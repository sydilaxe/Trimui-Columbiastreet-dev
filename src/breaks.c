#include "breaks.h"
#include "safefile.h" /* lib/brickio: saved whole, or the old file kept */
#include "samplefs.h" /* lib/brickio: sample names and folders, the same in every app */

#include <ctype.h>
#include <errno.h>
#include <dirent.h>
#include <pthread.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

Bank banks[MAX_BANKS];
int nbanks;
BassSample bass_smp[MAX_BASS];
int nbass;

static float sr = 48000.f;

void breaks_set_rate(int rate) { sr = (float)rate; }

/* ------------------------------------------------------------------ wav */

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

/* any PCM or float WAV, mixed to mono and resampled to the engine rate */
static float *load_wav(const char *path, int *out_len, float max_secs)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 44 || sz > 64 * 1024 * 1024) {
        fclose(f);
        return NULL;
    }
    uint8_t *buf = malloc(sz);
    int ok = buf && fread(buf, 1, sz, f) == (size_t)sz;
    fclose(f);
    if (!ok || memcmp(buf, "RIFF", 4) || memcmp(buf + 8, "WAVE", 4)) {
        free(buf);
        return NULL;
    }
    int fmt = 0, ch = 0, rate = 0, bits = 0;
    const uint8_t *data = NULL;
    uint32_t dlen = 0;
    for (long p = 12; p + 8 <= sz;) {
        uint32_t clen = rd32(buf + p + 4);
        if (clen > (uint32_t)(sz - p - 8))
            clen = (uint32_t)(sz - p - 8);
        if (!memcmp(buf + p, "fmt ", 4) && clen >= 16) {
            fmt = rd16(buf + p + 8);
            ch = rd16(buf + p + 10);
            rate = (int)rd32(buf + p + 12);
            bits = rd16(buf + p + 22);
            if (fmt == 0xFFFE && clen >= 26)
                fmt = rd16(buf + p + 32);
        }
        else if (!memcmp(buf + p, "data", 4)) {
            data = buf + p + 8;
            dlen = clen;
        }
        p += 8 + clen + (clen & 1);
    }
    int bps = bits / 8;
    if (!data || ch < 1 || rate < 4000 || bps < 1 || !((fmt == 1 && bps <= 4) || (fmt == 3 && bps == 4))) {
        free(buf);
        return NULL;
    }
    int frames = (int)(dlen / (bps * ch));
    double ratio = (double)rate / sr;
    int n = (int)(frames / ratio);
    if (n > (int)(max_secs * sr))
        n = (int)(max_secs * sr);
    if (n < 16) {
        free(buf);
        return NULL;
    }
    float *mono = malloc(frames * sizeof(float));
    float *out = malloc(n * sizeof(float));
    if (!mono || !out) {
        free(mono);
        free(out);
        free(buf);
        return NULL;
    }
    for (int i = 0; i < frames; i++) {
        float acc = 0.f;
        for (int c = 0; c < ch; c++) {
            const uint8_t *q = data + ((size_t)i * ch + c) * bps;
            float x;
            if (fmt == 3) {
                uint32_t u = rd32(q);
                memcpy(&x, &u, 4);
            }
            else if (bps == 1)
                x = (q[0] - 128) / 128.f;
            else if (bps == 2)
                x = (int16_t)rd16(q) / 32768.f;
            else if (bps == 3)
                x = (int32_t)((uint32_t)q[0] << 8 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 24) / 2147483648.f;
            else
                x = (int32_t)rd32(q) / 2147483648.f;
            acc += x;
        }
        mono[i] = acc / ch;
    }
    free(buf);
    for (int i = 0; i < n; i++) {
        double pos = i * ratio;
        int j = (int)pos;
        float fr = (float)(pos - j);
        float a = mono[j < frames ? j : frames - 1], b = mono[j + 1 < frames ? j + 1 : frames - 1];
        out[i] = a + (b - a) * fr;
    }
    free(mono);
    *out_len = n;
    return out;
}

/* ---------------------------------------------------------------- names */

/* "amen_153bpm.wav" -> 153; "think-112.wav" -> 112; else 0 */
static float bpm_from_name(const char *s)
{
    const char *p = strcasestr(s, "bpm");
    if (p) {
        const char *q = p;
        while (q > s && isdigit((unsigned char)q[-1]))
            q--;
        if (q < p) {
            float v = (float)atof(q);
            if (v >= 50.f && v <= 300.f)
                return v;
        }
        if (isdigit((unsigned char)p[3])) {
            float v = (float)atof(p + 3);
            if (v >= 50.f && v <= 300.f)
                return v;
        }
    }
    for (const char *q = s; *q; q++)
        if (isdigit((unsigned char)*q) && (q == s || !isalnum((unsigned char)q[-1]))) {
            float v = (float)atof(q);
            int len = 0;
            while (isdigit((unsigned char)q[len]))
                len++;
            if (len >= 2 && len <= 3 && v >= 60.f && v <= 250.f && !isalpha((unsigned char)q[len]))
                return v;
        }
    return 0.f;
}

/* labels are unique: a repeat ends in 2, 3, ... */
static void dedupe(char *out, const char *taken, int stride, int n)
{
    for (int tries = 2; tries < 10; tries++) {
        int clash = 0;
        for (int i = 0; i < n; i++)
            clash |= !strcmp(taken + i * stride, out);
        if (!clash)
            return;
        int l = (int)strlen(out);
        if (l >= 6)
            l = 5;
        out[l] = (char)('0' + tries);
        out[l + 1] = 0;
    }
}

/* bass names: the first 6 letters and digits after the number prefix,
 * separators dropped ("001_fat_808_sub" -> FAT808) */
static void label_compact(const char *s, char *out)
{
    int k = 0;
    while (isdigit((unsigned char)*s) || *s == '_' || *s == '-' || *s == ' ')
        s++;
    for (; *s && *s != '.' && k < 6; s++)
        if (isalnum((unsigned char)*s))
            out[k++] = (char)toupper((unsigned char)*s);
    if (!k)
        out[k++] = '?';
    out[k] = 0;
}

