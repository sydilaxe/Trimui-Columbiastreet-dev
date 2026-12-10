/* Where the sound goes on a multichannel interface: see route.h */
#include "route.h"

#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void route_default(RouteSettings *s)
{
    memset(s, 0, sizeof *s);
    /* 3-6 breaks 1-4, 7 the bass, each mono; the reverb in the mix */
    for (int v = 0; v < NV; v++)
        s->dest[v] = RD_CH3 + v;
    for (int v = 0; v < RT_NREC; v++)
        s->rec_in[v] = RT_SAME;
}

int route_rec_pair(const RouteSettings *s, int v)
{
    int p = s->rec_in[v];
    if (p >= 0 && p < RT_INPAIRS)
        return p;
    return s->multichannel ? s->in_pair : s->pop_in_pair;
    s->dest[V_VERB] = RD_MIX;
}

/* a destination's channels, counted from 0: b -1 for a mono one; a -1 for the mix only */
static void dest_ch(int d, int *a, int *b)
{
    *a = *b = -1;
    if (d >= RD_CH3 && d <= RD_CH8)
        *a = 2 + d - RD_CH3;
    else if (d >= RD_PAIR34 && d <= RD_PAIR78)
        *a = 2 + 2 * (d - RD_PAIR34), *b = *a + 1;
}

int route_dest_fits(int d, int out_ch)
{
    int a, b;
    dest_ch(d, &a, &b);
    return a >= 0 && a < out_ch && b < out_ch;
}

int route_in_fits(int pair, int in_ch) { return 2 * pair + 1 < in_ch || (pair == 0 && in_ch == 1); }

const char *route_dest_name(int d)
{
    static const char *const n[RD_COUNT] = {"MIX ONLY", "OUT 3", "OUT 4", "OUT 5", "OUT 6", "OUT 7", "OUT 8",
                                            "OUT 3-4", "OUT 5-6", "OUT 7-8"};
    return d >= 0 && d < RD_COUNT ? n[d] : "?";
}

void route_build(RouteTable *t, const RouteSettings *s)
{
    memset(t, 0, sizeof *t);
    for (int ch = 0; ch <= RT_TABCH; ch++) {
        RouteOut *o = &t->out[ch];
        for (int v = 0; v < RT_NSRC; v++)
            o->lane[v][0] = o->lane[v][1] = -1;
        /* the mix: one channel takes (L + R) / 2; off, on the pop-up's pair (1-2 when it hasn't that pair), on, 1-2 */
        if (ch == 0)
            o->mix_l = o->mix_r = -1;
        else if (ch == 1)
            o->mix_l = o->mix_r = 0;
        else {
            int a = s->multichannel ? 0 : 2 * s->pop_out_pair;
            if (a < 0 || a + 1 >= ch)
                a = 0;
            o->mix_l = (int8_t)a, o->mix_r = (int8_t)(a + 1);
        }
        if (s->multichannel)
            for (int v = 0; v < RT_NSRC; v++) {
                int a, b;
                dest_ch(s->dest[v], &a, &b);
                if (a < 0 || !route_dest_fits(s->dest[v], ch))
                    continue; /* the mix only, or past the interface's channels: it stays in the mix */
                o->lane[v][0] = (int8_t)a, o->lane[v][1] = (int8_t)b;
                o->lanes = 1;
                if (s->leave_mix)
                    o->leave |= (uint8_t)(1u << v);
            }

        RouteIn *r = &t->in[ch];
        if (ch == 0)
            r->l = r->r = -1;
        else if (!s->multichannel) {
            /* as brickio took it: the pair, or the first when the interface hasn't it; a mono one on both sides */
            int a = 2 * s->pop_in_pair, b = a + 1;
            if (a < 0 || b >= ch)
                a = 0, b = ch > 1 ? 1 : 0;
            r->l = (int8_t)a, r->r = (int8_t)b;
        }
        else if (ch == 1 && s->in_pair == 0)
            r->l = r->r = 0; /* a mono input feeds both sides */
        else if (route_in_fits(s->in_pair, ch))
            r->l = (int8_t)(2 * s->in_pair), r->r = (int8_t)(2 * s->in_pair + 1);
        else
            r->l = r->r = -1; /* a pair the interface hasn't: silence */

        /* each break channel's sampler: the pair above, or its own (a mono interface's one channel on both sides
         * for 1-2; a pair it hasn't: silence) */
        for (int v = 0; v < RT_NREC; v++) {
            RouteIn *q = &t->rec[v][ch];
            int p = s->rec_in[v];
            if (p < 0 || p >= RT_INPAIRS)
                *q = *r;
            else if (ch == 1 && p == 0)
                q->l = q->r = 0;
            else if (ch > 0 && route_in_fits(p, ch))
                q->l = (int8_t)(2 * p), q->r = (int8_t)(2 * p + 1);
            else
                q->l = q->r = -1;
        }
    }
}