/* up to 6 characters before the first '_', '.', '-' or space, upper-cased */
static void label_from_name(const char *s, char *out)
{
    int k = 0;
    for (; *s && k < 6; s++) {
        if (*s == '_' || *s == '.' || *s == '-' || *s == ' ') {
            if (k)
                break;
            continue;
        }
        if (isdigit((unsigned char)*s) && !k)
            continue; /* "000_amen" -> AMEN */
        out[k++] = (char)toupper((unsigned char)*s);
    }
    if (!k)
        out[k++] = '?';
    out[k] = 0;
}

/* -------------------------------------------------------------- slicing */

static int band_tag(const float *x, int n)
{
    /* first 40 ms: share of energy below ~150 Hz and above ~5 kHz */
    float lp = 0.f, lp2 = 0.f, el = 0.f, eh = 0.f, et = 1e-9f;
    float kl = 1.f - expf(-2.f * (float)M_PI * 150.f / sr);
    float kh = 1.f - expf(-2.f * (float)M_PI * 5000.f / sr);
    int m = (int)(0.04f * sr);
    if (m > n)
        m = n;
    for (int i = 0; i < m; i++) {
        lp += kl * (x[i] - lp);
        lp2 += kh * (x[i] - lp2);
        float hi = x[i] - lp2;
        el += lp * lp;
        eh += hi * hi;
        et += x[i] * x[i];
    }
    if (el / et > 0.35f)
        return TAG_KICK;
    if (eh / et > 0.3f)
        return TAG_HAT;
    return TAG_SNARE;
}

static float clampf01(float x) { return x < 0.f ? 0.f : x > 1.f ? 1.f : x; }

/* each slice's tag, and how much of a kick and of a snare it starts with next to the others of its break: the level under
 * ~100 Hz, and above ~200 Hz, in its first 50 ms. Measured against the break's own loudest, so a thin recording's kicks
 * show as well as a heavy one's */
static void tag_slices(Bank *b)
{
    float lo[MAX_SLICES], hi[MAX_SLICES], ml = 1e-9f, mh = 1e-9f;
    float kl = 1.f - expf(-2.f * (float)M_PI * 100.f / sr), kh = 1.f - expf(-2.f * (float)M_PI * 200.f / sr);
    for (int i = 0; i < b->nslices; i++) {
        const float *x = b->data + b->start[i];
        int n = b->start[i + 1] - b->start[i], m = (int)(0.05f * sr);
        b->tag[i] = (uint8_t)band_tag(x, n);
        float a = 0.f, a2 = 0.f, c = 0.f, el = 0.f, eh = 0.f;
        for (int k = 0; k < m && k < n; k++) {
            a += kl * (x[k] - a), a2 += kl * (a - a2), c += kh * (x[k] - c);
            el += a2 * a2, eh += (x[k] - c) * (x[k] - c);
        }
        lo[i] = sqrtf(el), hi[i] = sqrtf(eh);
        ml = fmaxf(ml, lo[i]), mh = fmaxf(mh, hi[i]);
    }
    for (int i = 0; i < b->nslices; i++) {
        float k = lo[i] / ml, s = hi[i] / mh;
        b->kick[i] = (uint8_t)(100.f * k * clampf01(1.f - 0.6f * (s - k)));
        b->snare[i] = (uint8_t)(100.f * s * clampf01(1.f - 0.6f * (k - s)));
    }
}

static void finish_bank(Bank *b)
{
    b->start[b->nslices] = b->len;
    tag_slices(b);
    float pk = 1e-9f;
    for (int i = 0; i < b->len; i++)
        pk = fmaxf(pk, fabsf(b->data[i]));
    /* bring every bank to the same peak so switching keeps the level */
    float g = 0.9f / pk;
    for (int i = 0; i < b->len; i++)
        b->data[i] *= g;
    for (int k = 0; k < NPEAK; k++) {
        int a = (int)((long long)b->len * k / NPEAK), e = (int)((long long)b->len * (k + 1) / NPEAK);
        float m = 0.f;
        for (int i = a; i < e; i++)
            m = fmaxf(m, fabsf(b->data[i]));
        b->peak[k] = m;
    }
}

/* tempo for a loop with none in its name: the bar count that puts it
 * nearest 140 BPM */
static float guess_bpm(float secs)
{
    static const int bars[] = {1, 2, 4, 8, 3};
    float best = 0.f, err = 1e9f;
    for (unsigned i = 0; i < sizeof bars / sizeof bars[0]; i++) {
        float bpm = bars[i] * 240.f / secs;
        if (bpm < 70.f || bpm > 200.f)
            continue;
        float e = fabsf(bpm - 140.f) + (bars[i] == 3 ? 30.f : 0.f);
        if (e < err) {
            err = e;
            best = bpm;
        }
    }
    return best > 0.f ? best : 240.f / secs;
}

/* Onsets from a 4 ms high-passed energy envelope: a hop louder than the
 * last 24 ms by more than e^1 starts a slice. Each start is moved back to
 * just before the attack, and with a known tempo snapped to the 16th grid
 * when it lies close to it. Takes ownership of data. */
/* the slices at the loop's hits: onsets in its energy, each moved back to
 * where its attack begins, put on the 16th grid when the tempo is known */
static void slice_hits(Bank *b, float bpm)
{
    int len = b->len;
    float g = sr * 15.f / b->bpm; /* samples per 16th */
    int hop = (int)(0.004f * sr), nh = len / hop;
    float *e = malloc((nh + 1) * sizeof(float));
    float emax = 1e-9f, prev = 0.f;
    for (int h = 0; h < nh; h++) {
        float s = 1e-7f;
        for (int i = h * hop; i < (h + 1) * hop; i++) {
            float d = b->data[i] - prev;
            prev = b->data[i];
            s += d * d;
        }
        e[h] = s;
        emax = fmaxf(emax, s);
    }
    b->nslices = 1;
    b->start[0] = 0;
    b->at[0] = 0.f;
    int last = 0;
    for (int h = 1; h + 1 < nh && b->nslices < MAX_SLICES; h++) {
        float mean = 0.f;
        int k0 = h - 6 < 0 ? 0 : h - 6;
        for (int k = k0; k < h; k++)
            mean += e[k];
        mean /= (h - k0);
        if (logf(e[h]) - logf(mean) <= 1.f || e[h] < emax * 0.001f || logf(e[h]) < logf(e[h + 1]) - 0.3f)
            continue;
        if ((h - last) * hop < 0.05f * sr)
            continue;
        last = h;
        /* back to where the hop's attack begins, less a millisecond */
        int a = h * hop;
        float pk = 0.f;
        for (int i = a; i < a + hop; i++)
            pk = fmaxf(pk, fabsf(b->data[i]));
        int s = a;
        while (s < a + hop && fabsf(b->data[s]) < pk * 0.2f)
            s++;
        s -= (int)(0.001f * sr);
        float at = s / g;
        float snap = roundf(at);
        if (bpm > 0.f && fabsf(at - snap) < 0.3f)
            at = snap;
        if (s <= b->start[b->nslices - 1] + hop)
            continue;
        b->start[b->nslices] = s;
        b->at[b->nslices] = at;
        b->nslices++;
    }
    free(e);
}

int bank_from_loop(Bank *b, const char *name, float *data, int len, float bpm)
{
    memset(b, 0, sizeof *b);
    snprintf(b->name, sizeof b->name, "%s", name);
    b->data = data;
    b->len = len;
    float secs = len / sr;
    b->bpm = bpm > 0.f ? bpm : guess_bpm(secs);
    float g = sr * 15.f / b->bpm; /* samples per 16th */
    b->steps = (int)(len / g + 0.5f);
    if (b->steps < 1)
        b->steps = 1;

    b->timed = bpm > 0.f;
    slice_hits(b, bpm);
    finish_bank(b);
    return 1;
}

static const char *const chop_names[NCHOP] = {"HITS", "16THS", "8THS", "BEATS"};
const char *chop_name(int style) { return style == CHOP_CUT ? "CUT" : style >= 0 && style < NCHOP ? chop_names[style] : "?"; }

int bank_chop(Bank *b, int style)
{
    if (b->chop == CHOP_CUT || style < 0 || style >= NCHOP || !b->data || b->len < 2)
        return 0;
    if (style == CHOP_HITS)
        slice_hits(b, b->timed ? b->bpm : 0.f);
    else {
        /* evenly, every 16th, 8th or beat (fewer when that would be over MAX_SLICES) */
        int every = style == CHOP_16 ? 1 : style == CHOP_8 ? 2 : 4;
        while ((b->steps + every - 1) / every > MAX_SLICES)
            every *= 2;
        double g = (double)b->len / b->steps; /* samples per 16th, as the loop is */
        b->nslices = 0;
        for (int st = 0; st < b->steps && b->nslices < MAX_SLICES; st += every) {
            b->start[b->nslices] = (int)(st * g + 0.5);
            b->at[b->nslices] = (float)st;
            b->nslices++;
        }
    }
    b->start[b->nslices] = b->len;
    tag_slices(b);
    b->chop = (uint8_t)style;
    return 1;
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* sorted names of the entries in dir; wavs only, or directories only */
static int list_dir(const char *dir, char **names, int max, int want_dirs)
{
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int n = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) && n < max) {
        const char *nm = ent->d_name;
        if (nm[0] == '.')
            continue;
        char path[1100];
        snprintf(path, sizeof path, "%s/%s", dir, nm);
        struct stat st;
        if (stat(path, &st) != 0)
            continue;
        size_t l = strlen(nm);
        if (want_dirs ? S_ISDIR(st.st_mode) : (S_ISREG(st.st_mode) && l > 4 && !strcasecmp(nm + l - 4, ".wav")))
            names[n++] = strdup(nm);
    }
    closedir(d);
    qsort(names, n, sizeof *names, cmp_str);
    return n;
}

/* a folder of slices, joined into one loop with a slice per file */
static int bank_from_folder(Bank *b, const char *dir, const char *name)
{
    char *files[MAX_SLICES];
    int nf = list_dir(dir, files, MAX_SLICES, 0);
    if (!nf)
        return 0;
    float *parts[MAX_SLICES];
    int lens[MAX_SLICES], total = 0, np = 0;
    for (int i = 0; i < nf; i++) {
        char path[2200];
        snprintf(path, sizeof path, "%s/%s", dir, files[i]);
        int n = 0;
        float *d = load_wav(path, &n, 4.f);
        if (d) {
            parts[np] = d;
            lens[np++] = n;
            total += n;
        }
        free(files[i]);
    }
    if (!np)
        return 0;
    memset(b, 0, sizeof *b);
    label_from_name(name, b->name);
    b->chop = CHOP_CUT;
    b->data = malloc(total * sizeof(float));
    b->len = total;
    int pos = 0;
    for (int i = 0; i < np; i++) {
        memcpy(b->data + pos, parts[i], lens[i] * sizeof(float));
        free(parts[i]);
        b->start[i] = pos;
        pos += lens[i];
    }
    b->nslices = np;
    float bpm = bpm_from_name(name);
    b->bpm = bpm > 0.f ? bpm : guess_bpm(total / sr);
    float g = sr * 15.f / b->bpm;
    b->steps = (int)(total / g + 0.5f);
    if (b->steps < 1)
        b->steps = 1;
    /* named with a tempo, the slices are taken as evenly spread over the
     * loop (a break cut on the grid); otherwise by their lengths */
    for (int i = 0; i < np; i++)
        b->at[i] = bpm > 0.f ? (float)i * b->steps / np : b->start[i] / g;
    finish_bank(b);
    /* a kit named by its files tags better than the spectrum guess */
    char *fn[MAX_SLICES];
    int nn = list_dir(dir, fn, MAX_SLICES, 0);
    for (int i = 0; i < nn; i++) {
        if (i < b->nslices) {
            if (strcasestr(fn[i], "kick") || strcasestr(fn[i], "bd"))
                b->tag[i] = TAG_KICK;
            else if (strcasestr(fn[i], "snare") || strcasestr(fn[i], "sd"))
                b->tag[i] = TAG_SNARE;
            else if (strcasestr(fn[i], "hh") || strcasestr(fn[i], "hat") || strcasestr(fn[i], "ride"))
                b->tag[i] = TAG_HAT;
        }
        free(fn[i]);
    }
    return 1;
}