void route_out(const RouteOut *o, const int16_t *mix, const float *stems, float *out, int out_ch, int frames)
{
    if (out_ch <= 0)
        return;
    const int ml = o->mix_l, mr = o->mix_r;
    if (ml >= 0)
        for (int i = 0; i < frames; i++) {
            /* the same floats the stereo path made: s / 32768 */
            float l = mix[2 * i] * (1.f / 32768.f), r = mix[2 * i + 1] * (1.f / 32768.f);
            float *f = out + (size_t)i * (size_t)out_ch;
            if (ml == mr)
                f[ml] = 0.5f * (l + r);
            else
                f[ml] = l, f[mr] = r;
        }
    if (!o->lanes || !stems)
        return;
    for (int v = 0; v < RT_NSRC; v++) {
        const int a = o->lane[v][0], b = o->lane[v][1];
        if (a < 0)
            continue;
        const float *st = stems + 3 * v;
        if (b < 0)
            for (int i = 0; i < frames; i++)
                out[(size_t)i * (size_t)out_ch + (size_t)a] += st[(size_t)i * STEM_W];
        else
            for (int i = 0; i < frames; i++) {
                float *f = out + (size_t)i * (size_t)out_ch;
                f[a] += st[(size_t)i * STEM_W + 1];
                f[b] += st[(size_t)i * STEM_W + 2];
            }
    }
}

void route_in(const RouteIn *r, const float *in, int in_ch, float *st, int frames)
{
    const int a = r->l, b = r->r;
    if (a < 0 || b < 0 || in_ch <= 0 || !in) {
        memset(st, 0, sizeof(float) * 2 * (size_t)frames);
        return;
    }
    for (int i = 0; i < frames; i++) {
        float x = in[(size_t)i * (size_t)in_ch + (size_t)a], y = in[(size_t)i * (size_t)in_ch + (size_t)b];
        st[2 * i] = x == x ? x : 0.f; /* (never a NaN into the sampler) */
        st[2 * i + 1] = y == y ? y : 0.f;
    }
}

/* ------------------------------------------------------------- the hand-over */

void route_box_init(RouteBox *b, const RouteSettings *s)
{
    route_build(&b->t[0], s);
    route_build(&b->t[1], s);
    atomic_init(&b->cur, 0);
    atomic_init(&b->reading, -1);
}

/* the table not being read is written, then made the one to read. The callback marks the table it reads and
 * checks it is still the one to read (route_acquire), so a table is never written while it is read: when the
 * callback still holds the other one (published just before), this waits for its block to end */
void route_publish(RouteBox *b, const RouteSettings *s)
{
    int w = 1 - atomic_load(&b->cur);
    while (atomic_load(&b->reading) == w)
        sched_yield();
    route_build(&b->t[w], s);
    atomic_store(&b->cur, w);
}

const RouteTable *route_acquire(RouteBox *b)
{
    int i;
    do {
        i = atomic_load(&b->cur);
        atomic_store(&b->reading, i);
    } while (atomic_load(&b->cur) != i);
    return &b->t[i];
}

void route_release(RouteBox *b) { atomic_store(&b->reading, -1); }

/* ------------------------------------------------------------- the settings file */

static const char *const src_key[RT_NSRC] = {"break1", "break2", "break3", "break4", "bass", "reverb"};
static const char *const dest_key[RD_COUNT] = {"mix", "3", "4", "5", "6", "7", "8", "3-4", "5-6", "7-8"};

int route_load(RouteSettings *s, const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *v = strchr(line, '=');
        if (!v || line[0] == '#')
            continue;
        *v++ = 0;
        if (!strcmp(line, "multichannel"))
            s->multichannel = atoi(v) != 0;
        else if (!strcmp(line, "leave_mix"))
            s->leave_mix = atoi(v) != 0;
        else if (!strcmp(line, "in")) {
            int p = (atoi(v) - 1) / 2; /* "1-2", "3-4" ... */
            s->in_pair = p >= 0 && p < RT_LANES / 2 ? p : 0;
        }
        else if (!strncmp(line, "rec", 3) && line[3] >= '1' && line[3] < '1' + RT_NREC && !line[4]) {
            int p = !strcmp(v, "same") ? RT_SAME : (atoi(v) - 1) / 2; /* "same", "1-2", "3-4" ... */
            s->rec_in[line[3] - '1'] = p >= 0 && p < RT_INPAIRS ? p : RT_SAME;
        }
        else
            for (int k = 0; k < RT_NSRC; k++)
                if (!strcmp(line, src_key[k]))
                    for (int d = 0; d < RD_COUNT; d++)
                        if (!strcmp(v, dest_key[d]))
                            s->dest[k] = d;
    }
    fclose(f);
    return 1;
}

int route_save(const RouteSettings *s, const char *path)
{
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return 0;
    fprintf(f, "# Columbia Street's outputs on a multichannel interface (the audio pop-up, hold MENU)\n");
    fprintf(f, "multichannel=%d\n", s->multichannel);
    for (int k = 0; k < RT_NSRC; k++)
        fprintf(f, "%s=%s\n", src_key[k], dest_key[s->dest[k] >= 0 && s->dest[k] < RD_COUNT ? s->dest[k] : 0]);
    fprintf(f, "leave_mix=%d\nin=%d-%d\n", s->leave_mix, 2 * s->in_pair + 1, 2 * s->in_pair + 2);
    fprintf(f, "# each break channel's sampler: same (the sampler's pair above, or IN CH with multichannel off) or its own\n");
    for (int v = 0; v < RT_NREC; v++)
        if (s->rec_in[v] >= 0 && s->rec_in[v] < RT_INPAIRS)
            fprintf(f, "rec%d=%d-%d\n", v + 1, 2 * s->rec_in[v] + 1, 2 * s->rec_in[v] + 2);
        else
            fprintf(f, "rec%d=same\n", v + 1);
    int ok = fclose(f) == 0;
    if (ok && rename(tmp, path) != 0)
        ok = 0;
    if (!ok)
        remove(tmp);
    return ok;
}