/* a set made here for sampling into (it has the mark) */
static int is_sample_set(const char *dir)
{
    char p[1100];
    snprintf(p, sizeof p, "%s/" SET_MARK, dir);
    return access(p, F_OK) == 0;
}

/* one set's banks into out[] (from *n on): its .wav files are loops, its
 * folders pre-chopped breaks, files first, then folders, in name order */
/* folders: its folders are pre-chopped banks (not for the loose set BREAKS, breaks/ itself: its folders are sets) */
static int load_set_dir(const char *dir, Bank *out, int *n, int folders)
{
    char *names[MAX_SET_BANKS * 2];
    int added = 0;
    int nn = list_dir(dir, names, MAX_SET_BANKS * 2, 0);
    for (int i = 0; i < nn; i++) {
        char path[1100], label[8];
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        int len = 0;
        float *d = *n < MAX_SET_BANKS ? load_wav(path, &len, 16.f) : NULL;
        if (d) {
            label_from_name(names[i], label);
            dedupe(label, out[0].name, sizeof(Bank), *n);
            float bpm = bpm_from_name(names[i]);
            int nb = 0;
            const char *u = strchr(names[i], '_');
            if (!bpm && u && sscanf(u + 1, "%dBAR", &nb) == 1 && nb > 0 && nb <= 64)
                bpm = nb * 16 * 15.f * sr / len; /* NAME_2BAR.wav: in time, the tempo exact from the length */
            bank_from_loop(&out[(*n)++], label, d, len, bpm);
            added++;
            fprintf(stderr, "breaks: %s -> %s, %d slices, %.1f BPM, %d steps\n", names[i], label,
                    out[*n - 1].nslices, out[*n - 1].bpm, out[*n - 1].steps);
        }
        else
            fprintf(stderr, "breaks: skipped %s\n", path);
        free(names[i]);
    }
    nn = folders ? list_dir(dir, names, MAX_SET_BANKS * 2, 1) : 0;
    for (int i = 0; i < nn; i++) {
        char path[1100];
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        if (*n < MAX_SET_BANKS && bank_from_folder(&out[*n], path, names[i])) {
            dedupe(out[*n].name, out[0].name, sizeof(Bank), *n);
            (*n)++;
            added++;
            fprintf(stderr, "breaks: %s/ -> %s, %d slices\n", names[i], out[*n - 1].name, out[*n - 1].nslices);
        }
        free(names[i]);
    }
    if (!added && is_sample_set(dir) && *n < MAX_SET_BANKS) {
        /* made for sampling into, nothing in it yet: a silent bar to stand in for the first recording */
        int len = (int)(2.f * sr);
        float *d = calloc((size_t)len, sizeof(float));
        if (d) {
            bank_from_loop(&out[(*n)++], EMPTY_BANK, d, len, 120.f);
            added++;
        }
    }
    return added;
}


/* ------------------------------------------------------------ recordings */

static char rec_dir[512];
void breaks_set_rec_dir(const char *dir) { snprintf(rec_dir, sizeof rec_dir, "%s", dir ? dir : ""); }

int breaks_rec_file(char *out, int n, const char *dir, int k, int bars, int chop)
{
    char tail[16] = "";
    if (chop > CHOP_HITS && chop < NCHOP)
        snprintf(tail, sizeof tail, "_%s", chop_name(chop));
    if (bars > 0)
        return snprintf(out, (size_t)n, "%s/REC%d_%dBAR%s.wav", dir, k, bars, tail);
    return snprintf(out, (size_t)n, "%s/REC%d%s.wav", dir, k, tail);
}

/* rec/'s recordings after a set's banks (RECn_<bars>BAR[_<chop>].wav, or free) */
static int load_rec_dir(Bank *out, int *n)
{
    if (!rec_dir[0])
        return 0;
    char *names[MAX_BANKS];
    int nn = list_dir(rec_dir, names, MAX_BANKS, 0), added = 0;
    for (int i = 0; i < nn; i++) {
        int k = 0, bars = 0, chop = CHOP_HITS;
        const char *nm = names[i];
        if (sscanf(nm, "REC%d", &k) == 1 && k >= 1 && k <= NREC && *n < MAX_BANKS) {
            const char *u = strchr(nm, '_');
            if (u)
                sscanf(u + 1, "%dBAR", &bars);
            for (int c = CHOP_16; c < NCHOP; c++) {
                char t[16];
                snprintf(t, sizeof t, "_%s.", chop_name(c));
                if (strstr(nm, t))
                    chop = c;
            }
            char path[1100];
            snprintf(path, sizeof path, "%s/%s", rec_dir, nm);
            int len = 0;
            float *d = load_wav(path, &len, REC_MAX_SECS);
            if (d) {
                char label[8];
                snprintf(label, sizeof label, "REC%d", k);
                /* recorded in time: exactly bars x 16 16ths long, so the tempo is in the length */
                float bpm = bars > 0 ? bars * 16 * 15.f * sr / len : 0.f;
                Bank *b = &out[(*n)++];
                bank_from_loop(b, label, d, len, bpm);
                if (chop != CHOP_HITS)
                    bank_chop(b, chop);
                added++;
                fprintf(stderr, "breaks: %s -> %s, %d slices (%s), %.2f BPM\n", nm, label, b->nslices, chop_name(b->chop), b->bpm);
            }
        }
        free(names[i]);
    }
    return added;
}

/* ----------------------------------------------------------------- sets */

static char set_root[512] = "breaks";
static char set_names[MAX_SETS][SET_NAME];
static int nsets, set_loose = -1, set_cur = -1;
static char choice_path[512];

static int has_wavs(const char *dir)
{
    char *nm[1];
    int n = list_dir(dir, nm, 1, 0);
    if (n)
        free(nm[0]);
    return n;
}

static long file_size(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) ? (long)st.st_size : -1;
}

/* Before sets, the curated breaks sat straight in breaks/ (AMEN_153bpm.wav,
 * AMENCUT_149bpm/, JUNGLE/); an update now brings them in breaks/DIRT/ and
 * leaves the old copies behind. A file there that is the same size as its
 * namesake in DIRT/ is that copy: it goes, and so does a folder it empties. */
static void tidy_legacy(const char *root)
{
    char dirt[700];
    snprintf(dirt, sizeof dirt, "%s/" CURATED_SET, root);
    struct stat st;
    if (stat(dirt, &st) != 0 || !S_ISDIR(st.st_mode))
        return;
    char *names[MAX_SETS * 2];
    int n = list_dir(dirt, names, MAX_SETS * 2, 0);
    for (int i = 0; i < n; i++) {
        char a[1400], b[1400];
        snprintf(a, sizeof a, "%s/%s", root, names[i]);
        snprintf(b, sizeof b, "%s/%s", dirt, names[i]);
        long sa = file_size(a);
        if (sa >= 0 && sa == file_size(b) && unlink(a) == 0)
            fprintf(stderr, "breaks: removed the old copy of %s/%s\n", CURATED_SET, names[i]);
        free(names[i]);
    }
    n = list_dir(dirt, names, MAX_SETS * 2, 1);
    for (int i = 0; i < n; i++) {
        char olddir[1400], newdir[1400];
        snprintf(olddir, sizeof olddir, "%s/%s", root, names[i]);
        snprintf(newdir, sizeof newdir, "%s/%s", dirt, names[i]);
        char *files[MAX_SLICES * 2];
        int nf = list_dir(olddir, files, MAX_SLICES * 2, 0), gone = 0;
        for (int k = 0; k < nf; k++) {
            char a[2900], b[2900];
            snprintf(a, sizeof a, "%s/%s", olddir, files[k]);
            snprintf(b, sizeof b, "%s/%s", newdir, files[k]);
            long sa = file_size(a);
            gone += sa >= 0 && sa == file_size(b) && unlink(a) == 0;
            free(files[k]);
        }
        if (gone) {
            fprintf(stderr, "breaks: removed %d old files of %s/%s/\n", gone, CURATED_SET, names[i]);
            rmdir(olddir); /* only if nothing of the user's is left in it */
        }
        free(names[i]);
    }
}

int breaks_scan_sets(const char *root)
{
    char cur[SET_NAME] = "";
    if (set_cur >= 0)
        snprintf(cur, sizeof cur, "%s", set_names[set_cur]);
    snprintf(set_root, sizeof set_root, "%s", root);
    tidy_legacy(root);
    nsets = 0;
    set_loose = -1;
    if (has_wavs(root)) {
        set_loose = nsets;
        snprintf(set_names[nsets++], SET_NAME, "%s", LOOSE_SET);
    }
    char *names[MAX_SETS];
    int n = list_dir(root, names, MAX_SETS, 1);
    for (int i = 0; i < n; i++) {
        char path[1100];
        snprintf(path, sizeof path, "%s/%s", root, names[i]);
        int any = has_wavs(path);
        if (!any) { /* a set of pre-chopped breaks only */
            char *sub[MAX_BANKS];
            int ns = list_dir(path, sub, MAX_BANKS, 1);
            for (int k = 0; k < ns; k++) {
                char sp[2200];
                snprintf(sp, sizeof sp, "%s/%s", path, sub[k]);
                any |= has_wavs(sp) > 0;
                free(sub[k]);
            }
        }
        any |= is_sample_set(path); /* made for sampling into: listed while still empty */
        if (any && nsets < MAX_SETS)
            snprintf(set_names[nsets++], SET_NAME, "%s", names[i]);
        free(names[i]);
    }
    set_cur = cur[0] ? breaks_find_set(cur) : -1; /* the set in banks[] keeps its place by name */
    return nsets;
}

int breaks_nsets(void) { return nsets; }
const char *breaks_set_name(int i) { return i >= 0 && i < nsets ? set_names[i] : ""; }
int breaks_set_current(void) { return set_cur; }

int breaks_find_set(const char *name)
{
    for (int i = 0; i < nsets; i++)
        if (!strcmp(set_names[i], name))
            return i;
    for (int i = 0; i < nsets; i++)
        if (!strcasecmp(set_names[i], name))
            return i;
    return -1;
}

static void set_dir(int i, char *buf, int len)
{
    if (i == set_loose)
        snprintf(buf, len, "%s", set_root);
    else
        snprintf(buf, len, "%s/%s", set_root, set_names[i]);
}

void breaks_set_choice_file(const char *path) { snprintf(choice_path, sizeof choice_path, "%s", path); }

static void save_choice(void)
{
    if (!choice_path[0] || set_cur < 0)
        return;
    SafeFile sf;
    FILE *f = safe_open(&sf, choice_path);
    if (f)
        fprintf(f, "%s\n", set_names[set_cur]);
    safe_close(&sf, 0);
}

int breaks_load_set(int i)
{
    if (i < 0 || i >= nsets)
        return 0;
    char dir[1100];
    set_dir(i, dir, sizeof dir);
    fprintf(stderr, "breaks: set %s\n", set_names[i]);
    set_cur = i;
    int n = load_set_dir(dir, banks, &nbanks, i != set_loose);
    load_rec_dir(banks, &nbanks);
    return n;
}

int breaks_new_set(char *name, int n)
{
    /* SAMPLES1, SAMPLES2 ...: brickio's samplefs, the same folders as the other apps' */
    sfs_fresh_folder(set_root, SAMPLE_SET, name, n);
    if (sfs_make_folder(set_root, name, SET_MARK, SET_MARK_TEXT))
        return -1;
    char root[sizeof set_root];
    snprintf(root, sizeof root, "%s", set_root); /* (scanning sets set_root from its argument) */
    breaks_scan_sets(root);
    return breaks_find_set(name);
}

static int is_rec_name(const char *nm) { return !strncmp(nm, "REC", 3) && nm[3] >= '1' && nm[3] <= '0' + NREC && !nm[4]; }

int breaks_set_count(void)
{
    int c = 0;
    for (int i = 0; i < nbanks; i++)
        c += !is_rec_name(banks[i].name) && strcmp(banks[i].name, EMPTY_BANK);
    return c;
}

static int has_empty(void)
{
    for (int i = 0; i < nbanks; i++)
        if (!strcmp(banks[i].name, EMPTY_BANK))
            return 1;
    return 0;
}

int breaks_set_takes_more(void)
{
    return set_cur >= 0 && strcmp(set_names[set_cur], CURATED_SET) && breaks_set_count() < MAX_SET_BANKS &&
           (nbanks < MAX_BANKS || has_empty());
}

int breaks_set_add_name(char *path, int n, char *label, int bars)
{
    if (!breaks_set_takes_more())
        return 0;
    char dir[1100];
    set_dir(set_cur, dir, sizeof dir);
    for (int k = 1; k < 100; k++) {
        char lb[8];
        snprintf(lb, sizeof lb, "S%02d", k);
        int used = 0;
        for (int i = 0; i < nbanks && !used; i++)
            used = !strcmp(banks[i].name, lb);
        /* nor a file of that name not loaded (one past the 32, say) */
        char *nm[MAX_SET_BANKS * 2];
        int nn = used ? 0 : list_dir(dir, nm, MAX_SET_BANKS * 2, 0);
        for (int i = 0; i < nn; i++) {
            char l2[8];
            label_from_name(nm[i], l2);
            used |= !strcmp(l2, lb);
            free(nm[i]);
        }
        if (used)
            continue;
        snprintf(label, 8, "%s", lb);
        if (bars > 0)
            snprintf(path, (size_t)n, "%s/%s_%dBAR.wav", dir, lb, bars);
        else
            snprintf(path, (size_t)n, "%s/%s.wav", dir, lb);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------ naming and moving */

/* where bank i came from: RECn's file in rec/, or the set's file or folder whose label (the loader's, repeats
 * numbered the same way) is its name. *what: 1 rec/, 2 the set; 0 when none (the stand-in, the fallback) */
int breaks_bank_file(int i, char *path, int n, int *what)
{
    *what = 0;
    if (i < 0 || i >= nbanks || !strcmp(banks[i].name, EMPTY_BANK))
        return 0;
    const char *nm = banks[i].name;
    if (is_rec_name(nm)) {
        char *names[MAX_BANKS];
        int nn = rec_dir[0] ? list_dir(rec_dir, names, MAX_BANKS, 0) : 0, found = 0;
        char pre[8], pre2[8];
        snprintf(pre, sizeof pre, "%s_", nm);
        snprintf(pre2, sizeof pre2, "%s.", nm);
        for (int k = 0; k < nn; k++) {
            if (!found && (!strncmp(names[k], pre, strlen(pre)) || !strncmp(names[k], pre2, strlen(pre2)))) {
                snprintf(path, (size_t)n, "%s/%s", rec_dir, names[k]);
                found = 1;
            }
            free(names[k]);
        }
        if (found)
            *what = 1;
        return found;
    }
    if (set_cur < 0)
        return 0;
    char dir[1100];
    set_dir(set_cur, dir, sizeof dir);
    char labels[MAX_SET_BANKS * 4][8];
    int nl = 0, found = 0;
    for (int pass = 0; pass < 2 && !found; pass++) { /* the files, then the folders, as load_set_dir */
        char *names[MAX_SET_BANKS * 2];
        int nn = list_dir(dir, names, MAX_SET_BANKS * 2, pass);
        for (int k = 0; k < nn; k++) {
            if (!found && nl < MAX_SET_BANKS * 4) {
                label_from_name(names[k], labels[nl]);
                dedupe(labels[nl], labels[0], 8, nl);
                if (!strcmp(labels[nl], nm)) {
                    snprintf(path, (size_t)n, "%s/%s", dir, names[k]);
                    found = 1;
                }
                nl++;
            }
            free(names[k]);
        }
    }
    if (found)
        *what = 2;
    return found;
}

int breaks_set_is_curated(int i) { return i >= 0 && i < nsets && !strcmp(set_names[i], CURATED_SET); }

int breaks_bank_move(int i, const char *name, const char *to, char *label, char *err, int en)
{
    char from[1100];
    int what;
    if (!breaks_bank_file(i, from, sizeof from, &what)) {
        snprintf(err, (size_t)en, "NO FILE FOR %s", i >= 0 && i < nbanks ? banks[i].name : "?");
        return 0;
    }
    if (what == 2 && breaks_set_is_curated(set_cur)) {
        snprintf(err, (size_t)en, "%s'S BREAKS STAY: UPDATES REPLACE THEM", CURATED_SET);
        return 0;
    }
    char nm[NP_NAME_MAX + 1];
    np_fit(nm, sizeof nm, name, NP_NAME_MAX);
    if (!name || !*nm || strcmp(nm, name)) {
        snprintf(err, (size_t)en, "NOT A NAME");
        return 0;
    }
    /* the folder: a set's (not DIRT), or a new one made for sampling into */
    int ti = to && *to ? breaks_find_set(to) : -1;
    if (ti >= 0 && breaks_set_is_curated(ti)) {
        snprintf(err, (size_t)en, "NOT INTO %s: UPDATES REPLACE IT", CURATED_SET);
        return 0;
    }
    char dir[1100];
    if (ti >= 0)
        set_dir(ti, dir, sizeof dir);
    else {
        int r = sfs_make_folder(set_root, to, SET_MARK, SET_MARK_TEXT);
        if (r) {
            snprintf(err, (size_t)en, r == EINVAL ? "NOT A FOLDER NAME" : "COULDN'T MAKE %.20s", to ? to : "");
            return 0;
        }
        snprintf(dir, sizeof dir, "%s/%s", set_root, to);
    }
    /* its new name: the name, then what followed the old one's first '_' (its bars, its tempo, its cut) */
    char tail[256], dest[1300];
    sfs_split(from, NULL, 0, tail, sizeof tail);
    int r = sfs_move(from, dir, name, tail, dest, sizeof dest);
    if (r == EEXIST) {
        snprintf(err, (size_t)en, "%.16s IS TAKEN THERE", name);
        return 0;
    }
    if (r) {
        snprintf(err, (size_t)en, "COULDN'T MOVE IT (%s)", strerror(r));
        return 0;
    }
    if (ti < 0) { /* the new folder listed (the set in banks[] keeps its place by name) */
        char root[sizeof set_root];
        snprintf(root, sizeof root, "%s", set_root);
        breaks_scan_sets(root);
    }
    /* its label, as the set's loader will give it, unique among the banks in */
    char lb[8];
    label_from_name(dest + strlen(dir) + 1, lb);
    char taken[MAX_BANKS][8];
    int nt = 0;
    for (int k = 0; k < nbanks; k++)
        if (k != i)
            snprintf(taken[nt++], 8, "%s", banks[k].name);
    dedupe(lb, taken[0], 8, nt);
    snprintf(label, 8, "%s", lb);
    return 1;
}

int breaks_load_chosen(void)
{
    int i = -1;
    FILE *f = choice_path[0] ? fopen(choice_path, "r") : NULL;
    if (f) {
        char line[SET_NAME + 8] = "";
        if (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            i = breaks_find_set(line);
        }
        fclose(f);
    }
    if (i < 0)
        i = breaks_find_set(CURATED_SET);
    if (i < 0)
        i = 0;
    return breaks_load_set(i);
}

/* Switching while the music plays: the new set loads into next[] on its own
 * thread; once it is in, breaks_switch_commit swaps it in under the audio
 * lock (a memcpy), and breaks_switch_cleanup frees the old samples after. */
static Bank next[MAX_BANKS], old[MAX_BANKS];
static int nnext, nold, next_set;
static volatile int sw_state; /* SWITCH_IDLE, SWITCH_LOADING, SWITCH_READY */
static pthread_t sw_thread;

static void *switch_main(void *arg)
{
    (void)arg;
    char dir[1100];
    set_dir(next_set, dir, sizeof dir);
    nnext = 0;
    if (load_set_dir(dir, next, &nnext, next_set != set_loose))
        load_rec_dir(next, &nnext);
    __sync_synchronize();
    sw_state = SWITCH_READY;
    return NULL;
}

int breaks_switch_start(int i)
{
    if (sw_state != SWITCH_IDLE || i < 0 || i >= nsets)
        return 0;
    next_set = i;
    sw_state = SWITCH_LOADING;
    if (pthread_create(&sw_thread, NULL, switch_main, NULL) != 0) {
        switch_main(NULL);
        return 1;
    }
    pthread_detach(sw_thread);
    return 1;
}

int breaks_switch_state(void) { return sw_state; }
int breaks_switch_target(void) { return sw_state != SWITCH_IDLE ? next_set : -1; }

int breaks_switch_commit(void)
{
    if (sw_state != SWITCH_READY)
        return 0;
    __sync_synchronize();
    if (!nnext) { /* nothing in it would load: keep what plays */
        sw_state = SWITCH_IDLE;
        return -1;
    }
    memcpy(old, banks, sizeof(Bank) * nbanks);
    nold = nbanks;
    memcpy(banks, next, sizeof(Bank) * nnext);
    nbanks = nnext;
    nnext = 0;
    set_cur = next_set;
    return 1;
}

void breaks_switch_cleanup(void)
{
    if (sw_state != SWITCH_READY)
        return;
    for (int i = 0; i < nold; i++)
        free(old[i].data);
    nold = 0;
    save_choice();
    sw_state = SWITCH_IDLE;
}

/* ----------------------------------------------------------------- bass */

/* the fundamental of a bass one-shot by autocorrelation (30-300 Hz),
 * taking the shortest lag that comes within 10% of the best */
static float detect_pitch(const float *x, int n)
{
    int a = (int)(0.03f * sr), w = (int)(0.08f * sr);
    int lmin = (int)(sr / 300.f), lmax = (int)(sr / 30.f);
    if (a + w + lmax > n) {
        a = 0;
        if (w + lmax > n)
            return 0.f;
    }
    static float r[4096];
    if (lmax >= 4096)
        lmax = 4095;
    float e0 = 1e-9f, best = 0.f;
    for (int i = 0; i < w; i++)
        e0 += x[a + i] * x[a + i];
    for (int l = lmin; l <= lmax; l++) {
        float s = 0.f, e1 = 1e-9f;
        for (int i = 0; i < w; i++) {
            s += x[a + i] * x[a + i + l];
            e1 += x[a + i + l] * x[a + i + l];
        }
        r[l] = s / sqrtf(e0 * e1);
        best = fmaxf(best, r[l]);
    }
    if (best < 0.5f)
        return 0.f;
    for (int l = lmin + 1; l < lmax; l++)
        if (r[l] >= best * 0.9f && r[l] >= r[l - 1] && r[l] >= r[l + 1]) {
            /* parabolic peak for a fractional lag */
            float d = r[l - 1] - 2.f * r[l] + r[l + 1];
            float off = d != 0.f ? 0.5f * (r[l - 1] - r[l + 1]) / d : 0.f;
            return sr / (l + off);
        }
    return 0.f;
}

int bass_load_dir(const char *dir)
{
    char *names[MAX_BASS];
    int n = list_dir(dir, names, MAX_BASS, 0), added = 0;
    for (int i = 0; i < n; i++) {
        char path[1100];
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        int len = 0;
        float *d = nbass < MAX_BASS ? load_wav(path, &len, 6.f) : NULL;
        if (d) {
            BassSample *s = &bass_smp[nbass++];
            label_compact(names[i], s->name);
            dedupe(s->name, bass_smp[0].name, sizeof(BassSample), nbass - 1);
            s->data = d;
            s->len = len;
            s->root_hz = detect_pitch(d, len);
            float pk = 1e-9f;
            for (int k = 0; k < len; k++)
                pk = fmaxf(pk, fabsf(d[k]));
            for (int k = 0; k < len; k++)
                d[k] *= 0.9f / pk;
            added++;
            fprintf(stderr, "bass: %s -> %s, root %.1f Hz\n", names[i], s->name, s->root_hz);
        }
        free(names[i]);
    }
    return added;
}

/* --------------------------------------------------------------- lookup */

/* Each slice belongs to the step nearest its onset. Two onsets closer
 * than a 16th share a step: the first is played and runs on through the
 * second. Returns the slice starting at this step and sets *exact, or the
 * slice still sounding from an earlier step. */
static int step_of(const Bank *b, int i) { return (int)floorf(b->at[i] + 0.5f); }

int bank_slice_at(const Bank *b, double step)
{
    double s = fmod(step, (double)b->steps);
    if (s < 0)
        s += b->steps;
    int si = (int)floor(s + 1e-3), i = 0;
    while (i + 1 < b->nslices && step_of(b, i + 1) <= si)
        i++;
    while (i > 0 && step_of(b, i - 1) == step_of(b, i))
        i--;
    return i;
}

int bank_slice_exact(const Bank *b, double step)
{
    int i = bank_slice_at(b, step);
    double s = fmod(step, (double)b->steps);
    if (s < 0)
        s += b->steps;
    return step_of(b, i) == (int)floor(s + 1e-3);
}

/* the end of slice i, past any later onsets sharing its step */
int bank_slice_end(const Bank *b, int i)
{
    int j = i + 1;
    while (j < b->nslices && step_of(b, j) == step_of(b, i))
        j++;
    return b->start[j];
}

int bank_count_tag(const Bank *b, int tag)
{
    int c = 0;
    for (int i = 0; i < b->nslices; i++)
        c += (b->tag[i] & tag) != 0;
    return c;
}

int bank_find_tag(const Bank *b, int tag, int nth)
{
    for (int i = 0; i < b->nslices; i++)
        if (b->tag[i] & tag) {
            if (!nth)
                return i;
            nth--;
        }
    return -1;
}

void bank_groove(const Bank *b, int bar, Groove *g)
{
    memset(g, 0, sizeof *g);
    int n = b->steps < 32 ? 16 : 32, bars = b->steps / 16;
    if (bars < 1)
        bars = 1;
    for (int i = 0; i < b->nslices; i++) {
        float at = b->at[i], r = floorf(at + 0.5f);
        if (r >= bars * 16)
            continue;
        int s = (((int)r - (bar % bars) * 16) % (bars * 16) + bars * 16) % (bars * 16);
        float k = b->kick[i] / 100.f, sn = b->snare[i] / 100.f;
        for (; s < 32; s += n) {
            g->kick[s] = fmaxf(g->kick[s], k), g->snare[s] = fmaxf(g->snare[s], sn);
            g->hit[s] = fmaxf(g->hit[s], fmaxf(0.3f, fmaxf(k, sn)));
        }
    }
}

/* ------------------------------------------------------------- fallback */

/* With no samples installed the app still plays: one bar of a plain drum
 * machine at 160 BPM, so the screens make sense until breaks/ is filled. */
void breaks_fallback(void)
{
    static const char pat[] = "KH.HSH.KK.KHS.HH"; /* K kick, S snare, H hat per 16th */
    float g = sr * 15.f / 160.f;
    int len = (int)(16 * g);
    float *d = calloc(len, sizeof(float));
    uint32_t rng = 1;
    for (int s = 0; s < 16; s++) {
        int p0 = (int)(s * g);
        for (int i = 0; p0 + i < len && i < (int)(0.4f * sr); i++) {
            float t = i / sr, x = 0.f;
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            float nz = (rng >> 8) * (2.f / 16777216.f) - 1.f;
            if (pat[s] == 'K')
                x = sinf(2.f * (float)M_PI * (50.f * t + 1.6f * (1.f - expf(-t / 0.03f)))) * expf(-t / 0.18f);
            else if (pat[s] == 'S')
                x = (0.6f * sinf(2.f * (float)M_PI * 190.f * t) * expf(-t / 0.06f) + 0.7f * nz * expf(-t / 0.12f));
            else if (pat[s] == 'H')
                x = 0.35f * nz * expf(-t / 0.03f);
            d[p0 + i] += x;
        }
    }
    bank_from_loop(&banks[nbanks++], "NOSMPL", d, len, 160.f);
}

void breaks_free(void)
{
    for (int i = 0; i < nbanks; i++)
        free(banks[i].data);
    for (int i = 0; i < nbass; i++)
        free(bass_smp[i].data);
    nbanks = nbass = 0;
}
