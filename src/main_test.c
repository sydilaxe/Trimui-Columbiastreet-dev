/* Headless host harness: plays a scripted button sequence over the real
 * samples, writes a WAV of the audio and a screenshot of each page, then
 * checks the engine: straight break playback, bit depth, compressor,
 * pattern generation, save / load and DSP time; on the TrimUI's side, USB
 * MIDI clock in and out and the Brick Pro's sticks.
 *
 * usage: cs_test OUTDIR [APP_DIR]   (APP_DIR holds breaks/ and bass/) */
#define _GNU_SOURCE /* (RTLD_NEXT: the fopen below watches the song files) */
#include <dirent.h>
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stddef.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include "aclock.h"
#include "sampler.h"
#include "breaks.h"
#include "engine.h"
#include "gfx.h"
#include "leds.h"
#include "link.h"
#include "midi.h"
#include "perflog.h"
#include "route.h"
#include "songsave.h"
#include "sync.h"
#include "ui.h"
void adjust_param(int v, int p, int dir, int repeats); /* ui_int.h */
#include "update.h"

#define RATE 48000

typedef struct {
    int ms, btn, down;
    const char *shot;
} Ev;

#define PRESS(t, b) {t, b, 1, NULL}, {t + 60, b, 0, NULL}
#define SHOT(t, name) {t, -1, 0, name}

static const Ev script[] = {
    PRESS(0, BTN_START),
    SHOT(3000, "pattern"),
    /* punch-in effects: repeat 1/16, reverse, tape stop */
    {4000, BTN_R2, 1, NULL},
    {4050, BTN_RIGHT, 1, NULL},
    SHOT(4600, "fx_repeat"),
    {5200, BTN_RIGHT, 0, NULL},
    {5300, BTN_LEFT, 1, NULL},
    {6300, BTN_LEFT, 0, NULL},
    {6400, BTN_DOWN, 1, NULL},
    {7600, BTN_DOWN, 0, NULL},
    {7650, BTN_R2, 0, NULL},
    /* L2 sweep */
    {8000, BTN_L2, 1, NULL},
    SHOT(9000, "filter"),
    {10000, BTN_L2, 0, NULL},
    /* pattern edits: BRK3 ALT cell, more hits, B+right rotates, B tap re-rolls */
    PRESS(10500, BTN_DOWN), PRESS(10600, BTN_DOWN), PRESS(10700, BTN_RIGHT), PRESS(10800, BTN_RIGHT),
    PRESS(10900, BTN_X),
    {11000, BTN_B, 1, NULL}, PRESS(11050, BTN_RIGHT), {11200, BTN_B, 0, NULL},
    SHOT(11400, "pattern_edit"),
    /* CHOP page: BRK2, bits down to 6, compressor up, filter */
    PRESS(12000, BTN_R1), PRESS(12100, BTN_RIGHT),
    /* up through the SET, CHOP and SAMPLE stops (above the params) and round, a column left -> BITS */
    PRESS(12130, BTN_UP), PRESS(12160, BTN_UP), PRESS(12190, BTN_UP), PRESS(12220, BTN_UP),
    {12250, BTN_B, 1, NULL}, PRESS(12270, BTN_LEFT), {12320, BTN_B, 0, NULL}, PRESS(12350, BTN_UP), PRESS(12400, BTN_UP),
    {12500, BTN_Y, 1, NULL}, {13600, BTN_Y, 0, NULL},
    PRESS(13700, BTN_DOWN), PRESS(13800, BTN_DOWN), /* -> COMP */
    {13900, BTN_X, 1, NULL}, {15200, BTN_X, 0, NULL},
    SHOT(16000, "chop"),
    /* BASS page: riff up */
    PRESS(16500, BTN_R1), PRESS(16600, BTN_DOWN), PRESS(16700, BTN_DOWN), PRESS(16800, BTN_DOWN),
    PRESS(16900, BTN_X),
    SHOT(18000, "bass"),
    /* MIX page: master glue up */
    PRESS(18500, BTN_R1), PRESS(18600, BTN_LEFT), PRESS(18700, BTN_DOWN),
    PRESS(18800, BTN_X), PRESS(18900, BTN_X),
    SHOT(20000, "mix"),
    /* SONG page: save to A, a new beat, save to B, queue A */
    PRESS(20500, BTN_R1), {20580, BTN_B, 1, NULL}, PRESS(20600, BTN_A), {20700, BTN_B, 0, NULL},
    PRESS(21000, BTN_SELECT), PRESS(21100, BTN_RIGHT), {21180, BTN_B, 1, NULL}, PRESS(21200, BTN_A), {21300, BTN_B, 0, NULL},
    PRESS(21400, BTN_LEFT), PRESS(21500, BTN_A),
    SHOT(21600, "song"),
    /* the generated beat on the pattern page (past PERFORM, the first page on the TrimUI) */
    PRESS(23000, BTN_R1), PRESS(23100, BTN_R1),
    PRESS(23200, BTN_SELECT),
    SHOT(25000, "pattern_generated"),
    PRESS(29900, BTN_START),
};
#define NSCRIPT ((int)(sizeof script / sizeof script[0]))
#define TOTAL_MS 30000

static void put32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void put16(FILE *f, uint16_t v) { fwrite(&v, 2, 1, f); }

static void write_wav(const char *path, const int16_t *pcm, int frames)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + frames * 4);
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put16(f, 1);
    put16(f, 2);
    put32(f, RATE);
    put32(f, RATE * 4);
    put16(f, 4);
    put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, frames * 4);
    fwrite(pcm, 4, frames, f);
    fclose(f);
}

/* a test break: a noise hit on every 16th at bpm for steps 16ths (len_ms
 * instead when steps is 0, one hit) */
static void write_hits(const char *path, float bpm, int steps, int len_ms)
{
    int g = (int)(RATE * 15.f / bpm), frames = steps ? steps * g : len_ms * RATE / 1000;
    int16_t *pcm = calloc(frames * 2, sizeof(int16_t));
    uint32_t r = 7;
    for (int i = 0; i < frames; i++) {
        int k = steps ? i % g : i;
        r = r * 1664525u + 1013904223u;
        float x = ((int)(r >> 16) - 32768) * 0.5f * expf(-k / (0.02f * RATE));
        pcm[2 * i] = pcm[2 * i + 1] = (int16_t)x;
    }
    write_wav(path, pcm, frames);
    free(pcm);
}

static void write_ppm(const char *path, const uint32_t *fb)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        uint8_t px[3] = {(uint8_t)(fb[i] >> 16), (uint8_t)(fb[i] >> 8), (uint8_t)fb[i]};
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

static uint32_t fb[SCREEN_W * SCREEN_H];

/* silence every channel but v, with plain settings */
static void solo_channel(int v)
{
    for (int i = 0; i < NV; i++) {
        song.pat.mute[i] = i != v;
        song.solo[i] = 0;
        for (int r = 0; r < NROW; r++)
            song.pat.cell[i][r].on = 0;
    }
    song.send[v] = 0;
    song.pan[v] = 0;
    song.vol[v] = 100;
    song.master = 77; /* gain = 0.77^2 * 1.3 ~ 0.77 */
    song.master_drive = 0;
    song.glue = 0;
    song.verb_time = 0;
}

static double corr(const float *a, const float *b, int n)
{
    double ab = 0, aa = 1e-12, bb = 1e-12;
    for (int i = 0; i < n; i++) {
        ab += a[i] * b[i];
        aa += a[i] * a[i];
        bb += b[i] * b[i];
    }
    return ab / sqrt(aa * bb);
}

/* render n frames to a mono float buffer (left channel) */
static void nopf(void) {}

/* the name pop-up's keyboard (brickio's namepop): the buttons that type s from the key at (*r, *c), found by a
 * search over the same moves (DEL is three keys wide, OK the whole last row) */
static const char np_keys[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ-<<<1234567890**********";
static void np_move(int *r, int *c, int b)
{
    int k = np_keys[*r * 10 + *c], a = *c, e = *c;
    while ((k == '<' || k == '*') && a > 0 && np_keys[*r * 10 + a - 1] == k)
        a--;
    while ((k == '<' || k == '*') && e < 9 && np_keys[*r * 10 + e + 1] == k)
        e++;
    if (b == BTN_UP) *r = (*r + 4) % 5;
    else if (b == BTN_DOWN) *r = (*r + 1) % 5;
    else if (b == BTN_LEFT) *c = (a + 9) % 10;
    else if (b == BTN_RIGHT) *c = (e + 1) % 10;
}
static void np_type(const char *s, int *r, int *c)
{
    static const int mv[4] = {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT};
    for (; *s; s++) {
        int prev[50], how[50], q[50], qh = 0, qt = 0, goal = -1;
        for (int i = 0; i < 50; i++)
            prev[i] = -2;
        prev[*r * 10 + *c] = -1, q[qt++] = *r * 10 + *c;
        while (qh < qt && goal < 0) {
            int at = q[qh++];
            if (np_keys[at] == *s) {
                goal = at;
                break;
            }
            for (int m = 0; m < 4; m++) {
                int rr = at / 10, cc = at % 10;
                np_move(&rr, &cc, mv[m]);
                if (prev[rr * 10 + cc] == -2)
                    prev[rr * 10 + cc] = at, how[rr * 10 + cc] = mv[m], q[qt++] = rr * 10 + cc;
            }
        }
        if (goal < 0)
            return;
        int path[50], n = 0;
        for (int at = goal; prev[at] >= 0; at = prev[at])
            path[n++] = how[at];
        while (n-- > 0)
            ui_button(path[n], 1), ui_button(path[n], 0);
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        *r = goal / 10, *c = goal % 10;
    }
}
static void tap(int b, int n)
{
    while (n-- > 0)
        ui_button(b, 1), ui_button(b, 0);
}

/* set i in through the SET stop's machinery (a thread, then the commit in ui_tick), the music stopped */
static int switch_set_wait(int i)
{
    static int16_t pcm[2 * 480];
    if (!breaks_switch_start(i))
        return 0;
    for (int t = 0; t < 3000 && breaks_switch_state() != SWITCH_IDLE; t++) {
        engine_render(pcm, 480);
        ui_tick(10);
        usleep(1000);
    }
    return breaks_set_current() == i;
}
static UpdateStatus fake_update; /* the update prompt, as if v9.9.9 were out */
static void fake_install(void)
{
    fake_update.state = UP_INSTALLING;
    fake_update.progress = 42;
}

static void render_mono(float *dst, int n)
{
    static int16_t buf[2048 * 2];
    for (int done = 0; done < n;) {
        int k = n - done < 1024 ? n - done : 1024;
        engine_render(buf, k);
        for (int i = 0; i < k; i++)
            dst[done + i] = buf[2 * i] / 32768.f;
        done += k;
    }
}

/* Wi-Fi sync over a simulated network: a leader 1.7 steps ahead whose
 * packets arrive 3 ms late at best and up to 40 ms later at random (one in
 * twenty held 100 ms, as for a power-saving unit), read only every 33 ms,
 * with the audio made in 1024-frame buffers. echo: the leader echoes our
 * packets (a current unit), or not (an older one). Returns how far the
 * follower is heard from the leader over the last 4 of 20 s, in ms. */
static unsigned sim_rand = 12345;
static double sim_jitter(void)
{
    sim_rand = sim_rand * 1103515245u + 12345u;
    double u = (sim_rand >> 8) / 16777216.0;
    return 3000.0 + (u < 0.05 ? 100000.0 : u * 40000.0);
}

typedef struct {
    uint8_t b[SYNC_PKT_LEN];
    uint64_t at;
    int live;
} SimPkt;

static void sim_sync(int echo, double *mean_ms, double *worst_ms, float *delay)
{
    const double bpm = 120.0, spu = bpm / 15e6; /* 16ths per us */
    const uint64_t off = 987654321ULL;           /* the leader's clock runs elsewhere */
    const int buf = 1024;
    song_default();
    engine_init(RATE);
    song.bpm = 97.f;
    song.sync_mode = SYNC_FOLLOW;
    sync_core_init(wifi_clock(), 100);
    aclock_init(RATE, 0);
    static int16_t pcm[2 * 1024];
    SimPkt q[64];
    memset(q, 0, sizeof q);
    uint64_t heard_mine = 0, heard_mine_at = 0;
    double sum = 0, worst = 0;
    int n = 0;
    uint64_t next_cb = 0, next_poll = 0, next_lead = 7000, next_mine = 57000;
    for (uint64_t t = 0; t < 20000000ULL; t += 250) {
        double lead_pos = 1.7 + spu * (double)t, wire_pos = lead_pos + SYNC_WIRE_LEAD_US * spu;
        if (t >= next_cb) { /* the audio device asks for a buffer */
            aclock_request(t, buf);
            engine_render(pcm, buf);
            aclock_made(buf, engine_position(), engine_steps_per_frame());
            next_cb += (uint64_t)(buf * 1e6 / RATE);
        }
        if (t >= next_lead) { /* the leader sends */
            next_lead += 100000;
            for (int i = 0; i < 64; i++)
                if (!q[i].live) {
                    uint8_t *b = q[i].b;
                    uint64_t ts = t + off;
                    float fb = (float)bpm;
                    uint32_t id = 7;
                    memset(b, 0, sizeof q[i].b);
                    memcpy(b, "HI5S", 4);
                    b[4] = 1, b[5] = 1, b[6] = SYNC_LEAD;
                    memcpy(b + 8, &id, 4);
                    memcpy(b + 12, &fb, 4);
                    memcpy(b + 16, &wire_pos, 8);
                    memcpy(b + 24, &ts, 8);
                    if (echo && heard_mine_at && t - heard_mine_at < 1000000) {
                        uint32_t me = 100, hold = (uint32_t)(t - heard_mine_at);
                        b[7] = 1;
                        memcpy(b + 32, &me, 4);
                        memcpy(b + 36, &heard_mine, 8);
                        memcpy(b + 44, &hold, 4);
                    }
                    q[i].at = t + (uint64_t)sim_jitter();
                    q[i].live = 1;
                    break;
                }
        }
        if (t >= next_mine) { /* we send; the leader hears it a trip later */
            next_mine += 100000;
            uint8_t b[SYNC_PKT_LEN];
            sync_make_packet(b, t);
            memcpy(&heard_mine, b + 24, 8);
            heard_mine_at = t + (uint64_t)sim_jitter();
        }
        if (t >= next_poll) { /* the screen's frame reads what has come in */
            next_poll += 33000;
            for (int i = 0; i < 64; i++)
                if (q[i].live && q[i].at <= t) {
                    sync_handle_packet(q[i].b, SYNC_PKT_LEN, q[i].at);
                    q[i].live = 0;
                }
        }
        if (t >= 16000000ULL && t % 10000 == 0) {
            double mine;
            if (aclock_position(t, &mine)) {
                double e = fmod(lead_pos - mine, 16.0);
                if (e > 8)
                    e -= 16;
                if (e <= -8)
                    e += 16;
                e = fabs(e / spu / 1000.0);
                sum += e;
                worst = e > worst ? e : worst;
                n++;
            }
        }
    }
    *mean_ms = n ? sum / n : 1e9;
    *worst_ms = worst;
    *delay = sync_status()->delay_ms;
    engine_set_rate(1.0);
    sync_core_init(wifi_clock(), 1);
}

/* ---- the outputs on a multichannel interface (route.h) */

/* the harness has no audio pop-up: the ROUTING row's A opens the page alone */
void uap_open(int on) { (void)on; }

/* one frame of the engine's mix and stems, each source's stems marked by its number, through the routing page's
 * plan for an interface of och channels (the pop-up's OUT CH out_pair) */
static void route_frame(int och, int out_pair, float *out, int guard)
{
    int16_t mix[2] = {8192, -16384}; /* 0.25, -0.5 */
    float stems[STEM_W];
    for (int v = 0; v < NSTEM; v++) /* the reverb (V_VERB) too: 0.06, 0.6, -0.6 */
        stems[3 * v] = 0.01f * (v + 1), stems[3 * v + 1] = 0.1f * (v + 1), stems[3 * v + 2] = -0.1f * (v + 1);
    for (int i = 0; i < och + guard; i++)
        out[i] = i < och ? 0.f : 99.f; /* brickio zeroes out_ch; past it, a guard that must stay */
    UarPlan p;
    uar_resolve(&p, &route_r, RT_NSRC, NULL, 2, och, 0, out_pair);
    route_out(&p, mix, p.any_own ? stems : NULL, out, och, 1);
}
static unsigned route_leave_for(int och)
{
    UarPlan p;
    uar_resolve(&p, &route_r, RT_NSRC, NULL, 2, och, 0, 0);
    return route_leave(&p);
}
static int route_any_for(int och)
{
    UarPlan p;
    uar_resolve(&p, &route_r, RT_NSRC, NULL, 2, och, 0, 0);
    return p.any_own;
}
/* break channel v's sampler's stereo from an interface of ich channels (the pop-up's IN CH in_pair) */
static void route_rec(int v, const float *in, int ich, int in_pair, float *st)
{
    UarPlan p;
    uar_resolve(&p, &route_r, RT_NSRC, NULL, ich, 2, in_pair, 0);
    route_in(&p, v, in, ich, st, 1);
}
static int near(float a, float b) { return fabsf(a - b) < 1e-6f; }

/* a song file saved by this build (at src) rewritten at dst as a v0.11 or older
 * build saved it ("CST1", the patterns NP_V11 params a channel), cut where the
 * field at cut (an offset in this layout) begins, as that version ended; the
 * bank names follow as they were. 1 if written */
static int old_from = 1; /* write_old's: 1 "CST1" (PatternV11), 2 "CST2" (PatternV12), 3 "CST3" (PATTERN_V13_SIZE), 4 "CST4", 5 "CST5", 6 "CST6", 7 "CST7" */
static size_t old_pat(void)
{
    return old_from == 1 ? sizeof(PatternV11) : old_from == 2 ? sizeof(PatternV12) : old_from == 3 ? PATTERN_V13_SIZE
                                                                              : old_from == 4 ? PATTERN_V16_SIZE
                                                                              : old_from == 5 ? PATTERN_V18_SIZE
                                                                              : old_from == 6 ? PATTERN_V21_SIZE
                                                                                              : PATTERN_V22_SIZE;
}
static size_t v1_off(size_t at)
{
    size_t k = 0, pn = sizeof(Pattern);
    if (at >= offsetof(Song, pat) + pn)
        k++;
    for (int i = 0; i < NSLOT_V4; i++)
        if (at >= offsetof(Song, slot) + (i + 1) * pn)
            k++;
    for (int i = 0; i < NSLOT - NSLOT_V4; i++)
        if (at >= offsetof(Song, slot_more) + (i + 1) * pn)
            k++;
    return at - k * (pn - old_pat());
}

static void v1_pat(unsigned char *o, const Pattern *p)
{
    if (old_from >= 6) { /* this layout, up to the lanes' rates, or to MOTION */
        memset(o, 0, old_pat());
        memcpy(o, p, old_from == 6 ? offsetof(Pattern, rate) : offsetof(Pattern, mv));
        return;
    }
    if (old_from >= 2) { /* NP_V18 params a channel (the bass 0 after its own); then this layout from the mutes on, up
                          * to v0.12's end, v0.13's steps, v0.9.0's locks or all of it, any padding 0 */
        PatternV12 t;
        memset(&t, 0, sizeof t);
        memcpy(t.cell, p->cell, sizeof t.cell);
        for (int v = 0; v < NV; v++)
            memcpy(t.param[v], p->param[v], (v == V_BASS ? NBASS_P_V18 : NP_V18) * sizeof(int));
        size_t to = old_from == 2 ? offsetof(Pattern, acc) : old_from == 3 ? offsetof(Pattern, step_mask)
                                                         : old_from == 4 ? offsetof(Pattern, lock) : offsetof(Pattern, rate);
        memset(o, 0, old_pat());
        memcpy(o, &t, offsetof(PatternV12, mute));
        memcpy(o + offsetof(PatternV12, mute), p->mute, to - offsetof(Pattern, mute));
        return;
    }
    PatternV11 t;
    memset(&t, 0, sizeof t);
    memcpy(t.cell, p->cell, sizeof t.cell);
    for (int v = 0; v < NV; v++)
        memcpy(t.param[v], p->param[v], sizeof t.param[v]);
    memcpy(t.mute, p->mute, sizeof t.mute);
    memcpy(o, &t, sizeof t);
}

static int write_old(const char *src, const char *dst, size_t cut, int from)
{
    old_from = from;
    static unsigned char in[sizeof(Song) + 4096], o[sizeof(Song)];
    FILE *f = fopen(src, "rb");
    if (!f)
        return 0;
    size_t got = fread(in, 1, sizeof in, f);
    fclose(f);
    if (got < sizeof(Song))
        return 0;
    const Song *s = (const Song *)in;
    memset(o, 0, sizeof o);
    const unsigned char *b = in;
    /* the fields between the patterns are the same, only further up */
    memcpy(o, b, offsetof(Song, pat));
    v1_pat(o + v1_off(offsetof(Song, pat)), &s->pat);
    memcpy(o + v1_off(offsetof(Song, pat) + sizeof(Pattern)), b + offsetof(Song, pat) + sizeof(Pattern),
           offsetof(Song, slot) - offsetof(Song, pat) - sizeof(Pattern));
    for (int i = 0; i < NSLOT_V4; i++)
        v1_pat(o + v1_off(offsetof(Song, slot) + i * sizeof(Pattern)), &s->slot[i]);
    size_t a = offsetof(Song, slot) + NSLOT_V4 * sizeof(Pattern);
    memcpy(o + v1_off(a), b + a, offsetof(Song, slot_more) - a);
    for (int i = 0; i < NSLOT - NSLOT_V4; i++)
        v1_pat(o + v1_off(offsetof(Song, slot_more) + i * sizeof(Pattern)), &s->slot_more[i]);
    a = offsetof(Song, slot_more) + (NSLOT - NSLOT_V4) * sizeof(Pattern);
    memcpy(o + v1_off(a), b + a, sizeof(Song) - a);
    uint32_t hdr[2] = {0x30545343u + ((uint32_t)from << 24), /* "CST1" .. */
                       (uint32_t)v1_off(cut)};
    memcpy(o, hdr, sizeof hdr);
    f = fopen(dst, "wb");
    if (!f)
        return 0;
    int ok = fwrite(o, hdr[1], 1, f) == 1 && fwrite(in + sizeof(Song), got - sizeof(Song), 1, f) == 1;
    return fclose(f) == 0 && ok;
}
/* as a v0.11 or older build saved it */
static int write_v1(const char *src, const char *dst, size_t cut) { return write_old(src, dst, cut, 1); }

static void page_fill(int x, int y, int w, int h, unsigned rgb, void *ud) { (void)ud, gfx_fill(x, y, w, h, rgb); }
static void page_text(int x, int y, const char *t, unsigned rgb, void *ud) { (void)ud, gfx_text(x, y, t, rgb, FONT_SMALL); }

static int stress_stop;
static UarBox stress_box;
static long stress_reads, stress_torn;
static void *stress_reader(void *ud)
{
    (void)ud;
    UarRouting r;
    while (!__atomic_load_n(&stress_stop, __ATOMIC_RELAXED)) {
        if (!uar_box_take(&stress_box, &r))
            continue;
        /* a copy is all of one routing: every source on 3-4, or every one on 7-8, and the inputs the same */
        int a = r.l[0].out;
        for (int v = 0; v < RT_NSRC; v++)
            if (r.l[v].out != a || (v < RT_NREC && r.l[v].in != (a == UAR_OUT_PAIR + 1 ? UAR_IN_PAIR + 1 : UAR_IN_PAIR + 3)))
                stress_torn++;
        __atomic_add_fetch(&stress_reads, 1, __ATOMIC_RELAXED);
    }
    return NULL;
}

static void test_routing(void)
{
    float o[40];
    route_page.changed = NULL, route_page.channels = NULL;

    /* MIX ONLY: the mix on the pop-up's pair, as brickio did it; the stems nowhere */
    route_default(&route_r);
    route_frame(2, 1, o, 4);
    int off2 = near(o[0], 0.25f) && near(o[1], -0.5f) && o[2] == 99.f; /* 3-4 not there: 1-2 */
    route_frame(4, 1, o, 4);
    int off4 = o[0] == 0.f && o[1] == 0.f && near(o[2], 0.25f) && near(o[3], -0.5f) && o[4] == 99.f;
    route_frame(1, 1, o, 4);
    int off1 = near(o[0], -0.125f) && o[1] == 99.f; /* one channel: (L + R) / 2 */
    route_frame(0, 1, o, 4);
    int off0 = o[0] == 99.f;
    off2 &= uar_page_which(&route_page) == RT_P_MIX && !route_any_for(8);
    printf("route off: the mix on OUT CH 3-4 %d, on 1-2 where there's no 3-4 %d, mono %d, nothing on none %d (want 1: %d)\n",
           off4, off2, off1, off0, off4 && off2 && off1 && off0);

    /* STEMS (3-6 breaks 1-4, 7 the bass, mono) on 2, 4 and 8 channels */
    uar_page_apply(&route_page, RT_P_STEMS);
    route_frame(8, 0, o, 4);
    int on8 = near(o[0], 0.25f) && near(o[1], -0.5f) && o[7] == 0.f && o[8] == 99.f;
    for (int v = 0; v < NV; v++)
        on8 &= near(o[2 + v], 0.01f * (v + 1));
    on8 &= route_leave_for(8) == 0 && uar_page_which(&route_page) == RT_P_STEMS;
    route_frame(4, 0, o, 4);
    int on4 = near(o[0], 0.25f) && near(o[2], 0.01f) && near(o[3], 0.02f) && o[4] == 99.f;
    route_frame(2, 0, o, 4);
    int on2 = near(o[0], 0.25f) && near(o[1], -0.5f) && o[2] == 99.f && !route_any_for(2);
    printf("route layout: 8 ch 1-2 mix, 3-7 the sources %d; 4 ch breaks 1-2 on 3-4, the rest in the mix %d; 2 ch the mix "
           "alone %d (want 1: %d)\n", on8, on4, on2, on8 && on4 && on2);

    /* STEMS ONLY: out of the mix only the sources whose output is there; the rest stay in it */
    uar_page_apply(&route_page, RT_P_STEMS_ONLY);
    unsigned l8 = route_leave_for(8), l4 = route_leave_for(4), l2 = route_leave_for(2);
    int leave_ok = l8 == 0x1f && l4 == 0x3 && l2 == 0 && uar_page_which(&route_page) == RT_P_STEMS_ONLY;
    printf("route leave: out of the mix on 8 ch 0x%02x, on 4 ch 0x%02x (breaks 1-2), on 2 ch 0x%02x (want 1: %d)\n", l8, l4, l2,
           leave_ok);

    /* TWO OUTS: the breaks in the mix on 1-2, the bass and the reverb on 3-4 out of it. FOUR OUTS: breaks 3-4 on 3-4, the bass
     * on 5-6, the reverb on 7-8. Where there are fewer channels the rest is in the mix. The other presets, after them,
     * have the reverb back in the mix, but leave one set by hand; the inputs stay */
    route_default(&route_r);
    route_r.l[1].in = UAR_IN_PAIR + 2;
    uar_page_apply(&route_page, RT_P_TWO_OUTS);
    route_frame(4, 0, o, 4);
    int two = near(o[0], 0.25f) && near(o[1], -0.5f) && near(o[2], 0.5f + 0.6f) && near(o[3], -0.5f - 0.6f) && o[4] == 99.f &&
              route_leave_for(4) == 0x30 && route_leave_for(2) == 0 && uar_page_which(&route_page) == RT_P_TWO_OUTS;
    uar_page_apply(&route_page, RT_P_FOUR_OUTS);
    route_frame(8, 0, o, 4);
    int four = near(o[0], 0.25f) && near(o[1], -0.5f) && near(o[2], 0.3f + 0.4f) && near(o[3], -0.7f) && near(o[4], 0.5f) &&
               near(o[5], -0.5f) && near(o[6], 0.6f) && near(o[7], -0.6f) && o[8] == 99.f && route_leave_for(8) == 0x3c &&
               route_leave_for(6) == 0x1c && route_leave_for(4) == 0x0c && route_leave_for(2) == 0 &&
               uar_page_which(&route_page) == RT_P_FOUR_OUTS;
    int around = 1;
    for (int k = 0; k < RT_PRESETS; k++) { /* the pop-up's ROUTING row, right, all the way round */
        uar_row_adjust(1, &route_page);
        around &= uar_page_which(&route_page) == k && route_r.l[1].in == UAR_IN_PAIR + 2 &&
                  (k >= RT_P_TWO_OUTS || route_r.l[V_VERB].out == UAR_OUT_MAIN);
    }
    uar_page_apply(&route_page, RT_P_STEMS);
    route_r.l[V_VERB].out = UAR_OUT_CH + 7, route_r.l[V_VERB].keep = 0;
    uar_page_apply(&route_page, RT_P_MIX);
    around &= route_r.l[V_VERB].out == UAR_OUT_CH + 7 && !route_r.l[V_VERB].keep;
    printf("route outs: TWO OUTS the breaks 1-2, bass and reverb 3-4 %d; FOUR OUTS breaks on 1-2 and 3-4, bass 5-6, reverb 7-8 %d; "
           "stepped round, a reverb set by hand kept %d (want 1: %d)\n", two, four, around, two && four && around);

    /* pairs: a stereo break on 3-4, another on 7-8, the bass mixed in with break 1 on 3 (its mono); 7-8 on 6
     * channels stays in the mix, and nothing is written past out_ch */
    route_default(&route_r);
    route_r.l[0].out = UAR_OUT_PAIR + 1, route_r.l[1].out = UAR_OUT_PAIR + 3, route_r.l[2].out = UAR_OUT_MAIN;
    route_r.l[3].out = UAR_OUT_CH + 4, route_r.l[4].out = UAR_OUT_CH + 2;
    route_frame(8, 0, o, 4);
    int pairs8 = near(o[2], 0.1f + 0.05f) && near(o[3], -0.1f) && near(o[4], 0.04f) && o[5] == 0.f && near(o[6], 0.2f) &&
                 near(o[7], -0.2f) && o[8] == 99.f && uar_page_which(&route_page) < 0;
    route_frame(6, 0, o, 4);
    int pairs6 = near(o[2], 0.15f) && near(o[3], -0.1f) && near(o[4], 0.04f) && o[5] == 0.f && o[6] == 99.f && o[7] == 99.f;
    route_frame(3, 0, o, 4);
    /* 3-4 on 3 channels: its first alone, break 1's mono there with the bass's */
    int pairs3 = near(o[2], 0.01f + 0.05f) && o[3] == 99.f;
    printf("route pairs: 3-4 and 7-8 stereo, the bass summed on 3 %d; 7-8 in the mix on 6 ch %d; 3-4 as 3 alone on 3 ch, "
           "nothing past out_ch %d (want 1: %d)\n", pairs8, pairs6, pairs3, pairs8 && pairs6 && pairs3);

    /* the reverb's return on its own output: 7-8 stereo (the bass moved off 7), out of the mix with the rest (bit
     * V_VERB, so the engine feeds it every send); OUT 8 mono its (L + R) / 2; 7-8 on 6 channels stays in the mix;
     * with the rest in the mix too it stays there as well */
    route_default(&route_r);
    uar_page_apply(&route_page, RT_P_STEMS_ONLY);
    route_r.l[V_BASS].out = UAR_OUT_CH + 7, route_r.l[V_VERB].out = UAR_OUT_PAIR + 3, route_r.l[V_VERB].keep = 0;
    route_frame(8, 0, o, 4);
    int rv8 = near(o[6], 0.6f) && near(o[7], -0.6f + 0.05f) && o[8] == 99.f && route_leave_for(8) == 0x3f;
    route_frame(6, 0, o, 4);
    int rv6 = o[6] == 99.f && route_leave_for(6) == 0x0f; /* breaks on 3-6 out; the bass, the reverb in */
    route_r.l[V_BASS].out = UAR_OUT_MAIN, route_r.l[V_VERB].out = UAR_OUT_CH + 7;
    route_frame(8, 0, o, 4);
    int rvm = near(o[7], 0.06f) && o[6] == 0.f;
    uar_page_apply(&route_page, RT_P_STEMS);
    route_r.l[V_VERB].keep = 1;
    int rvin = route_leave_for(8) == 0 && route_any_for(8);
    printf("route reverb: 7-8 stereo, out of the mix with the rest 0x3f %d; on 6 ch, in the mix %d; OUT 8 (L + R) / 2 "
           "%d; in the mix too with the rest %d (want 1: %d)\n", rv8, rv6, rvm, rvin, rv8 && rv6 && rvm && rvin);

    /* the input: MAIN IN, the pop-up's pair (1-2 where it isn't there, a mono one on both sides); a break's own
     * pair, a mono interface on both sides, a pair past in_ch silent */
    float in8[8] = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f}, st[2];
    route_default(&route_r);
    route_rec(0, in8, 4, 1, st);
    int ioff4 = near(st[0], 0.3f) && near(st[1], 0.4f);
    route_rec(0, in8, 2, 1, st);
    int ioff2 = near(st[0], 0.1f) && near(st[1], 0.2f);
    route_rec(0, in8, 1, 0, st);
    int ioff1 = near(st[0], 0.1f) && near(st[1], 0.1f);
    route_r.l[0].in = UAR_IN_PAIR + 2; /* 5-6 */
    route_rec(0, in8, 8, 0, st);
    int ion8 = near(st[0], 0.5f) && near(st[1], 0.6f);
    route_rec(0, in8, 4, 0, st);
    int ion4 = st[0] == 0.f && st[1] == 0.f;
    route_r.l[0].in = UAR_IN_PAIR;
    route_rec(0, in8, 1, 0, st);
    int ion1 = near(st[0], 0.1f) && near(st[1], 0.1f);
    route_r.l[0].in = UAR_IN_CH + 2; /* channel 3 on both sides */
    route_rec(0, in8, 8, 0, st);
    ion1 &= near(st[0], 0.3f) && near(st[1], 0.3f);
    printf("route input: MAIN IN CH 3-4 %d, 1-2 where there's no 3-4 %d, mono %d; own 5-6 %d, 5-6 on 4 ch silent %d, mono "
           "on both sides %d (want 1: %d)\n", ioff4, ioff2, ioff1, ion8, ion4, ion1,
           ioff4 && ioff2 && ioff1 && ion8 && ion4 && ion1);

    /* kept in routing.txt (brickio's); a missing file keeps the defaults */
    route_default(&route_r);
    uar_page_apply(&route_page, RT_P_STEMS_ONLY);
    route_r.l[0].out = UAR_OUT_PAIR + 2, route_r.l[V_BASS].out = UAR_OUT_MAIN, route_r.l[V_VERB].out = UAR_OUT_PAIR + 3;
    route_r.l[2].in = UAR_IN_PAIR + 3;
    UarRouting want = route_r;
    int saved = route_save("build/test/routing.txt");
    route_default(&route_r);
    int loaded = route_load("build/test/routing.txt");
    int same = !memcmp(&want, &route_r, sizeof want);
    int missing = !route_load("build/test/no_routing.txt") && uar_page_which(&route_page) == RT_P_MIX &&
                  route_r.l[0].in == UAR_IN_MAIN && route_r.l[V_VERB].out == UAR_OUT_MAIN;
    printf("route kept: saved %d, loaded %d, the same %d, a missing file keeps the defaults %d (want 1: %d)\n", saved, loaded,
           same, missing, saved && loaded && same && missing);

    /* each break channel's sampler: MAIN IN (the pop-up's IN CH) or its own pair; a pair the interface hasn't
     * silent; a mono interface's 1-2 on both sides; the SAMPLE stop's pair and its B (the next pair); the first
     * routing.txt read into the page once (SAME as MAIN IN, or the SAMPLER IN pair with multichannel on) */
    {
        float in16[16];
        for (int k = 0; k < 16; k++)
            in16[k] = 0.05f * (k + 1);
        route_default(&route_r);
        route_r.l[1].in = UAR_IN_PAIR + 2, route_r.l[2].in = UAR_IN_PAIR, route_r.l[3].in = UAR_IN_PAIR + 3; /* 5-6, 1-2, 7-8 */
        route_rec(0, in16, 8, 1, st);
        int same_off = near(st[0], 0.15f) && near(st[1], 0.2f);
        route_rec(1, in16, 8, 1, st);
        int own56 = near(st[0], 0.25f) && near(st[1], 0.3f);
        route_rec(2, in16, 8, 1, st);
        int own12 = near(st[0], 0.05f) && near(st[1], 0.1f);
        route_rec(3, in16, 6, 1, st);
        int past = st[0] == 0.f && st[1] == 0.f;
        route_rec(3, in16, 16, 1, st);
        int on16 = near(st[0], 0.35f) && near(st[1], 0.4f);
        route_rec(2, in16, 1, 1, st);
        int mono = near(st[0], 0.05f) && near(st[1], 0.05f);
        int pair = route_rec_pair(0, 1) == 1 && route_rec_pair(1, 1) == 2 && route_rec_pair(3, 0) == 3;
        route_rec_next(1, 1, 4), pair &= route_rec_pair(1, 1) == 3;
        route_rec_next(1, 1, 4), pair &= route_rec_pair(1, 1) == 0;
        route_rec_next(0, 1, 2), pair &= route_rec_pair(0, 1) == 0 && route_r.l[0].in == UAR_IN_PAIR;
        FILE *old = fopen("build/test/routing_old.txt", "w");
        if (old) {
            fputs("multichannel=1\nbreak1=3-4\nbass=mix\nreverb=7-8\nleave_mix=1\nin=3-4\nrec2=5-6\nrec3=same\n", old);
            fclose(old);
        }
        int older = route_load("build/test/routing_old.txt") && route_r.l[0].out == UAR_OUT_PAIR + 1 &&
                    route_r.l[1].out == UAR_OUT_CH + 3 && route_r.l[V_BASS].out == UAR_OUT_MAIN &&
                    route_r.l[V_VERB].out == UAR_OUT_PAIR + 3 && !route_r.l[0].keep && route_r.l[0].in == UAR_IN_PAIR + 1 &&
                    route_r.l[1].in == UAR_IN_PAIR + 2 && route_r.l[2].in == UAR_IN_PAIR + 1;
        UarRouting conv = route_r;
        route_default(&route_r);
        older &= route_load("build/test/routing_old.txt") && !memcmp(&conv, &route_r, sizeof conv); /* now brickio's */
        old = fopen("build/test/routing_old.txt", "w");
        if (old) {
            fputs("multichannel=0\nbreak1=3-4\nleave_mix=1\nin=3-4\nrec4=1-2\n", old);
            fclose(old);
        }
        older &= route_load("build/test/routing_old.txt") && uar_page_which(&route_page) == RT_P_MIX &&
                 route_r.l[0].in == UAR_IN_MAIN && route_r.l[3].in == UAR_IN_PAIR;
        printf("route rec inputs: MAIN as IN CH 3-4 %d, own 5-6 %d, own 1-2 %d, 7-8 on 6 ch silent %d, on 16 ch %d, mono %d; "
               "the SAMPLE stop's pair and B %d; the first routing.txt read in %d (want 1: %d)\n",
               same_off, own56, own12, past, on16, mono, pair, older,
               same_off && own56 && own12 && past && on16 && mono && pair && older);
    }

    /* the hand-over: a reader taking copies as fast as it can while they are published, never half of one; and a
     * change followed with a dip to silence and back */
    UarRouting s34, s78;
    route_default(&s34), route_default(&s78);
    for (int v = 0; v < RT_NSRC; v++)
        s34.l[v].out = UAR_OUT_PAIR + 1, s78.l[v].out = UAR_OUT_PAIR + 3;
    for (int v = 0; v < RT_NREC; v++)
        s34.l[v].in = UAR_IN_PAIR + 1, s78.l[v].in = UAR_IN_PAIR + 3;
    memset(&stress_box, 0, sizeof stress_box);
    uar_box_publish(&stress_box, &s34);
    pthread_t th;
    pthread_create(&th, NULL, stress_reader, NULL);
    /* 20000 or more, until the reader has taken 100 beside them (it may start late on a busy machine); 10 s at most */
    int pubs = 0;
    time_t give_up = time(NULL) + 10;
    while (pubs < 20000 || (__atomic_load_n(&stress_reads, __ATOMIC_RELAXED) < 100 && time(NULL) < give_up)) {
        uar_box_publish(&stress_box, &s78);
        uar_box_publish(&stress_box, &s34);
        pubs += 2;
    }
    __atomic_store_n(&stress_stop, 1, __ATOMIC_RELAXED);
    pthread_join(th, NULL);
    UarFollow fol;
    memset(&fol, 0, sizeof fol);
    float g0, g1, lo = 1.f;
    uar_follow(&fol, &stress_box, 256, RATE, &g0, &g1);
    uar_box_publish(&stress_box, &s34);
    uar_follow(&fol, &stress_box, 256, RATE, &g0, &g1);
    uar_box_publish(&stress_box, &s78);
    for (int k = 0; k < 8; k++) {
        uar_follow(&fol, &stress_box, 256, RATE, &g0, &g1);
        lo = fminf(lo, fminf(g0, g1));
    }
    int dip = lo == 0.f && g1 == 1.f && fol.cur.l[0].out == UAR_OUT_PAIR + 3;
    printf("route hand-over: %d published, %ld read, %ld torn, a change dips %d (want 1: %d)\n", pubs, stress_reads,
           stress_torn, dip, stress_torn == 0 && stress_reads >= 100 && dip);
    { /* the page as main_trimui.c's pop_draw draws it: STEMS, break 2's sampler on 5-6 */
        static uint32_t pfb[SCREEN_W * SCREEN_H];
        const UapDraw d = {page_fill, page_text, gfx_text_w("M", FONT_SMALL), gfx_font_h(FONT_SMALL), 0, 0x15171e,
                           0x323644, 0xff5a2a, 0xeceef4, 0x858ba2, 0x20232d, 0x3cdc78, 0xff3c50, NULL};
        route_default(&route_r);
        uar_page_apply(&route_page, RT_P_STEMS);
        route_r.l[1].in = UAR_IN_PAIR + 2;
        uar_page_open(&route_page, 1);
        ui_draw(pfb);
        gfx_target(pfb);
        gfx_fill_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 150);
        uar_page_draw(&route_page, &d, 8, 8, SCREEN_W - 16, SCREEN_H - 16);
        uar_page_open(&route_page, 0);
        write_ppm("build/test/routing.ppm", pfb);
    }
    route_default(&route_r);

    /* the engine: sources out of the mix leave it (their reverb too), their stems go on */
    song_default();
    engine_set_playing(1);
    static int16_t m[RATE * 2];
    static float sm[(size_t)RATE / 10 * STEM_W];
    double mix_in = 0.0, mix_out = 0.0, stem_out = 0.0;
    for (int k = 0; k < 10; k++) { /* 1 s in the mix */
        engine_render_mc(m, sm, 0, RATE / 10);
        for (int i = 0; i < RATE / 10 * 2; i++)
            mix_in += (double)m[i] * m[i];
    }
    for (int k = 0; k < 60; k++) { /* 6 s out of it: the last second measured, the reverb's tail gone */
        engine_render_mc(m, sm, 0x1f, RATE / 10);
        if (k < 50)
            continue;
        for (int i = 0; i < RATE / 10 * 2; i++)
            mix_out += (double)m[i] * m[i];
        for (int i = 0; i < RATE / 10; i++)
            for (int v = 0; v < NV; v++)
                stem_out += (double)sm[(size_t)i * STEM_W + 3 * v] * sm[(size_t)i * STEM_W + 3 * v];
    }
    engine_set_playing(0);
    double rin = sqrt(mix_in / (RATE * 2.0)) / 32768.0, rout = sqrt(mix_out / (RATE / 10 * 10 * 2.0)) / 32768.0;
    double rst = sqrt(stem_out / (RATE / 10 * 10.0 * NV));
    int left = rin > 0.01 && rout < 0.001 && rst > 0.005;
    printf("route engine: the mix %.4f, every source out of it %.5f, their stems %.4f (want 1: %d)\n", rin, rout, rst, left);

    /* the engine's reverb on its own output: every source and the reverb out of the mix, the mix silent and the
     * reverb's return still fed by their sends; with the sources out and the reverb in the mix, its return dies
     * away (their sends left with them, as before) */
    double verb_on = 0.0, mix_on = 0.0, verb_off = 0.0, verb_lr = 0.0;
    for (int v = 0; v < NV; v++)
        song.send[v] = 40; /* (the default song sends nothing) */
    engine_set_playing(1);
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < 60; k++) {
            engine_render_mc(m, sm, pass ? 0x1f : 0x3f, RATE / 10);
            if (k < 50)
                continue;
            for (int i = 0; i < RATE / 10; i++) {
                const float *st = sm + (size_t)i * STEM_W + 3 * V_VERB;
                *(pass ? &verb_off : &verb_on) += (double)st[0] * st[0];
                if (!pass) {
                    mix_on += (double)m[2 * i] * m[2 * i] + (double)m[2 * i + 1] * m[2 * i + 1];
                    verb_lr = fmax(verb_lr, fabs(st[0] - 0.5 * (st[1] + st[2])));
                }
            }
        }
    engine_set_playing(0);
    double rv_on = sqrt(verb_on / (RATE / 10 * 10.0)), rv_off = sqrt(verb_off / (RATE / 10 * 10.0));
    double rm_on = sqrt(mix_on / (RATE / 10 * 10 * 2.0)) / 32768.0;
    int vok = rv_on > 0.001 && rm_on < 0.001 && rv_off < 0.0001 && verb_lr < 1e-6;
    printf("route engine reverb: on its own output %.4f (the mix %.5f), its sends gone with the sources %.6f, the mono "
           "(L + R) / 2 %d (want 1: %d)\n", rv_on, rm_on, rv_off, verb_lr < 1e-6, vok);
}

/* the live input through break channel 1 (a steady 0.3 in, so open is plain to see on its stem): OFF hears none
 * of it, THRU all of it, GATE opens on the channel's hits only, on the step, for the slice's length (LENGTH 50%:
 * half a 16th), and nothing at all without an input */
static void test_input(const char *out)
{
    engine_set_playing(0);
    for (int i = 0; i < breaks_nsets(); i++) /* the tests before may have left an empty set in */
        if (!strcmp(breaks_set_name(i), "DIRT") && breaks_set_current() != i)
            switch_set_wait(i);
    song_default();
    solo_channel(0);
    song.swing = 0, song.breath = 0, song.groove_lock = 0, song.groove_ghost = 0;
    int amen = 0;
    for (int i = 0; i < nbanks; i++)
        if (!strcmp(banks[i].name, "AMEN"))
            amen = i;
    int *P = song.pat.param[0];
    P[B_BANK] = amen, P[B_SLICE] = 0, P[B_MODE] = MODE_FIX, P[B_PITCH] = 0, P[B_FIT] = 1, P[B_LEN] = 50;
    P[B_TONE] = 0, P[B_BITS] = 24, P[B_RATE] = 0, P[B_COMP] = 0;
    song_clamp();
    static float in[2 * 64], st[64 * STEM_W];
    static int16_t pcm[2 * 64];
    for (int i = 0; i < 2 * 64; i++)
        in[i] = 0.3f;
    int bar = (int)(RATE * 60.0 / song.bpm * 4.0); /* frames */
    double sps = RATE * 15.0 / song.bpm;
    /* frames open (stem above 1e-4) in a bar, and how far each opening starts from its step */
    int open[3] = {0}, onset_err = 0, onsets = 0, nostep = 0;
    float thru_lvl = 0.f;
    for (int m = IN_OFF; m <= IN_GATED; m++) {
        song.in_mode[0] = (uint8_t)m;
        Cell *c = &song.pat.cell[0][ROW_HIT];
        c->on = m != IN_THRU, c->steps = 16, c->hits = 4, c->rot = 0; /* steps 0, 4, 8, 12 */
        engine_set_playing(1);
        int was = 0;
        for (int f = 0; f < bar; f += 64) {
            engine_input(in);
            engine_render_mc(pcm, st, 0, 64);
            for (int i = 0; i < 64; i++) {
                float x = st[(size_t)i * STEM_W];
                int on = fabsf(x) > 1e-4f;
                open[m] += on;
                if (m == IN_THRU && f > bar / 2)
                    thru_lvl = x;
                if (m == IN_GATED && on && !was && f + i < bar - 64) {
                    int s = (int)((f + i) / sps + 0.5);
                    int e = abs(f + i - (int)(s * sps + 0.5));
                    onsets++;
                    if (e > onset_err)
                        onset_err = e;
                    if (s % 4)
                        nostep++;
                }
                was = on;
            }
        }
        engine_set_playing(0);
        for (int k = 0; k < 20; k++) { /* the tails out before the next */
            engine_render_mc(pcm, st, 0, 64);
        }
    }
    /* GATE with no input: nothing */
    engine_set_playing(1);
    float none = 0.f;
    for (int f = 0; f < bar; f += 64) {
        engine_render_mc(pcm, st, 0, 64);
        for (int i = 0; i < 64; i++)
            none = fmaxf(none, fabsf(st[(size_t)i * STEM_W]));
    }
    engine_set_playing(0);
    /* the MIX page's INPUT row, under BRK1's SEND: X steps it OFF, THRU, GATE */
    song.in_mode[0] = IN_OFF;
    ui_set_page(PAGE_MIX);
    int ui_ok = 1;
    ui_button(BTN_RIGHT, 1), ui_button(BTN_RIGHT, 0); /* from MASTER round to BRK1 */
    int vol0 = song.vol[0], pan0 = song.pan[0], send0 = song.send[0];
    for (int k = 0; k < 4 && song.in_mode[0] == IN_OFF; k++) { /* down the rows till X changes INPUT */
        ui_button(BTN_X, 1), ui_button(BTN_X, 0);
        if (song.in_mode[0] == IN_OFF)
            song.vol[0] = vol0, song.pan[0] = pan0, song.send[0] = send0, song.in_trim[0] = 0, ui_button(BTN_DOWN, 1), ui_button(BTN_DOWN, 0);
    }
    ui_ok &= song.in_mode[0] == IN_THRU;
    ui_button(BTN_X, 1), ui_button(BTN_X, 0);
    ui_ok &= song.in_mode[0] == IN_GATED;
    ui_tick(10);
    ui_draw(fb);
    char path[512];
    snprintf(path, sizeof path, "%s/mix_input.ppm", out);
    write_ppm(path, fb);
    ui_button(BTN_RIGHT, 1), ui_button(BTN_RIGHT, 0); /* to BRK2, then on to the bass: no INPUT row there */
    ui_button(BTN_RIGHT, 1), ui_button(BTN_RIGHT, 0);
    ui_button(BTN_RIGHT, 1), ui_button(BTN_RIGHT, 0);
    ui_button(BTN_RIGHT, 1), ui_button(BTN_RIGHT, 0);
    int bsend = song.send[V_BASS];
    ui_button(BTN_X, 1), ui_button(BTN_X, 0); /* the bass has no INPUT: its last row, SEND */
    ui_ok &= song.send[V_BASS] > bsend && song.in_mode[1] == IN_OFF && song.in_mode[2] == IN_OFF && song.in_mode[3] == IN_OFF;
    /* kept in the song file */
    snprintf(path, sizeof path, "%s/input.sav", out);
    int kept = song_save(path);
    song.in_mode[0] = IN_OFF;
    kept = kept && song_load(path) && song.in_mode[0] == IN_GATED;
    song.in_mode[0] = IN_OFF;
    /* GATED takes the slice's shaping: GATE 1/32 cuts a whole-16th opening to half, ATTACK 50 rises over its
     * first half (a tenth of the way in quieter than the middle) */
    P[B_LEN] = 100, P[B_GATE] = GATE_32;
    song.in_mode[0] = IN_GATED;
    static float one[8192];
    int cut = 0, nshape = 0;
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1)
            P[B_GATE] = GATE_OFF, P[B_ATK] = 50;
        engine_set_playing(1);
        int got = 0;
        for (int f = 0; f < bar; f += 64) {
            engine_input(in);
            engine_render_mc(pcm, st, 0, 64);
            for (int i = 0; i < 64; i++) {
                float x = st[(size_t)i * STEM_W];
                cut += pass == 0 && fabsf(x) > 1e-4f;
                if (pass == 1 && f + i < (int)sps && f + i < 8192)
                    one[got++] = x;
            }
        }
        engine_set_playing(0);
        for (int k = 0; k < 20; k++)
            engine_render_mc(pcm, st, 0, 64);
        nshape = got;
    }
    P[B_ATK] = 0;
    double cut_frac = (double)cut / bar;
    int rises = nshape > 100 && one[nshape / 10] > 0.f && one[nshape / 10] < 0.5f * one[nshape / 2];
    song.in_mode[0] = IN_OFF;
    double gate_frac = (double)open[IN_GATED] / bar;
    /* the stem at the mix's headroom (0.7), full volume: 0.3 * 0.7 */
    int ok = open[IN_OFF] > 0 && open[IN_THRU] >= bar - 64 && fabsf(thru_lvl - 0.21f) < 0.002f && onsets == 4 &&
             nostep == 0 && onset_err <= 64 && gate_frac > 0.10 && gate_frac < 0.15 && none == 0.f && ui_ok && kept &&
             cut_frac > 0.10 && cut_frac < 0.15 && rises;
    printf("input: OFF plays its slices (%d frames sound, none of them the input), THRU open %.3f at %.4f (want 0.2100), "
           "GATED %d openings on HIT steps only %d, %d frames off the step at most, open %.3f of the bar (want about "
           "0.125), silent with no input %d, GATE 1/32 open %.3f (want about 0.125), ATTACK rises %d, the MIX page's INPUT row %d, kept in the song %d (want 1: %d)\n",
           open[IN_OFF], (double)open[IN_THRU] / bar, thru_lvl, onsets, nostep == 0, onset_err, gate_frac, none == 0.f,
           cut_frac, rises, ui_ok, kept, ok);
}

/* the input's staircase for CHOP: each 16th of the bar its own level, 0.02 for the first .. 0.32 for the last,
 * as played at frame g from the start (the input comes in lat frames later) */
static float stair(double g, double sps) { return g < 0 ? 0.f : 0.02f * (float)((long)(g / sps) % 16 + 1); }

/* render one bar on break channel 1 with the staircase in (lat frames late), the stem into y */
static void chop_bars(float *y, int frames, int lat, double sps, int start)
{
    static float in[2 * 64], st[64 * STEM_W];
    static int16_t pcm[2 * 64];
    for (int f = 0; f < frames; f += 64) {
        for (int i = 0; i < 64; i++)
            in[2 * i] = in[2 * i + 1] = stair(start + f + i - lat, sps);
        engine_input(in);
        engine_render_mc(pcm, st, 0, 64);
        for (int i = 0; i < 64 && f + i < frames; i++)
            y[f + i] = st[(size_t)i * STEM_W];
    }
}

/* CHOP, DUCK, TRIM, the slots and the CCs */
static void test_input_more(void)
{
    engine_set_playing(0);
    song_default();
    solo_channel(0);
    song.swing = 0, song.breath = 0, song.groove_lock = 0, song.groove_ghost = 0;
    int amen = 0;
    for (int i = 0; i < nbanks; i++)
        if (!strcmp(banks[i].name, "AMEN"))
            amen = i;
    int *P = song.pat.param[0];
    P[B_BANK] = amen, P[B_SLICE] = 3, P[B_MODE] = MODE_FIX, P[B_PITCH] = 0, P[B_FIT] = 1, P[B_LEN] = 50;
    P[B_TONE] = 0, P[B_BITS] = 24, P[B_RATE] = 0, P[B_COMP] = 0, P[B_ATK] = 0, P[B_REL] = 0, P[B_GATE] = 0;
    song_clamp();
    double sps = RATE * 15.0 / song.bpm;
    int bar = (int)(sps * 16 + 0.5);
    static float y[2 * 48000 * 4];
    static float st[64 * STEM_W];
    static int16_t pcm[2 * 64];

    /* CHOP, SLICE 4 (FIX) on step 1 only: the next bar's hit plays the 4th 16th of the bar before (0.08), lined up
     * whether the input is on time or 1234 frames late */
    song.in_mode[0] = IN_CHOP;
    Cell *c = &song.pat.cell[0][ROW_HIT];
    *c = (Cell){.on = 1, .steps = 16, .hits = 1, .rot = 0};
    float fix[2];
    for (int k = 0; k < 2; k++) {
        int lat = k ? 1234 : 0;
        engine_set_input_latency(lat);
        engine_set_playing(1);
        chop_bars(y, 2 * bar + 64, lat, sps, 0);
        engine_set_playing(0);
        for (int j = 0; j < 20; j++)
            engine_render_mc(pcm, st, 0, 64);
        fix[k] = y[bar + (int)(sps * 0.25)];
    }
    int fix_ok = fabsf(fix[0] - 0.08f * 0.7f) < 0.002f && fabsf(fix[1] - 0.08f * 0.7f) < 0.002f;
    /* GRID with a full HIT cell and LENGTH 100: the bar before, straight */
    P[B_MODE] = MODE_GRID, P[B_LEN] = 100;
    *c = (Cell){.on = 1, .steps = 16, .hits = 16, .rot = 0};
    engine_set_input_latency(1234);
    engine_set_playing(1);
    chop_bars(y, 2 * bar + 64, 1234, sps, 0);
    engine_set_playing(0);
    for (int j = 0; j < 20; j++)
        engine_render_mc(pcm, st, 0, 64);
    float grid_err = 0.f;
    for (int k = 0; k < 16; k++)
        grid_err = fmaxf(grid_err, fabsf(y[bar + (int)(sps * (k + 0.5))] - 0.02f * (k + 1) * 0.7f));
    /* PITCH +12 on SLICE 4 FIX at LENGTH 100: twice as fast, so the 16th is over in half of one */
    P[B_MODE] = MODE_FIX, P[B_PITCH] = 12;
    *c = (Cell){.on = 1, .steps = 16, .hits = 1, .rot = 0};
    engine_set_playing(1);
    chop_bars(y, 2 * bar + 64, 1234, sps, 0);
    engine_set_playing(0);
    for (int j = 0; j < 20; j++)
        engine_render_mc(pcm, st, 0, 64);
    int pitch_ok = fabsf(y[bar + (int)(sps * 0.2)] - 0.08f * 0.7f) < 0.002f && y[bar + (int)(sps * 0.6)] == 0.f;
    P[B_PITCH] = 0;
    engine_set_input_latency(0);
    printf("input chop: SLICE 4 plays the bar before's 4th 16th %.4f, 1234 frames late %.4f (want 0.0560), GRID plays "
           "it straight (worst %.4f off), PITCH +12 over in half a 16th %d (want 1: %d)\n",
           fix[0], fix[1], grid_err, pitch_ok, fix_ok && grid_err < 0.002f && pitch_ok);

    /* DUCK: the slices play and the input (0.3) dips under them: silent while a slice is at full, back after.
     * The break's samples silenced for this, so only the input is heard */
    static float in[2 * 64];
    for (int i = 0; i < 2 * 64; i++)
        in[i] = 0.3f;
    float *data = banks[amen].data;
    static float zeros[48000 * 20];
    int zl = banks[amen].len <= 48000 * 20;
    if (zl)
        banks[amen].data = zeros;
    song.in_mode[0] = IN_DUCK;
    P[B_LEN] = 50, P[B_SLICE] = 0;
    *c = (Cell){.on = 1, .steps = 16, .hits = 4, .rot = 0};
    engine_set_playing(1);
    for (int f = 0; f < bar; f += 64) {
        engine_input(in);
        engine_render_mc(pcm, st, 0, 64);
        for (int i = 0; i < 64 && f + i < bar; i++)
            y[f + i] = st[(size_t)i * STEM_W];
    }
    engine_set_playing(0);
    for (int f = 0; f < bar; f += 64) /* its last slice out */
        engine_render_mc(pcm, st, 0, 64);
    banks[amen].data = data;
    float dip = y[(int)(sps * 4.25)], back = y[(int)(sps * 6.5)];
    int duck_ok = zl && fabsf(dip) < 0.005f && fabsf(back - 0.21f) < 0.002f;

    /* TRIM +6 dB on THRU: twice as loud, and the meter says so */
    song.in_mode[0] = IN_THRU;
    song.in_trim[0] = 6;
    for (int k = 0; k < 4; k++) {
        engine_input(in);
        engine_render_mc(pcm, st, 0, 64);
    }
    float trimmed = st[32 * STEM_W], meter = live.in_meter[0];
    song.in_trim[0] = 0;
    int trim_ok = fabsf(trimmed - 0.21f * 1.99526f) < 0.003f && fabsf(meter - 0.3f * 1.99526f) < 0.003f;

    /* a slot keeps IN as it keeps the groove; the CCs set it and its trim */
    song.in_mode[0] = IN_CHOP, song.in_mode[2] = IN_GATED;
    slot_save(7);
    song.in_mode[0] = IN_OFF, song.in_mode[2] = IN_OFF;
    slot_load(7);
    int slot_ok = song.in_mode[0] == IN_CHOP && song.in_mode[2] == IN_GATED;
    slot_clear(7);
    ui_midi_cc(0, 2, 0); /* BREAK 1 */
    int cc_ok = 1;
    for (int m = 0; m < NINMODE; m++) { /* each mode's range, both ends (docs/MIDI.md) */
        static const int lo[NINMODE + 1] = {0, 19, 37, 55, 74, 92, 110, 128};
        ui_midi_cc(0, 117, lo[m]);
        cc_ok &= song.in_mode[0] == m;
        ui_midi_cc(0, 117, lo[m + 1] - 1);
        cc_ok &= song.in_mode[0] == m;
    }
    ui_midi_cc(0, 117, 30);
    cc_ok &= song.in_mode[0] == IN_THRU;
    ui_midi_cc(0, 118, 127);
    cc_ok &= song.in_trim[0] == IN_TRIM_MAX;
    ui_midi_cc(0, 118, 0);
    cc_ok &= song.in_trim[0] == IN_TRIM_MIN;
    ui_midi_cc(0, 2, 127); /* the bass: no IN */
    ui_midi_cc(0, 117, 127);
    ui_midi_cc(0, 2, 0);
    /* each channel its own input: BRK1 0.3, BRK2 0.1, BRK3 none, all THRU at full level */
    static float in_b[2 * 64];
    for (int i = 0; i < 2 * 64; i++)
        in_b[i] = 0.1f;
    const float *ins[NBRK] = {in, in_b, NULL, in};
    for (int v = 0; v < NBRK; v++) {
        int *Q = song.pat.param[v];
        Q[B_TONE] = 0, Q[B_BITS] = 24, Q[B_RATE] = 0, Q[B_COMP] = 0;
        song.in_mode[v] = IN_THRU, song.in_trim[v] = 0, song.vol[v] = 100, song.pat.mute[v] = 0, song.solo[v] = 0;
        for (int r = 0; r < NROW; r++)
            song.pat.cell[v][r].on = 0;
    }
    for (int f = 0; f < bar; f += 64) /* any slices out */
        engine_render_mc(pcm, st, 0, 64);
    for (int k = 0; k < 4; k++) {
        engine_input_mc(ins);
        engine_render_mc(pcm, st, 0, 64);
    }
    const float *f32 = st + 32 * STEM_W;
    int own_ok = fabsf(f32[0] - 0.21f) < 0.002f && fabsf(f32[3] - 0.07f) < 0.002f && f32[6] == 0.f &&
                 fabsf(f32[9] - 0.21f) < 0.002f;
    printf("input own: BRK1 %.4f (0.2100), BRK2 %.4f (0.0700), BRK3 with none %.4f, BRK4 %.4f (want 1: %d)\n", f32[0],
           f32[3], f32[6], f32[9], own_ok);
    solo_channel(0);
    for (int v = 0; v < NBRK; v++)
        song.in_mode[v] = IN_OFF, song.in_trim[v] = 0;
    printf("input duck: under a slice %.4f (want 0), after it %.4f (want 0.2100) %d; TRIM +6 dB %.4f, meter %.4f %d; "
           "kept in a slot %d; CC 117 / 118 %d (want 1: %d)\n",
           dip, back, duck_ok, trimmed, meter, trim_ok, slot_ok, cc_ok, duck_ok && trim_ok && slot_ok && cc_ok);
}

/* RING and GMIX against the same bar of the break by itself (OFF): RING is the break times the input, silent when the
 * input is; GMIX is the break and the input over it, open for the slice (LENGTH 50%: half a 16th) and shut after it.
 * Without an input RING is silent and GMIX the break. */
static void test_input_mix(const char *out)
{
    engine_set_playing(0);
    song_default();
    solo_channel(0);
    song.swing = 0, song.breath = 0, song.groove_lock = 0, song.groove_ghost = 0;
    int *P = song.pat.param[0];
    for (int i = 0; i < nbanks; i++)
        if (!strcmp(banks[i].name, "AMEN"))
            P[B_BANK] = i;
    P[B_SLICE] = 0, P[B_MODE] = MODE_FIX, P[B_PITCH] = 0, P[B_FIT] = 1, P[B_LEN] = 50;
    P[B_TONE] = 0, P[B_BITS] = 24, P[B_RATE] = 0, P[B_COMP] = 0, P[B_ATK] = 0, P[B_REL] = 0, P[B_GATE] = 0;
    song.pat.cell[0][ROW_HIT] = (Cell){.on = 1, .steps = 16, .hits = 4, .rot = 0};
    song_clamp();
    double sps = RATE * 15.0 / song.bpm;
    enum { DRY, RING, RING_LOW, RING_NONE, GMIX, GMIX_NONE, GMIX_FULL, NPASS };
    static const struct { int mode; float in; } pass[NPASS] = {
        {IN_OFF, 0.3f}, {IN_RING, 0.3f}, {IN_RING, 0.f}, {IN_RING, -1.f}, {IN_GMIX, 0.3f}, {IN_GMIX, -1.f}, {IN_GMIX, 0.3f}}; /* (-1: none) */
    static float y[NPASS][48000 * 2], in[2 * 64], st[64 * STEM_W];
    static int16_t pcm[2 * 64];
    int len = (int)(sps * 8);
    for (int p = 0; p < NPASS; p++) {
        song.in_mode[0] = (uint8_t)pass[p].mode;
        for (int i = 0; i < 2 * 64; i++)
            in[i] = pass[p].in;
        if (p == GMIX_FULL) { /* full slices, one on another: the hand-over is no louder than the input open */
            P[B_LEN] = 100;
            song.pat.cell[0][ROW_HIT].hits = 16;
        }
        engine_set_playing(1);
        for (int f = 0; f < len; f += 64) {
            if (pass[p].in >= 0.f)
                engine_input(in);
            engine_render_mc(pcm, st, 0, 64);
            for (int i = 0; i < 64 && f + i < len; i++)
                y[p][f + i] = st[(size_t)i * STEM_W];
        }
        engine_set_playing(0);
        for (int f = 0; f < (int)(sps * 16); f += 64)
            engine_render_mc(pcm, st, 0, 64);
    }
    float dry = 0.f, ring_err = 0.f, ring_low = 0.f, none = 0.f, open_err = 0.f, shut = 0.f, over = 0.f, alone = 0.f;
    for (int i = 0; i < len; i++) {
        double at = fmod(i / sps, 4.0);
        float d = y[GMIX][i] - y[DRY][i];
        dry = fmaxf(dry, fabsf(y[DRY][i]));
        ring_err = fmaxf(ring_err, fabsf(y[RING][i] - y[DRY][i] * 0.3f * IN_RING_GAIN));
        ring_low = fmaxf(ring_low, fabsf(y[RING_LOW][i]));
        none = fmaxf(none, fabsf(y[RING_NONE][i]));
        alone = fmaxf(alone, fabsf(y[GMIX_NONE][i] - y[DRY][i]));
        if (at > 0.1 && at < 0.35)
            open_err = fmaxf(open_err, fabsf(d - 0.21f));
        if (at > 0.6 && at < 3.9)
            shut = fmaxf(shut, fabsf(d));
        over = fmaxf(over, d);
    }
    /* the crossfades, the break silenced: the input by itself */
    Bank *b = &banks[P[B_BANK]];
    float *data = b->data, bump = 0.f;
    float *quiet = calloc((size_t)b->len + 8, sizeof *quiet);
    b->data = quiet;
    engine_set_playing(1);
    for (int f = 0; f < len; f += 64) {
        engine_input(in);
        engine_render_mc(pcm, st, 0, 64);
        for (int i = 0; i < 64; i++)
            bump = fmaxf(bump, st[(size_t)i * STEM_W]);
    }
    engine_set_playing(0);
    for (int f = 0; f < (int)(sps * 16); f += 64)
        engine_render_mc(pcm, st, 0, 64);
    b->data = data;
    free(quiet);
    /* the page with each new mode on */
    char path[512];
    song.in_mode[0] = IN_RING, song.in_mode[1] = IN_GMIX;
    ui_set_page(PAGE_MIX);
    ui_tick(10);
    ui_draw(fb);
    snprintf(path, sizeof path, "%s/mix_input_ring.ppm", out);
    write_ppm(path, fb);
    song.in_mode[0] = song.in_mode[1] = IN_OFF;
    int ok = dry > 0.05f && ring_err < 1e-4f && ring_low == 0.f && none == 0.f && open_err < 0.002f && shut < 1e-4f &&
             over < 0.212f && alone < 1e-6f && bump > 0.2f && bump < 0.212f;
    printf("input mix: RING is the break times the input to %.6f, silent with it (%.4f) and without one (%.4f); GMIX lets the "
           "input in over the break to %.4f, shut after its slices %.5f, at most %.4f, %.4f where hits meet (want 0.2100), the "
           "break alone without one %.6f (want 1: %d)\n",
           ring_err, ring_low, none, open_err, shut, over, bump, alone, ok);
}

/* the song files' reads and writes, watched: how many were opened with the sound locked (ui_lock held), which they
 * never should be (the SD card can be slow: the audio would wait) */
static __thread int tl_held; /* (this thread's: the saves have their own) */
static int tl_watch, tl_io_locked, tl_io;
static void tl_lock(void) { tl_held++; }
static void tl_unlock(void) { tl_held--; }
FILE *fopen(const char *path, const char *mode)
{
    static FILE *(*real)(const char *, const char *);
    if (!real)
        real = (FILE * (*)(const char *, const char *)) dlsym(RTLD_NEXT, "fopen");
    if (tl_watch && strstr(path, ".sav")) {
        tl_io++;
        tl_io_locked += tl_held > 0;
    }
    return real(path, mode);
}

/* the LED tests' stand-in for the led_anim driver: its files as a user's settings would have them (frame: the Brick
 * Pro's frame_hex too) */
static void led_dir_fill(const char *dir, int frame)
{
    static const char *const files[] = {"effect_rgb_hex_f1", "effect_rgb_hex_f2", "effect_rgb_hex_m", "effect_rgb_hex_lr",
                                        "effect_f1", "effect_f2", "effect_m", "effect_lr", "max_scale", "max_scale_lr",
                                        "max_scale_f1f2", "effect_enable", "frame_hex"};
    static const char *const before[] = {"123456", "123456", "123456", "123456", "2", "2", "2", "2",
                                         "10", "10", "10", "1", "000000"};
    mkdir(dir, 0755);
    for (int i = 0; i < 12 + frame; i++) {
        char p[700];
        snprintf(p, sizeof p, "%s/%s", dir, files[i]);
        FILE *f = fopen(p, "w");
        if (f)
            fprintf(f, "%s\n", before[i]), fclose(f);
    }
}

/* the first word of an LED file (16 bytes at most), "" if none; 1 if there was one */
static int led_word(const char *dir, const char *name, char *out)
{
    char p[700];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    out[0] = 0;
    FILE *f = fopen(p, "r");
    if (!f)
        return 0;
    int r = fscanf(f, "%15s", out) == 1;
    fclose(f);
    return r;
}

/* frame_hex's LEDs into v[23] (the rest 0); returns how many were there */
static int led_frame(const char *dir, unsigned *v)
{
    char p[700], frame[400] = "";
    snprintf(p, sizeof p, "%s/frame_hex", dir);
    memset(v, 0, 23 * sizeof *v);
    FILE *f = fopen(p, "r");
    if (f) {
        if (!fgets(frame, sizeof frame, f))
            frame[0] = 0;
        fclose(f);
    }
    int n = 0;
    for (char *q = frame; n < 23 && sscanf(q, "%6x", &v[n]) == 1; q += 7)
        n++;
    return n;
}

static void press(int b) { ui_button(b, 1), ui_button(b, 0); }

/* a wave's pitch from its rising zero crossings, between frames a and b of y */
static double pitch_of(const float *y, int a, int b)
{
    double first = -1, last = -1;
    int n = 0;
    for (int i = a + 1; i < b; i++)
        if (y[i - 1] < 0.f && y[i] >= 0.f) {
            double at = i - y[i] / (y[i] - y[i - 1]);
            if (first < 0)
                first = at;
            last = at, n++;
        }
    return n > 1 ? (n - 1) * (double)RATE / (last - first) : 0;
}
static double rms_of(const float *y, int a, int b)
{
    double e = 0;
    for (int i = a; i < b; i++)
        e += (double)y[i] * y[i];
    return sqrt(e / (b - a));
}
/* the last frame of y with a sound in it */
static int end_of(const float *y, int n)
{
    while (n > 0 && fabsf(y[n - 1]) < 1e-4f)
        n--;
    return n;
}
/* one hit of channel 0 (or the bass), n frames */
static void hit(int v, float *y, int n)
{
    render_mono(y, 4800);
    engine_audition(v);
    render_mono(y, n);
}

/* a bank of the test's own in the place of the first: one 0.5 s slice of a tone, then one of another */
static float tone_buf[RATE];
static Bank tone_bank(double hz)
{
    Bank b = banks[0];
    b.data = tone_buf, b.len = RATE, b.bpm = 120.f, b.steps = 4, b.nslices = 2;
    b.start[0] = 0, b.start[1] = RATE / 2, b.start[2] = RATE;
    for (int i = 0; i < RATE; i++)
        tone_buf[i] = 0.4f * sinf((float)(2 * M_PI * (i < RATE / 2 ? hz : 5000.0) * i / RATE));
    return b;
}

/* FIT STRETCH: the slice in time at its own pitch; smoothly on a tone; at the break's tempo the slice itself */
static void test_stretch(const char *out)
{
    enum { N = 2 * RATE };
    float *y = malloc(sizeof(float) * N), *z = malloc(sizeof(float) * N);
    engine_set_playing(0), song_default(), solo_channel(0);
    int *P = song.pat.param[0];
    P[B_BANK] = P[B_SLICE] = P[B_COMP] = 0, P[B_LEN] = 100, P[B_MODE] = MODE_FIX;
    song.bpm = banks[0].bpm;
    P[B_FIT] = FIT_ON, hit(0, y, N);
    P[B_FIT] = FIT_STRETCH, hit(0, z, N);
    double off = 0;
    for (int i = 0; i < N; i++)
        off = fmax(off, fabs(y[i] - z[i]));
    int same = off < 2e-4 && rms_of(y, 0, 4800) > 1e-3;

    Bank was = banks[0];
    banks[0] = tone_bank(220.0);
    static const float bpm[4] = {80.f, 100.f, 150.f, 174.f};
    int ok = 1, still = 1, inside = 1, up = 1, rough = 1;
    double worst = 0;
    for (int g = 0; g < 2; g++)
        for (int i = 0; i < 4; i++) {
            int len = (int)(RATE / 2 * 120.f / bpm[i]);
            P[B_GRAIN] = g ? 3 : GRAIN_SMOOTH, P[B_PITCH] = 0, song.bpm = bpm[i];
            hit(0, y, N);
            ok &= abs(end_of(y, N) - len) < 300;
            double hz = pitch_of(y, 2400, len - 2400), lo = 1, hi = 0;
            for (int a = 2400; a + 1200 < len - 2400; a += 600) { /* its level, by 25 ms */
                double r = rms_of(y, a, a + 1200);
                lo = fmin(lo, r), hi = fmax(hi, r);
            }
            if (!g)
                ok &= fabs(hz - 220) < 1, still &= lo > 0.8 * hi, worst = fmax(worst, fabs(hz - 220));
            else
                rough &= fabs(hz - 220) > 5; /* a fixed grain has its own sound */
            /* the next slice, 5 kHz, never heard */
            double hf = 0;
            for (int k = 1; k < len; k++)
                hf = fmax(hf, fabsf(y[k] - y[k - 1]));
            P[B_FIT] = FIT_ON, hit(0, z, N), P[B_FIT] = FIT_STRETCH;
            double plain = 0;
            for (int k = 1; k < len; k++)
                plain = fmax(plain, fabsf(z[k] - z[k - 1]));
            inside &= hf < 4 * plain;
        }
    P[B_GRAIN] = GRAIN_SMOOTH, song.bpm = 100.f, P[B_PITCH] = 12;
    hit(0, y, N);
    up = fabs(pitch_of(y, 2400, 26000) - 440) < 2 && abs(end_of(y, N) - 28800) < 300;
    /* every grain, pitch, tempo and length: in range, never past the slice, never stuck */
    int sane = 1;
    srand(3);
    for (int i = 0; i < 200; i++) {
        P[B_GRAIN] = rand() % NGRAIN, P[B_PITCH] = rand() % 49 - 24, P[B_LEN] = 5 + rand() % 96, song.bpm = 40 + rand() % 211;
        P[B_DEPTH] = rand() % 101, P[B_TO] = TO_PITCH, P[B_LFO] = rand() % NLFO, P[B_SHAPE] = rand() % NSHAPE;
        banks[0].start[1] = i % 3 ? RATE / 2 : 40 + rand() % 2000;
        engine_audition(0), render_mono(y, 4800);
        for (int k = 0; k < 4800; k++)
            sane &= y[k] >= -1.f && y[k] <= 1.f;
    }
    banks[0] = was;
    printf("stretch: at the break's tempo itself %d, in time at its pitch at 80 to 174 BPM %d (off by %.2f Hz of 220), steady %d, "
           "PITCH alone %d, a fixed grain rougher %d, only its slice %d, in range %d (want 1: %d)\n",
           same, ok, worst, still, up, rough, inside, sane, same && ok && still && up && rough && inside && sane);
    if (out) {
        song_default();
        solo_channel(3); /* the break straight at 120, to listen to: ON, STRETCH, STRETCH with a 16 ms grain */
        song.bpm = 120.f;
        static int16_t pcm[2 * 3 * 2 * RATE];
        engine_set_playing(1);
        for (int k = 0; k < 3; k++) {
            song.pat.param[3][B_FIT] = k ? FIT_STRETCH : FIT_ON, song.pat.param[3][B_GRAIN] = k == 2 ? 3 : 0;
            song.pat.param[3][B_RATE] = 0;
            engine_render(pcm + k * 4 * RATE, 2 * RATE);
        }
        engine_set_playing(0);
        char p[600];
        snprintf(p, sizeof p, "%s/stretch.wav", out);
        write_wav(p, pcm, 6 * RATE);
    }
    free(y), free(z);
    song_default();
}

/* the filter's resonance, envelope and LFO, and the LFO's other ends; the bass's; kept with the song, an older one
 * without; on the page and from the CCs */
/* how much of y[a..b) lies near f Hz (a quarter of an octave or so) */
int bass_on_riff(void); /* ui_int.h */
static double near_hz(const float *y, int a, int b, double f)
{
    double sum = 0;
    for (double g = f * 0.86; g <= f * 1.16; g *= 1.02) {
        double c = 0, s = 0, w = 2 * M_PI * g / RATE;
        for (int i = a; i < b; i++) {
            double h = 0.5 - 0.5 * cos(2 * M_PI * (i - a) / (b - a));
            c += h * y[i] * cos(w * i), s += h * y[i] * sin(w * i);
        }
        sum += c * c + s * s;
    }
    return sqrt(sum) / (b - a);
}

/* how much of y there is at f itself, to a fraction of a Hz over a second or more */
static double at_hz(const float *y, int a, int b, double f)
{
    double c = 0, s = 0, w = 2 * M_PI * f / RATE;
    for (int i = a; i < b; i++) {
        double h = 0.5 - 0.5 * cos(2 * M_PI * (i - a) / (b - a));
        c += h * y[i] * cos(w * i), s += h * y[i] * sin(w * i);
    }
    return sqrt(c * c + s * s) / (b - a);
}

/* the bass's second oscillator, its mouth, and the wobble's shapes and steps */
static void test_talk(const char *out)
{
    enum { N = 4 * RATE };
    float *y = malloc(sizeof(float) * N), *z = malloc(sizeof(float) * N);
    engine_init(RATE), engine_set_playing(0), song_default(), solo_channel(V_BASS), song.bpm = 60.f; /* (LENGTH 16: 4 s) */
    int *Q = song.pat.param[V_BASS];
    /* OSC 2: every synth wave thicker, never thinner than a third of itself; an octave down is an octave down */
    int thick = 1, down, tune, vow = 1, weight = 1, talk, step = 1, sane = 1, page, ccs;
    Q[S_LEN] = 16, Q[S_CUT] = 90, Q[S_DRIVE] = 0;
    for (int w = 0; w < NWAVE_SYNTH; w++) {
        Q[S_WAVE] = w, Q[S_OSC2] = OSC2_OFF, hit(V_BASS, y, N);
        double r = rms_of(y, 4800, N);
        for (int o = 1; o < NOSC2; o++) {
            Q[S_OSC2] = o, hit(V_BASS, z, N);
            for (int a = 9600; a + 9600 < N; a += 4800)
                thick &= rms_of(z, a, a + 9600) > 0.25 * r && rms_of(z, a, a + 9600) < 2 * r;
        }
    }
    Q[S_WAVE] = WAVE_SUB, Q[S_WIDTH] = 0;
    double root = 440 * pow(2, (12 * (Q[S_OCT] + 1) + Q[S_ROOT] - 69) / 12.0);
    Q[S_OSC2] = OSC2_OFF, hit(V_BASS, y, N), Q[S_OSC2] = OSC2_DOWN, hit(V_BASS, z, N);
    down = near_hz(z, RATE, 3 * RATE, root / 2) > 20 * near_hz(y, RATE, 3 * RATE, root / 2);
    /* DETUNE: shown in cents from the interval, and that far off it; in tune, the two never cancel, whatever their phases */
    char s1[16], s2[16];
    Q[S_OSC2] = OSC2_SAME, Q[S_DETUNE] = 0, param_format(V_BASS, S_DETUNE, s1, sizeof s1);
    Q[S_DETUNE] = -9, param_format(V_BASS, S_DETUNE, s2, sizeof s2);
    tune = !strcmp(s1, "+9c") && !strcmp(s2, "0c");
    Q[S_OSC2] = OSC2_UP, Q[S_DETUNE] = 47, hit(V_BASS, z, N); /* +50c */
    tune &= at_hz(z, RATE, 3 * RATE, root * 2 * pow(2, 50 / 1200.0)) > 10 * at_hz(z, RATE, 3 * RATE, root * 2);
    for (int k = 0; k < 4; k++) {
        Q[S_OSC2] = OSC2_OFF, hit(V_BASS, y, N);
        Q[S_OSC2] = OSC2_SAME, Q[S_DETUNE] = 11 + 7 * k, hit(V_BASS, z, 9000 + 1111 * k); /* (apart by now) */
        Q[S_DETUNE] = -9, hit(V_BASS, z, N);
        tune &= rms_of(z, RATE, 3 * RATE) > 0.95 * rms_of(y, RATE, 3 * RATE);
    }
    Q[S_DETUNE] = 0;
    /* the mouth: EE high, OO low, AH between; the lows stay */
    engine_init(RATE), Q[S_WAVE] = WAVE_REESE, Q[S_WIDTH] = 0, Q[S_OSC2] = OSC2_OFF, Q[S_CUT] = 100; /* (as in test_motion: not beating) */
    hit(V_BASS, y, N);
    double low = near_hz(y, RATE, 3 * RATE, root), hi[3], mid[3];
    for (int k = 0; k < 3; k++) {
        Q[S_FORMANT] = 100, Q[S_VOWEL] = 50 * k, hit(V_BASS, z, N);
        hi[k] = near_hz(z, RATE, 2 * RATE, 2250) / low;
        mid[k] = near_hz(z, RATE, 2 * RATE, 1150) / low;
        weight &= near_hz(z, RATE, 3 * RATE, root) > 0.4 * low;
    }
    vow = hi[2] > 3 * hi[0] && hi[2] > 3 * hi[1] && mid[1] > 3 * mid[0] && mid[1] > 3 * mid[2]; /* 10 dB */
    /* TALK: the wobble moves it; STEPS: how often, beat by beat, counted as its swings up through the middle */
    Q[S_VOWEL] = 50, Q[S_TALK] = 100, Q[S_WOBBLE] = LFO_1_4, hit(V_BASS, z, N);
    double a = 0, b = 1e9;
    for (int t = RATE; t + 2400 < 3 * RATE; t += 1200) {
        double v = near_hz(z, t, t + 2400, 2250) / near_hz(z, t, t + 2400, 500);
        a = fmax(a, v), b = fmin(b, v);
    }
    talk = a > 8 * b;
    static const int want[4] = {1, 2, 3, 4}; /* BUILD */
    int got[4] = {0};
    song.pat.cell[V_BASS][ROW_HIT] = (Cell){1, 16, 1, 0};
    Q[S_STEPS] = 1;
    song.bpm = 120.f;
    engine_set_playing(1);
    float was = 0;
    for (int i = 0; i < 2 * RATE; i += 32) { /* a bar at 120 */
        static float q[32];
        render_mono(q, 32);
        float w = engine_bass_wobble();
        got[i * 2 / RATE] += was <= 0.f && w > 0.f;
        was = w;
    }
    for (int k = 0; k < 4; k++)
        step &= got[k] == want[k];
    engine_set_playing(0);
    /* anything at all: in range */
    srand(5);
    for (int i = 0; i < 300; i++) {
        for (int q = 0; q < NBASS_P; q++)
            param_set(V_BASS, q, param_min(V_BASS, q) + rand() % (param_max(V_BASS, q) - param_min(V_BASS, q) + 1));
        engine_audition(V_BASS), render_mono(y, 4800);
        for (int k = 0; k < 4800; k++)
            sane &= y[k] >= -1.f && y[k] <= 1.f;
    }
    /* the page: WAVE, right to OSC 2, right to VOWEL, round to WAVE; down the last column to its end and the riff */
    song_default();
    ui_set_page(PAGE_BASS), ui_set_bass_row(S_WAVE);
    press(BTN_RIGHT), press(BTN_X), press(BTN_RIGHT), press(BTN_X), press(BTN_RIGHT), press(BTN_X);
    page = Q[S_OSC2] == 1 && Q[S_FORMANT] == 1 && Q[S_WAVE] == 1;
    press(BTN_LEFT);
    for (int k = 0; k < 6; k++)
        press(BTN_DOWN);
    press(BTN_X), page &= Q[S_STEPS] == 1;
    press(BTN_DOWN), page &= bass_on_riff();
    press(BTN_UP), press(BTN_X), page &= Q[S_STEPS] == 2;
    ui_midi_cc(0, 2, 0), ui_midi_cc(0, 12, 127), ui_midi_cc(0, 13, 64);
    ccs = Q[S_VOWEL] == 100 && Q[S_TALK] == 50;
    if (getenv("CS_DEBUG"))
        printf("  talk: hi %.4f %.4f %.4f mid %.4f %.4f %.4f sway %.3f..%.3f\n", hi[0], hi[1], hi[2], mid[0], mid[1], mid[2], b, a);
    printf("talking bass: OSC 2 thicker %d, an octave down %d, DETUNE %d; vowels %d, the lows kept %d, TALK %d; STEPS BUILD %d %d %d %d a beat %d; "
           "in range %d; page %d, CCs %d (want 1: %d)\n", thick, down, tune, vow, weight, talk, got[0], got[1], got[2], got[3], step, sane,
           page, ccs, thick && down && tune && vow && weight && talk && step && sane && page && ccs);
    static uint32_t fb[SCREEN_W * SCREEN_H];
    char p[600];
    song_default(), song.pat.riff_n = 0;
    Q[S_WAVE] = WAVE_REESE, Q[S_OSC2] = OSC2_FIFTH, Q[S_FORMANT] = 80, Q[S_TALK] = 70, Q[S_STEPS] = 5, Q[S_CUT] = 85;
    ui_set_bass_row(S_VOWEL), ui_tick(2000), ui_draw(fb);
    snprintf(p, sizeof p, "%s/bass_talk.ppm", out), write_ppm(p, fb);
    free(y), free(z);
    song_default();
}

static void test_motion(const char *out)
{
    enum { N = RATE };
    static float y[N], z[N];
    char p[600];
    engine_set_playing(0), song_default(), solo_channel(0);
    Bank was = banks[0];
    banks[0] = tone_bank(220.0);
    banks[0].start[1] = RATE, banks[0].nslices = 1;
    for (int i = 0; i < RATE; i++) /* a saw at 110 Hz: something to filter */
        tone_buf[i] = 0.3f * (float)(2.0 * fmod(110.0 * i / RATE, 1.0) - 1.0);
    int *P = song.pat.param[0];
#define PLAIN() (memcpy(P, plain, sizeof plain), song.bpm = 120.f)
    int plain[NP];
    P[B_BANK] = P[B_SLICE] = P[B_COMP] = P[B_FIT] = 0, P[B_LEN] = 100, P[B_MODE] = MODE_FIX, song.bpm = 120.f;
    memcpy(plain, P, sizeof plain);
    /* brightness: the steps between samples against the level */
#define BRIGHT(b, a, e) ({ double d_ = 0; for (int i_ = (a) + 1; i_ < (e); i_++) d_ += ((double)(b)[i_] - (b)[i_ - 1]) * ((b)[i_] - (b)[i_ - 1]); sqrt(d_ / ((e) - (a))); })
    P[B_TONE] = -30, hit(0, y, N);
    double shut0 = BRIGHT(y, 480, 2400), shut1 = BRIGHT(y, 24000, 40000);
    P[B_ENV] = 60, P[B_DECAY] = 60, hit(0, z, N);
    int env = BRIGHT(z, 480, 2400) > 2 * shut0 && fabs(BRIGHT(z, 24000, 40000) / shut1 - 1) < 0.02;
    PLAIN(), P[B_ENV] = -80, hit(0, z, N), hit(0, y, N); /* from OPEN it closes, and comes back */
    env &= BRIGHT(z, 480, 1200) < 0.6 * BRIGHT(z, 24000, 40000);
    PLAIN(), P[B_TONE] = -30, hit(0, y, N), P[B_RESO] = 80, hit(0, z, N);
    int res = 0;
    for (int i = 0; i < N; i++)
        res += fabsf(z[i]) > 1.2f * fabsf(y[i]) + 0.01f;
    res = res > N / 20;

    /* the LFO, 1/4 a cycle of half a second: the level's square, the pan's, the pitch, the rate */
    PLAIN(), P[B_LFO] = LFO_1_4, P[B_DEPTH] = 100, P[B_SHAPE] = SHAPE_SQUARE, P[B_TO] = TO_LEVEL;
    double hi = 0, lo = 1;
    hit(0, y, N);
    for (int a = 0; a + 2400 < N; a += 1200) {
        double r = rms_of(y, a, a + 2400);
        hi = fmax(hi, r), lo = fmin(lo, r);
    }
    int lev = lo < 0.02 * hi;
    P[B_TO] = TO_PITCH, hit(0, y, N);
    double most = 0, least = 1e9;
    for (int a = 0; a + 6000 < 36000; a += 1500) { /* (it plays out sooner, faster) */
        double hz = pitch_of(y, a, a + 6000);
        most = fmax(most, hz), least = fmin(least, hz);
    }
    int pit = fabs(most - 220) < 3 && fabs(least - 55) < 3;
    P[B_TO] = TO_CRUSH, hit(0, y, N), PLAIN(), hit(0, z, N);
    int crush = BRIGHT(y, 0, N) != BRIGHT(z, 0, N);
    static int16_t st[2 * N];
    P[B_TO] = TO_PAN, P[B_DEPTH] = 100, P[B_SHAPE] = SHAPE_SQUARE, P[B_LFO] = LFO_1_4, engine_audition(0), engine_render(st, N);
    int only_l = 0, only_r = 0;
    for (int a = 0; a < N; a += 1200) {
        long l = 0, r = 0;
        for (int i = a; i < a + 1200; i++)
            l += abs(st[2 * i]), r += abs(st[2 * i + 1]);
        only_l += l > 50 * r + 1, only_r += r > 50 * l + 1;
    }
    int pan = only_l > 5 && only_r > 5;

    /* everything at once in range */
    int sane = 1;
    srand(9);
    for (int i = 0; i < 150; i++) {
        for (int q = B_GRAIN; q < NP; q++)
            param_set(0, q, param_min(0, q) + rand() % (param_max(0, q) - param_min(0, q) + 1));
        for (int q = S_CUT; q < NBASS_P; q++)
            param_set(V_BASS, q, param_min(V_BASS, q) + rand() % (param_max(V_BASS, q) - param_min(V_BASS, q) + 1));
        param_set(V_BASS, S_WAVE, rand() % 4);
        song.solo[V_BASS] = 1;
        engine_audition(0), engine_audition(V_BASS), render_mono(y, 4800);
        for (int k = 0; k < 4800; k++)
            sane &= y[k] >= -1.f && y[k] <= 1.f;
    }
    banks[0] = was;

    /* the bass: opened by the envelope, moved by the wobble */
    song_default(), solo_channel(V_BASS), song.bpm = 120.f;
    int *Q = song.pat.param[V_BASS];
    /* (its saws from the same phase, whatever played before, and not beating: only the filter tells two hits apart) */
    engine_init(RATE), Q[S_WIDTH] = 0;
    Q[S_WAVE] = WAVE_REESE, Q[S_CUT] = 30, Q[S_LEN] = 16, Q[S_DRIVE] = 0;
    hit(V_BASS, y, N);
    Q[S_ENV] = 70, Q[S_DECAY] = 65, hit(V_BASS, z, N);
    int bas = BRIGHT(z, 480, 3000) > 1.5 * BRIGHT(y, 480, 3000) && fabs(BRIGHT(z, 30000, 47000) / BRIGHT(y, 30000, 47000) - 1) < 0.1;
    Q[S_ENV] = 0, Q[S_DEPTH] = 100, Q[S_WOBBLE] = LFO_1_4, hit(V_BASS, z, N);
    hi = 0, lo = 1e9;
    for (int a = 4800; a + 4800 < N; a += 2400) {
        double r = BRIGHT(z, a, a + 4800);
        hi = fmax(hi, r), lo = fmin(lo, r);
    }
    bas &= hi > 3 * lo;

    /* kept, and an older song ("CST5") with every param it had, the rest as they start */
    song_default(), song.bpm = 151.f, song.pat.param[2][B_GATE] = GATE_8, song.pat.param[1][B_ENV] = -33;
    song.pat.param[2][B_FIT] = FIT_STRETCH, song.pat.lock[1][3].slice = 4, Q[S_WOBBLE] = 2, song.jr_mix = JR_MIX_BLEND;
    slot_save(9);
    snprintf(p, sizeof p, "%s/motion.sav", out);
    Pattern keep = song.pat;
    song_save(p), song_default();
    int kept = song_load(p) && !memcmp(song.pat.param, keep.param, sizeof keep.param) &&
               !memcmp(song_slot(&song, 9)->param, keep.param, sizeof keep.param);
    song.pat.param[2][B_FIT] = FIT_ON, *song_slot(&song, 9) = song.pat;
    song_save(p), write_old(p, p, sizeof(Song), 5), song_default();
    kept &= song_load(p);
    for (int i = 0; i < 2; i++) {
        const Pattern *o = i ? song_slot(&song, 9) : &song.pat;
        kept &= o->param[2][B_GATE] == GATE_8 && o->param[1][B_ENV] == 0 && o->param[1][B_DECAY] == 50 && o->lock[1][3].slice == 4 &&
                o->param[V_BASS][S_WOBBLE] == LFO_1_8 && o->param[V_BASS][S_ALT] == keep.param[V_BASS][S_ALT];
    }
    kept &= near(song.bpm, 151.f) && song.jr_mix == JR_MIX_BLEND && song.pat.param[0][B_BANK] == keep.param[0][B_BANK];

    /* the page: B + right from the first column to the second and the third and round; the CCs */
    song_default();
    ui_set_page(PAGE_CHOP), ui_set_chop_channel(0), ui_set_chop_row(B_PITCH);
    ui_button(BTN_B, 1), press(BTN_RIGHT), press(BTN_RIGHT), ui_button(BTN_B, 0); /* ALT.. and FILTER..: LFO */
    press(BTN_X);
    int pg = P[B_LFO] == LFO_1_4 + 1 && chop_channel() == 0 && !song.pat.mute[0];
    ui_button(BTN_B, 1), press(BTN_RIGHT), ui_button(BTN_B, 0), press(BTN_X);
    pg &= P[B_PITCH] == 1;
    ui_midi_cc(0, 2, 0), ui_midi_cc(0, 72, 127), ui_midi_cc(0, 74, 127);
    pg &= P[B_ENV] == 100 && P[B_DEPTH] == 100;
    ui_midi_cc(0, 72, 64), pg &= P[B_ENV] == 0;
    ui_midi_cc(0, 2, 127), ui_midi_cc(0, 72, 0), ui_midi_cc(0, 71, 127), ui_midi_cc(0, 2, 0);
    pg &= Q[S_ENV] == -100 && Q[S_RES] == 100;
    printf("filter and LFO: envelope %d, RESO %d; LFO on the level %d, pitch %d (%.0f to %.0f Hz of 110), pan %d, rate %d; bass %d; "
           "in range %d; kept, a CST5 song whole %d; page and CCs %d (want 1: %d)\n", env, res, lev, pit, least, most, pan, crush, bas,
           sane, kept, pg, env && res && lev && pit && pan && crush && bas && sane && kept && pg);

    static uint32_t fb[SCREEN_W * SCREEN_H];
    song_default();
    P[B_FIT] = FIT_STRETCH, P[B_TONE] = -24, P[B_RESO] = 40, P[B_ENV] = 45, P[B_DEPTH] = 30, P[B_SHAPE] = SHAPE_RANDOM;
    ui_set_chop_row(B_ENV), ui_tick(2000), ui_draw(fb);
    snprintf(p, sizeof p, "%s/chop_motion.ppm", out), write_ppm(p, fb);
    Q[S_ENV] = 40, Q[S_DEPTH] = 25;
    ui_set_page(PAGE_BASS), ui_set_bass_row(S_WOBBLE), ui_draw(fb);
    snprintf(p, sizeof p, "%s/bass_motion.ppm", out), write_ppm(p, fb);
    song_default();
}

/* the engine's */
static inline float softclip(float x)
{
    if (x > 3.f)
        return 1.f;
    if (x < -3.f)
        return -1.f;
    float x2 = x * x;
    return x * (27.f + x2) / (27.f + 9.f * x2);
}

/* MOTION: off it is nothing (the other sounds here are as they were); on, it plays the same each time and in any
 * block size, never writes to the settings, ducks the bass under a kick, and goes with its channel and slot */
/* one beat checked against what TIGHT promises: the kick, snare and ghosts from one break, the kicks and ghosts off
 * the backbeat, the running break on the bar with its backbeats in, a two-bar loop (the walk included), the bass on
 * the one and not talking */
static int beat_fits(const Pattern *p)
{
    uint32_t hit[NV][NROW] = {{0}}, all[NV] = {0};
    int good = p->param[0][B_BANK] == p->param[1][B_BANK];
    for (int v = 0; v < NV; v++)
        for (int r = 0; r < NROW; r++) {
            good &= !p->cell[v][r].on || 32 % p->cell[v][r].steps == 0;
            for (int i = 0; i < 32; i++)
                hit[v][r] |= (uint32_t)(p->cell[v][r].on && cell_hit(p, v, r, i)) << i;
            all[v] |= hit[v][r];
        }
    /* the snare's backbeat, in time or half time; kept clear by the kicks and ghosts, and played by the break running */
    uint32_t back = hit[1][ROW_HIT];
    good &= back == 0x10101010u || back == 0x01000100u;
    good &= !(all[0] & back) && !(all[2] & back) && (hit[0][ROW_HIT] & 1) && (hit[V_BASS][ROW_HIT] & 1);
    if (p->cell[3][ROW_HIT].on) {
        const Bank *b = &banks[p->param[3][B_BANK]];
        good &= (hit[3][ROW_HIT] & back) == back && (hit[3][ROW_HIT] & 1) && b->steps % 16 == 0 && bank_backbeat(b);
    }
    /* the ghosts' run comes round with the two bars */
    int m = p->param[2][B_MODE], r = p->param[2][B_RANGE], g = p->param[2][B_BANK];
    good &= m == MODE_WALK || m == MODE_BACK || m == MODE_SHUF || m == MODE_BOUNCE;
    good &= __builtin_popcount(all[2]) % (m == MODE_BOUNCE ? 2 * r - 2 : r) == 0;
    good &= g == p->param[0][B_BANK] || bank_backbeat(&banks[g]);
    return good && !p->param[V_BASS][S_FORMANT] && !p->param[V_BASS][S_TALK];
}

/* how many of n beats' answers (which) are different ones */
static int differ(uint32_t *x, int n)
{
    int c = 0;
    for (int i = 0; i < n; i++) {
        int k = 0;
        while (k < c && x[k] != x[i])
            k++;
        if (k == c)
            x[c++] = x[i];
    }
    return c;
}

/* ---- SELECT's new beat: each FEEL, what KEEP leaves, the talking bass, the pop-up, and its settings saved */
static void test_new_beat(const char *out)
{
    static uint32_t fb[SCREEN_W * SCREEN_H];
    static Pattern p, was;
    static Song kept;
    char q[600];
    enum { N = 1000 };
    int fit[NFEEL] = {0}, talk[2] = {0}, bad = 0;
    static uint32_t vary[5][N];
    memset(vary, 0, sizeof vary);
    for (int feel = 0; feel < NFEEL; feel++)
        for (int t = 0; t < 2; t++)
            for (unsigned s = 1; s <= N; s++) {
                BeatSet set = {.feel = (uint8_t)feel, .talk = (uint8_t)t};
                pattern_generate(&p, s, &set);
                fit[feel] += !t && beat_fits(&p);
                talk[t] += p.param[V_BASS][S_FORMANT] || p.param[V_BASS][S_TALK];
                if (feel == FEEL_TIGHT && !t) {
                    static const int lane[4] = {0, 2, 3, V_BASS};
                    for (int k = 0; k < 4; k++)
                        for (int i = 0; i < 32; i++)
                            vary[k][s - 1] = vary[k][s - 1] << 1 ^ (vary[k][s - 1] >> 31 ? 0x04c11db7u : 0u) ^
                                             (uint32_t)(cell_hit(&p, lane[k], ROW_HIT, i) || (p.cell[lane[k]][ROW_ALT].on && cell_hit(&p, lane[k], ROW_ALT, i)));
                    vary[4][s - 1] = (uint32_t)(p.param[0][B_BANK] << 16 | p.param[0][B_SLICE] << 8 | p.param[1][B_SLICE]);
                }
                song.pat = p;
                song_clamp();
                bad += memcmp(&p, &song.pat, sizeof p) != 0;
            }
    /* and TIGHT's are not one beat over and over: the rhythms of the kicks, ghosts, running break and bass, and the drums */
    int many[5], varied = 1;
    static const int least[5] = {60, 50, 40, 15, 80};
    for (int k = 0; k < 5; k++)
        many[k] = differ(vary[k], N), varied &= many[k] >= least[k] || (k == 4 && nbanks < 2);
    int feels = fit[FEEL_TIGHT] == N && fit[FEEL_LOOSE] < N && fit[FEEL_WILD] < fit[FEEL_LOOSE] && !bad;
    int talks = !talk[0] && talk[1] > 0;

    /* KEEP: a pattern with something in every part, each part kept alone, then all of them */
    int keeps = 1, moves = 1;
    song_default();
    was = song.pat;
    for (int v = 0; v < NV; v++) {
        for (int k = 0; k < nparam(v); k++)
            was.param[v][k] = param_max(v, k) > param_min(v, k) ? param_max(v, k) : was.param[v][k];
        pattern_set_step(&was, v, 1);
        was.lock[v][0].skip = 11, was.lock[v][0].slice = v < NBRK ? 3 : 0;
        was.rate[v] = 1, was.skip[v][ROW_HIT] = 7, was.acc_depth[v] = 9;
        was.mv[v][0].depth = 33;
    }
    was.riff_n = 3, was.riff[1] = 5;
    for (int feel = 0; feel < NFEEL; feel++) {
        for (int g = 0; g < NGEN; g++) {
            BeatSet set = {.feel = (uint8_t)feel};
            set.keep[g] = 1;
            p = was;
            pattern_generate(&p, 77, &set);
            moves &= memcmp(&p, &was, sizeof p) != 0;
            switch (g) {
            case GEN_RHYTHM:
                for (int v = 0; v < NBRK; v++)
                    keeps &= !memcmp(p.cell[v], was.cell[v], sizeof p.cell[v]) && p.step_mask[v][0] == was.step_mask[v][0] &&
                             p.lock[v][0].skip == 11 && !p.lock[v][0].slice && p.rate[v] == 1 && p.skip[v][ROW_HIT] == 7 &&
                             p.acc_depth[v] == 9 && !p.mv[v][0].depth;
                keeps &= !p.step_seq[V_BASS] && !p.rate[V_BASS];
                break;
            case GEN_BREAKS: keeps &= p.param[1][B_SLICE] == was.param[1][B_SLICE] && !p.rate[1]; break;
            case GEN_SOUND: keeps &= p.param[1][B_PITCH] == was.param[1][B_PITCH] && p.mv[1][0].depth == 33 && !p.mv[V_BASS][0].depth; break;
            case GEN_BASSLINE: keeps &= p.riff_n == 3 && p.riff[1] == 5 && p.rate[V_BASS] == 1 && !p.rate[0]; break;
            case GEN_BASSSND: keeps &= p.param[V_BASS][S_FORMANT] == was.param[V_BASS][S_FORMANT] && p.mv[V_BASS][0].depth == 33; break;
            default: keeps &= p.param[V_BASS][S_ROOT] == was.param[V_BASS][S_ROOT]; break;
            }
        }
        BeatSet all = {.feel = (uint8_t)feel, .keep = {1, 1, 1, 1, 1, 1}};
        Pattern w = was;
        memset(w.mute, 0, sizeof w.mute);
        p = was;
        pattern_generate(&p, 77, &all);
        keeps &= !memcmp(&p, &w, sizeof p);
    }

    /* the pop-up: A on NEW BEAT, each setting, SELECT in it, all kept says so and changes nothing */
#define TAP(b) (ui_button(b, 1), ui_button(b, 0))
    song_default();
    undo_forget();
    ui_set_page(PAGE_SONG);
    ui_set_song_row(SG_BEAT);
    ui_draw(fb);
    snprintf(q, sizeof q, "%s/beatrow.ppm", out);
    write_ppm(q, fb);
    TAP(BTN_X);
    int pop = song.beat.feel == FEEL_LOOSE;
    TAP(BTN_Y), TAP(BTN_A);
    pop &= songpop_is_open() && song.beat.feel == FEEL_TIGHT;
    for (int i = 0; i < NGEN; i++)
        TAP(BTN_DOWN), TAP(BTN_X);
    was = song.pat;
    TAP(BTN_SELECT);
    pop &= !memcmp(&was, &song.pat, sizeof was) && song.beat.keep[0] && song.beat.keep[NGEN - 1];
    for (int i = 0; i < NGEN - 1; i++)
        TAP(BTN_X), TAP(BTN_UP); /* all but RHYTHM new again */
    ui_draw(fb);
    snprintf(q, sizeof q, "%s/beatpop.ppm", out);
    write_ppm(q, fb);
    TAP(BTN_SELECT);
    pop &= !memcmp(was.cell, song.pat.cell, sizeof was.cell[0] * NBRK) && memcmp(&was, &song.pat, sizeof was);
    TAP(BTN_UP), TAP(BTN_UP), TAP(BTN_X); /* round to TALKING BASS */
    pop &= song.beat.talk;
    ui_button(BTN_R2, 1), TAP(BTN_SELECT), TAP(BTN_SELECT), ui_button(BTN_R2, 0); /* undone: it, then the beat */
    pop &= !song.beat.talk && !memcmp(&was, &song.pat, sizeof was);
    TAP(BTN_B);
    pop &= !songpop_is_open();
#undef TAP

    /* saved with the song; a song from before has the defaults */
    song.beat = (BeatSet){.feel = FEEL_WILD, .talk = 1, .keep = {[GEN_KEY] = 1}};
    snprintf(q, sizeof q, "%s/beat.sav", out);
    int saved = song_save(q);
    kept = song;
    song_default();
    saved &= song_load(q) && !memcmp(&song.beat, &kept.beat, sizeof kept.beat);
    saved &= write_old(q, q, offsetof(Song, beat), 7) && song_load(q);
    static const BeatSet none;
    saved &= !memcmp(&song.beat, &none, sizeof none);
    song_default();
    undo_forget();
    ui_set_page(PAGE_PATTERN);
    ui_set_song_row(0);
    printf("new beat: %d / %d / %d of %d fit together TIGHT / LOOSE / WILD, %d out of range %d; TIGHT's kicks %d, ghosts %d, "
           "running breaks %d, basses %d, drums %d ways %d; talking %d times OFF, %d "
           "SOMETIMES %d; KEEP keeps %d, the rest changes %d; its pop-up %d; saved %d (want 1: %d)\n",
           fit[0], fit[1], fit[2], N, bad, feels, many[0], many[1], many[2], many[3], many[4], varied, talk[0], talk[1], talks, keeps, moves, pop, saved,
           feels && varied && talks && keeps && moves && pop && saved);
}

static void test_movers(const char *out)
{
    static int16_t a1[2 * 65536], a2[2 * 65536];
    static uint32_t fb[SCREEN_W * SCREEN_H];
    char q[600];
#define TAP(b) (ui_button(b, 1), ui_button(b, 0))
#define WITH(h, b) (ui_button(h, 1), TAP(b), ui_button(h, 0))
#define PLAY(buf, blk)                                              \
do {                                                            \
    engine_init(RATE), engine_set_playing(0);                   \
    engine_set_playing(1);                                      \
    for (int i_ = 0; i_ < 65536; i_ += (blk))                   \
        engine_render((buf) + 2 * i_, (blk));                   \
    engine_set_playing(0);                                      \
} while (0)
    song_default();
    undo_forget();
    Pattern *p = &song.pat;
    for (int v = 0; v < NV; v++)
        p->cell[v][ROW_ROLL].on = p->cell[v][ROW_ALT].on = 0;
    for (int v = 0; v < NBRK; v++)
        if (p->param[v][B_MODE] == MODE_RAND || p->param[v][B_MODE] == MODE_SHUF)
            p->param[v][B_MODE] = MODE_WALK;
    /* depth 0 is off, to the bit, at least in what a hit is made of */
    PLAY(a1, 512);
    for (int v = 0; v < NV; v++)
        p->mv[v][0] = (Mover){SH_SINE, 4, (uint8_t)(TG_PARAM + (v == V_BASS ? (int)S_GLIDE : (int)B_LEN)), 0, 0, {0}};
    PLAY(a2, 512);
    long diff = 0, most = 0;
    for (int i = 0; i < 2 * 65536; i++) {
        long d = labs((long)a1[i] - a2[i]);
        diff += d, most = d > most ? d : most;
    }
    int none = most <= 40;
    for (int v = 0; v < NV; v++) { /* nothing idle: a roll and an ALT, an envelope, an LFO, STRETCH, a mouth */
        p->cell[v][ROW_ROLL] = (Cell){1, 16, 2, 4}, p->cell[v][ROW_ALT] = (Cell){1, 16, 2, 8};
        if (v < NBRK)
            p->cell[v][ROW_HIT] = (Cell){1, 16, 8, 0}, p->param[v][B_MODE] = MODE_WALK, p->param[v][B_FIT] = FIT_STRETCH, p->param[v][B_ENV] = 40,
            p->param[v][B_DEPTH] = 40, p->param[v][B_GATE] = 0, p->param[v][B_ALT] = ALT_OCTUP, p->param[v][B_LEN] = 60, p->param[v][B_PITCH] = 3;
    }
    p->cell[V_BASS][ROW_HIT] = (Cell){1, 16, 4, 0};
    p->param[V_BASS][S_ENV] = p->param[V_BASS][S_DEPTH] = p->param[V_BASS][S_FORMANT] = p->param[V_BASS][S_TALK] = 50;
    p->param[V_BASS][S_RIFF] = 3, p->param[V_BASS][S_WAVE] = WAVE_REESE, p->param[V_BASS][S_LEN] = 2, p->param[V_BASS][S_CUT] = 50;
    char deaf[200] = "";
    /* every target of every channel: heard, finite, the settings as they were, the same again and in other blocks */
    int heard = 0, targets = 0, same = 1, kept = 1, blocks = 1;
    for (int v = 0; v < NV; v++)
        for (int t = move_target_next(v, 0, 1), n = 0; t; t = move_target_next(v, t, 1), n++) {
            if ((n + v) % 3) /* (a third of them each: the time) */
                continue;
            memset(p->mv, 0, sizeof p->mv);
            p->mv[v][0] = (Mover){SH_PATTERN, 5, (uint8_t)t, 3, 100, {0}};
            Pattern was = *p;
            PLAY(a1, 512);
            PLAY(a2, 512);
            same &= !memcmp(a1, a2, sizeof a1) || (v < NBRK && t == TG_PARAM + B_ALT); /* (one of the ALTs is a random slice) */
            kept &= !memcmp(&was, p, sizeof was);
            targets++;
            memset(p->mv, 0, sizeof p->mv);
            PLAY(a2, 512);
            int h = memcmp(a1, a2, sizeof a1) != 0;
            heard += h;
            if (!h)
                snprintf(deaf + strlen(deaf), sizeof deaf - strlen(deaf), " %s %s", voice_names[v], move_target_name(v, t));
        }
    p->mv[0][0] = (Mover){SH_SINE, 7, TG_PARAM + B_TONE, 0, 80, {0}}, p->mv[V_BASS][0] = (Mover){SH_TRIANGLE, 7, TG_PARAM + S_CUT, 0, -60, {0}};
    PLAY(a1, 512);
    PLAY(a2, 128);
    double e1 = 0, ed = 0;
    for (int i = 0; i < 2 * 65536; i++)
        e1 += (double)a1[i] * a1[i], ed += (double)(a1[i] - a2[i]) * (a1[i] - a2[i]);
    blocks &= e1 > 0 && ed < 1e-3 * e1;
    /* PATTERN on SLICE at 1/16 for 2 beats' cycle: the same slices each time round */
    memset(p->mv, 0, sizeof p->mv);
    p->cell[0][ROW_HIT] = (Cell){1, 16, 16, 0};
    p->param[0][B_MODE] = MODE_FIX, p->param[0][B_FIT] = FIT_ON, p->param[0][B_SLICE] = 0;
    p->mv[0][0] = (Mover){SH_PATTERN, 4, TG_PARAM + B_SLICE, 5, 100, {0}}; /* 1/2 */
    int sl[32], loops = 1, kinds = 0, seen_sl[MAX_SLICES] = {0};
    engine_init(RATE), engine_set_playing(1);
    for (int k = 0; k < 32;) {
        int s0 = live.step;
        engine_render(a1, 64);
        if (live.step != s0)
            sl[k++] = live.slice[0];
    }
    engine_set_playing(0);
    for (int k = 1; k < 32; k++) {
        loops &= k < 9 || sl[k] == sl[k - 8];
        kinds += !seen_sl[sl[k]], seen_sl[sl[k]] = 1;
    }
    loops &= kinds >= 3 && song.pat.param[0][B_SLICE] == 0;
    /* the duck: BRK1 loud, the bass down under it, BRK1 muted all the same */
    song_default();
    memset(p->mv, 0, sizeof p->mv);
    for (int v = 0; v < NV; v++)
        p->cell[v][ROW_HIT].on = v == 0 || v == V_BASS, p->cell[v][ROW_ROLL].on = p->cell[v][ROW_ALT].on = 0;
    p->cell[0][ROW_HIT] = (Cell){1, 16, 4, 0}, p->cell[V_BASS][ROW_HIT] = (Cell){1, 16, 1, 0};
    p->param[V_BASS][S_WAVE] = WAVE_SUB, p->param[V_BASS][S_LEN] = 17, p->param[V_BASS][S_RIFF] = 0;
    p->mute[0] = 1;
    PLAY(a1, 512);
    p->mv[V_BASS][0] = (Mover){SH_FOLLOW, 3, TG_LEVEL, 0, -100, {0}};
    PLAY(a2, 512);
    double under = 0, was_e = 0;
    int st = (int)(RATE * 15.f / song.bpm);
    for (int i = 2 * (4 * st + 600); i < 2 * (4 * st + 2600); i++)
        under += (double)a2[i] * a2[i], was_e += (double)a1[i] * a1[i];
    int duck = under < 0.5 * was_e && was_e > 0;
    /* kept with its slot, copied with its channel, undone, saved; an older song loads with none and all else as it was */
    slot_save(2);
    memset(p->mv, 0, sizeof p->mv);
    slot_load(2);
    int goes = p->mv[V_BASS][0].depth == -100;
    snprintf(q, sizeof q, "%s/motion.jng", out);
    song_save(q);
    song_default();
    goes &= song_load(q) && p->mv[V_BASS][0].shape == SH_FOLLOW && song.slot[2].mv[V_BASS][0].target == TG_LEVEL;
    static Song full, old;
    full = song;
    memset(full.pat.mv, 0, sizeof full.pat.mv), memset(full.slot[2].mv, 0, sizeof full.slot[2].mv);
    for (int from = 6; from <= 7; from++) { /* as v0.12.0 saved it, and as the lanes' rates did, before MOTION */
        full.pat.rate[1] = full.slot[2].rate[V_BASS] = from == 7 ? 2 : 0;
        song = full;
        song.pat.mv[0][0].target = TG_LEVEL;
        goes &= song_save(q) && write_old(q, q, sizeof(Song), from);
        song_default();
        goes &= song_load(q);
        old = song;
        goes &= !memcmp(&full, &old, sizeof old);
    }
    /* the pop-up: CHOP's TONE picked, X on MOVES takes it; the shape, rate, depth; the other one; off; undo; the bass */
    song_default();
    undo_forget();
    engine_init(RATE), engine_set_playing(0);
    memset(p->mv, 0, sizeof p->mv);
    ui_set_page(PAGE_CHOP);
    ui_set_chop_channel(1);
    ui_set_chop_row(B_TONE);
    WITH(BTN_B, BTN_START);
    int pop = motpop_is_open() && ui_modal();
    const Mover *m = &p->mv[1][0];
    TAP(BTN_X);
    pop &= m->target == TG_PARAM + B_TONE && m->depth == 30;
    TAP(BTN_DOWN), TAP(BTN_X), TAP(BTN_X);
    pop &= m->shape == SH_RISE;
    TAP(BTN_DOWN), WITH(BTN_B, BTN_X);
    pop &= m->rate == 6;
    TAP(BTN_DOWN), WITH(BTN_B, BTN_X), TAP(BTN_A);
    pop &= m->depth == -40;
    TAP(BTN_RIGHT), TAP(BTN_UP), TAP(BTN_UP), TAP(BTN_UP), TAP(BTN_Y);
    pop &= p->mv[1][1].target != 0;
    WITH(BTN_R2, BTN_Y);
    pop &= !p->mv[1][1].target && motpop_is_open();
    WITH(BTN_R2, BTN_SELECT);
    pop &= p->mv[1][1].target != 0;
    p->mv[1][1] = (Mover){SH_FOLLOW, 5, TG_LEVEL, 0, -60, {0}};
    engine_set_playing(1);
    for (int i = 0; i < 40; i++)
        engine_render(a1, 512), ui_tick(100);
    ui_draw(fb);
    snprintf(q, sizeof q, "%s/motion.ppm", out), write_ppm(q, fb);
    engine_set_playing(0);
    for (int i = 0; i < 3; i++)
        TAP(BTN_R1);
    for (int i = 0; i < 30; i++)
        TAP(BTN_A);
    pop &= p->mv[V_BASS][1].target != 0;
    TAP(BTN_B);
    pop &= !motpop_is_open() && !p->mute[1];
    WITH(BTN_B, BTN_L1); /* BRK2 copied, onto BRK3 */
    ui_set_chop_channel(2);
    WITH(BTN_B, BTN_R1);
    goes &= !memcmp(p->mv[2], p->mv[1], sizeof p->mv[1]);
    printf("motion: depth 0 is off (at most %ld out) %d; %d of %d targets heard%s, the same again %d, the settings as they were "
           "%d, in blocks of 128 %d; PATTERN's slices round again %d; the bass ducks %.2f %d; slots, copies, songs old and new %d; "
           "its pop-up %d (want 1: %d)\n", most, none, heard, targets, deaf, same, kept, blocks, loops, sqrt(under / was_e), duck, goes, pop,
           none && heard == targets && same && kept && blocks && loops && duck && goes && pop);
    song_default();
    engine_init(RATE);
    undo_forget();
#undef TAP
#undef WITH
#undef PLAY
}

/* the lanes' rates: how many hits lane v plays over `len` 16ths, and whether they are evenly apart (nudged: the position
 * moved a hair back and forth meanwhile, as a sync's follower is) */
static int rate_hits(int v, int len, int *even, int nudged)
{
    static int16_t o[2 * 16];
    int n = 0, last = -1, lo = 1 << 30, hi = 0, at = 0, k = 0;
    engine_set_playing(0), engine_set_playing(1);
    int end = (int)(RATE * 15.0 / song.bpm * len) - 200;
    for (; at < end; at += 16, k++) {
        uint32_t was = live.trig_count[v];
        engine_render(o, 16);
        if (nudged && k % 97 == 50)
            engine_set_position(engine_position() + (k & 1 ? 0.004 : -0.004));
        if (live.trig_count[v] == was)
            continue;
        n += (int)(live.trig_count[v] - was);
        if (last >= 0)
            lo = at - last < lo ? at - last : lo, hi = at - last > hi ? at - last : hi;
        last = at;
    }
    engine_set_playing(0);
    if (even)
        *even = n < 2 || hi - lo <= 32;
    return n;
}
static void rate_lane(int v, int rate, int steps) /* lane v alone, a hit on each of its steps */
{
    song_default();
    song.bpm = 125.f;
    for (int i = 0; i < NV; i++)
        for (int r = 0; r < NROW; r++)
            song.pat.cell[i][r] = (Cell){i == v && r == ROW_HIT, 1, 1, 0};
    pattern_set_step(&song.pat, v, steps);
    song.pat.rate[v] = (int8_t)rate;
}
static void test_rate(const char *out)
{
    static const int want[NLRATE] = {8, 16, 24, 32, 48, 64, 96, 128, 256}; /* in four bars */
    static uint32_t fb[SCREEN_W * SCREEN_H];
    int counts = 1, even, n;
    for (int k = 0; k < 4 * NLRATE; k++) {
        int rate = k % NLRATE, v = k / NLRATE & 1 ? V_BASS : 1, steps = k / NLRATE >> 1;
        rate_lane(v, rate + RATE_SLOW, steps);
        n = rate_hits(v, 64, &even, 0);
        int moved = rate_hits(v, 64, NULL, 1);
        if (n != want[rate] || !even || abs(moved - n) > 1)
            counts = 0, printf("  %s %s %s: %d hits in four bars, not %d; even %d; nudged %d\n", voice_names[v],
                               steps ? "STEPS" : "EUCLID", lane_rate_names[rate], n, want[rate], even, moved);
    }
    /* SWING: the triplets stay straight, the 32nds bend and none is lost */
    rate_lane(1, -1, 0), song.swing = 25, song.breath = 60;
    int feel = rate_hits(1, 64, &even, 0) == 48 && even;
    rate_lane(1, 2, 0), song.swing = 25;
    feel &= rate_hits(1, 64, &even, 0) == 128 && !even;
    /* the fills and the remixes have the steps between the 16ths too: DROP none, HALF half as many */
    int ways = 1;
    rate_lane(1, 3, 0);
    song.fill_style = FST_DROP, song.fill_len = FILL_2BARS;
    static int16_t o[2 * 64];
    engine_set_playing(1), live.step = 0;
    while (live.step < 17)
        engine_render(o, 64);
    engine_fill();
    int from = live.fill_from, to = live.fill_to;
    while (live.step < from)
        engine_render(o, 64);
    engine_render(o, 64);
    uint32_t t0 = live.trig_count[1];
    while (live.step < to - 1)
        engine_render(o, 64);
    ways &= from > 0 && to > from + 8 && live.trig_count[1] == t0;
    engine_set_playing(0);
    for (int k = 0; k < NREMIX_STYLE; k++) {
        rate_lane(1, 2, 0);
        song.remix_style = (uint8_t)k, song.remix_len = RLEN_4;
        engine_set_playing(1), live.step = 0;
        engine_render(o, 64);
        engine_remix();
        int end = live.remix_to;
        while (live.step < 16)
            engine_render(o, 64);
        t0 = live.trig_count[1];
        while (live.step < 32)
            engine_render(o, 64);
        n = (int)(live.trig_count[1] - t0);
        if (end < 48 || (k == RST_HALF ? n != 16 : n < 28))
            ways = 0, printf("  remix %s to %d: %d hits in a bar at 1/32\n", remix_style_name(k), end, n);
        engine_set_playing(0);
    }
    /* pattern dependent: A at 1/8T, B at 1/16; the save has both; a bad file; one from before (CST6) at 1/16 */
    char path[600];
    rate_lane(1, -1, 0), song.pat.param[2][B_ENV] = -33, song.pat.lock[4][31].alt = 2, song.jr_mix = JR_MIX_BLEND;
    slot_save(0), song.pat.rate[1] = 0, slot_save(9), slot_load(0);
    int slots = song.pat.rate[1] == -1;
    slot_load(9), slots &= !song.pat.rate[1];
    slot_load(0), song.pat.rate[3] = 99;
    snprintf(path, sizeof path, "%s/rate.sav", out);
    slots &= song_save(path), song_default();
    slots &= song_load(path) && song.pat.rate[1] == -1 && song.pat.rate[3] == RATE_FAST && song.slot[0].rate[1] == -1 &&
             !song_slot(&song, 9)->rate[1];
    slots &= write_old(path, path, sizeof(Song), 6), song_default();
    slots &= song_load(path) && !song.pat.rate[1] && !song.slot[0].rate[1] && song.pat.param[2][B_ENV] == -33 &&
             song.pat.lock[4][31].alt == 2 && song_slot(&song, 9)->param[2][B_ENV] == -33 && song.jr_mix == JR_MIX_BLEND &&
             near(song.bpm, 125.f);
    /* the pop-up, in either sequencer; copied and pasted with the lane, undone, tapped in at the lane's own steps */
    song_default(), undo_forget();
    ui_set_page(PAGE_PATTERN), pattern_set_channel(1);
    ui_button(BTN_B, 1), press(BTN_START), press(BTN_START), ui_button(BTN_B, 0); /* (twice: past STEPS, to its rows) */
    press(BTN_DOWN), press(BTN_RIGHT);
    int pop = song.pat.rate[1] == 1;
    for (int i = 0; i < 12; i++)
        press(BTN_LEFT);
    pop &= song.pat.rate[1] == RATE_SLOW;
    press(BTN_A), pop &= !song.pat.rate[1];
    ui_button(BTN_R2, 1), press(BTN_SELECT), ui_button(BTN_R2, 0), pop &= song.pat.rate[1] == RATE_SLOW;
    press(BTN_A), press(BTN_LEFT), press(BTN_LEFT), press(BTN_UP), press(BTN_A), press(BTN_DOWN); /* 1/8, then STEPS */
    pop &= song.pat.step_seq[1] && song.pat.rate[1] == -2;
    song.pat.step_mask[1][ROW_HIT] = 0, cell_step_sync(&song.pat, 1, ROW_HIT);
    engine_set_playing(1), live.step = 0;
    while (live.step < 10)
        engine_render(o, 1);
    press(BTN_R1), pop &= song.pat.step_mask[1][ROW_HIT] == 1u << (5 % song.pat.cell[1][ROW_HIT].steps);
    press(BTN_UP);
    ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/rate_pop.ppm", out), write_ppm(path, fb);
    press(BTN_B);
    ui_button(BTN_B, 1), press(BTN_L1), ui_button(BTN_B, 0);
    pattern_set_channel(3);
    ui_button(BTN_B, 1), press(BTN_R1), ui_button(BTN_B, 0), pop &= song.pat.rate[3] == -2;
    pattern_set_channel(1);
    song.pat.rate[0] = 1, song.pat.rate[V_BASS] = 2;
    song.pat.mute[3] = 1;
    ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/rate_page.ppm", out), write_ppm(path, fb);
    engine_set_playing(0);
    printf("lane rates: nine of them, breaks and bass, Euclidean and steps %d; swing %d; fills and remixes %d; in the slots, the "
           "save and an older one %d; the pop-up %d (want 1: %d)\n", counts, feel, ways, slots, pop,
           counts && feel && ways && slots && pop);
    song_default(), undo_forget();
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--midi-chart")) { /* the CC table of docs/MIDI.md */
        song_default();
        ui_midi_chart(stdout);
        return 0;
    }
    const char *out = argc > 1 ? argv[1] : "build/test";
    const char *app = argc > 2 ? argv[2] : "dist/ColumbiaStreet";
    char path[512];

    engine_init(RATE);
    snprintf(path, sizeof path, "%s/breaks", app);
    breaks_scan_sets(path);
    int nb = breaks_load_chosen();
    snprintf(path, sizeof path, "%s/bass", app);
    int ns = bass_load_dir(path);
    if (!nbanks)
        breaks_fallback();
    printf("samples: %d banks, %d bass\n", nb, ns);
    for (int i = 0; i < nbanks; i++)
        printf("bank %-6s %5.1f BPM %2d steps %2d slices (kick %d, snare %d, hat %d)\n", banks[i].name, banks[i].bpm,
               banks[i].steps, banks[i].nslices, bank_count_tag(&banks[i], TAG_KICK),
               bank_count_tag(&banks[i], TAG_SNARE), bank_count_tag(&banks[i], TAG_HAT));

    if (argc > 3 && !strcmp(argv[3], "--motion")) { /* MOTION's checks alone */
        ui_init();
        test_movers(out);
        return 0;
    }

    if (argc > 3 && !strcmp(argv[3], "--newbeat")) { /* what SELECT makes, alone */
        ui_init();
        test_new_beat(out);
        return 0;
    }

    /* ---- the scripted session */
    song_default();
    ui_init();
    if (argc > 3 && !strcmp(argv[3], "--rate")) { /* that check alone */
        test_rate(out);
        return 0;
    }
    int start_page = ui_page(); /* (checked below: the app opens on PERFORM) */
    ui_set_page(PAGE_PATTERN);  /* the session is the Miyoo harness's, which starts on PATTERN */
    sync_core_init(wifi_clock(), 1);
    int frames = TOTAL_MS * RATE / 1000;
    int16_t *pcm = malloc(frames * 4);
    int ev = 0, block = RATE / 100; /* 10 ms */
    double dsp_s = 0.0;
    /* the session renders with the stems on (a multichannel interface's outputs): the mix must be the same
     * sample for sample (session.wav as the Miyoo harness makes it); the stems checked as it goes */
    static float sstems[RATE / 100 * STEM_W];
    double stem_e[NV] = {0}, stem_pair_err = 0.0;
    for (int ms = 0, pos = 0; ms < TOTAL_MS; ms += 10, pos += block) {
        while (ev < NSCRIPT && script[ev].ms <= ms) {
            const Ev *e = &script[ev++];
            if (e->shot) {
                ui_draw(fb);
                snprintf(path, sizeof path, "%s/%s.ppm", out, e->shot);
                write_ppm(path, fb);
            }
            else
                ui_button(e->btn, e->down);
        }
        ui_tick(10);
        clock_t t0 = clock();
        engine_render_mc(pcm + pos * 2, sstems, 0, block);
        dsp_s += (double)(clock() - t0) / CLOCKS_PER_SEC;
        for (int i = 0; i < block; i++)
            for (int v = 0; v < NV; v++) {
                const float *st = sstems + (size_t)i * STEM_W + 3 * v;
                stem_e[v] += (double)st[0] * st[0];
                /* a pair's sides hold the mono's power (the pan law) */
                stem_pair_err = fmax(stem_pair_err, fabs((double)st[1] * st[1] + (double)st[2] * st[2] - 2.0 * st[0] * st[0]));
            }
    }
    {
        int all = 1;
        for (int v = 0; v < NV; v++)
            all &= stem_e[v] > 0.0;
        printf("stems: every source heard on its own %d, a pair as loud as the mono %d (want 1: %d)\n", all,
               stem_pair_err < 1e-5, all && stem_pair_err < 1e-5);
    }
    snprintf(path, sizeof path, "%s/session.wav", out);
    write_wav(path, pcm, frames);
    int full = 0;
    double rms = 0;
    for (int i = 0; i < frames * 2; i++) {
        full += pcm[i] >= 32767 || pcm[i] <= -32768;
        rms += (double)pcm[i] * pcm[i];
    }
    rms = sqrt(rms / (frames * 2)) / 32768.0;
    printf("session: %.0f s, rms %.3f, %d full-scale samples (want 0)\n", TOTAL_MS / 1000.0, rms, full);
    printf("dsp: %.1f%% of real time on this host\n", 100.0 * dsp_s / (TOTAL_MS / 1000.0));
    free(pcm);

    /* ---- GRID with a full HIT cell at the break's own tempo plays it straight */
    int amen = -1;
    for (int i = 0; i < nbanks; i++)
        if (!strcmp(banks[i].name, "AMEN"))
            amen = i;
    int gb = amen >= 0 ? amen : 0;
    const Bank *b = &banks[gb];
    engine_set_playing(0);
    song_default();
    solo_channel(0);
    int *P = song.pat.param[0];
    P[B_BANK] = gb;
    P[B_MODE] = MODE_GRID;
    P[B_FIT] = 1;
    P[B_LEN] = 100;
    P[B_COMP] = 0;
    song.pat.cell[0][ROW_HIT] = (Cell){.on = 1, .steps = 16, .hits = 16, .rot = 0};
    song.bpm = b->bpm;
    {
        /* every slice plays once, and the first matches the loop exactly */
        float *y = malloc(b->len * sizeof(float));
        int seen[MAX_SLICES] = {0}, played = 0, last = -1;
        static int16_t buf[512];
        engine_set_playing(1);
        for (int i = 0; i < b->len; i += 256) {
            int k = b->len - i < 256 ? b->len - i : 256;
            engine_render(buf, k);
            for (int j = 0; j < k; j++)
                y[i + j] = buf[2 * j] / 32768.f;
            if (live.slice[0] != last) {
                last = live.slice[0];
                played += !seen[last];
                seen[last] = 1;
            }
        }
        engine_set_playing(0);
        double c = corr(y + 64, b->data + 64, b->start[1] - 128);
        /* slices sharing a step play as one */
        int want = 0;
        for (int i = 0; i < b->nslices; i++)
            want += i == 0 || floorf(b->at[i] + 0.5f) != floorf(b->at[i - 1] + 0.5f);
        printf("grid straight: %s at %.0f BPM, %d of %d steps with onsets played, first slice correlation %.3f "
               "(want all and over 0.99: %d)\n",
               b->name, b->bpm, played, want, c, played == want && c > 0.99);
        free(y);
    }

    /* ---- FIT: at double the tempo the same slice plays twice as fast */
    {
        song.bpm = b->bpm * 2.f;
        P[B_MODE] = MODE_FIX;
        P[B_SLICE] = 0;
        song.pat.cell[0][ROW_HIT] = (Cell){.on = 1, .steps = 16, .hits = 1, .rot = 0};
        int n = b->start[1] - b->start[0];
        float *y = malloc(n * sizeof(float));
        engine_set_playing(1);
        render_mono(y, n);
        engine_set_playing(0);
        int last = 0;
        for (int i = 0; i < n; i++)
            if (fabsf(y[i]) > 1e-4f)
                last = i;
        printf("fit: slice of %d samples played in %d at x2 tempo (want about half: %d)\n", n, last,
               last > n * 0.4 && last < n * 0.6);
        free(y);
    }

    /* ---- bit depth: a 4-bit slice has at most 16 levels, 1 bit three */
    song.bpm = 170.f;
    for (int bits = 1; bits <= 24; bits += bits < 4 ? 3 : bits < 16 ? 4 : 8) {
        P[B_BITS] = bits;
        P[B_SLICE] = 0;
        engine_set_playing(0);
        float *y = malloc(RATE / 4 * sizeof(float));
        engine_audition(0);
        render_mono(y, RATE / 4);
        int levels = 0;
        float seen[4096];
        for (int i = 0; i < RATE / 4 && levels < 4096; i++) {
            int dup = 0;
            for (int k = 0; k < levels && !dup; k++)
                dup = seen[k] == y[i];
            if (!dup)
                seen[levels++] = y[i];
        }
        printf("bits %2d: %d output levels\n", bits, levels);
        free(y);
    }
    P[B_BITS] = 24;

    /* ---- compressor: COMP 100 pulls the peak down and reports reduction */
    {
        float peak[2], gr = 0.f;
        for (int k = 0; k < 2; k++) {
            P[B_COMP] = k ? 100 : 0;
            float *y = malloc(RATE / 2 * sizeof(float));
            engine_audition(0);
            for (int i = 0; i < RATE / 2; i += 1024) {
                render_mono(y + i, RATE / 2 - i < 1024 ? RATE / 2 - i : 1024);
                if (k && live.gr[0] > gr)
                    gr = live.gr[0];
            }
            float rmsv = 0.f;
            for (int i = 0; i < RATE / 2; i++)
                rmsv += y[i] * y[i];
            peak[k] = sqrtf(rmsv / (RATE / 2));
            free(y);
        }
        printf("comp: rms %.3f -> %.3f with COMP 100, up to %.1f dB gain reduction (want over 6: %d)\n", peak[0],
               peak[1], gr, gr > 6.f);
        P[B_COMP] = 0;
    }

    test_new_beat(out);

    /* ---- generator: in range, and different seeds differ */
    {
        Pattern a, c;
        int same = 0, bad = 0;
        for (unsigned s = 1; s < 200; s++) {
            pattern_generate(&a, s, NULL);
            pattern_generate(&c, s + 1000, NULL);
            same += !memcmp(&a, &c, sizeof a);
            song.pat = a;
            Pattern before = song.pat;
            song_clamp();
            bad += memcmp(&before, &song.pat, sizeof before) != 0;
        }
        printf("generator: 199 seeds, %d identical pairs, %d out of range (want 0 0)\n", same, bad);
    }

    /* ---- save and load keep the pattern, banks by name */
    {
        song_default();
        song.pat.param[2][B_BITS] = 7;
        song.bpm = 163.5f;
        slot_save(3);
        snprintf(path, sizeof path, "%s/test.sav", out);
        int ok = song_save(path);
        Song before = song;
        song_default();
        ok &= song_load(path);
        printf("save/load: %d, same %d, bpm %.1f, bits %d, slot D used %d\n", ok,
               !memcmp(&before.pat, &song.pat, sizeof song.pat), song.bpm, song.pat.param[2][B_BITS],
               song.slot_used[3]);
    }

    /* ---- a v0.1 save (without the output settings) still loads, in stereo */
    {
        song_default();
        song.bpm = 151.f;
        song.out_mode = OUT_MONO_CLOCK;
        song_save(path);
        char p1[600];
        snprintf(p1, sizeof p1, "%s/v01.sav", out);
        write_v1(path, p1, offsetof(Song, out_mode)); /* without the new fields */
        song_default();
        int ok = song_load(p1);
        printf("save compat v0.1: %d, bpm %.0f, output %d, ppqn %d, pulse %d\n", ok, song.bpm, song.out_mode,
               clk_ppqn_value(song.clk_ppqn), song.clk_width);
    }

    /* ---- mono + clock: the pulses' count, spacing and width on the clock
     * side, nothing but pulses there, and the sound on the other side */
    {
        int16_t *pc = malloc(sizeof(int16_t) * 2 * 48000 * 4);
        static const int idx[4] = {1, 5, 6, 1}; /* 2, 24, 32 PPQN; the last on the left */
        for (int k = 0; k < 4; k++) {
            song_default();
            song.bpm = 120.f;
            song.pan[0] = -100, song.pan[1] = 100;
            song.out_mode = OUT_MONO_CLOCK;
            song.clk_ppqn = idx[k];
            song.clk_side = k == 3;
            engine_set_playing(0);
            engine_render(pc, 4800);
            engine_set_playing(1);
            engine_render(pc, 48000 * 4);
            int cs = k == 3 ? 0 : 1, edges = 0, prev = 0, width = 0, last = -1, other = 0;
            double gaps = 0;
            float apk = 0.f;
            for (int i = 0; i < 48000 * 4; i++) {
                int c = pc[2 * i + cs], hi = c > 16000;
                other += c != 0 && c != 31128;
                if (hi && !prev) {
                    if (last >= 0)
                        gaps += i - last;
                    last = i, edges++;
                }
                if (hi && edges == 1)
                    width++;
                prev = hi;
                if (abs(pc[2 * i + 1 - cs]) > apk)
                    apk = (float)abs(pc[2 * i + 1 - cs]);
            }
            printf("clock out: %d PPQN at 120 BPM on the %s -> %d pulses in 4 s, mean gap %.2f ms, width %.2f ms, "
                   "other values %d, sound peak %.2f\n",
                   clk_ppqn_value(idx[k]), cs ? "right" : "left", edges, gaps / (edges - 1) * 1000.0 / 48000,
                   width * 1000.0 / 48000, other, apk / 32768.f);
        }
        engine_set_playing(0);
        engine_render(pc, 24000);
        int any = 0;
        for (int i = 0; i < 24000; i++)
            any += pc[2 * i] > 16000; /* the last pass had the clock on the left */
        printf("clock out stopped: pulses %d (want 0)\n", any);
        free(pc);
        song_default();
    }

    /* ---- every bass voice sounds */
    {
        song_default();
        solo_channel(V_BASS);
        int quiet = 0;
        for (int w = 0; w < NWAVE_SYNTH + nbass; w++) {
            song.pat.param[V_BASS][S_WAVE] = w;
            song.pat.param[V_BASS][S_LEN] = 8;
            float *y = malloc(RATE / 4 * sizeof(float));
            engine_audition(V_BASS);
            render_mono(y, RATE / 4);
            float pk = 0.f;
            for (int i = 0; i < RATE / 4; i++)
                pk = fmaxf(pk, fabsf(y[i]));
            quiet += pk < 0.05f;
            free(y);
            for (int k = 0; k < 4; k++) { /* let it ring out */
                static int16_t tmp[4096];
                engine_render(tmp, 2048);
            }
        }
        printf("bass voices: %d, %d silent (want 0)\n", NWAVE_SYNTH + nbass, quiet);
    }

    /* ---- SELECT keeps the mutes and the mixer; so does its undo */
    {
        song_default();
        song.pat.mute[1] = song.pat.mute[V_BASS] = 1;
        song.solo[2] = 1;
        song.vol[0] = 33;
        song.pan[3] = -45;
        song.send[1] = 61;
        song.master = 71;
        song.glue = 12;
        song.master_drive = 27;
        song.verb_time = 64;
        song.verb_tone = 22;
        song.sweep_rate = 1;
        song.out_mode = 1;
        song.clk_ppqn = 5;
        Song mix = song;
        Pattern before = song.pat;
        ui_button(BTN_SELECT, 1);
        ui_button(BTN_SELECT, 0);
        int new_beat = memcmp(song.pat.cell, before.cell, sizeof before.cell) != 0;
        int mutes = !memcmp(song.pat.mute, mix.pat.mute, sizeof mix.pat.mute);
        int mixer = !memcmp(song.vol, mix.vol, sizeof mix.vol) && !memcmp(song.pan, mix.pan, sizeof mix.pan) &&
                    !memcmp(song.send, mix.send, sizeof mix.send) && !memcmp(song.solo, mix.solo, sizeof mix.solo) &&
                    song.master == mix.master && song.glue == mix.glue && song.master_drive == mix.master_drive &&
                    song.verb_time == mix.verb_time && song.verb_tone == mix.verb_tone &&
                    song.sweep_rate == mix.sweep_rate && song.bpm == mix.bpm && song.out_mode == mix.out_mode &&
                    song.clk_side == mix.clk_side && song.clk_ppqn == mix.clk_ppqn && song.clk_width == mix.clk_width;
        /* unmute one on the new beat, then undo: the undo keeps that too */
        song.pat.mute[1] = 0;
        ui_button(BTN_R2, 1);
        ui_button(BTN_SELECT, 1);
        ui_button(BTN_SELECT, 0);
        ui_button(BTN_R2, 0);
        int undone = !memcmp(song.pat.cell, before.cell, sizeof before.cell);
        int undo_mutes = song.pat.mute[1] == 0 && song.pat.mute[V_BASS] == 1;
        printf("select: new beat %d, mutes kept %d, mixer kept %d; undo back %d, mutes kept %d\n", new_beat, mutes,
               mixer, undone, undo_mutes);
    }

    /* ---- mute scenes: save the mutes and solos on MIX (R2 + L1), change
     * them, F1 switches the scene on and back off; R2 + F2 saves M2 anywhere;
     * an empty scene changes nothing; the scenes survive a save and load */
    {
        song_default();
        /* the defaults: M1 the bass alone, M2 the breaks alone */
        int def1 = song.scene_used[0], def2 = song.scene_used[1];
        for (int v = 0; v < NV; v++) {
            def1 &= song.scene_mute[0][v] == (v != V_BASS) && !song.scene_solo[0][v];
            def2 &= song.scene_mute[1][v] == (v == V_BASS) && !song.scene_solo[1][v];
        }
        printf("default scenes: F1 the bass alone %d, F2 the breaks alone %d\n", def1, def2);
        song.scene_used[0] = song.scene_used[1] = 0; /* empty, for what follows */
        memset(song.pat.mute, 0, NV);
        memset(song.solo, 0, NV);
        song.pat.mute[1] = song.pat.mute[V_BASS] = 1;
        song.solo[3] = 1;
        uint8_t m1[NV], s1[NV];
        memcpy(m1, song.pat.mute, NV);
        memcpy(s1, song.solo, NV);
        ui_set_page(PAGE_MIX);
        ui_button(BTN_R2, 1), ui_button(BTN_L1, 1), ui_button(BTN_L1, 0), ui_button(BTN_R2, 0);
        int saved = song.scene_used[0] && !memcmp(song.scene_mute[0], m1, NV) && !memcmp(song.scene_solo[0], s1, NV) &&
                    ui_page() == PAGE_MIX; /* R2 + L1 saved, and didn't change the page */
        /* everything playing, then F1: M1's mutes and solos; F1 again: back */
        memset(song.pat.mute, 0, NV);
        memset(song.solo, 0, NV);
        ui_set_page(PAGE_PATTERN);
        int empty_f2 = 0;
        ui_button(BTN_F2, 1), ui_button(BTN_F2, 0); /* M2 empty: nothing changes */
        for (int v = 0; v < NV; v++)
            empty_f2 |= song.pat.mute[v] | song.solo[v];
        empty_f2 = !empty_f2 && ui_scene_on() < 0;
        ui_button(BTN_F1, 1), ui_button(BTN_F1, 0);
        int on = ui_scene_on() == 0 && !memcmp(song.pat.mute, m1, NV) && !memcmp(song.solo, s1, NV);
        ui_button(BTN_F1, 1), ui_button(BTN_F1, 0);
        int off = ui_scene_on() < 0;
        for (int v = 0; v < NV; v++)
            off &= !song.pat.mute[v] && !song.solo[v];
        /* R2 + F2 saves M2 (the bass alone muted); R2 + L1 off MIX switches M1 */
        song.pat.mute[V_BASS] = 1;
        ui_button(BTN_R2, 1), ui_button(BTN_F2, 1), ui_button(BTN_F2, 0), ui_button(BTN_R2, 0);
        song.pat.mute[V_BASS] = 0;
        ui_button(BTN_R2, 1), ui_button(BTN_L1, 1), ui_button(BTN_L1, 0), ui_button(BTN_R2, 0);
        int combo = ui_scene_on() == 0 && ui_page() == PAGE_PATTERN && !memcmp(song.pat.mute, m1, NV);
        /* M2 while M1 is on swaps to it; off from there goes back to before M1 */
        ui_button(BTN_F2, 1), ui_button(BTN_F2, 0);
        int swap = ui_scene_on() == 1 && song.pat.mute[V_BASS] && !song.pat.mute[1] && !song.solo[3];
        ui_button(BTN_F2, 1), ui_button(BTN_F2, 0);
        int back = ui_scene_on() < 0 && !song.pat.mute[V_BASS] && !song.pat.mute[1];
        /* kept in the song file */
        char sp[600];
        snprintf(sp, sizeof sp, "%s/scenes.sav", out);
        song_save(sp);
        Song keep = song;
        song_default();
        int kept = song_load(sp) && song.scene_used[0] && song.scene_used[1] &&
                   !memcmp(song.scene_mute, keep.scene_mute, sizeof keep.scene_mute) &&
                   !memcmp(song.scene_solo, keep.scene_solo, sizeof keep.scene_solo);
        /* a screenshot: MIX with M1 on (lit in the header) and M2 saved (dim) */
        ui_set_page(PAGE_MIX);
        ui_button(BTN_F1, 1), ui_button(BTN_F1, 0);
        ui_draw(fb);
        snprintf(path, sizeof path, "%s/scenes.ppm", out);
        write_ppm(path, fb);
        ui_button(BTN_F1, 1), ui_button(BTN_F1, 0);
        printf("scenes: saved %d, empty does nothing %d, on %d, off %d, R2+L1 %d, swap %d, back %d, kept %d\n", saved,
               empty_f2, on, off, combo, swap, back, kept);
    }

    /* ---- a save from before the scenes (v0.3) still loads, with the default scenes */
    {
        song_default();
        song.bpm = 147.f;
        song.scene_used[0] = 1;
        char p3[600];
        snprintf(p3, sizeof p3, "%s/v03.sav", out);
        song_save(p3);
        write_v1(p3, p3, offsetof(Song, scene_mute)); /* without the new fields */
        song_default();
        int ok = song_load(p3);
        printf("save compat v0.3: %d, bpm %.0f, scenes %d\n", ok, song.bpm, song.scene_used[0] + song.scene_used[1]);
    }

    /* ---- a v0.11 song ("CST1", before ATTACK, RELEASE and GATE) loads with
     * every param where it was, the new ones off; and saves as "CST2" */
    {
        song_default();
        song.bpm = 163.f;
        song.pat.param[3][B_COMP] = 77;
        song.pat.param[1][B_LEN] = 35;
        song.pat.param[V_BASS][S_ALT] = BALT_FIFTH;
        song.pat.cell[2][ROW_ALT] = (Cell){.on = 1, .steps = 7, .hits = 3, .rot = 2};
        song.pat.mute[4] = 1;
        slot_save(9);
        song_slot(&song, 9)->param[0][B_PITCH] = -7;
        song.slot[4].param[2][B_RATE] = 13;
        song.swing = 11;
        song.half_time = 1;
        Song want = song;
        char p11[600];
        snprintf(p11, sizeof p11, "%s/v011.sav", out);
        song_save(p11);
        write_v1(p11, p11, sizeof(Song));
        song_default();
        song.pat.param[0][B_ATK] = 40; /* gone once the old song is in */
        int ok = song_load(p11);
        int same = 1, off = 1;
        for (int i = -1; i < NSLOT; i++) {
            const Pattern *a = i < 0 ? &want.pat : song_slot(&want, i), *c = i < 0 ? &song.pat : song_slot(&song, i);
            same &= !memcmp(a->cell, c->cell, sizeof a->cell) && !memcmp(a->mute, c->mute, sizeof a->mute);
            for (int v = 0; v < NV; v++) {
                int had = v == V_BASS ? NBASS_P_V18 : NP_V11;
                same &= !memcmp(a->param[v], c->param[v], sizeof(int) * had);
                for (int q = had; q < NP; q++)
                    off &= c->param[v][q] == param_def(v, q)->def;
            }
        }
        int rest = near(song.bpm, 163.f) && song.swing == 11 && song.half_time == 1 &&
                   *song_slot_used(&song, 9) && song.switch_div == want.switch_div;
        song.pat.param[0][B_REL] = 30;
        song_save(p11);
        FILE *f = fopen(p11, "rb");
        uint32_t hdr[2] = {0, 0};
        int cst2 = f && fread(hdr, sizeof hdr, 1, f) == 1 && hdr[0] == 0x38545343u && hdr[1] == sizeof(Song);
        if (f)
            fclose(f);
        song_default();
        int back = song_load(p11) && song.pat.param[0][B_REL] == 30;
        printf("save compat v0.11: loads %d, params and cells kept %d, ATTACK RELEASE GATE off %d, the rest %d; "
               "saved as CST8 %d, read back %d (want 1: %d)\n",
               ok, same, off, rest, cst2, back, ok && same && off && rest && cst2 && back);
    }

    /* ---- ATTACK and RELEASE shape a slice over the length it plays, and
     * GATE cuts it at a 16th; all off plays it as before */
    {
        engine_set_playing(0);
        song_default();
        solo_channel(0);
        int *Q = song.pat.param[0];
        Q[B_BANK] = 0;
        Q[B_FIT] = 0;
        Q[B_LEN] = 100;
        Q[B_COMP] = 0;
        Q[B_PITCH] = 0;
        const Bank *bk = &banks[0];
        int sl = 0;
        for (int i = 0; i < bk->nslices; i++) /* the longest slice, for a clear shape */
            if (bk->start[i + 1] - bk->start[i] > bk->start[sl + 1] - bk->start[sl])
                sl = i;
        Q[B_SLICE] = sl;
        int L = (int)(bk->start[sl + 1] - bk->start[sl]);
        float *y = malloc(sizeof(float) * (L + 4800));
        double w[5][8];
        static const int cfg[5][4] = {{0, 0, 0, 100}, {100, 0, 0, 100}, {0, 100, 0, 100}, {0, 0, GATE_16, 100},
                                      {0, 100, 0, 50}}; /* ATTACK, RELEASE, GATE, LENGTH */
        double after_gate = 0, before_gate = 0, after_len = 0;
        float sps16 = 48000.f * 15.f / song.bpm;
        for (int c = 0; c < 5; c++) {
            Q[B_ATK] = cfg[c][0], Q[B_REL] = cfg[c][1], Q[B_GATE] = cfg[c][2], Q[B_LEN] = cfg[c][3];
            render_mono(y, 4800); /* the last hit gone */
            engine_audition(0);
            render_mono(y, L + 4800);
            int len = c == 4 ? L / 2 : L;
            for (int k = 0; k < 8; k++) {
                double e = 0;
                for (int i = k * len / 8; i < (k + 1) * len / 8; i++)
                    e += (double)y[i] * y[i];
                w[c][k] = sqrt(e / (len / 8));
            }
            if (c == 3) {
                for (int i = 0; i < L; i++) {
                    if (i > (int)sps16 + 8)
                        after_gate += fabsf(y[i]);
                    else
                        before_gate += fabsf(y[i]);
                }
            }
            if (c == 4)
                for (int i = L / 2 + 8; i < L; i++)
                    after_len += fabsf(y[i]);
        }
        free(y);
        /* each eighth of the slice against the same eighth played plain */
        double a0 = w[1][0] / w[0][0], a7 = w[1][7] / w[0][7], r0 = w[2][0] / w[0][0], r7 = w[2][7] / w[0][7];
        int atk = a0 < 0.25 && a7 > 0.8, rel = r0 > 0.8 && r7 < 0.05;
        int gate = before_gate > 0 && after_gate == 0.0;
        int follows = after_len == 0.0 && w[4][7] < 0.05 * w[4][0] + 1e-9; /* LENGTH 50%: the release ends with it */
        printf("slice envelope: attack first/last eighth %.2f/%.2f, release %.2f/%.2f, GATE 1/16 silent after %d, "
               "release follows LENGTH %d (want 1: %d)\n",
               a0, a7, r0, r7, gate, follows, atk && rel && gate && follows);
        /* the CHOP page with the shape drawn over the slices in play */
        for (int v = 0; v < NBRK; v++) {
            int *R = song.pat.param[v];
            R[B_BANK] = 0, R[B_SLICE] = 2, R[B_MODE] = MODE_WALK, R[B_RANGE] = 4;
            R[B_LEN] = 70, R[B_ATK] = 15, R[B_REL] = 60, R[B_GATE] = GATE_OFF;
        }
        static uint32_t efb[SCREEN_W * SCREEN_H];
        ui_set_page(PAGE_CHOP);
        ui_set_chop_row(B_REL);
        ui_draw(efb);
        char ep[600];
        snprintf(ep, sizeof ep, "%s/chop_envelope.ppm", out);
        write_ppm(ep, efb);
        song_default();
    }

    test_stretch(out);
    test_motion(out);
    test_talk(out);

    /* ---- the LEDs, into a stand-in for the led_anim driver: F1 lit with M1
     * on, the top bar orange on the bar's first beat, lr in the loudest
     * channel's colour; the settings found at start back at the end */
    {
        char ld[600], f1[16], f2[16], m[16], lr[16], want_m[16];
        snprintf(ld, sizeof ld, "%s/led_anim", out);
        led_dir_fill(ld, 0);
        setenv("CS_LED_DIR", ld, 1);
        int started = leds_start();
        song_default();
        live.playing = 1;
        live.step = 0;
        for (int v = 0; v <= NV; v++)
            live.meter[v] = 0.f;
        live.meter[2] = 0.6f, live.meter[NV] = 0.5f;
        leds_update(0);
        usleep(80000); /* the LED thread writes it */
        int r = led_word(ld, "effect_rgb_hex_f1", f1) + led_word(ld, "effect_rgb_hex_f2", f2) +
                led_word(ld, "effect_rgb_hex_m", m) + led_word(ld, "effect_rgb_hex_lr", lr);
        int lit = r == 4 && !strcmp(f1, "FF2030") && !strcmp(f2, "000000") && !strcmp(m, "FF6414");
        int level = !strcmp(lr, "388957"); /* 0x5adc8c at 5/8 */
        /* a fill playing: the beat in its style's colour (TAPE's), a remix in its (DUB's) */
        song.fill_style = FST_TAPE;
        live.fill_from = 0, live.fill_to = 16, live.step = 4; /* a new beat: full */
        live.fill_style = FST_TAPE;
        leds_update(0);
        usleep(80000);
        snprintf(want_m, sizeof want_m, "%06X", (unsigned)fill_style_rgb(FST_TAPE));
        int fill_col = led_word(ld, "effect_rgb_hex_m", m) && !strcmp(m, want_m);
        live.fill_to = 0;
        live.remix_from = 0, live.remix_to = 16, live.remix_style = RST_DUB, live.step = 8;
        leds_update(0);
        usleep(80000);
        snprintf(want_m, sizeof want_m, "%06X", (unsigned)remix_style_rgb(RST_DUB));
        int remix_col = led_word(ld, "effect_rgb_hex_m", m) && !strcmp(m, want_m);
        live.remix_to = 0, live.step = 0;
        /* the cues: ENERGY up warms the beats between the bar's first; a slot queued for the bar line counts the
         * last bar down in green (half lit with two beats to go, full on the last), and a pattern landing flashes
         * the bar and the triggers white */
        char cm[3][16], landm[16], clr[16];
        float e_was = live.energy;
        live.energy = 1.f, live.step = 4;
        leds_update(0);
        usleep(80000);
        r = led_word(ld, "effect_rgb_hex_m", cm[0]);
        live.energy = 0.f;
        live.queued_slot = 2, song.switch_div = SW_BAR, song.chain_on = 0, live.journey = 0;
        live.step = 20; /* (a beat of its own: 12 16ths to the bar line) */
        leds_update(0);
        usleep(80000);
        r += led_word(ld, "effect_rgb_hex_m", cm[1]);
        live.step = 28;
        leds_update(0);
        usleep(80000);
        r += led_word(ld, "effect_rgb_hex_m", cm[2]);
        int counted = engine_change_in() == 4;
        live.queued_slot = -1, live.pat_gen++, live.step = 32;
        leds_update(0);
        usleep(80000);
        r += led_word(ld, "effect_rgb_hex_m", landm) + led_word(ld, "effect_rgb_hex_lr", clr);
        int none = engine_change_in() == -1;
        /* the chain just turned on (no entry yet): its first entry is due at the bar line; one bar into a 2-bar
         * entry, not yet */
        song.chain_on = 1, song.chain_n = 2, song.chain_slot[0] = 0, song.chain_slot[1] = 1;
        *song_slot_used(&song, 0) = *song_slot_used(&song, 1) = 1;
        live.chain_pos = -1, live.step = 40;
        int chain_cue = engine_change_in() == 8;
        live.chain_pos = 0, live.chain_left = 2;
        chain_cue &= engine_change_in() == -1;
        live.chain_left = 1;
        chain_cue &= engine_change_in() == 8;
        song.chain_on = 0, song.chain_n = 0, live.chain_pos = -1;
        *song_slot_used(&song, 0) = *song_slot_used(&song, 1) = 0;
        none &= chain_cue;
        live.energy = e_was, live.step = 0;
        int hot = !strcmp(cm[0], "FF3C14"), half = !strcmp(cm[1], "187F30"), full = !strcmp(cm[2], "30FF60");
        int land = !strcmp(landm, "FFFFFF") && !strcmp(clr, "FFFFFF");
        printf("leds cues: ENERGY warms the beats %d (%s); the bar before a change counts down green, two beats to go "
               "%d (%s), the last %d (%s), %d 16ths %d; landing white %d (%s %s), none due after, the chain's next %d (want 1: %d)\n",
               hot, cm[0], half, cm[1], full, cm[2], 4, counted, land, landm, clr, none,
               r == 5 && hot && half && full && counted && land && none);
        leds_stop();
        live.playing = 0;
        char sc[16];
        int restored = led_word(ld, "effect_rgb_hex_f1", f1) && !strcmp(f1, "123456") &&
                       led_word(ld, "max_scale_f1f2", sc) && !strcmp(sc, "10");
        unsetenv("CS_LED_DIR");
        printf("leds: driven %d, F1 lit, F2 dark, bar orange %d, level in the loudest channel's colour %d (%s), restored %d; "
               "a fill in its style's colour %d, a remix in its %d\n",
               started, lit, level, lr, restored, fill_col, remix_col);
    }

    /* ---- the Brick Pro, LED by LED (frame_hex): F1 lit with M1 on, the top bar's left half lit by a full-scale
     * left channel (the right silent), the shoulders the beat, the left ring's upper corners with the left stick
     * up, the right ring's right corners in REPEAT 1/16's colour with the right stick right; given back at the end */
    {
        char ld[600], en[16], f1[16];
        unsigned v[23];
        snprintf(ld, sizeof ld, "%s/led_frame", out);
        led_dir_fill(ld, 1);
        setenv("CS_LED_DIR", ld, 1);
        setenv("CS_LED_FRAME", "1", 1);
        int started = leds_start();
        song_default();
        live.playing = 1;
        live.step = 0;
        static short pk[256 * 2];
        for (int i = 0; i < 256; i++)
            pk[i * 2] = 32000, pk[i * 2 + 1] = 0;
        leds_audio(pk, 256);
        leds_sticks(0.f, 1.f, 1.f, 0.f);
        leds_update(0);
        /* the LED thread writes it: read until the frame is all there (a slow runner takes longer), at most 2 s */
        int ok = 0;
        for (int tries = 0; tries < 100 && !ok; tries++) {
            usleep(20000);
            ok = started && led_frame(ld, v) == 23 && led_word(ld, "effect_enable", en) && en[0] == '0' &&
                 v[9] == 0xff2030 && !v[8]; /* F1 lit, F2 dark */
            for (int k = 0; k < 4; k++)
                ok &= v[k] != 0 && v[4 + k] == 0 && v[18 + k] != 0; /* the bar's left half, the shoulders */
            ok &= v[10] && !v[11] && !v[12] && v[13];                 /* the left ring: upper corners */
            ok &= !v[14] && !v[15] && v[16] == 0xffb428 && v[17] == 0xffb428; /* the right ring: right corners */
            ok &= !v[22];
        }
        /* a slot due at the bar line: the top bar green from the edges in, two beats to go = two each side */
        int cd = 0;
        live.queued_slot = 2, song.switch_div = SW_BAR, song.chain_on = 0, live.journey = 0;
        live.step = 20;
        leds_update(0);
        for (int tries = 0; tries < 100 && !cd; tries++) {
            usleep(20000);
            cd = led_frame(ld, v) == 23 && v[0] == 0x30ff60 && v[1] == 0x30ff60 && v[6] == 0x30ff60 &&
                 v[7] == 0x30ff60 && !v[2] && !v[3] && !v[4] && !v[5];
        }
        live.queued_slot = -1, live.step = 0;
        printf("leds frame countdown: a slot due in 12 16ths lights the top bar's outer two each side green %d "
               "(want 1: %d)\n", cd, cd);
        leds_stop();
        live.playing = 0;
        unsetenv("CS_LED_FRAME");
        unsetenv("CS_LED_DIR");
        leds_sticks(0.f, 0.f, 0.f, 0.f);
        int back = led_frame(ld, v) == 23 && !v[0] && !v[1] && led_word(ld, "effect_enable", en) && en[0] == '1' &&
                   led_word(ld, "effect_rgb_hex_f1", f1) && !strcmp(f1, "123456");
        printf("leds frame: F1, the level on the bar, the beat on the shoulders, each ring its stick: %d; given back "
               "(dark frame, effects on, colours as found): %d\n", ok, back);
    }

    /* ---- sync: a leader's packet sets our tempo */
    {
        song_default();
        song.sync_mode = SYNC_AUTO;
        sync_core_init(wifi_clock(), 100);
        uint8_t pkt[SYNC_PKT_LEN];
        float save_bpm = song.bpm;
        song.bpm = 140.f;
        song.sync_mode = SYNC_LEAD;
        sync_core_init(wifi_clock(), 5);
        sync_make_packet(pkt, 1000);
        song.bpm = save_bpm;
        song.sync_mode = SYNC_AUTO;
        sync_core_init(wifi_clock(), 100);
        sync_handle_packet(pkt, sizeof pkt, 2000);
        printf("sync: bpm=%.1f following=%d\n", song.bpm, sync_status()->following);
    }

    /* ---- sync timing over a slow, uneven network */
    {
        double mean, worst;
        float delay;
        sim_sync(1, &mean, &worst, &delay);
        printf("sync timing: packets 3-43 ms late, read every 33 ms -> off by %.2f ms on average, %.2f at worst, "
               "trip measured %.1f ms (want under 1 and 2: %d)\n",
               mean, worst, delay, mean < 1.0 && worst < 2.0);
        sim_sync(0, &mean, &worst, &delay);
        printf("sync timing, a leader without echo: off by %.2f ms on average (want under 6: %d)\n", mean, mean < 6.0);
    }

    /* ---- the update prompt: A starts the install; the B that closes it doesn't roll a rhythm */
    {
        song_default();
        ui_set_page(PAGE_PATTERN);
        snprintf(fake_update.latest, sizeof fake_update.latest, "9.9.9");
        fake_update.state = UP_AVAILABLE;
        ui_set_update(&fake_update, fake_install);
        ui_tick(10);
        ui_draw(fb);
        int shown = (fb[120 * SCREEN_W + SCREEN_W / 2] & 0xffffff) == 0xff5a2a; /* the panel's orange border */
        snprintf(path, sizeof path, "%s/update.ppm", out);
        write_ppm(path, fb);
        ui_button(BTN_A, 1);
        ui_button(BTN_A, 0);
        ui_draw(fb);
        snprintf(path, sizeof path, "%s/update_install.ppm", out);
        write_ppm(path, fb);
        int started = fake_update.state == UP_INSTALLING;
        fake_update.state = UP_AVAILABLE;
        Pattern before = song.pat;
        ui_button(BTN_B, 1);
        ui_button(BTN_B, 0);
        ui_tick(10);
        ui_draw(fb);
        int closed = (fb[120 * SCREEN_W + SCREEN_W / 2] & 0xffffff) != 0xff5a2a;
        int same = !memcmp(&before, &song.pat, sizeof before);
        printf("update prompt: shown %d, A installs %d, B closes it %d, pattern untouched %d\n", shown, started, closed,
               same);
        ui_set_update(NULL, NULL);
    }
    /* ---- USB MIDI (midi.c), bytes in as from a port: START plays from the
     * first step, the tempo and the phase follow the clock, STOP stops */
    {
        static int16_t pcm[2048 * 2];
        song_default();
        engine_init(RATE);
        engine_set_playing(0);
        midi_reset();
        midi_set_latency(0.f);
        const uint8_t start = 0xfa, stop = 0xfc, tick = 0xf8;
        uint64_t t = 1000000;
        uint32_t trig0 = live.trig_count[0] + live.trig_count[1] + live.trig_count[2] + live.trig_count[3];
        midi_feed(&start, 1, t);
        int started = live.playing;
        engine_render(pcm, 64);
        int first = live.step == 0 &&
                    live.trig_count[0] + live.trig_count[1] + live.trig_count[2] + live.trig_count[3] > trig0;
        double worst = 0.0;
        for (int i = 1; i <= 24 * 16; i++) { /* 16 beats at 120 BPM: a tick each 20.833 ms */
            t += 20833;
            midi_feed(&tick, 1, t);
            engine_render(pcm, 1000); /* the time between ticks */
            if (i > 24 * 12) {
                double err = fabs(engine_position() - i / 6.0);
                worst = err > worst ? err : worst;
            }
        }
        float bpm_in = song.bpm;
        int following = midi_following();
        midi_feed(&stop, 1, t);
        printf("midi clock in: START plays %d from the first step %d, 120 BPM -> %.1f (%d), "
               "phase within %.3f steps (want under 0.1: %d), STOP stops %d\n",
               started, first, bpm_in, fabsf(bpm_in - 120.f) < 0.5f && following, worst, worst < 0.1, !live.playing);

        { /* MIDI CC: the bass chosen, its cutoff, its HIT cell, the tempo, a mute */
            song_default();
            midi_reset();
            uint8_t m[3] = {0xb9, 2, 127}; /* channel 10: any channel is heard */
            int mch, mcc, mv, n = 0;
            midi_feed(m, 3, 1000);
            m[1] = 14 + S_CUT, m[2] = 0;
            midi_feed(m, 3, 2000);
            m[1] = 103, m[2] = 127; /* HIT steps: 32 */
            midi_feed(m, 3, 3000);
            m[1] = 85, m[2] = 127;  /* BPM: 250 */
            midi_feed(m, 3, 4000);
            m[1] = 30, m[2] = 127;  /* muted */
            midi_feed(m, 3, 5000);
            m[1] = 7, m[2] = 100;   /* not one of ours */
            midi_feed(m, 3, 6000);
            while (midi_take_cc(&mch, &mcc, &mv))
                n += ui_midi_cc(mch, mcc, mv);
            int ok = n == 5 && song.pat.param[V_BASS][S_CUT] == 0 && song.pat.param[0][S_CUT] != 0 &&
                     song.pat.cell[V_BASS][ROW_HIT].steps == MAX_STEPS && song.bpm == 250.f &&
                     song.pat.mute[V_BASS] && !song.pat.mute[0];
            printf("midi cc: bass chosen, its cutoff 0, HIT 32 steps, BPM 250, muted, CC7 not ours: %d\n", ok);
            song_default();
            midi_reset();
        }

        { /* program change: 1-10 the pattern slots, at the next SWITCH while playing; empty ones and the rest nothing */
            song_default();
            engine_init(RATE);
            midi_reset();
            song.pat.cell[0][ROW_HIT].hits = 7, slot_save(2);
            song.pat.cell[0][ROW_HIT].hits = 2, slot_save(0);
            int mch, mcc, mv;
#define PROGRAM(...) \
    do { \
        const uint8_t pm[] = {__VA_ARGS__}; \
        midi_feed(pm, sizeof pm, 1000); \
        while (midi_take_cc(&mch, &mcc, &mv)) \
            ui_midi_cc(mch, mcc, mv); \
    } while (0)
            PROGRAM(0xc5, 2); /* any channel; stopped: at once */
            int slot = song.pat.cell[0][ROW_HIT].hits == 7 && live.cur_slot == 2;
            Song was = song;
            PROGRAM(0xc0, 4, 10, 127); /* running status: an empty slot, not ours */
            int none = !memcmp(&was, &song, sizeof song) && live.cur_slot == 2;
            engine_set_playing(1);
            engine_render(pcm, 64);
            PROGRAM(0xc0, 0);
            int waits = live.queued_slot == 0 && live.cur_slot == 2;
            for (int i = 0; i < RATE * 10 / 1000 && live.cur_slot != 0; i++) /* ten seconds: past any SWITCH */
                engine_render(pcm, 1000);
            int then = live.cur_slot == 0 && song.pat.cell[0][ROW_HIT].hits == 2;
            engine_set_playing(0);
#undef PROGRAM
            printf("midi program: 3 loads slot C %d, empty or past 10 nothing %d, 1 waits for the SWITCH %d and comes %d: %d\n",
                   slot, none, waits, then, slot && none && waits && then);
            song_default();
            midi_reset();
        }

        { /* MIDI notes: channel 1 plays break 1's slices, channel 5 the bass at the key's pitch */
            song_default();
            engine_init(RATE);
            engine_set_playing(0);
            midi_reset();
            static int16_t nb[512 * 2];
            uint32_t t0 = live.trig_count[0], t2 = live.trig_count[2], tb = live.trig_count[V_BASS];
            uint8_t on1[3] = {0x90, 37, 100}, on5[3] = {0x94, 45, 100}, off5[3] = {0x84, 45, 0};
            midi_feed(on1, 3, 1000);
            midi_feed(on5, 3, 2000);
            engine_render(nb, 512);
            float peak = 0.f;
            for (int k = 0; k < 40; k++) { /* the bass sounds while held */
                engine_render(nb, 512);
                for (int i = 0; i < 1024; i++)
                    peak = fmaxf(peak, fabsf(nb[i] / 32768.f));
            }
            int brk_ok = live.trig_count[0] == t0 + 1 && live.trig_count[2] == t2;
            int bass_ok = live.trig_count[V_BASS] == tb + 1 && live.note == 45 && peak > 0.01f;
            midi_feed(off5, 3, 3000);
            float tail = 0.f;
            for (int k = 0; k < 200; k++)
                engine_render(nb, 512);
            for (int i = 0; i < 1024; i++)
                tail = fmaxf(tail, fabsf(nb[i] / 32768.f));
            printf("midi notes: channel 1 plays break 1 %d, channel 5 the bass at A2 %d (peak %.2f), "
                   "let go fades %d (%.4f)\n", brk_ok, bass_ok, peak, tail < 0.01f, tail);
            song_default();
            midi_reset();
        }

        { /* each note on the frame it came in on: the bass at each of several moments, in blocks of several
           * sizes, starts the same number of frames after it was played */
            static int16_t nb[1024 * 2];
            static const int sizes[] = {64, 256, 480, 1024};
            int lo = 1 << 30, hi = -1, order = 1;
            for (int z = 0; z < 4; z++)
                for (int k = 0; k < 7; k++) {
                    song_default();
                    engine_init(RATE);
                    engine_set_playing(0);
                    midi_reset();
                    int bs = sizes[z], at = 1500 + 211 * k, first = -1;
                    double npf = 1e9 / RATE;
                    uint64_t base = 5000000000ull;
                    uint32_t trig = live.trig_count[V_BASS];
                    int sent = 0;
                    for (int f = 0; f < 6000 && first < 0; f += bs) {
                        if (!sent && at < f + bs) /* it comes in while this stretch of time passes */
                            engine_note_at(V_BASS, 45, 100, base + (uint64_t)(at * npf) + 10), sent = 1;
                        engine_note_time(base + (uint64_t)(f * npf), npf);
                        engine_render(nb, bs);
                        for (int i = 0; i < bs && first < 0; i++)
                            if (nb[2 * i] || nb[2 * i + 1])
                                first = f + i;
                    }
                    order &= first >= at && live.trig_count[V_BASS] == trig + 1;
                    lo = first - at < lo ? first - at : lo, hi = first - at > hi ? first - at : hi;
                }
            /* one for a later block waits for it; one with no time plays at once */
            song_default(), engine_init(RATE), engine_set_playing(0), midi_reset();
            uint32_t t0 = live.trig_count[0];
            engine_note_at(0, 36, 100, 5000000000ull + 7000000ull);
            engine_note_time(5000000000ull, 1e9 / RATE);
            engine_render(nb, 256); /* 5.3 ms */
            int waits = live.trig_count[0] == t0;
            engine_note_time(5000000000ull + (uint64_t)(256e9 / RATE), 1e9 / RATE);
            engine_render(nb, 256);
            waits &= live.trig_count[0] == t0 + 1;
            engine_note(0, 36, 100);
            engine_render(nb, 16);
            waits &= live.trig_count[0] == t0 + 2;
            printf("midi notes on their frame: first heard %d to %d frames after, in blocks of 64 to 1024 (want within 1: %d), "
                   "a later one waits its block (want 1: %d)\n", lo, hi, order && hi - lo <= 1, waits);
            song_default();
            midi_reset();
        }

        song_default();
        song.bpm = 120.f;
        engine_init(RATE);
        engine_set_playing(1);
        midi_reset();
        midi_set_latency(0.f);
        uint8_t out[64];
        int ticks_out = 0, starts = 0, stops = 0;
        t = 5000000;
        for (int i = 0; i < 400; i++) { /* 4 s in 10 ms steps */
            engine_render(pcm, RATE / 100);
            t += 10000;
            int n = midi_clock_step(t, out, sizeof out);
            for (int k = 0; k < n; k++)
                ticks_out += out[k] == 0xf8, starts += out[k] == 0xfa;
        }
        engine_set_playing(0);
        int n = midi_clock_step(t + 10000, out, sizeof out);
        for (int k = 0; k < n; k++)
            stops += out[k] == 0xfc;
        printf("midi clock out: START %d, %d ticks in 4 s at 120 BPM (want 192: %d), STOP %d\n", starts, ticks_out,
               abs(ticks_out - 192) <= 1, stops);
        midi_reset();
    }

    { /* JUMP: a click in a clean tone is found; a tone, a square wave, a crushed tone and the beat itself are not */
        static int16_t b[48000 * 2];
        unsigned seg[5];
        for (int k = 0; k < 4; k++) {
            for (int i = 0; i < 48000; i++) {
                double ph = 2 * M_PI * 220.0 * i / 48000.0, x = k == 2 ? (sin(ph) > 0 ? 0.5 : -0.5) : 0.4 * sin(ph);
                if (k == 3)
                    x = floor(x * 8.0) / 8.0;
                if (k == 1 && i == 30000)
                    x += 0.5;
                b[i * 2] = b[i * 2 + 1] = (int16_t)(x * 32767);
            }
            if (k >= 2)
                perf_audio_output(b, 48000); /* a second of it first: the switch to it is a jump of its own */
            unsigned before = perf_jumps();
            perf_audio_output(b, 48000);
            seg[k] = perf_jumps() - before;
        }
        song_default();
        song.bpm = 160.f;
        engine_init(RATE);
        engine_set_playing(1);
        for (int i = 0; i < 4; i++) /* settle */
            engine_render(b, 512), perf_audio_output(b, 512);
        unsigned before = perf_jumps();
        static int16_t beat[20 * RATE * 2];
        for (int i = 0; i < 20 * RATE / 512; i++) {
            engine_render(b, 512);
            perf_audio_output(b, 512);
            memcpy(beat + i * 1024, b, 1024 * sizeof b[0]);
        }
        seg[4] = perf_jumps() - before;
        engine_set_playing(0);
        snprintf(path, sizeof path, "%s/jumpbeat.wav", out);
        write_wav(path, beat, 20 * RATE / 512 * 512);
        printf("perflog jumps: tone %u, tone with a click %u, square %u, crushed %u, 20 s of the beat %u "
               "(want 0 1 0 0 0: %d)\n", seg[0], seg[1], seg[2], seg[3], seg[4],
               seg[0] == 0 && seg[1] == 1 && seg[2] == 0 && seg[3] == 0 && seg[4] == 0);
    }

    /* ---- the Brick Pro's sticks: the left closes the bus filter by hand and
     * lets it go again; the right plays the punch-in effects, R2's d-pad first */
    {
        song_default();
        engine_init(RATE);
        engine_set_playing(1);
        static float buf[RATE];
        double hf[3];
        for (int k = 0; k < 3; k++) {
            live.sweep_hand = k == 1 ? 1.f : 0.f;
            render_mono(buf, RATE / 2); /* settle */
            render_mono(buf, RATE);
            double e = 0.0;
            for (int i = 1; i < RATE; i++)
                e += (buf[i] - buf[i - 1]) * (double)(buf[i] - buf[i - 1]);
            hf[k] = e;
        }
        live.sweep_hand = 0.f;
        int fx_stick, fx_r2, fx_back, fx_off;
        ui_stick_fx(FX_REVERSE);
        fx_stick = live.fx == FX_REVERSE;
        ui_button(BTN_R2, 1);
        ui_button(BTN_UP, 1);
        fx_r2 = live.fx == FX_REPEAT8;
        ui_button(BTN_UP, 0);
        ui_button(BTN_R2, 0);
        fx_back = live.fx == FX_REVERSE;
        ui_stick_fx(-1);
        fx_off = live.fx == -1;
        engine_set_playing(0);
        printf("stick: filter closed by hand %.1f%% of the highs (darker: %d), let go %.0f%% (open again: %d); "
               "fx: stick %d, R2 first %d, back %d, off %d\n",
               100.0 * hf[1] / hf[0], hf[1] < 0.2 * hf[0], 100.0 * hf[2] / hf[0], hf[2] > 0.5 * hf[0], fx_stick, fx_r2,
               fx_back, fx_off);
    }
    /* ---- the groove (the side switch up): the lock pulls each channel's HIT
     * cell to a traditional rhythm, so at full every bar is the same; part
     * way it changes some steps; ghost notes land on empty 16ths off the beat
     * near a hit (only the e and a of the beat, next to it, at 0.4), quiet, and
     * more of them in the fill at the end of each fourth bar; and at rest
     * nothing changes (session.wav is the same sound) */
    {
        song_default();
        engine_init(RATE);
        int same_full = 1, active = 0, changed_part = 0, changed_full = 0, steps = 0, clave_differs = 0;
        for (int v = 0; v < NV; v++) {
            const Cell *c = &song.pat.cell[v][ROW_HIT];
            if (!c->on || c->hits < 1)
                continue;
            active++;
            for (int s = 0; s < 64; s++) {
                live.groove_lock = 0.f;
                int base = groove_flags(v, s) != 0;
                live.groove_lock = 0.3f;
                changed_part += (groove_flags(v, s) != 0) != base;
                live.groove_lock = 1.f;
                int full = groove_flags(v, s) != 0;
                changed_full += full != base;
                live.groove_lock = -1.f;
                clave_differs += (groove_flags(v, s) != 0) != full;
                live.groove_lock = 1.f;
                if (s >= 16 && full != (groove_flags(v, s - 16) != 0))
                    same_full = 0;
                steps++;
            }
        }
        live.groove_lock = 0.f;
        int ghosts = 0, ghost_bad = 0, low_bad = 0, vel_bad = 0, fill1 = 0, fill4 = 0;
        for (int dir = -1; dir <= 1; dir += 2)
            for (int lvl = 0; lvl < 2; lvl++) {
                live.groove_ghost = dir * (lvl ? 1.f : 0.4f);
                for (int v = 0; v < NBRK; v++)
                    for (int s = 0; s < 256; s++) {
                        float gv = groove_ghost_at(v, s);
                        if (gv <= 0.f)
                            continue;
                        int i = s & 15, by = 0;
                        for (int d = 1; d <= 1 + lvl; d++) {
                            int n = s + (dir > 0 ? -d : d);
                            by |= n >= 0 && groove_flags(v, n) != 0;
                        }
                        ghosts++;
                        ghost_bad += groove_flags(v, s) != 0 || (i & 3) == 0 || !by;
                        low_bad += !lvl && (i & 1) == 0;
                        vel_bad += gv < 0.2f || gv > 0.5f;
                        if (i >= 8 && (s >> 4 & 3) == 0)
                            fill1++;
                        if (i >= 8 && (s >> 4 & 3) == 3)
                            fill4++;
                    }
            }
        /* and they sound: more hits in 4 s with the ghosts than without */
        uint32_t hits[2];
        for (int k = 0; k < 2; k++) {
            engine_init(RATE);
            live.groove_ghost = k ? 1.f : 0.f;
            uint32_t t0 = 0;
            for (int v = 0; v < NBRK; v++)
                t0 += live.trig_count[v];
            engine_set_playing(1);
            static float buf[RATE];
            for (int i = 0; i < 4; i++)
                render_mono(buf, RATE);
            engine_set_playing(0);
            hits[k] = 0;
            for (int v = 0; v < NBRK; v++)
                hits[k] += live.trig_count[v];
            hits[k] -= t0;
        }
        live.groove_ghost = 0.f;
        ui_left_mode(1, "LEFT STICK: GROOVE");
        ui_draw(fb);
        char path[512];
        snprintf(path, sizeof path, "%s/groove.ppm", out);
        write_ppm(path, fb);
        ui_left_mode(0, NULL);
        printf("groove: %d channels, %d steps; lock 0.3 changes %d, full %d, bars repeat at full %d, clave differs %d; "
               "ghosts %d, on an empty 16th off the beat by a hit %d, odd 16ths only at 0.4 %d, quiet %d, "
               "bar 4 fills %d -> %d, heard %u -> %u (want 1 1 1: %d)\n",
               active, steps, changed_part, changed_full, same_full, clave_differs, ghosts, !ghost_bad, !low_bad,
               !vel_bad, fill1, fill4, hits[0], hits[1],
               same_full && changed_part > 0 && changed_part < changed_full && clave_differs > 0 && ghosts > 0 &&
                   !ghost_bad && !low_bad && !vel_bad && fill4 > fill1 && hits[1] > hits[0]);
    }
    /* ---- half time (HOME on the Brick Pro, the side switch on the Brick): halves the tempo, the next press
     * puts back the tempo it was; saves keep the full tempo */
    {
        song_default();
        song.bpm = 163.5f;
        ui_half_time();
        float half = song.bpm, saved = ui_full_bpm();
        ui_draw(fb);
        char path[512];
        snprintf(path, sizeof path, "%s/halftime.ppm", out);
        write_ppm(path, fb);
        ui_half_time();
        float back = song.bpm;
        /* a tempo changed in half time doubles when it ends */
        ui_half_time();
        song.bpm = 90.f;
        ui_half_time();
        float changed = song.bpm;
        /* the Brick's side switch sets it, and setting it twice changes nothing */
        song.bpm = 170.f;
        int set_ok = ui_set_half_time(1) && ui_set_half_time(1) && song.bpm == 85.f && ui_set_half_time(0) &&
                     ui_set_half_time(0) && song.bpm == 170.f;
        printf("half time: 163.5 -> %.1f, saves %.1f, back %.1f; changed to 90 in half time -> %.1f; switch on, on, "
               "off, off from 170: %d (want 1: %d)\n",
               half, saved, back, changed, set_ok,
               half == 81.8f && saved == 163.5f && back == 163.5f && changed == 180.f && set_ok);
    }
    /* ---- the Brick's L2: alone it does nothing; with the d-pad it closes the
     * filter as the left stick does, with A B X Y it plays the right stick's
     * effects (X up, A right, Y left, B down); the page sees none of it */
    {
        song_default();
        ui_set_page(PAGE_PATTERN);
        ui_l2_sticks(1);
        Pattern before = song.pat;
        ui_button(BTN_L2, 1);
        int alone = !live.filter_held && live.fx < 0;
        ui_button(BTN_DOWN, 1);
        int sweep = live.filter_held;
        ui_button(BTN_DOWN, 0);
        int open = !live.filter_held;
        ui_button(BTN_X, 1);
        int fx_x = live.fx == FX_REPEAT8;
        ui_button(BTN_A, 1);
        int fx_a = live.fx == FX_REPEAT16; /* the latest pressed wins */
        ui_button(BTN_A, 0);
        int fx_back = live.fx == FX_REPEAT8;
        ui_button(BTN_X, 0);
        ui_button(BTN_Y, 1);
        int fx_y = live.fx == FX_REVERSE;
        ui_button(BTN_Y, 0);
        ui_button(BTN_B, 1);
        int fx_b = live.fx == FX_TAPESTOP;
        ui_button(BTN_B, 0); /* not a random rhythm on PATTERN */
        ui_button(BTN_LEFT, 1);
        ui_button(BTN_L2, 0); /* let go of L2 first: the filter opens */
        int let_go = !live.filter_held && live.fx < 0;
        ui_button(BTN_LEFT, 0);
        int untouched = !memcmp(&before, &song.pat, sizeof before);
        /* R2 + the d-pad: the groove, not the effects */
        ui_button(BTN_R2, 1);
        ui_button(BTN_UP, 1);
        int g_up = live.groove_lock > 0.f && live.groove_ghost == 0.f && live.fx < 0;
        ui_button(BTN_RIGHT, 1);
        int g_diag = live.groove_lock > 0.f && live.groove_ghost > 0.f;
        ui_button(BTN_UP, 0);
        ui_button(BTN_RIGHT, 0);
        ui_button(BTN_DOWN, 1);
        ui_button(BTN_LEFT, 1);
        int g_down = live.groove_lock < 0.f && live.groove_ghost < 0.f;
        ui_button(BTN_R2, 0); /* let go of R2: the pattern as programmed */
        int g_off = live.groove_lock == 0.f && live.groove_ghost == 0.f;
        ui_button(BTN_DOWN, 0);
        ui_button(BTN_LEFT, 0);
        int g_untouched = !memcmp(&before, &song.pat, sizeof before);
        ui_l2_sticks(0);
        ui_button(BTN_L2, 1);
        int pro = live.filter_held; /* the Brick Pro: L2 alone sweeps, as before */
        ui_button(BTN_L2, 0);
        ui_button(BTN_R2, 1);
        ui_button(BTN_UP, 1);
        int pro_fx = live.fx == FX_REPEAT8 && live.groove_lock == 0.f; /* and R2 + up repeats */
        ui_button(BTN_UP, 0);
        ui_button(BTN_R2, 0);
        printf("brick r2: + up locks %d, + right too %d, down + left %d, let go %d, pattern untouched %d; "
               "Brick Pro R2 + up repeats %d (want 1: %d)\n",
               g_up, g_diag, g_down, g_off, g_untouched, pro_fx, g_up && g_diag && g_down && g_off && g_untouched && pro_fx);
        printf("brick l2: alone %d, + d-pad sweeps %d, opens %d; X %d, A %d, back %d, Y %d, B %d; let go %d; "
               "pattern untouched %d; Brick Pro L2 alone %d (want 1: %d)\n",
               alone, sweep, open, fx_x, fx_a, fx_back, fx_y, fx_b, let_go, untouched, pro,
               alone && sweep && open && fx_x && fx_a && fx_back && fx_y && fx_b && let_go && untouched && pro);
    }
    /* ---- the groove kept with the pattern: R2 + the Brick Pro's left stick
     * changes it (and plays nothing live), it stays when let go, the stick
     * alone plays over it, a slot keeps it, R2 + B lets it go, and on the
     * Brick R2 + A keeps what R2 + the d-pad plays */
    {
        song_default();
        engine_init(RATE);
        ui_l2_sticks(0);
        ui_set_page(PAGE_PATTERN);
        ui_button(BTN_R2, 1);
        ui_left_stick(0.7f, 1.f, 1);
        int edits = live.groove_lock == 0.f && live.groove_ghost == 0.f;
        for (int t = 0; t < 50; t++)
            ui_tick(20);
        int lock1 = song.groove_lock, ghost1 = song.groove_ghost;
        ui_left_stick(0.f, 0.f, 1);
        ui_button(BTN_R2, 0);
        int stays = song.groove_lock == lock1 && song.groove_ghost == ghost1;
        ui_left_stick(0.f, -1.f, 1);
        int over = groove_lock_now() == -1.f && groove_ghost_now() == ghost1 / 100.f;
        ui_left_stick(0.f, 0.f, 1);
        int back = groove_lock_now() == lock1 / 100.f;
        /* kept at 100 the ghosts are those the stick plays all the way over */
        int8_t kl = song.groove_lock, kg = song.groove_ghost;
        song.groove_lock = 0, song.groove_ghost = 100;
        int same = 1;
        for (int v = 0; v < NBRK; v++)
            for (int st = 0; st < 64; st++) {
                float k = groove_ghost_at(v, st);
                live.groove_ghost = 1.f;
                same &= k == groove_ghost_at(v, st);
                live.groove_ghost = 0.f;
            }
        song.groove_lock = kl, song.groove_ghost = kg;
        slot_save(9);
        song.groove_lock = song.groove_ghost = 0;
        slot_load(9);
        int slot_ok = song.groove_lock == lock1 && song.groove_ghost == ghost1 && live.cur_slot == 9;
        ui_draw(fb);
        char gp[600];
        snprintf(gp, sizeof gp, "%s/groove_kept.ppm", out);
        write_ppm(gp, fb);
        ui_button(BTN_R2, 1);
        ui_button(BTN_B, 1);
        ui_button(BTN_B, 0);
        ui_button(BTN_R2, 0);
        int cleared = !song.groove_lock && !song.groove_ghost;
        ui_l2_sticks(1);
        ui_button(BTN_R2, 1);
        ui_button(BTN_UP, 1);
        ui_button(BTN_RIGHT, 1);
        ui_button(BTN_A, 1);
        ui_button(BTN_A, 0);
        ui_button(BTN_UP, 0);
        ui_button(BTN_RIGHT, 0);
        ui_button(BTN_R2, 0);
        int brick = song.groove_lock == 50 && song.groove_ghost == 35 && groove_lock_now() == 0.5f;
        ui_l2_sticks(0);
        song.groove_lock = song.groove_ghost = 0;
        printf("groove kept: R2 + stick edits %d, 1 s up-right -> lock %d ghosts %d, stays %d, the stick plays over %d, "
               "back %d, kept 100 = stick all the way %d, slot J keeps it %d, R2+B lets go %d, Brick R2+A keeps %d "
               "(want 1: %d)\n",
               edits, lock1, ghost1, stays, over, back, same, slot_ok, cleared, brick,
               edits && lock1 >= 70 && lock1 <= 90 && ghost1 >= 30 && ghost1 <= 48 && stays && over && back && same &&
                   slot_ok && cleared && brick);
    }
    /* ---- ten slots: I and J saved and loaded; a v0.4 save (eight slots)
     * loads with I and J empty, switching at the bar; a queued slot switches
     * in on the next beat, half bar, bar, 2 bars or 4 bars */
    {
        song_default();
        engine_init(RATE);
        slot_save(2);
        slot_save(8);
        song.pat.param[0][B_PITCH] = 5;
        song.groove_ghost = -40;
        slot_save(9);
        song.switch_div = SW_2BARS;
        char sp[600];
        snprintf(sp, sizeof sp, "%s/slots.sav", out);
        song_save(sp);
        song_default();
        int ij = song_load(sp) && *song_slot_used(&song, 8) && *song_slot_used(&song, 9) &&
                 song_slot(&song, 9)->param[0][B_PITCH] == 5 && song.slot_groove[9][1] == -40 &&
                 song.switch_div == SW_2BARS;
        write_v1(sp, sp, offsetof(Song, slot_more)); /* without the new fields (I's and J's names are skipped) */
        song_default();
        int v4ok = song_load(sp) && *song_slot_used(&song, 2) && !*song_slot_used(&song, 8) &&
                   !*song_slot_used(&song, 9) && song.switch_div == SW_BAR && !song.groove_ghost;
        int at[NSWITCH], want_at = 1;
        for (int d = 0; d < NSWITCH; d++) {
            song_default();
            engine_init(RATE);
            slot_save(0);
            song.pat.param[0][B_PITCH] = 3;
            slot_save(1);
            slot_load(0);
            song.switch_div = (uint8_t)d;
            engine_set_playing(1);
            live.step = 0; /* the step before is from the run before */
            static float b2[64];
            while (live.step < 1)
                render_mono(b2, 64);
            slot_load(1);
            at[d] = -1;
            for (int n = 0; n < 200000 && at[d] < 0; n++) {
                render_mono(b2, 64);
                if (live.cur_slot == 1)
                    at[d] = live.step;
            }
            engine_set_playing(0);
            want_at &= at[d] == switch_steps(d);
        }
        printf("slots: %d, I and J saved and loaded %d, v0.4 save %d; switch on the beat %d, 1/2 bar %d, bar %d, "
               "2 bars %d, 4 bars %d (want 1: %d)\n",
               NSLOT, ij, v4ok, at[0], at[1], at[2], at[3], at[4], NSLOT == 10 && ij && v4ok && want_at);
    }
    /* ---- the chain: A for a bar, C for two, B for one, round again, each in at its bar line; A on an entry
     * jumps to it at the next bar; a slot loaded by hand lets the chain go; kept in the song */
    {
        song_default();
        engine_init(RATE);
        for (int i = 0; i < 3; i++) {
            song.pat.param[0][B_PITCH] = i + 1;
            slot_save(i);
        }
        song.pat.param[0][B_PITCH] = 0;
        song.chain_n = 3;
        song.chain_slot[0] = 0, song.chain_bars[0] = 1;
        song.chain_slot[1] = 2, song.chain_bars[1] = 2;
        song.chain_slot[2] = 1, song.chain_bars[2] = 1;
        song.chain_on = 1;
        engine_set_playing(1);
        static float b2[64];
        int seen[6] = {-1, -1, -1, -1, -1, -1}, at[6] = {0}, ns = 0, last = -2;
        for (int n = 0; n < 400000 && live.step < 80; n++) {
            render_mono(b2, 64);
            int p = song.pat.param[0][B_PITCH];
            if (p != last && ns < 6)
                seen[ns] = p, at[ns] = live.step, ns++, last = p;
        }
        int order = ns >= 4 && seen[0] == 1 && at[0] == 0 && seen[1] == 3 && at[1] == 16 && seen[2] == 2 &&
                    at[2] == 48 && seen[3] == 1 && at[3] == 64;
        /* A on the third entry: B at the next bar line */
        ui_lock();
        chain_jump(2);
        ui_unlock();
        int from = live.step, jumped = -1;
        for (int n = 0; n < 400000 && jumped < 0; n++) {
            render_mono(b2, 64);
            if (live.chain_pos == 2)
                jumped = live.step;
        }
        int jump_ok = jumped == ((from >> 4) + 1) * 16 && song.pat.param[0][B_PITCH] == 2;
        /* by hand, from the SONG page: slot A lets the chain go */
        ui_set_page(PAGE_SONG);
        int was = live.cur_slot;
        ui_midi_cc(0, 116, 0); /* the pattern slot CC: A */
        int let_go = !song.chain_on && live.chain_pos == -1 && was != 0;
        ui_lock();
        chain_jump(1);
        ui_unlock();
        for (int n = 0; n < 400000 && live.chain_pos != 1; n++)
            render_mono(b2, 64);
        for (int n = 0; n < 2000; n++)
            render_mono(b2, 64);
        {
            char path[700];
            ui_draw(fb);
            snprintf(path, sizeof path, "%s/chain.ppm", out);
            write_ppm(path, fb);
        }
        engine_set_playing(0);
        char cp[600];
        snprintf(cp, sizeof cp, "%s/chain.sav", out);
        song.chain_on = 1;
        song_save(cp);
        song_default();
        int kept = song_load(cp) && song.chain_on && song.chain_n == 3 && song.chain_slot[1] == 2 && song.chain_bars[1] == 2;
        write_old(cp, cp, offsetof(Song, chain_on), 2); /* as v0.12 saved it: no chain */
        song_default();
        int old = song_load(cp) && !song.chain_on && !song.chain_n && *song_slot_used(&song, 2) &&
                  song_slot(&song, 2)->param[0][B_PITCH] == 3;
        printf("chain: A at %d, C at %d, B at %d, A again at %d %d; a jump to entry 3 at the bar line %d; a slot by hand lets it "
               "go %d; kept %d; a v0.12 song loads without one %d (want 1: %d)\n",
               at[0], at[1], at[2], at[3], order, jump_ok, let_go, kept, old, order && jump_ok && let_go && kept && old);
    }
    /* ---- song files from the SONG page: B saves the set (B twice over one
     * already there), A loads it, now when stopped and on the next SWITCH ON
     * while playing; the output and sync settings stay the device's; half
     * time comes back as it was saved */
    {
        char sd[600], f3[700];
        snprintf(sd, sizeof sd, "%s/songs", out);
        snprintf(f3, sizeof f3, "%s/song03.sav", sd);
        unlink(f3);
        ui_set_song_dir(sd);
        song_default();
        engine_init(RATE);
        void (*was_lock)(void) = ui_lock, (*was_unlock)(void) = ui_unlock;
        ui_lock = tl_lock, ui_unlock = tl_unlock, tl_watch = 1;
        ui_set_page(PAGE_SONG);
        ui_set_song_row(0);
        ui_button(BTN_UP, 1), ui_button(BTN_UP, 0); /* from A up to SETUP's last row, and up to its first */
        for (int k = SG_START; k > SG_SONG; k--)
            ui_button(BTN_UP, 1), ui_button(BTN_UP, 0);
        for (int k = 0; k < 2; k++)
            ui_button(BTN_X, 1), ui_button(BTN_X, 0); /* song 3 */
        song.bpm = 150.f;
        song.pat.param[1][B_PITCH] = 7;
        slot_save(9);
        song.groove_lock = 30;
        song.switch_div = SW_HALF;
        ui_button(BTN_B, 1), ui_button(BTN_A, 1), ui_button(BTN_A, 0), ui_button(BTN_B, 0);
        songsave_wait(), ui_tick(10); /* (written in the background) */
        int saved = access(f3, R_OK) == 0;
        song_default();
        song.out_mode = OUT_MONO_CLOCK;
        song.sync_mode = SYNC_OFF;
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        ui_tick(10);
        int loaded = song.bpm == 150.f && song.pat.param[1][B_PITCH] == 7 && *song_slot_used(&song, 9) &&
                     song.groove_lock == 30 && song.switch_div == SW_HALF;
        int device = song.out_mode == OUT_MONO_CLOCK && song.sync_mode == SYNC_OFF;
        song.bpm = 120.f;
        ui_button(BTN_B, 1), ui_button(BTN_A, 1), ui_button(BTN_A, 0), ui_button(BTN_B, 0); /* asks */
        song.bpm = 99.f;
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        int asks = song.bpm == 150.f;
        song.bpm = 120.f;
        for (int k = 0; k < 2; k++)
            ui_button(BTN_B, 1), ui_button(BTN_A, 1), ui_button(BTN_A, 0), ui_button(BTN_B, 0);
        song.bpm = 99.f;
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        int over = song.bpm == 120.f;
        /* while playing: in on the next half bar */
        song.pat.param[1][B_PITCH] = 0;
        engine_set_playing(1);
        live.step = 0;
        static float b2[64];
        while (live.step < 1)
            render_mono(b2, 64);
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        int waits = song.pat.param[1][B_PITCH] == 0 && live.queued_song != NULL;
        ui_draw(fb);
        char sp[600];
        snprintf(sp, sizeof sp, "%s/songs.ppm", out);
        write_ppm(sp, fb);
        int in_at = -1;
        for (int n = 0; n < 200000 && in_at < 0; n++) {
            render_mono(b2, 64);
            if (!live.queued_song)
                in_at = live.step;
        }
        int switched = waits && in_at == 8 && song.pat.param[1][B_PITCH] == 7;
        engine_set_playing(0);
        ui_tick(10);
        /* a song comes in at the half or full time it was saved with: song 3
         * (saved at full time, 120) turns half time off, and saved in half
         * time it brings half time back, at half its full tempo */
        ui_half_time();
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        ui_tick(10);
        int half = song.bpm == 120.f && !song.half_time && ui_full_bpm() == 120.f;
        song.bpm = 140.f;
        ui_set_half_time(1);
        for (int k = 0; k < 2; k++)
            ui_button(BTN_B, 1), ui_button(BTN_A, 1), ui_button(BTN_A, 0), ui_button(BTN_B, 0); /* saved over, in half time */
        ui_set_half_time(0);
        song.bpm = 99.f;
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        ui_tick(10);
        half &= song.bpm == 70.f && song.half_time && ui_full_bpm() == 140.f;
        ui_set_half_time(0);
        ui_set_page(PAGE_PATTERN);
        tl_watch = 0, ui_lock = was_lock, ui_unlock = was_unlock;
        printf("song files: saved %d, loaded %d, device settings kept %d, saving over asks first %d then saves %d, "
               "playing switches in at the 1/2 bar %d (step %d), half time as saved %d (want 1: %d)\n",
               saved, loaded, device, asks, over, switched, in_at, half,
               saved && loaded && device && asks && over && switched && half);
        printf("song files unlocked: %d opened, %d of them with the sound locked (want 1: %d)\n", tl_io, tl_io_locked,
               tl_io > 5 && !tl_io_locked);
    }
    /* ---- the one-touch fill: it starts on the next 16th wherever in the bar
     * (here near its start), a drummer's fill: the kick and snare channels play
     * the shape from there, hit for hit, while the break running in GRID drops
     * out, and it ends at the bar line by itself; the shapes change, never the
     * same twice running; later in the bar it starts on the next 16th too, on
     * the last 16th it plays the whole next bar; again calls it off; stopped, nothing;
     * the Brick's L2 tapped alone plays it, L2 + the d-pad doesn't.
     * fill.wav: two bars, the fill in the first */
    {
        static float b2[64];
        int armed = 0, over = 0, plays = 0, grid_out = 0, shape = 0;
        song_default();
        engine_init(RATE);
        engine_set_playing(0);
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 2)
            render_mono(b2, 64);
        ui_fill();
        shape = live.fill_shape;
        armed = live.fill_from == 3 && live.fill_to == 16 && live.fill_snare == 1 && live.fill_kick == 0;
        uint32_t k0 = live.trig_count[0], s0 = live.trig_count[1]; /* step 3 hasn't played yet */
        while (live.step < 15) {
            render_mono(b2, 64);
            if (live.step == 10 && !over) {
                ui_draw(fb);
                char fp[600];
                snprintf(fp, sizeof fp, "%s/fill.ppm", out);
                write_ppm(fp, fb);
                over = 1;
            }
            if (live.step == 13)
                grid_out = live.play_pos[3] < 0.f;
        }
        const char *sh = engine_fill_shape(shape);
        uint32_t want_k = 0, want_s = 0;
        for (int i = 3; i < 16; i++)
            want_k += sh[i] == 'K', want_s += sh[i] != 'K' && sh[i] != '.';
        plays = live.trig_count[0] - k0 == want_k && live.trig_count[1] - s0 == want_s;
        while (live.step < 16)
            render_mono(b2, 64);
        over = live.fill_to == 0;
        /* twelve fills, one a bar */
        int prev = shape, repeats = 0, seen = 1 << shape, kinds = 0;
        for (int n = 0; n < 12; n++) {
            ui_fill();
            repeats += live.fill_shape == prev;
            prev = live.fill_shape;
            seen |= 1 << prev;
            int stop = live.fill_to;
            while (live.step < stop)
                render_mono(b2, 64);
        }
        for (int i = 0; i < engine_fill_shapes(); i++)
            kinds += seen >> i & 1;
        engine_set_playing(0);
        /* later in the bar, the last 16th, again, stopped */
        engine_init(RATE);
        engine_set_playing(0);
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 10)
            render_mono(b2, 64);
        ui_fill();
        int late = live.fill_from == 11 && live.fill_to == 16;
        ui_fill();
        int off = live.fill_to == 0;
        while (live.step < 15)
            render_mono(b2, 64);
        ui_fill();
        int next_bar = live.fill_from == 16 && live.fill_to == 32;
        engine_set_playing(0);
        int stop_clears = live.fill_to == 0;
        ui_fill();
        int stopped = live.fill_to == 0;
        /* the Brick: L2 alone tapped plays it, L2 + the d-pad not */
        ui_l2_sticks(1);
        engine_set_playing(1);
        ui_button(BTN_L2, 1);
        ui_button(BTN_L2, 0);
        int tap = live.fill_to > 0;
        ui_button(BTN_L2, 1);
        ui_button(BTN_L2, 0); /* again: off */
        ui_button(BTN_L2, 1);
        ui_button(BTN_DOWN, 1);
        ui_button(BTN_DOWN, 0);
        ui_button(BTN_L2, 0);
        int combo = live.fill_to == 0;
        engine_set_playing(0);
        ui_l2_sticks(0);
        /* to listen to */
        {
            song_default();
            engine_init(RATE);
            engine_set_playing(0);
            engine_set_playing(1);
            live.step = 0;
            int frames = (int)(2 * 16 * RATE * 15.f / song.bpm) / 512 * 512 + 512;
            int16_t *pcm = malloc(sizeof(int16_t) * 2 * frames);
            engine_render(pcm, 512);
            ui_fill();
            for (int done = 512; done < frames; done += 512)
                engine_render(pcm + 2 * done, 512);
            engine_set_playing(0);
            char wp[600];
            snprintf(wp, sizeof wp, "%s/fill.wav", out);
            write_wav(wp, pcm, frames);
            free(pcm);
        }
        printf("fill: armed from the next 16th to the bar line %d, shape %s played hit for hit %d, the GRID break out %d, over at the "
               "bar line %d; 12 more: twice running %d, %d of %d shapes; later from the next 16th %d, again off %d, "
               "last 16th the whole next bar %d, stop clears %d, stopped nothing %d; Brick L2 tap %d, L2 + d-pad not %d "
               "(want 1: %d)\n",
               armed, sh, plays, grid_out, over, repeats, kinds, engine_fill_shapes(), late, off, next_bar, stop_clears,
               stopped, tap, combo,
               armed && plays && grid_out && over && !repeats && kinds >= 5 && late && off && next_bar && stop_clears &&
                   stopped && tap && combo);
    }
    /* ---- the fill's length (1/2 BAR waits for the bar's second half, 2 BARS runs on through the next) and
     * its style: DROP takes every break channel out to the bar line (the bass plays on, the breaks back on the
     * one); CHOPS cuts up the other break channels, every 16th on the fill's last beat, the kick and snare on */
    {
        static float b2[64];
        song_default();
        engine_init(RATE);
        song.fill_len = FILL_HALF;
        engine_set_playing(1);
        live.step = 0; /* the step before is from the run before */
        while (live.step < 2)
            render_mono(b2, 64);
        engine_fill();
        int half_ok = live.fill_from == 8 && live.fill_to == 16;
        engine_fill(); /* called off */
        song.fill_len = FILL_2BARS;
        engine_fill();
        int two_ok = live.fill_from == 3 && live.fill_to == 32;
        while (live.step < 40) /* it plays out: the lead-in, then the fill */
            render_mono(b2, 64);
        two_ok &= live.fill_to == 0;
        /* DROP */
        song.fill_len = FILL_BAR, song.fill_style = FST_DROP;
        engine_fill();
        int from = live.fill_from, to = live.fill_to;
        while (live.step < from)
            render_mono(b2, 64);
        uint32_t brk0 = 0, brk1 = 0, bass0 = live.trig_count[V_BASS];
        for (int v = 0; v < NBRK; v++)
            brk0 += live.trig_count[v];
        int silent = 1;
        while (live.step < to - 1) {
            render_mono(b2, 64);
            if (live.step > from)
                for (int v = 0; v < NBRK; v++)
                    silent &= live.play_pos[v] < 0.f;
        }
        for (int v = 0; v < NBRK; v++)
            brk1 += live.trig_count[v];
        int bass_hits = (int)(live.trig_count[V_BASS] - bass0);
        while (live.step < to)
            render_mono(b2, 64);
        uint32_t brk2 = 0;
        for (int v = 0; v < NBRK; v++)
            brk2 += live.trig_count[v];
        int drop_ok = brk1 == brk0 && silent && bass_hits > 0 && brk2 > brk1;
        /* CHOPS */
        song.fill_style = FST_CHOPS;
        while ((live.step & 15) != 1)
            render_mono(b2, 64);
        engine_fill();
        from = live.fill_from, to = live.fill_to;
        int ks = live.fill_snare, kk = live.fill_kick, other = -1;
        for (int v = NBRK - 1; v >= 0; v--)
            if (v != ks && v != kk && song.pat.cell[v][ROW_HIT].on)
                other = v;
        while (live.step < from)
            render_mono(b2, 64);
        uint32_t ks0 = live.trig_count[ks], kk0 = kk >= 0 ? live.trig_count[kk] : 0, o0 = 0;
        while (live.step < to - 4)
            render_mono(b2, 64);
        o0 = other >= 0 ? live.trig_count[other] : 0;
        while (live.step < to - 1)
            render_mono(b2, 64);
        for (int n = 0; n < 200; n++) /* the last 16th's hits too */
            render_mono(b2, 64);
        int last_beat = other >= 0 ? (int)(live.trig_count[other] - o0) : 0;
        int on = live.trig_count[ks] > ks0 && (kk < 0 || live.trig_count[kk] > kk0);
        int chops_ok = other >= 0 && last_beat >= 4 && on;
        engine_set_playing(0);
        song.fill_style = FST_DRUM;
        printf("fill styles: 1/2 BAR from the bar's 8th 16th to the bar line %d, 2 BARS on through the next %d; DROP: the "
               "breaks out %d, silent %d, the bass %d hits, back on the one %d; CHOPS: BRK%d hit %d times on the last beat, "
               "the kick and snare on %d (want 1: %d)\n",
               half_ok, two_ok, brk1 == brk0, silent, bass_hits, brk2 > brk1, other + 1, last_beat, on,
               half_ok && two_ok && drop_ok && chops_ok);
    }
    /* ---- the hits out as MIDI notes (OFF: none; CH 1-5: the breaks on 1-4 at 36 + the slice, the bass on 5;
     * GM: the breaks as a drum kit on 10), each sent once its position is heard and let go after; the ACC cell's
     * hits full and the others softer (here in the notes' velocities); a cell's PROB leaving hits out */
    {
        static float b2[64];
        static uint8_t mb[8192];
        song_default();
        engine_init(RATE);
        while (midi_notes_step(1e18, mb, sizeof mb) > 0) {}
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 16)
            render_mono(b2, 64);
        engine_set_playing(0);
        int none = midi_notes_step(1e18, mb, sizeof mb) == 0;
        /* CH 1-5, BRK1's ACC on the one, 50% softer off it */
        song.notes_out = NOTES_CH;
        song.pat.acc[0] = (Cell){1, 16, 1, 0};
        song.pat.acc_depth[0] = 50;
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 17)
            render_mono(b2, 64);
        int n = midi_notes_step(15.5, mb, sizeof mb), want1 = 0, ons1 = 0, full = 0, soft = 0, bass_on = 0, bass_off = 0;
        for (int i = 0; i < 16; i++)
            want1 += euclid_hit(&song.pat.cell[0][ROW_HIT], i);
        int held_bass = 0, bass_pairs = 1;
        for (int i = 0; i + 3 <= n; i += 3) {
            if (mb[i] == 0x90 && mb[i + 2]) {
                ons1++;
                full += mb[i + 2] == 127 && ons1 == 1;
                soft += mb[i + 2] == 64 && ons1 > 1;
            }
            if (mb[i] == 0x94) /* a bass note on: the one before let go first */
                bass_pairs &= !held_bass, held_bass = 1, bass_on++;
            if (mb[i] == 0x84)
                held_bass = 0, bass_off++;
        }
        int ons = 0, offs = 0;
        for (int i = 0; i + 3 <= n; i += 3)
            ons += (mb[i] & 0xf0) == 0x90, offs += (mb[i] & 0xf0) == 0x80;
        /* nothing of the next bar until it is heard: the one's kick then */
        int early = midi_notes_step(15.9, mb, sizeof mb) == 0, next = midi_notes_step(16.05, mb, sizeof mb);
        early &= next > 0 && mb[0] == 0x90 && mb[2] == 127;
        for (int i = 0; i + 3 <= next; i += 3)
            ons += (mb[i] & 0xf0) == 0x90, offs += (mb[i] & 0xf0) == 0x80;
        engine_set_playing(0);
        int rest = midi_notes_step(1e18, mb, sizeof mb);
        for (int i = 0; i + 3 <= rest; i += 3)
            ons += (mb[i] & 0xf0) == 0x90, offs += (mb[i] & 0xf0) == 0x80;
        int ch_ok = none && ons1 == want1 && full == 1 && soft == want1 - 1 && bass_on > 0 && bass_pairs;
        /* every note let go once stopped */
        int let_go = offs == ons && ons > 0;
        /* GM: the kick and the snare */
        song.notes_out = NOTES_GM;
        song.pat.acc[0].on = 0;
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 16)
            render_mono(b2, 64);
        engine_set_playing(0);
        n = midi_notes_step(1e18, mb, sizeof mb);
        int kick = 0, snare = 0, other_ch = 0;
        for (int i = 0; i + 3 <= n; i += 3) {
            if (mb[i] == 0x99 && mb[i + 2])
                kick += mb[i + 1] == 36, snare += mb[i + 1] == 38;
            if ((mb[i] & 0xf0) == 0x90 && (mb[i] & 15) != 9 && (mb[i] & 15) != 4)
                other_ch++;
        }
        int gm_ok = kick > 0 && snare > 0 && !other_ch;
        /* PROB: BRK2's two snares a bar over 16 bars, at 100%, 50% and 5% */
        song.notes_out = NOTES_OFF;
        song.pat.cell[1][ROW_ROLL].on = song.pat.cell[1][ROW_ALT].on = 0;
        int got[3];
        static const int skips[3] = {0, 50, 95};
        for (int k = 0; k < 3; k++) {
            song.pat.skip[1][ROW_HIT] = (uint8_t)skips[k];
            uint32_t t0 = live.trig_count[1];
            engine_set_playing(1);
            live.step = 0;
            while (live.step < 256)
                render_mono(b2, 64);
            engine_set_playing(0);
            got[k] = (int)(live.trig_count[1] - t0);
        }
        song.pat.skip[1][ROW_HIT] = 0;
        int prob_ok = got[0] == 32 && got[1] >= 8 && got[1] <= 24 && got[2] <= 8;
        printf("notes out: OFF none %d; CH 1-5: BRK1 %d of %d hits, the one at 127 %d, the rest at 64 (ACC 50%%) %d, the "
               "bass %d notes each let go before the next %d, the next bar not yet %d; all let go at the stop %d; GM: "
               "kicks %d, snares %d on channel 10 %d; PROB 100%% %d hits, 50%% %d, 5%% %d of 32 (want 1: %d)\n",
               none, ons1, want1, full, soft == want1 - 1, bass_on, bass_pairs, early, let_go, kick, snare, !other_ch,
               got[0], got[1], got[2], ch_ok && early && let_go && gm_ok && prob_ok);
    }
    /* ---- the bass's own riff, edited on the BASS page's RIFF stop: X on a preset's note makes it USER (the
     * preset's notes copied in, that one a semitone up), R2 + Y takes a note out, A on + adds one, Y below the
     * lowest is a rest; it plays its notes and skips its rests; kept in the song, a v0.12 song has none */
    {
        static float b2[64];
        static uint8_t mb[4096];
        song_default();
        engine_init(RATE);
        ui_set_page(PAGE_BASS);
        for (int b = 0; b < BTN_COUNT; b++) /* nothing held from before */
            ui_button(b, 0);
        int *P = song.pat.param[V_BASS];
        int pre = P[S_RIFF], pn = riff_len(pre), p0 = riff_note(pre, 0);
#undef PRESS
#define PRESS(b) (ui_button(b, 1), ui_button(b, 0))
        ui_set_bass_row(0);
        PRESS(BTN_UP); /* from the first param up: the RIFF stop */
        PRESS(BTN_X);
        int made = P[S_RIFF] == riff_user() && song.pat.riff_n == pn && song.pat.riff[0] == p0 + 1;
        for (int k = 1; k < pn; k++)
            made &= song.pat.riff[k] == riff_note(pre, k);
        PRESS(BTN_RIGHT);
        ui_button(BTN_R2, 1);
        PRESS(BTN_Y);
        ui_button(BTN_R2, 0);
        int removed = song.pat.riff_n == pn - 1;
        PRESS(BTN_LEFT), PRESS(BTN_LEFT); /* round to + */
        PRESS(BTN_A);
        int added = song.pat.riff_n == pn && song.pat.riff[pn - 1] == song.pat.riff[pn - 2];
        /* the last one down to a rest: B + Y an octave at a time */
        ui_button(BTN_B, 1);
        for (int k = 0; k < 6; k++)
            PRESS(BTN_Y);
        ui_button(BTN_B, 0);
        int rest = song.pat.riff[pn - 1] == RIFF_REST;
        {
            char path[700];
            ui_draw(fb);
            snprintf(path, sizeof path, "%s/riff.ppm", out);
            write_ppm(path, fb);
        }
        PRESS(BTN_DOWN); /* off the RIFF stop */
        /* played: the bass's notes out on channel 5 follow the riff, the rest none */
        song.notes_out = NOTES_CH;
        midi_notes_step(1e18, mb, sizeof mb);
        uint32_t t0 = live.trig_count[V_BASS];
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 64)
            render_mono(b2, 64);
        engine_set_playing(0);
        int trigs = (int)(live.trig_count[V_BASS] - t0);
        int n = midi_notes_step(1e18, mb, sizeof mb), ons = 0, follows = 1, base = 12 * (P[S_OCT] + 1) + P[S_ROOT];
        for (int i = 0; i + 3 <= n; i += 3)
            if (mb[i] == 0x94 && mb[i + 2]) { /* each the riff's, none the rest's */
                int in = 0;
                for (int k = 0; k < pn - 1; k++)
                    in |= mb[i + 1] == base + song.pat.riff[k];
                follows &= in;
                ons++;
            }
        /* a rest every pn hits */
        int plays = ons > 0 && follows && ons < trigs && ons >= trigs - (trigs + pn - 1) / pn;
        song.notes_out = NOTES_OFF;
        char cp[600];
        snprintf(cp, sizeof cp, "%s/riff.sav", out);
        int8_t want[RIFF_MAX];
        memcpy(want, song.pat.riff, sizeof want);
        song_save(cp);
        song_default();
        int kept = song_load(cp) && song.pat.param[V_BASS][S_RIFF] == riff_user() && song.pat.riff_n == pn &&
                   !memcmp(want, song.pat.riff, (size_t)pn);
        write_old(cp, cp, offsetof(Song, chain_on), 2); /* v0.12 */
        song_default();
        int old = song_load(cp) && !song.pat.riff_n;
        song.notes_out = NOTES_OFF;
#undef PRESS
        printf("riff: made USER from the preset %d, a note out %d, one added %d, a rest %d; plays it, %d notes of %d hits, "
               "the riff's and the rest silent %d; kept %d, a v0.12 song has none %d (want 1: %d)\n",
               made, removed, added, rest, ons, trigs, plays, kept, old, made && removed && added && rest && plays && kept && old);
    }
    /* ---- the one-touch remix (L3 on the Brick Pro): timed as the fill, from
     * the next 16th to the bar line; the pattern plays on, the other channels
     * hit for hit, and the snare channel gains a few flams, ghosts and at most
     * one roll (never more than two flams and three ghosts); again calls it
     * off; it and the fill call each other off; stopped, nothing; R2 + L3
     * still lets the kept groove go. remix.wav: two bars, the remix in the first */
    {
        static float b2[64];
        uint32_t plain[NV], mixed[NV];
        /* a bar as the pattern plays it, then the same bar remixed */
        for (int pass = 0; pass < 2; pass++) {
            song_default();
            engine_init(RATE);
            engine_set_playing(0);
            engine_set_playing(1);
            live.step = 0;
            while (live.step < 15)
                render_mono(b2, 64);
            if (pass)
                ui_l3();
            uint32_t *d = pass ? mixed : plain;
            for (int v = 0; v < NV; v++)
                d[v] = live.trig_count[v];
            while (live.step < 32)
                render_mono(b2, 64);
            for (int v = 0; v < NV; v++)
                d[v] = live.trig_count[v] - d[v];
            engine_set_playing(0);
        }
        int armed_ok = 1, others = 1;
        for (int v = 0; v < NV; v++)
            if (v != 1 && mixed[v] != plain[v])
                others = 0;
        int extra = (int)mixed[1] - (int)plain[1];
        /* many remixes, one a bar: how much they add, and that they add it */
        song_default();
        engine_init(RATE);
        engine_set_playing(0);
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 1)
            render_mono(b2, 64);
        int most_flams = 0, most_ghosts = 0, flams = 0, ghosts = 0, rolls = 0, over = 1, n = 24;
        for (int k = 0; k < n; k++) {
            int from = live.step + 1;
            ui_l3();
            armed_ok &= live.remix_from == from && live.remix_to == (from & ~15) + 16 && live.remix_snare == 1;
            rolls += live.remix_roll >= 0;
            int stop = live.remix_to;
            while (live.step < stop - 1)
                render_mono(b2, 64);
            while (live.remix_to > 0 && live.step < stop + 1)
                render_mono(b2, 64);
            over &= live.remix_to == 0;
            flams += live.remix_flams > 0, ghosts += live.remix_ghosts > 0;
            most_flams = live.remix_flams > most_flams ? live.remix_flams : most_flams;
            most_ghosts = live.remix_ghosts > most_ghosts ? live.remix_ghosts : most_ghosts;
        }
        ui_l3();
        ui_l3();
        int off = live.remix_to == 0;
        ui_l3();
        ui_fill();
        int fill_wins = live.remix_to == 0 && live.fill_to > 0;
        ui_l3();
        int remix_wins = live.fill_to == 0 && live.remix_to > 0;
        engine_set_playing(0);
        int stop_clears = live.remix_to == 0;
        ui_l3();
        int stopped = live.remix_to == 0;
        song.groove_lock = 40;
        ui_button(BTN_R2, 1);
        ui_l3();
        ui_button(BTN_R2, 0);
        int r2_groove = song.groove_lock == 0 && live.remix_to == 0;
        /* to listen to */
        {
            song_default();
            engine_init(RATE);
            engine_set_playing(0);
            engine_set_playing(1);
            live.step = 0;
            int frames = (int)(2 * 16 * RATE * 15.f / song.bpm) / 512 * 512 + 512;
            int16_t *pcm = malloc(sizeof(int16_t) * 2 * frames);
            engine_render(pcm, 512);
            ui_l3();
            for (int done = 512; done < frames; done += 512)
                engine_render(pcm + 2 * done, 512);
            engine_set_playing(0);
            char wp[600];
            snprintf(wp, sizeof wp, "%s/remix.wav", out);
            write_wav(wp, pcm, frames);
            free(pcm);
        }
        int ok = armed_ok && others && extra >= 0 && extra <= 4 && over && most_flams <= 2 && most_ghosts <= 3 &&
                 flams > n / 4 && ghosts > n / 4 && rolls > n / 4 && rolls < n && off && fill_wins && remix_wins &&
                 stop_clears && stopped && r2_groove;
        printf("remix: armed from the next 16th to the bar line %d, the other channels as the pattern %d, snare +%d hits, "
               "over at the bar line %d; %d remixes: flams in %d (most %d), ghosts in %d (most %d), a roll in %d; "
               "again off %d, the fill calls it off %d and it the fill %d, stop clears %d, stopped nothing %d, "
               "R2 + L3 the groove %d (want 1: %d)\n",
               armed_ok, others, extra, over, n, flams, most_flams, ghosts, most_ghosts, rolls, off, fill_wins,
               remix_wins, stop_clears, stopped, r2_groove, ok);
    }
    /* ---- the remix's LENGTH: from the next 16th to the end of so many bars, a new one each bar, over at the last bar
     * line; HALF the bar's second half, as the fill's; called off part of the way; a position from before it ends it;
     * a chain entry's last bars, or all of a shorter entry; saved, and a bar in a song from before it */
    {
        static float b2[64];
        static const int bars[NREMIX_LEN] = {1, 1, 2, 4, 8, 16, 32};
        int spans = 1, anew = 1, over = 1, rolls = 0, max_f = 0, max_g = 0;
        for (int l = 0; l < NREMIX_LEN; l++) {
            song_default();
            engine_init(RATE);
            song.remix_len = (uint8_t)l, song.remix_roll = ROLL_ALWAYS;
            engine_set_playing(0);
            engine_set_playing(1);
            live.step = 0;
            while (live.step < 2)
                render_mono(b2, 64);
            ui_l3();
            int to = 16 * bars[l], seed = live.remix_seed, bar = 0;
            spans &= remix_len_bars(l) == bars[l] && live.remix_to == to && live.remix_from == (l == RLEN_HALF ? 8 : 3);
            while (live.step < to - 1) {
                render_mono(b2, 64);
                if (live.step / 16 != bar) { /* the bar line: another remix, with its own roll in it */
                    bar = live.step / 16;
                    anew &= live.remix_seed != seed && live.remix_roll / 16 == bar;
                    seed = live.remix_seed;
                }
                max_f = live.remix_flams > max_f ? live.remix_flams : max_f;
                max_g = live.remix_ghosts > max_g ? live.remix_ghosts : max_g;
            }
            rolls += bar + 1;
            over &= bar == bars[l] - 1 && live.remix_to == to && engine_step_rgb(to - 1) && !engine_step_rgb(to);
            while (live.step < to)
                render_mono(b2, 64);
            over &= live.remix_to == 0;
            engine_set_playing(0);
        }
        song_default();
        engine_init(RATE);
        song.remix_len = RLEN_32;
        engine_set_playing(0);
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 20)
            render_mono(b2, 64);
        ui_l3();
        while (live.step < 70)
            render_mono(b2, 64);
        int off = live.remix_to == 16 + 512;
        ui_l3();
        off &= live.remix_to == 0;
        ui_l3();
        engine_set_position(0.0);
        int moved = live.remix_to == 0;
        engine_set_playing(0);
        /* a chain of 6 bars and 2, each ending in a 4 bar remix */
        song_default();
        engine_init(RATE);
        song.remix_len = RLEN_4;
        song.chain_n = 2, song.chain_bars[0] = 6, song.chain_bars[1] = 2, song.chain_on = 1;
        song.chain_end[0] = song.chain_end[1] = CHAIN_END_REMIX;
        engine_set_playing(0);
        engine_set_playing(1);
        live.step = 0;
        unsigned in = 0; /* the bars remixed */
        for (int bar = 0; bar < 8; bar++) {
            while (live.step < 16 * bar + 4)
                render_mono(b2, 64);
            in |= (live.remix_to > 0 && engine_step_rgb(live.step) != 0) << bar;
        }
        engine_set_playing(0);
        char rp[600];
        snprintf(rp, sizeof rp, "%s/remixlen.sav", out);
        song.remix_len = RLEN_32;
        song_save(rp), song_default(), song_load(rp);
        int kept = song.remix_len == RLEN_32;
        write_old(rp, rp, offsetof(Song, dd_bars), 5);
        song_load(rp);
        kept &= song.remix_len == RLEN_BAR;
        /* the phrases: 8 bars from a bar line turn in the 4th and the 8th, that one bigger; each style's snare hits in
         * the last beat of a bar inside, of the 4th and of the last; CHOPS fewer cuts inside (its climb at the end) */
        int turns = 1, picks = 1, cuts = 1;
        for (int st = 0; st < NREMIX_STYLE; st++) {
            song_default();
            engine_init(RATE);
            song.remix_len = RLEN_8, song.remix_style = (uint8_t)st;
            engine_set_playing(0);
            engine_set_playing(1);
            live.step = 0;
            while (live.step < 15)
                render_mono(b2, 64);
            ui_l3();
            unsigned beat[9] = {0}, all[9] = {0};
            for (int bar = 1; bar <= 8; bar++) {
                while (live.step < 16 * bar)
                    render_mono(b2, 64);
                turns &= live.remix_turn == (bar == 8 ? 2 : bar == 4);
                unsigned a = 0, b = 0;
                for (int v = 0; v < NBRK; v++)
                    a += v != live.remix_snare && v != live.remix_kick ? live.trig_count[v] : 0;
                while (live.step < 16 * bar + 11)
                    render_mono(b2, 64);
                b = live.trig_count[live.remix_snare];
                while (live.step < 16 * bar + 15)
                    render_mono(b2, 64);
                for (int i = 0; i < 8; i++) /* (into the last 16th, its hit played) */
                    render_mono(b2, 64);
                beat[bar] = live.trig_count[live.remix_snare] - b;
                for (int v = 0; v < NBRK; v++)
                    all[bar] += v != live.remix_snare && v != live.remix_kick ? live.trig_count[v] : 0;
                all[bar] -= a;
            }
            if (st == RST_CHOPS)
                cuts = all[8] > all[4];
            else
                picks &= beat[8] >= 4 && beat[8] >= beat[4] && beat[8] > beat[2];
            printf("remix phrases, %s: the snare's last beat %u %u %u %u %u %u %u %u, the others' hits in the 4th bar %u, the last %u\n",
                   remix_style_name(st), beat[1], beat[2], beat[3], beat[4], beat[5], beat[6], beat[7], beat[8], all[4], all[8]);
            engine_set_playing(0);
        }
        /* each style's 8 bars, from the second, to listen to */
        for (int st = 0; st < NREMIX_STYLE; st++) {
            song_default();
            engine_init(RATE);
            song.remix_len = RLEN_8, song.remix_style = (uint8_t)st;
            engine_set_playing(0);
            engine_set_playing(1);
            int frames = (int)(10 * 16 * RATE * 15.f / song.bpm) / 512 * 512, armed = 0;
            int16_t *pcm = malloc(sizeof(int16_t) * 2 * (size_t)frames);
            for (int done = 0; done < frames; done += 512) {
                if (!armed && live.step == 15)
                    ui_l3(), armed = 1;
                engine_render(pcm + 2 * done, 512);
            }
            engine_set_playing(0);
            char wp[600];
            snprintf(wp, sizeof wp, "%s/remix8-%s.wav", out, remix_style_name(st));
            write_wav(wp, pcm, frames);
            free(pcm);
        }
        /* none set, none played, in the turnarounds too */
        int none = 1;
        song_default();
        engine_init(RATE);
        song.remix_len = RLEN_8, song.remix_flams = -REMIX_FLAMS_DEF, song.remix_ghosts = -REMIX_GHOSTS_DEF, song.remix_roll = ROLL_NEVER;
        engine_set_playing(0);
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 15)
            render_mono(b2, 64);
        ui_l3();
        while (live.step < 143) {
            render_mono(b2, 64);
            none &= !live.remix_flams && !live.remix_ghosts && live.remix_roll < 0;
        }
        engine_set_playing(0);
        int ok = spans && anew && over && max_f <= 4 && max_g <= 5 && off && moved && in == 0xfc && kept && turns && picks && cuts && none;
        printf("remix length: 1/2 to 32 bars %d, each of %d bars its own %d (at most %d flams, %d ghosts), over at the "
               "line %d, off part way %d, a position before it %d, the chain's bars %02x (want fc), saved %d; a turnaround every 4 bars and last %d, "
               "a pickup into it %d, CHOPS climbs out %d, FUNK with none set none %d (want 1: %d)\n",
               spans, rolls, anew, max_f, max_g, over, off, moved, in, kept, turns, picks, cuts, none, ok);
    }
    /* ---- the remix's and the fill's styles and their settings (the SONG page's REMIX and FILL pop-ups): the
     * second bar played plain, or remixed or filled from its first 16th; each setting at 0 plays as before
     * (remix.wav, fill.wav) */
    {
        static float b2[64], mono[2][16 * 2048];
        uint32_t cnt[8][NV];
        int nmono[2] = {0, 0};
        /* k: 0 plain, 1 FUNK (no flams, ghosts or roll), 2 CHOPS, 3 CHOPS keeping 90%, 4 HALF, 5 HALF and the bass,
         * 6 fill DROP with the bass, 7 fill CHOPS without the climb (against the fill CHOPS with it: 8 is k 7's
         * pair, run as k 1 of the second loop) */
        double diff[8] = {0};
        for (int k = 0; k < 8; k++) {
            song_default();
            engine_init(RATE);
            switch (k) {
            case 1: song.remix_flams = -REMIX_FLAMS_DEF, song.remix_ghosts = -REMIX_GHOSTS_DEF, song.remix_roll = ROLL_NEVER; break;
            case 2: song.remix_style = RST_CHOPS; break;
            case 3: song.remix_style = RST_CHOPS, song.remix_keep = 90; break;
            case 4: song.remix_style = RST_HALF; break;
            case 5: song.remix_style = RST_HALF, song.remix_half_bass = 1; break;
            case 6: song.fill_style = FST_DROP, song.fill_drop_bass = 1; break;
            case 7: song.fill_style = FST_CHOPS, song.fill_no_climb = 1; break;
            }
            engine_set_playing(0);
            engine_set_playing(1);
            live.step = 0;
            while (live.step < 15)
                render_mono(b2, 64);
            if (k >= 6)
                ui_fill();
            else if (k)
                ui_l3();
            int n = 0;
            while (live.step < 16) { /* counted after the bar's first 16th, so nothing step 15 rang on into it counts */
                render_mono(b2, 64);
                for (int i = 0; i < 64 && n < 16 * 2048; i++)
                    if (k == 0 || k == 2 || k == 3)
                        mono[k == 0 ? 0 : 1][n++] = b2[i];
                    else
                        n++;
            }
            for (int v = 0; v < NV; v++)
                cnt[k][v] = live.trig_count[v];
            while (live.step < 31) { /* to the bar line, the next bar's one not counted */
                render_mono(b2, 64);
                for (int i = 0; i < 64 && n < 16 * 2048; i++)
                    if (k == 0 || k == 2 || k == 3)
                        mono[k == 0 ? 0 : 1][n++] = b2[i];
                    else
                        n++;
            }
            if (k == 0)
                nmono[0] = n;
            if (k == 2 || k == 3) {
                double d = 0;
                for (int i = 0; i < n && i < nmono[0]; i++)
                    d += fabs(mono[1][i] - mono[0][i]);
                diff[k] = d;
            }
            for (int v = 0; v < NV; v++)
                cnt[k][v] = live.trig_count[v] - cnt[k][v];
            engine_set_playing(0);
        }
        /* the fill CHOPS with its climb, to set against k 7 */
        uint32_t climb[NV];
        {
            song_default();
            engine_init(RATE);
            song.fill_style = FST_CHOPS;
            engine_set_playing(0);
            engine_set_playing(1);
            live.step = 0;
            while (live.step < 15)
                render_mono(b2, 64);
            ui_fill();
            while (live.step < 16)
                render_mono(b2, 64);
            for (int v = 0; v < NV; v++)
                climb[v] = live.trig_count[v];
            while (live.step < 31)
                render_mono(b2, 64);
            for (int v = 0; v < NV; v++)
                climb[v] = live.trig_count[v] - climb[v];
            engine_set_playing(0);
        }
        int brk_plain = 0, brk_half = 0, brk_climb = 0, brk_noclimb = 0;
        for (int v = 0; v < NBRK; v++)
            brk_plain += (int)cnt[0][v], brk_half += (int)cnt[4][v], brk_climb += (int)climb[v], brk_noclimb += (int)cnt[7][v];
        /* FUNK with none of each, many remixes: none played; with a roll ALWAYS and up to 6 flams, a roll in each */
        int most_flams = 0, most_ghosts = 0, rolls0 = 0, rolls1 = 0, nr = 12;
        for (int pass = 0; pass < 2; pass++) {
            song_default();
            engine_init(RATE);
            if (pass)
                song.remix_roll = ROLL_ALWAYS, song.remix_flams = REMIX_FLAMS_MAX - REMIX_FLAMS_DEF;
            else
                song.remix_flams = -REMIX_FLAMS_DEF, song.remix_ghosts = -REMIX_GHOSTS_DEF, song.remix_roll = ROLL_NEVER;
            engine_set_playing(0);
            engine_set_playing(1);
            live.step = 0;
            while (live.step < 1)
                render_mono(b2, 64);
            for (int k = 0; k < nr; k++) {
                ui_l3();
                if (pass)
                    rolls1 += live.remix_roll >= 0;
                else
                    rolls0 += live.remix_roll >= 0;
                int stop = live.remix_to;
                while (live.step < stop + 1)
                    render_mono(b2, 64);
                if (!pass) {
                    most_flams = live.remix_flams > most_flams ? live.remix_flams : most_flams;
                    most_ghosts = live.remix_ghosts > most_ghosts ? live.remix_ghosts : most_ghosts;
                }
            }
            engine_set_playing(0);
        }
        /* the fill's SHAPE 3, every time */
        song_default();
        engine_init(RATE);
        song.fill_shape = 3;
        engine_set_playing(0);
        engine_set_playing(1);
        live.step = 0;
        int shape3 = 1;
        for (int k = 0; k < 4; k++) {
            while (live.step < 16 * k + 1)
                render_mono(b2, 64);
            ui_fill();
            shape3 &= live.fill_shape == 2;
            while (live.step < 16 * k + 16)
                render_mono(b2, 64);
        }
        engine_set_playing(0);
        int funk_ok = most_flams == 0 && most_ghosts == 0 && rolls0 == 0 && rolls1 == nr;
        int chops_ok = cnt[2][0] == cnt[0][0] && cnt[2][1] == cnt[0][1] && diff[2] > 0 && diff[3] < diff[2];
        int half_ok = brk_half < brk_plain && cnt[4][V_BASS] == cnt[0][V_BASS] && cnt[5][V_BASS] < cnt[0][V_BASS];
        int drop_ok = cnt[6][V_BASS] == 0 && cnt[0][V_BASS] > 0;
        int climb_ok = brk_noclimb < brk_climb;
        printf("remix styles: FUNK none of each: flams %d ghosts %d rolls %d, a roll ALWAYS %d of %d; CHOPS the kick and "
               "snare as the pattern, the rest cut up %d, keeping 90%% nearer the pattern %d; HALF breaks %d hits of %d, "
               "the bass as set %d, in half time too %d; the fill: SHAPE 3 each time %d, DROP the bass too %d, CHOPS "
               "without the climb %d hits of %d (want 1: %d)\n",
               most_flams, most_ghosts, rolls0, rolls1, nr, diff[2] > 0, diff[3] < diff[2], brk_half, brk_plain,
               cnt[4][V_BASS] == cnt[0][V_BASS], cnt[5][V_BASS] < cnt[0][V_BASS], shape3, drop_ok, brk_noclimb, brk_climb,
               funk_ok && chops_ok && half_ok && shape3 && drop_ok && climb_ok);
    }
    /* ---- the groove's feel on the SONG page's GROOVE row: SWING delays the
     * 16ths between the 8ths (75%: half a 16th) and leaves the rest on the
     * grid; BREATH softens all but the beats, swells into the fourth bar and
     * leans the off-beat hits a little late; at 0 nothing moves (session.wav);
     * X / Y / A on the row change them; a slot keeps them; R2 + B lets go */
    {
        static float b1[1];
        int delay[16];
        song_default();
        song.swing = 25;
        Cell *c = &song.pat.cell[0][ROW_HIT];
        c->on = 1, c->hits = 16, c->steps = 16, c->rot = 0;
        song.pat.cell[0][ROW_ROLL].on = song.pat.cell[0][ROW_ALT].on = 0;
        engine_init(RATE);
        engine_set_playing(0);
        engine_set_playing(1);
        live.step = -1;
        int at = 0, step_at = 0, cur = -1;
        uint32_t t = live.trig_count[0];
        for (int i = 0; i < 16; i++)
            delay[i] = -1;
        while (cur < 16 && at < RATE * 4) {
            render_mono(b1, 1);
            at++;
            if (live.step != cur)
                cur = live.step, step_at = at;
            if (live.trig_count[0] != t) {
                t = live.trig_count[0];
                if (cur >= 0 && cur < 16 && delay[cur] < 0)
                    delay[cur] = at - step_at;
            }
        }
        engine_set_playing(0);
        float sps = RATE * 15.f / song.bpm;
        int swing_ok = 1;
        for (int i = 0; i < 16; i++)
            swing_ok &= i & 1 ? abs(delay[i] - (int)(0.5f * sps)) <= 2 : delay[i] == 0;
        /* breath */
        song.swing = 0;
        song.breath = 0;
        int flat = 1;
        for (int st = 0; st < 64; st++)
            flat &= engine_step_gain(st) == 1.f;
        song.breath = 100;
        /* in the fourth bar the beat is full, the 8th offbeat softer, the 16th between softer still;
         * the same step in the first bar softer than in the fourth */
        int shape = engine_step_gain(48) == 1.f && engine_step_gain(50) < 1.f &&
                    engine_step_gain(49) < engine_step_gain(50) && engine_step_gain(1) < engine_step_gain(49);
        engine_init(RATE);
        engine_set_playing(1);
        live.step = -1;
        at = 0, cur = -1, t = live.trig_count[0];
        int lean = -1, beat = -1;
        while (cur < 3 && at < RATE) {
            render_mono(b1, 1);
            at++;
            if (live.step != cur)
                cur = live.step, step_at = at;
            if (live.trig_count[0] != t) {
                t = live.trig_count[0];
                if (cur == 0 && beat < 0)
                    beat = at - step_at;
                if (cur == 2 && lean < 0)
                    lean = at - step_at;
            }
        }
        engine_set_playing(0);
        int lean_ok = beat == 0 && lean >= 0 && lean <= (int)(0.06f * sps) + 1;
        song.breath = 0;
        /* the GROOVE row: from SWITCH / SONG up one row, right to SWING */
        ui_set_page(PAGE_SONG);
        ui_set_song_row(SG_SONG);
        ui_button(BTN_UP, 1), ui_button(BTN_UP, 0); /* from SETUP back up to ARRANGE's GROOVE row */
        ui_button(BTN_RIGHT, 1), ui_button(BTN_RIGHT, 0);
        ui_button(BTN_RIGHT, 1), ui_button(BTN_RIGHT, 0);
        ui_button(BTN_X, 1), ui_button(BTN_X, 0);
        int row_swing = song.swing == 1;
        ui_button(BTN_RIGHT, 1), ui_button(BTN_RIGHT, 0);
        for (int k = 0; k < 3; k++)
            ui_button(BTN_X, 1), ui_button(BTN_X, 0);
        int row_breath = song.breath == 3;
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        row_breath &= song.breath == 0;
        song.swing = 8, song.breath = 40;
        ui_draw(fb);
        char gp[600];
        snprintf(gp, sizeof gp, "%s/groove_row.ppm", out);
        write_ppm(gp, fb);
        slot_save(4);
        song.swing = song.breath = 0;
        slot_load(4);
        int slot = song.swing == 8 && song.breath == 40;
        ui_button(BTN_R2, 1);
        ui_button(BTN_B, 1), ui_button(BTN_B, 0);
        ui_button(BTN_R2, 0);
        int cleared = !song.swing && !song.breath;
        ui_set_page(PAGE_PATTERN);
        printf("feel: swing 75%% delays the 16ths between the 8ths half a 16th, the rest on the grid %d; breath 0 flat %d, "
               "beats full, offbeats softer, the phrase swelling %d, a lean of %d frames, the beat on time %d; the GROOVE "
               "row: swing %d, breath %d; a slot keeps them %d; R2+B lets go %d (want 1: %d)\n",
               swing_ok, flat, shape, lean, lean_ok, row_swing, row_breath, slot, cleared,
               swing_ok && flat && shape && lean_ok && row_swing && row_breath && slot && cleared);
    }
    /* ---- R2 + R3 (the Brick Pro): every break channel's LENGTH to 20%, the
     * bass untouched, no fill; R3 alone still plays the fill */
    {
        static float b2[64];
        song_default();
        engine_init(RATE);
        int bass_len = song.pat.param[V_BASS][S_LEN];
        engine_set_playing(0);
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 2)
            render_mono(b2, 64);
        ui_button(BTN_R2, 1);
        ui_r3();
        ui_button(BTN_R2, 0);
        int all = 1;
        for (int v = 0; v < NBRK; v++)
            all &= song.pat.param[v][B_LEN] == 20;
        int bass = song.pat.param[V_BASS][S_LEN] == bass_len, no_fill = live.fill_to == 0;
        ui_r3();
        int fill = live.fill_to > 0;
        engine_set_playing(0);
        ui_button(BTN_R2, 1);
        ui_r3(); /* back, so the next press shortens */
        ui_button(BTN_R2, 0);
        /* again: back to how they were, but a length changed in between stays */
        int was[NBRK];
        song_default();
        for (int v = 0; v < NBRK; v++)
            song.pat.param[v][B_LEN] = was[v] = 50 + 10 * v;
        ui_button(BTN_R2, 1);
        ui_r3();
        song.pat.param[2][B_LEN] = 70; /* changed by hand meanwhile */
        ui_r3();
        ui_button(BTN_R2, 0);
        int back = song.pat.param[0][B_LEN] == was[0] && song.pat.param[1][B_LEN] == was[1] &&
                   song.pat.param[2][B_LEN] == 70 && song.pat.param[3][B_LEN] == was[3];
        ui_button(BTN_R2, 1);
        ui_r3();
        int again = song.pat.param[0][B_LEN] == 20; /* and the next press shortens again */
        ui_r3();
        ui_button(BTN_R2, 0);
        printf("r2+r3: every break channel's length 20%% %d, the bass untouched %d, no fill %d; R3 alone fills %d; "
               "again back to how they were %d (one changed meanwhile kept), then short again %d (want 1: %d)\n",
               all, bass, no_fill, fill, back, again, all && bass && no_fill && fill && back && again);
    }
    /* ---- the SONG page's MIDI setting: AUTO follows a clock coming in and
     * sends one, SEND only sends (and ignores one coming in), FOLLOW only
     * follows, OFF neither; the setting cycles on the page with X */
    {
        static int16_t pcm[2048 * 2];
        const uint8_t start = 0xfa, stop = 0xfc, tick = 0xf8;
        int got[NMIDIMODE][2], ok = 1;
        static const int want[NMIDIMODE][2] = {{1, 1}, {0, 1}, {1, 0}, {0, 0}}; /* follows, sends */
        for (int m = 0; m < NMIDIMODE; m++) {
            song_default();
            song.midi_mode = (uint8_t)m;
            engine_init(RATE);
            engine_set_playing(0);
            midi_reset();
            midi_set_latency(0.f);
            uint64_t t = 1000000;
            midi_feed(&start, 1, t);
            for (int i = 0; i < 48; i++) {
                t += 20833;
                midi_feed(&tick, 1, t);
                engine_render(pcm, 1000);
            }
            got[m][0] = midi_following() && live.playing;
            midi_feed(&stop, 1, t);
            engine_set_playing(0);
            midi_reset();
            engine_set_playing(1);
            uint8_t out[64];
            int ticks = 0;
            for (int i = 0; i < 100; i++) {
                engine_render(pcm, RATE / 100);
                t += 10000;
                int n = midi_clock_step(t, out, sizeof out);
                for (int k = 0; k < n; k++)
                    ticks += out[k] == 0xf8;
            }
            engine_set_playing(0);
            midi_clock_step(t + 10000, out, sizeof out);
            got[m][1] = ticks > 0;
            ok &= got[m][0] == want[m][0] && got[m][1] == want[m][1];
        }
        midi_reset();
        /* on the page: the last row's third setting */
        song_default();
        ui_set_page(PAGE_SONG);
        ui_set_song_row(SG_MIDI);
        ui_button(BTN_X, 1), ui_button(BTN_X, 0);
        int page = song.midi_mode == MIDI_SEND;
        ui_draw(fb);
        char mp[600];
        snprintf(mp, sizeof mp, "%s/midi_row.ppm", out);
        write_ppm(mp, fb);
        /* A on MIDI: the MIDI pop-up, the notes out and the clock out; X there turns the notes on, down and X the
         * clock out; B closes it */
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        int opened = songpop_is_open();
        ui_button(BTN_X, 1), ui_button(BTN_X, 0);
        int notes = song.notes_out == NOTES_CH;
        ui_button(BTN_DOWN, 1), ui_button(BTN_DOWN, 0);
        ui_button(BTN_X, 1), ui_button(BTN_X, 0);
        int clk = song.out_mode == OUT_MONO_CLOCK && song.midi_mode == MIDI_SEND;
        ui_draw(fb);
        snprintf(mp, sizeof mp, "%s/midipop.ppm", out);
        write_ppm(mp, fb);
        ui_button(BTN_B, 1), ui_button(BTN_B, 0);
        int popup = opened && notes && clk && !songpop_is_open();
        song.notes_out = NOTES_OFF;
        song.out_mode = 0;
        song.midi_mode = MIDI_AUTO;
        ui_set_page(PAGE_PATTERN);
        printf("midi modes (follows, sends): AUTO %d %d, SEND %d %d, FOLLOW %d %d, OFF %d %d; set on the SONG page %d; "
               "the MIDI pop-up (notes out, clock out) %d (want 1: %d)\n",
               got[0][0], got[0][1], got[1][0], got[1][1], got[2][0], got[2][1], got[3][0], got[3][1], page, popup,
               ok && page && popup);
    }
    /* ---- the SONG page's FILL and REMIX pop-ups (A on the FILL row's two), each its style's own settings, from
     * where the midi modes test left the page (the last row, MIDI); and the CCs for the fill, the remix, the
     * chain, the accents and the chances */
    {
        static float b2[64];
#define PRESS(b) (ui_button(b, 1), ui_button(b, 0))
        song_default();
        engine_init(RATE);
        ui_set_page(PAGE_SONG);
        ui_set_song_row(SG_FILL);
        ui_button(BTN_B, 1), PRESS(BTN_START), ui_button(BTN_B, 0); /* B + START: its pop-up */
        int fill_open = songpop_is_open();
        PRESS(BTN_DOWN), PRESS(BTN_X); /* STYLE: CHOPS, and with it its SHAPE and CLIMB */
        PRESS(BTN_DOWN), PRESS(BTN_X); /* SHAPE 1 */
        PRESS(BTN_DOWN), PRESS(BTN_X); /* CLIMB OFF */
        int fill_set = song.fill_style == FST_CHOPS && song.fill_shape == 1 && song.fill_no_climb == 1;
        char pp[700];
        ui_draw(fb);
        snprintf(pp, sizeof pp, "%s/fillpop.ppm", out);
        write_ppm(pp, fb);
        PRESS(BTN_B);
        int fill_closed = !songpop_is_open();
        PRESS(BTN_RIGHT), ui_button(BTN_B, 1), PRESS(BTN_START), ui_button(BTN_B, 0); /* REMIX */
        int remix_open = songpop_is_open();
        PRESS(BTN_X);
        int len_set = song.remix_len == RLEN_2;
        for (int i = 0; i < 4; i++)
            PRESS(BTN_X);
        len_set &= song.remix_len == RLEN_32;
        PRESS(BTN_X); /* round to the shortest */
        len_set &= song.remix_len == RLEN_HALF;
        PRESS(BTN_Y); /* 32 bars */
        PRESS(BTN_DOWN), PRESS(BTN_X);  /* STYLE: CHOPS, and its CUT UP */
        PRESS(BTN_DOWN), PRESS(BTN_Y); /* 90% of the hits cut up */
        int remix_set = len_set && song.remix_len == RLEN_32 && song.remix_style == RST_CHOPS && song.remix_keep == 10 && song.fill_style == FST_CHOPS;
        PRESS(BTN_X), PRESS(BTN_UP), PRESS(BTN_Y);              /* back to 100%, then FUNK: FLAMS .. ROLL */
        PRESS(BTN_DOWN), PRESS(BTN_X);                            /* up to 3 flams */
        remix_set &= song.remix_style == RST_FUNK && song.remix_keep == 0 && song.remix_flams == 1;
        ui_draw(fb);
        snprintf(pp, sizeof pp, "%s/remixpop.ppm", out);
        write_ppm(pp, fb);
        PRESS(BTN_A);
        int remix_closed = !songpop_is_open();
        PRESS(BTN_LEFT), PRESS(BTN_DOWN), PRESS(BTN_DOWN), PRESS(BTN_DOWN); /* back to the last row */
        int pops = fill_open && fill_set && fill_closed && remix_open && remix_set && remix_closed;
        /* the CCs */
        song_default();
        engine_init(RATE);
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 2)
            render_mono(b2, 64);
        ui_midi_cc(0, 3, 127);
        int fill_cc = live.fill_to > 0;
        ui_midi_cc(0, 3, 127); /* still held: nothing */
        fill_cc &= live.fill_to > 0;
        ui_midi_cc(0, 3, 0), ui_midi_cc(0, 3, 127); /* pressed again: off */
        fill_cc &= live.fill_to == 0;
        ui_midi_cc(0, 9, 127), ui_midi_cc(0, 119, 40);
        fill_cc &= song.fill_len == FILL_2BARS && song.fill_style == FST_CHOPS;
        ui_midi_cc(0, 82, 50), ui_midi_cc(0, 81, 127);
        int remix_cc = song.remix_style == RST_HALF && live.remix_to > 0 && live.remix_style == RST_HALF;
        ui_midi_cc(0, 2, 30); /* BREAK 2 */
        ui_midi_cc(0, 75, 127), ui_midi_cc(0, 76, 0), ui_midi_cc(0, 77, 0), ui_midi_cc(0, 79, 127);
        int acc_cc = song.pat.acc[1].on && song.pat.acc_depth[1] == 0 && song.pat.skip[1][ROW_HIT] == 95 &&
                     song.pat.skip[1][ROW_ALT] == 0;
        ui_midi_cc(0, 80, 127);
        int chain_cc = !song.chain_on; /* none to play */
        song.chain_n = 1, song.chain_slot[0] = 0, song.chain_bars[0] = 1;
        ui_midi_cc(0, 80, 127);
        chain_cc &= song.chain_on;
        ui_midi_cc(0, 80, 0);
        chain_cc &= !song.chain_on;
        engine_set_playing(0);
        ui_midi_cc(0, 2, 0);
        song_default();
        ui_set_page(PAGE_PATTERN);
#undef PRESS
        printf("fill and remix pop-ups: FILL opens %d, its style and settings %d, closes %d; REMIX opens %d, its style "
               "and settings %d, closes %d; CCs: the fill %d, the remix %d, accents and chances %d, the chain %d "
               "(want 1: %d)\n",
               fill_open, fill_set, fill_closed, remix_open, remix_set, remix_closed, fill_cc, remix_cc, acc_cc, chain_cc,
               pops && fill_cc && remix_cc && acc_cc && chain_cc);
    }
    /* ---- undo and redo on every page (src/ui_undo.c): R2 + SELECT undoes, R2 + START redoes; a press that
     * changes nothing, or only the mutes and solos, is no edit; an edit of a pattern that has switched since leaves
     * the playing one alone */
    {
#define TAP(b) (ui_button(b, 1), ui_button(b, 0))
#define WITH(h, b) (ui_button(h, 1), TAP(b), ui_button(h, 0))
        song_default();
        engine_init(RATE);
        engine_set_playing(0);
        undo_forget();
        ui_set_page(PAGE_PATTERN);
        pattern_set_channel(0); /* (the channel follows you between the pages: the last test's was the bass) */
        for (int r = 0; r < NROW; r++) /* hits to take away, whichever cell the page is on */
            song.pat.cell[0][r].on = 1, song.pat.cell[0][r].hits = 6;
        song.pat.acc[0].on = 1, song.pat.acc[0].hits = 6;
        static Song s0, s1, s2;
        s0 = song;
        TAP(BTN_Y); /* fewer hits */
        s1 = song;
        TAP(BTN_Y);
        s2 = song;
        int edits = undo_count(0) == 2 && memcmp(&s1, &s0, sizeof s0) && memcmp(&s2, &s1, sizeof s1);
        WITH(BTN_R2, BTN_SELECT);
        int back1 = !memcmp(&song, &s1, sizeof song);
        WITH(BTN_R2, BTN_SELECT);
        int back0 = !memcmp(&song, &s0, sizeof song);
        WITH(BTN_R2, BTN_START);
        int redo = !memcmp(&song, &s1, sizeof song) && undo_count(1) == 1 && !live.playing;
        /* the mixer's mutes are no edit: a mute on the MIX page leaves the history as it was */
        int n = undo_count(0);
        ui_set_page(PAGE_MIX);
        TAP(BTN_B);
        int mute_kept = undo_count(0) == n;
        TAP(BTN_B);
        /* other pages: the MIX page's master, then undone */
        ui_set_page(PAGE_SONG);
        ui_set_song_row(SG_TEMPO);
        float bpm = song.bpm;
        TAP(BTN_X);
        int tempo = song.bpm != bpm;
        WITH(BTN_R2, BTN_SELECT);
        tempo &= song.bpm == bpm;
        /* an edit, then the pattern switches: undone, the pattern playing stays */
        ui_set_page(PAGE_PATTERN);
        slot_save(3);
        TAP(BTN_X);
        static Pattern edited;
        edited = song.pat;
        song.pat.param[0][B_PITCH] = 3, slot_save(4);
        song.pat = edited;
        slot_load(4);
        static Pattern loaded;
        loaded = song.pat;
        WITH(BTN_R2, BTN_SELECT);
        int gone = !memcmp(&song.pat, &loaded, sizeof loaded);
        /* MIDI: a knob turned (CC 85, the tempo) is one edit, undone whole; CC 83 (mutate) undone */
        undo_forget();
        bpm = song.bpm;
        for (int v = 40; v <= 90; v += 5)
            ui_midi_cc(0, 85, v);
        int knob = undo_count(0) == 1 && song.bpm != bpm;
        WITH(BTN_R2, BTN_SELECT);
        knob &= song.bpm == bpm;
        static Pattern pm;
        pm = song.pat;
        ui_midi_cc(0, 83, 127), ui_midi_cc(0, 83, 0);
        int cc_mut = memcmp(&song.pat, &pm, sizeof pm) != 0;
        WITH(BTN_R2, BTN_SELECT);
        cc_mut &= !memcmp(&song.pat, &pm, sizeof pm);
        /* another song switched in: the history goes */
        TAP(BTN_X);
        live.songs_loaded++;
        ui_tick(0);
        int switched = undo_count(0) == 0;
        printf("undo: two edits %d; undone one by one %d %d; redone %d; a mute no edit %d; the tempo undone %d; "
               "a pattern gone by left alone %d; a knob one edit %d, a CC's mutate %d; forgotten with a new song %d "
               "(want 1: %d)\n",
               edits, back1, back0, redo, mute_kept, tempo, gone, knob, cc_mut, switched,
               edits && back1 && back0 && redo && mute_kept && tempo && gone && knob && cc_mut && switched);
    }
    /* ---- a chain entry ending in the fill or the remix: armed in the entry's last bar, over at its end */
    {
        static float b2[64];
        song_default();
        engine_init(RATE);
        slot_save(0), slot_save(1);
        song.chain_on = 1, song.chain_n = 2;
        song.chain_slot[0] = 0, song.chain_slot[1] = 1;
        song.chain_bars[0] = 2, song.chain_bars[1] = 2;
        song.chain_end[0] = CHAIN_END_FILL, song.chain_end[1] = CHAIN_END_REMIX;
        engine_set_playing(0);
        engine_set_playing(1);
        live.step = 0;
        int fill_ok = 0, fill_bad = 0, remix_ok = 0, remix_bad = 0;
        while (live.step < 64) {
            render_mono(b2, 64);
            if (live.fill_to > 0) {
                fill_ok |= live.fill_from >= 16 && live.fill_to == 32;
                fill_bad |= live.step < 16 || live.fill_to != 32;
            }
            if (live.remix_to > 0) {
                remix_ok |= live.remix_from >= 48 && live.remix_to == 64;
                remix_bad |= live.step < 48 || live.remix_to != 64;
            }
        }
        engine_set_playing(0);
        /* off: neither */
        song.chain_end[0] = song.chain_end[1] = CHAIN_END_NONE;
        engine_set_playing(1);
        live.step = 0;
        int none = 1;
        while (live.step < 64) {
            render_mono(b2, 64);
            none &= live.fill_to == 0 && live.remix_to == 0;
        }
        engine_set_playing(0);
        /* a 2BARS fill on an entry of one bar: a bar's fill there, into the next on time */
        song.fill_len = FILL_2BARS;
        song.chain_bars[0] = song.chain_bars[1] = 1;
        song.chain_end[0] = CHAIN_END_FILL;
        engine_set_playing(1);
        live.step = 0;
        int one_bar = 0, one_bad = 0;
        while (live.step < 32) {
            render_mono(b2, 64);
            if (live.fill_to > 0 && live.step < 32) { /* the chain round again at 32 */
                one_bar |= live.fill_to == 16;
                one_bad |= live.fill_to != 16;
            }
        }
        engine_set_playing(0);
        song.fill_len = FILL_BAR;
        printf("chain endings: the fill in entry 1's last bar %d, the remix in entry 2's %d, none before %d; "
               "off: neither %d; 2BARS on a bar's entry, into the next on time %d (want 1: %d)\n",
               fill_ok, remix_ok, !fill_bad && !remix_bad, none, one_bar && !one_bad,
               fill_ok && remix_ok && !fill_bad && !remix_bad && none && one_bar && !one_bad);
    }
    /* ---- the fill's ROLL-UP and TAPE, the remix's DUB, SWAP and REVERSE: each plays its bar differently from the
     * pattern, and as it says */
    {
        static float b2[64], mono[7][16 * 2048];
        uint32_t cnt[7][NV];
        int nn[7] = {0};
        int tape_seen = 0, sw_k = -1, sw_s = -1;
        /* k 6: the pattern with the kick and snare channels' cells traded by hand, what SWAP should play */
        for (int k = 0; k < 7; k++) {
            song_default();
            engine_init(RATE);
            for (int v = 0; v < NV; v++)
                for (int r = 0; r < NROW; r++)
                    song.pat.skip[v][r] = 0;
            /* the break channels told apart by their hits a bar */
            for (int v = 0; v < NBRK; v++) {
                static const uint8_t hits[NBRK] = {5, 2, 3, 6};
                Cell *c = &song.pat.cell[v][ROW_HIT];
                c->on = 1, c->hits = hits[v], c->steps = 16, c->rot = (uint8_t)v;
                song.pat.param[v][B_MODE] = MODE_FIX; /* every hit a new slice, counted */
                song.pat.cell[v][ROW_ROLL].on = song.pat.cell[v][ROW_ALT].on = 0;
            }
            switch (k) {
            case 1: song.fill_style = FST_ROLL, song.fill_roll_rate = 1; break;
            case 2: song.fill_style = FST_TAPE, song.fill_tape = 2; break;
            case 3: song.remix_style = RST_DUB; break;
            case 4: song.remix_style = RST_SWAP; break;
            case 5: song.remix_style = RST_REV; break;
            case 6:
                if (sw_k >= 0 && sw_s >= 0) {
                    Cell t[NROW];
                    memcpy(t, song.pat.cell[sw_k], sizeof t);
                    memcpy(song.pat.cell[sw_k], song.pat.cell[sw_s], sizeof t);
                    memcpy(song.pat.cell[sw_s], t, sizeof t);
                }
                break;
            }
            engine_set_playing(0);
            engine_set_playing(1);
            live.step = 0;
            while (live.step < 15)
                render_mono(b2, 64);
            if (k == 1 || k == 2)
                ui_fill();
            else if (k && k < 6)
                ui_l3();
            while (live.step < 16)
                render_mono(b2, 64);
            if (k == 4)
                sw_k = live.remix_kick, sw_s = live.remix_snare;
            for (int v = 0; v < NV; v++)
                cnt[k][v] = live.trig_count[v];
            int n = 0;
            uint32_t before[NV]; /* the counts before the frame the next bar's one rang in: that one not counted */
            while (live.step < 32) {
                memcpy(before, (const void *)live.trig_count, sizeof before);
                render_mono(b2, 1);
                tape_seen |= k == 2 && live.tape > 0;
                if (n < 16 * 2048)
                    mono[k][n++] = b2[0];
            }
            nn[k] = n;
            for (int v = 0; v < NV; v++)
                cnt[k][v] = before[v] - cnt[k][v];
            engine_set_playing(0);
        }
        int differs = 1, finite = 1;
        for (int k = 1; k < 6; k++) {
            double d = 0;
            for (int i = 0; i < nn[k] && i < nn[0]; i++) {
                d += fabs(mono[k][i] - mono[0][i]);
                finite &= isfinite(mono[k][i]);
            }
            differs &= d > 1.0;
        }
        /* ROLL-UP in 32nds: two hits a step on the snare channel; TAPE: quieter at the end of the bar */
        int sn = -1, kk = -1;
        uint32_t most = 0;
        for (int v = 0; v < NBRK; v++)
            if (cnt[1][v] > most)
                most = cnt[1][v], sn = v;
        int roll = most >= 15 && most > cnt[0][sn]; /* every step of the bar after the first counted */
        double e_end = 0, e_plain = 0;
        for (int i = nn[2] - 4000; i < nn[2]; i++)
            e_end += fabs(mono[2][i]), e_plain += fabs(mono[0][i]);
        int tape = tape_seen && e_end < e_plain;
        /* SWAP: the two channels it traded play each other's number of hits */
        int swap = sw_k >= 0 && sw_s >= 0 && cnt[0][sw_k] != cnt[0][sw_s] && cnt[4][sw_k] == cnt[6][sw_k] &&
                   cnt[4][sw_s] == cnt[6][sw_s];
        kk = sw_k;
        printf("more styles: each plays its bar differently %d, finite %d; ROLL-UP every step: %d hits on BRK%d %d; TAPE "
               "winds down %d; SWAP trades the kick and snare %d (want 1: %d)\n",
               differs, finite, most, sn + 1, roll, tape, swap, differs && finite && roll && tape && swap);
        (void)kk;
    }
    /* ---- mutate: L2 + SELECT changes a few things, R2 + SELECT takes them back */
    {
        song_default();
        undo_forget();
        ui_set_page(PAGE_PATTERN);
        static Pattern p0;
        p0 = song.pat;
        WITH(BTN_L2, BTN_SELECT);
        int changed = memcmp(&song.pat, &p0, sizeof p0) != 0;
        int nfill = live.fill_to == 0;
        int ndiff = 0;
        for (size_t i = 0; i < sizeof p0; i++)
            ndiff += ((uint8_t *)&song.pat)[i] != ((uint8_t *)&p0)[i];
        WITH(BTN_R2, BTN_SELECT);
        int back = !memcmp(&song.pat, &p0, sizeof p0);
        printf("mutate: changed %d (%d bytes), no fill %d, undone %d (want 1: %d)\n", changed, ndiff, nfill, back,
               changed && ndiff <= 64 && nfill && back);
    }
    /* ---- a riff played in from MIDI: channel 5 notes on the BASS page's RIFF stop write it, note by note */
    {
        song_default();
        ui_set_page(PAGE_BASS);
        ui_set_bass_row(-1);
        const int *P = song.pat.param[V_BASS];
        int base = 12 * (P[S_OCT] + 1) + P[S_ROOT];
        song.pat.param[V_BASS][S_RIFF] = riff_user();
        song.pat.riff_n = 0;
        int took = ui_midi_note(base + 3) && ui_midi_note(base + 7) && ui_midi_note(base - 2 + 48);
        int riff = song.pat.riff_n == 3 && song.pat.riff[0] == 3 && song.pat.riff[1] == 7 &&
                   song.pat.riff[2] == 22 && song.pat.param[V_BASS][S_RIFF] == riff_user();
        ui_set_bass_row(0);
        int not_here = !ui_midi_note(base);
        ui_set_page(PAGE_PATTERN);
        int other = !ui_midi_note(base);
        printf("riff from keys: taken %d, the notes in order, folded by octaves %d; elsewhere not %d %d (want 1: %d)\n",
               took, riff, not_here, other, took && riff && not_here && other);
    }
    /* ---- copy a channel (B + A on the PATTERN page) and paste it (B + SELECT): on a break all of it, on the bass
     * the cells only, into a slot on the channel it came from; undone like any edit */
    {
        song_default();
        undo_forget();
        ui_set_page(PAGE_PATTERN);
        while (pattern_channel() != 0)
            TAP(BTN_DOWN);
        Cell *c = &song.pat.cell[0][ROW_HIT];
        c->on = 1, c->hits = 7, c->steps = 13, c->rot = 2;
        song.pat.param[0][B_PITCH] = 5;
        WITH(BTN_B, BTN_L1); /* copied */
        TAP(BTN_DOWN);
        WITH(BTN_B, BTN_R1);
        int brk = !memcmp(&song.pat.cell[1], &song.pat.cell[0], sizeof song.pat.cell[0]) &&
                  song.pat.param[1][B_PITCH] == 5;
        while (pattern_channel() != V_BASS)
            TAP(BTN_DOWN);
        static int bp[NP];
        memcpy(bp, song.pat.param[V_BASS], sizeof bp);
        WITH(BTN_B, BTN_R1);
        int bass = !memcmp(&song.pat.cell[V_BASS], &song.pat.cell[0], sizeof song.pat.cell[0]) &&
                   !memcmp(bp, song.pat.param[V_BASS], sizeof bp);
        WITH(BTN_R2, BTN_SELECT);
        int undone = memcmp(&song.pat.cell[V_BASS], &song.pat.cell[0], sizeof song.pat.cell[0]) != 0;
        ui_set_page(PAGE_SONG);
        ui_set_song_row(6);
        *song_slot_used(&song, 6) = 0;
        WITH(BTN_B, BTN_R1);
        int slot = *song_slot_used(&song, 6) && song_slot(&song, 6)->cell[0][ROW_HIT].hits == 7;
        /* on the CHOP page too: BRK3's onto BRK4 */
        ui_set_page(PAGE_CHOP);
        ui_set_chop_row(0);
        ui_set_chop_channel(2);
        song.pat.param[2][B_SLICE] = 9;
        WITH(BTN_B, BTN_L1);
        ui_set_chop_channel(3);
        WITH(BTN_B, BTN_R1);
        int chop = song.pat.param[3][B_SLICE] == 9;
        /* B + SELECT on PATTERN: a new rhythm for the cell picked (only it); B + A: the pattern kept in the slot playing */
        ui_set_page(PAGE_PATTERN);
        while (pattern_channel() != 0)
            TAP(BTN_DOWN);
        Pattern pre = song.pat;
        int rolled = 0;
        for (int k = 0; k < 8 && !rolled; k++) {
            WITH(BTN_B, BTN_SELECT);
            rolled = memcmp(song.pat.cell[0], pre.cell[0], sizeof pre.cell[0]) != 0;
        }
        rolled &= !memcmp(song.pat.cell[1], pre.cell[1], sizeof pre.cell[1]) && !song.pat.mute[0];
        live.cur_slot = 3;
        WITH(BTN_B, BTN_A);
        int kept = *song_slot_used(&song, 3) && !memcmp(song_slot(&song, 3)->cell, song.pat.cell, sizeof song.pat.cell);
        live.cur_slot = -1;
        ui_set_page(PAGE_SONG);
        ui_draw(fb);
        printf("copy and paste: a break whole %d, the bass its cells %d, undone %d, into an empty slot %d, on CHOP %d; "
               "B+SELECT a new rhythm %d, B+A kept %d (want 1: %d)\n",
               brk, bass, undone, slot, chop, rolled, kept, brk && bass && undone && slot && chop && rolled && kept);
        ui_set_song_row(SG_BOUNCE); /* for the screenshot */
        ui_draw(fb);
        char bp2[600];
        snprintf(bp2, sizeof bp2, "%s/bounce_row.ppm", out);
        write_ppm(bp2, fb);
        ui_set_page(PAGE_PATTERN);
    }
    /* ---- bounce: from the top (stopped), or from the next bar line (playing), exactly its bars, the sound as it
     * was heard, written to bounce/BOUNCEnnn.wav */
    {
        static int16_t pcm[2], heard[RATE * 12 * 2];
        char bd[600];
        snprintf(bd, sizeof bd, "%s/bounce", out);
        char cmd[700];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", bd);
        if (system(cmd)) {
        }
        bounce_set_dir(bd);
        int ok[4] = {0}, frames[4] = {0}, want[4] = {0}, same[4] = {0}, file[4] = {0};
        double e_heard0 = 0, e_heard3 = 0, e_file3 = 0;
        /* k 2: MONO + CLOCK out: the bounce is the mix (its two sides make the mono heard), without the clock */
        /* k 3: every lane on an output of its own (none in the mix): the bounce has them all */
        for (int k = 0; k < 4; k++) {
            song_default();
            engine_init(RATE);
            engine_set_playing(0);
            if (k == 2)
                song.out_mode = OUT_MONO_CLOCK;
            if (k == 1) { /* playing: from step 5 */
                engine_set_playing(1);
                live.step = 0;
                while (live.step < 5)
                    engine_render(pcm, 1);
            }
            unsigned leave = k == 3 ? 0x7fu : 0;
            int bars = k == 1 ? 1 : 2, from = k == 1 ? 16 : 0, to = from + 16 * bars;
            bounce_start(bars, 0);
            int at = 0, f_from = -1, f_to = -1, cur = live.step;
            while (at < RATE * 12) {
                engine_render_mc(pcm, NULL, leave, 1);
                heard[2 * at] = pcm[0], heard[2 * at + 1] = pcm[1];
                if (live.step != cur) {
                    cur = live.step;
                    if (cur == from && f_from < 0)
                        f_from = at;
                    if (cur == to)
                        f_to = at;
                }
                at++;
                if (f_to >= 0)
                    break;
            }
            int n;
            int st = engine_bounce_state(&n, NULL);
            frames[k] = n, want[k] = f_to - f_from;
            ok[k] = st == BNC_DONE && f_from >= 0 && n == f_to - f_from;
            int mono_side = song.clk_side ? 1 : 0;
            bounce_poll();
            for (int t = 0; t < 400 && bounce_writing(); t++)
                usleep(5000);
            bounce_poll();
            char fp[700];
            snprintf(fp, sizeof fp, "%s/%s", bd, bounce_last());
            FILE *f = fopen(fp, "rb");
            if (f) {
                fseek(f, 0, SEEK_END);
                long len = ftell(f);
                file[k] = len == 44 + 4L * n;
                fseek(f, 44, SEEK_SET);
                same[k] = 1;
                int16_t s2[2];
                for (int i = 0; i < n && same[k]; i++) {
                    if (k == 0 || k == 3) {
                        *(k ? &e_heard3 : &e_heard0) += abs(heard[2 * (f_from + i)]);
                        if (k == 3 && fread(s2, 2, 2, f) == 2) {
                            e_file3 += abs(s2[0]);
                            continue;
                        }
                        if (k == 3)
                            break;
                    }
                    same[k] = fread(s2, 2, 2, f) == 2 &&
                              (k == 2 ? abs((s2[0] + s2[1]) / 2 - heard[2 * (f_from + i) + mono_side]) <= 1
                                      : s2[0] == heard[2 * (f_from + i)] && s2[1] == heard[2 * (f_from + i) + 1]);
                }
                fclose(f);
            }
            engine_set_playing(0);
        }
        printf("bounce: from the top %d frames of %d %d, the file %d, as heard %d; from the next bar line %d frames of %d "
               "%d, the file %d, as heard %d; with MONO + CLOCK out the mix without the clock %d; with every lane on its own output, the lanes in it %d "
               "(want 1: %d)\n",
               frames[0], want[0], ok[0], file[0], same[0], frames[1], want[1], ok[1], file[1], same[1], same[2] && ok[2], ok[3] && e_heard3 < 0.1 * e_heard0 && e_file3 > 0.5 * e_heard0,
               ok[3] && e_heard3 < 0.1 * e_heard0 && e_file3 > 0.5 * e_heard0 && ok[0] && file[0] && same[0] && ok[1] && file[1] && same[1] && ok[2] && file[2] && same[2]);
        /* quitting: a bounce caught part of the way is kept, one waiting for its bar line leaves nothing, and quitting
         * just as one ends waits for its file; a folder that can't be written refuses the bounce before it starts, and one
         * that goes away while it catches leaves nothing and doesn't hang */
        int part = 0, none = 0, whole = 0, refused = 0, bad = 0, tmps = 0;
        for (int k = 0; k < 5; k++) {
            song_default();
            engine_init(RATE);
            engine_set_playing(k == 1);
            char bad_dir[700], was[64], fp[800];
            snprintf(bad_dir, sizeof bad_dir, "%s/no/such", bd);
            bounce_set_dir(k == 3 ? bad_dir : bd);
            snprintf(was, sizeof was, "%s", bounce_last());
            if (k == 1)
                engine_render(pcm, 1); /* past the bar line */
            bounce_start(2, 0);
            if (k == 3) {
                refused = !bounce_busy() && !live.playing;
                continue;
            }
            if (k == 4)
                bounce_set_dir(bad_dir);
            int n = 0;
            for (int i = 0; i < RATE * 12 && engine_bounce_state(&n, NULL) != BNC_DONE && (k > 1 || i < RATE / 2); i++)
                engine_render(pcm, 1);
            engine_bounce_state(&n, NULL);
            if (k > 1)
                bounce_poll(); /* the writer started, then quit at once */
            bounce_quit();
            snprintf(fp, sizeof fp, "%s/%s", k == 4 ? bad_dir : bd, bounce_last());
            struct stat st;
            int there = stat(fp, &st) == 0, len = there && n > 0 && st.st_size == 44 + 4L * n;
            if (k == 0)
                part = len && strcmp(was, bounce_last()) != 0;
            else if (k == 1)
                none = !strcmp(was, bounce_last()) && !bounce_busy();
            else if (k == 2)
                whole = len && strcmp(was, bounce_last()) != 0;
            else
                bad = !there && !bounce_busy();
            bounce_poll();
            engine_set_playing(0);
        }
        DIR *bdir = opendir(bd);
        for (struct dirent *de; bdir && (de = readdir(bdir));)
            tmps += strstr(de->d_name, ".tmp") != NULL;
        if (bdir)
            closedir(bdir);
        printf("bounce at quit: part of one kept %d, one not begun leaves no file %d, one just done is waited for %d, a "
               "folder that can't be written refused %d, one gone meanwhile %d, unfinished files left %d (want 1: %d)\n",
               part, none, whole, refused, bad, tmps, part && none && whole && refused && bad && !tmps);
        /* with stems: the same mix, a file as long for each source that sounded and none for one that didn't, and with
         * nothing on the bus they add up to it */
        {
            static float sum[RATE * 12 * 2];
            int n = 0, as_long = 1, files = 0, quiet, whole2 = 0;
            double worst = 0;
            bounce_set_dir(bd);
            song_default();
            engine_init(RATE);
            engine_set_playing(0);
            song.glue = 0, song.pat.mute[2] = 1, song.send[0] = 40, song.pan[1] = 60;
            bounce_start(2, 1);
            int at = 0;
            for (; at < RATE * 12 && engine_bounce_state(&n, NULL) != BNC_DONE; at++)
                engine_render(pcm, 1), heard[2 * at] = pcm[0], heard[2 * at + 1] = pcm[1];
            bounce_poll();
            for (int t = 0; t < 2000 && bounce_writing(); t++)
                usleep(5000);
            bounce_poll();
            char sd[700], fp[800];
            snprintf(sd, sizeof sd, "%s/%.9s", bd, bounce_last());
            memset(sum, 0, sizeof sum);
            static const char *const nm[] = {"BREAK1", "BREAK2", "BREAK3", "BREAK4", "BASS", "REVERB"};
            for (int v = 0; v < 6; v++) {
                snprintf(fp, sizeof fp, "%s/%s.wav", sd, nm[v]);
                FILE *f = fopen(fp, "rb");
                if (!f)
                    continue;
                files |= 1 << v;
                fseek(f, 0, SEEK_END);
                as_long &= ftell(f) == 44 + 4L * n;
                fseek(f, 44, SEEK_SET);
                int16_t s2[2];
                for (int i = 0; i < n && fread(s2, 2, 2, f) == 2; i++)
                    sum[2 * i] += s2[0] / 32767.f, sum[2 * i + 1] += s2[1] / 32767.f;
                fclose(f);
            }
            quiet = !(files & 4);
            /* the mix's drive and master on their sum */
            snprintf(fp, sizeof fp, "%s/%s", bd, bounce_last());
            FILE *f = fopen(fp, "rb");
            if (f) {
                fseek(f, 44, SEEK_SET);
                int16_t s2[2];
                float drive = 1.f + song.master_drive * 0.06f, master = song.master / 100.f;
                master *= master * 1.3f;
                for (int i = 0; i < n && fread(s2, 2, 2, f) == 2; i++, whole2++)
                    for (int c = 0; c < 2; c++) {
                        float x = softclip(softclip(sum[2 * i + c] * drive) / softclip(drive) * master);
                        worst = fmax(worst, fabs(x - s2[c] / 32767.f));
                    }
                fclose(f);
            }
            printf("bounce with stems: files %x (3b), as long as the mix %d, a muted break has none %d, added up %.5f off the mix (want 1: %d)\n",
                   files, as_long, quiet, worst, files == 0x3b && as_long && quiet && whole2 == n && n > 0 && worst < 0.001);
            engine_set_playing(0);
        }
        bounce_set_dir("bounce");
    }
    /* ---- the step sequencer, a lane at a time: B + START's pop-up switches the lane to steps (the same beat), sets
     * them one by one, and the other lanes stay Euclidean; saved, loaded, undone; a CST3 song loads all Euclidean */
    {
        song_default();
        undo_forget();
        engine_set_playing(0);
        ui_set_page(PAGE_PATTERN);
        song.pat.acc[2].on = 1, song.pat.acc[2].hits = 5, song.pat.acc[2].steps = 12, song.pat.acc[2].rot = 3;
        static int fl[NV][64], ac[NV][64];
        for (int v = 0; v < NV; v++)
            for (int k = 0; k < 64; k++)
                fl[v][k] = groove_flags(v, k), ac[v][k] = song.pat.acc[v].on && cell_hit(&song.pat, v, ROW_ACC, k);
        for (int v = 0; v < NV; v++)
            pattern_set_step(&song.pat, v, 1);
        int same = 1;
        for (int v = 0; v < NV; v++)
            for (int k = 0; k < 64; k++)
                same &= fl[v][k] == groove_flags(v, k) &&
                        ac[v][k] == (song.pat.acc[v].on && cell_hit(&song.pat, v, ROW_ACC, k));
        for (int v = 0; v < NV; v++)
            pattern_set_step(&song.pat, v, 0);
        /* the pop-up, on BRK2: its sequencer to steps, then its HIT row cleared and steps 1, 3 and 16 set */
        while (pattern_channel() != 1)
            TAP(BTN_DOWN);
        WITH(BTN_B, BTN_START); WITH(BTN_B, BTN_START); /* (again: from STEPS to its rows) */
        int open = steppop_is_open();
        TAP(BTN_A);
        int lane = song.pat.step_seq[1] && !song.pat.step_seq[0] && !song.pat.step_seq[2];
        TAP(BTN_DOWN), TAP(BTN_DOWN); /* past RATE */
        song.pat.step_mask[1][ROW_HIT] = 0;
        cell_step_sync(&song.pat, 1, ROW_HIT);
        int nlen = song.pat.cell[1][ROW_HIT].steps;
        TAP(BTN_A), TAP(BTN_RIGHT), TAP(BTN_RIGHT), TAP(BTN_A), TAP(BTN_LEFT), TAP(BTN_LEFT), TAP(BTN_LEFT), TAP(BTN_A);
        int set = 1;
        for (int k = 0; k < nlen; k++)
            set &= !!(groove_flags(1, k) & TRIG_HIT) == (k == 0 || k == 2 || k == nlen - 1);
        set &= song.pat.cell[1][ROW_HIT].hits == 3 && song.pat.cell[1][ROW_HIT].on;
        TAP(BTN_X);
        int len = song.pat.cell[1][ROW_HIT].steps == nlen + 1 && song.pat.cell[1][ROW_HIT].hits == 3;
        ui_draw(fb);
        char sp[600];
        snprintf(sp, sizeof sp, "%s/step_pop.ppm", out);
        write_ppm(sp, fb);
        TAP(BTN_B);
        int closed = !steppop_is_open();
        ui_draw(fb);
        snprintf(sp, sizeof sp, "%s/step_lane.ppm", out);
        write_ppm(sp, fb);
        /* saved and loaded back */
        static Pattern keep;
        keep = song.pat;
        char path[600];
        snprintf(path, sizeof path, "%s/steps.sav", out);
        song.chain_end[3] = CHAIN_END_REMIX, song.bpm = 151.f; /* a field after the patterns, and one before */
        song_save(path);
        song_default();
        int back = song_load(path) && !memcmp(song.pat.step_mask, keep.step_mask, sizeof keep.step_mask) &&
                   !memcmp(song.pat.step_seq, keep.step_seq, sizeof keep.step_seq) &&
                   !memcmp(song.pat.cell, keep.cell, sizeof keep.cell);
        /* as v0.9.0 saved it ("CST4": the steps, no locks, nothing after the chain endings' styles): the steps kept,
         * in the pattern and a slot, and the fields after the patterns where they were */
        char p9[600];
        snprintf(p9, sizeof p9, "%s/steps_v090.sav", out);
        slot_save(2);
        song.pat.lock[0][0].slice = 3; /* (not in a v0.9.0 song: none after) */
        song.chain_bpm[0] = 120;
        song_save(p9);
        write_old(p9, p9, offsetof(Song, chain_bpm), 4);
        song_default();
        int v090 = song_load(p9) && !memcmp(song.pat.step_mask, keep.step_mask, sizeof keep.step_mask) &&
                   !memcmp(song.pat.step_seq, keep.step_seq, sizeof keep.step_seq) &&
                   !memcmp(song.slot[2].step_mask, keep.step_mask, sizeof keep.step_mask) &&
                   !memcmp(song.slot[2].cell, keep.cell, sizeof keep.cell) && !song.pat.lock[0][0].slice &&
                   !song.chain_bpm[0] && song.chain_end[3] == CHAIN_END_REMIX && near(song.bpm, 151.f);
        song.pat = keep;
        song.chain_end[3] = CHAIN_END_REMIX, song.bpm = 151.f;
        song_save(path);
        /* as v0.15 saved it: the same cells, no steps */
        write_old(path, path, sizeof(Song), 3);
        song_default();
        int old = song_load(path) && !memcmp(song.pat.cell[0], keep.cell[0], sizeof keep.cell[0]) &&
                  !song.pat.step_seq[1] && !song.pat.step_mask[1][ROW_HIT] && song.chain_end[3] == CHAIN_END_REMIX &&
                  near(song.bpm, 151.f);
        /* undo takes the pop-up's edits back, one press at a time */
        song.pat = keep;
        undo_forget();
        WITH(BTN_B, BTN_START); WITH(BTN_B, BTN_START); /* (again: from STEPS to its rows) */
        TAP(BTN_DOWN), TAP(BTN_DOWN), TAP(BTN_A);
        int k1 = song.pat.step_mask[1][ROW_HIT] != keep.step_mask[1][ROW_HIT];
        TAP(BTN_B);
        WITH(BTN_R2, BTN_SELECT);
        int undone = k1 && song.pat.step_mask[1][ROW_HIT] == keep.step_mask[1][ROW_HIT];
        /* R1 taps steps in as it plays: the step nearest the position heard, set (a second tap leaves it) */
        song.pat.step_mask[1][ROW_HIT] = 0;
        cell_step_sync(&song.pat, 1, ROW_HIT);
        WITH(BTN_B, BTN_START); WITH(BTN_B, BTN_START); /* (again: from STEPS to its rows) */
        TAP(BTN_DOWN), TAP(BTN_DOWN);
        TAP(BTN_R1);
        int idle = !song.pat.step_mask[1][ROW_HIT]; /* stopped: nothing */
        engine_set_playing(1);
        live.step = 0;
        static int16_t tp[2 * 64];
        while (live.step < 6)
            engine_render(tp, 1);
        engine_render(tp, 32);
        TAP(BTN_R1), TAP(BTN_R1);
        int tn = song.pat.cell[1][ROW_HIT].steps;
        int tapped = idle && song.pat.step_mask[1][ROW_HIT] == 1u << (6 % tn) && song.pat.cell[1][ROW_HIT].hits == 1;
        engine_set_playing(0);
        TAP(BTN_B);
        printf("step sequencer: to steps the same beat %d; the pop-up %d, one lane %d, steps set %d, length %d, closed "
               "%d; saved %d, a v0.9.0 (CST4) song %d, a CST3 song Euclidean %d, undone %d, tapped in %d (want 1: %d)\n",
               same, open, lane, set, len, closed, back, v090, old, undone, tapped,
               same && open && lane && set && len && closed && back && v090 && old && undone && tapped);
    }
    /* ---- a step's locks (its slice, pitch and chance), L1 erasing as it plays, the PADS and REC (and MIDI notes
     * recorded), and each chain entry's tempo */
    {
        song_default();
        undo_forget();
        engine_set_playing(0);
        ui_set_page(PAGE_PATTERN);
        for (int b = 0; b < BTN_COUNT; b++)
            ui_button(b, 0);
        static int16_t lp[2 * 64];
        Pattern *p = &song.pat;
        /* BRK1 on steps 0 and 4, step 4's slice 3; the bass on step 0 a fifth up */
        pattern_set_step(p, 0, 1);
        p->cell[0][ROW_HIT].steps = 16;
        p->step_mask[0][ROW_HIT] = 1u | 1u << 4;
        cell_step_sync(p, 0, ROW_HIT);
        p->param[0][B_MODE] = MODE_FIX, p->param[0][B_SLICE] = 0;
        p->cell[0][ROW_ROLL].on = p->cell[0][ROW_ALT].on = 0;
        p->lock[0][4].slice = 3 + 1;
        pattern_set_step(p, V_BASS, 1);
        p->cell[V_BASS][ROW_HIT].steps = 16;
        p->step_mask[V_BASS][ROW_HIT] = 1u;
        cell_step_sync(p, V_BASS, ROW_HIT);
        p->cell[V_BASS][ROW_ALT].on = 0;
        p->lock[V_BASS][0].pitch = LOCK_PITCH0 + 7;
        int root = 12 * (p->param[V_BASS][S_OCT] + 1) + p->param[V_BASS][S_ROOT];
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 1)
            engine_render(lp, 1);
        engine_render(lp, 64);
        int s0 = live.slice[0] == 0, bnote = live.note == root + 7;
        while (live.step < 4)
            engine_render(lp, 1);
        engine_render(lp, 64);
        int s4 = live.slice[0] == 3;
        /* step 0's chance 5%: far fewer hits over 32 bars */
        p->step_mask[0][ROW_HIT] = 1u;
        cell_step_sync(p, 0, ROW_HIT);
        p->lock[0][0].skip = 95;
        int t0 = live.trig_count[0];
        while (live.step < 16 * 33)
            engine_render(lp, 64);
        int fewer = live.trig_count[0] - t0 < 12;
        p->lock[0][0].skip = 0;
        /* the pop-up: SELECT to SLICE, X on HIT step 2 locks slice 1 (the channel's own) and sets the step */
        while (pattern_channel() != 0)
            TAP(BTN_DOWN);
        WITH(BTN_B, BTN_START); WITH(BTN_B, BTN_START); /* (again: from STEPS to its rows) */
        TAP(BTN_DOWN), TAP(BTN_DOWN), TAP(BTN_RIGHT), TAP(BTN_RIGHT);
        TAP(BTN_SELECT);
        TAP(BTN_X), TAP(BTN_X);
        int lock = p->lock[0][2].slice == 2 && (p->step_mask[0][ROW_HIT] >> 2 & 1u);
        ui_draw(fb);
        char lpth[600];
        snprintf(lpth, sizeof lpth, "%s/step_locks.ppm", out);
        write_ppm(lpth, fb);
        for (int k = 0; k < 6; k++) /* round to LENGTH (from SLICE, seven layers) */
            TAP(BTN_SELECT);
        /* L1 held for a bar: every HIT step cleared as it passed, one edit to undo */
        p->step_mask[0][ROW_HIT] = 0x1111u;
        cell_step_sync(p, 0, ROW_HIT);
        undo_forget();
        ui_button(BTN_L1, 1);
        int until = live.step + 18;
        while (live.step < until) {
            engine_render(lp, 64);
            ui_tick(1);
        }
        ui_button(BTN_L1, 0);
        int erased = (p->step_mask[0][ROW_HIT] & 0xffffu) == 0;
        WITH(BTN_R2, BTN_SELECT); /* undone in the pop-up */
        int er_undo = (p->step_mask[0][ROW_HIT] & 0xffffu) == 0x1111u && steppop_is_open();
        TAP(BTN_B);
        /* PADS: L2 + R1; REC on; pad A on BRK3 (a Euclidean lane: to steps) as it plays; a MIDI note on BRK2 too */
        while (pattern_channel() != 2)
            TAP(BTN_DOWN);
        WITH(BTN_L2, BTN_R1);
        int pads = padpop_is_open();
        TAP(BTN_SELECT);
        int recon = ui_rec();
        p->step_seq[2] = 0;
        TAP(BTN_A);
        int pad_sl = (p->param[2][B_SLICE] + 7) % (param_max(2, B_SLICE) + 1), padrec = 0, midirec = 0;
        for (int k = 0; k < MAX_STEPS; k++)
            padrec |= p->step_seq[2] && (p->step_mask[2][ROW_HIT] >> k & 1u) && p->lock[2][k].slice == pad_sl + 1;
        ui_rec_note(1, NOTE_SLICE0 + 5);
        for (int k = 0; k < MAX_STEPS; k++)
            midirec |= p->step_seq[1] && (p->step_mask[1][ROW_HIT] >> k & 1u) && p->lock[1][k].slice == 6;
        ui_draw(fb);
        snprintf(lpth, sizeof lpth, "%s/pads.ppm", out);
        write_ppm(lpth, fb);
        TAP(BTN_SELECT);
        TAP(BTN_MENU);
        int closed = !padpop_is_open() && !ui_rec();
        engine_set_playing(0);
        /* the chain: A for a bar at the tempo it has, B for a bar at 120 (a jump), A again gliding to 160 */
        song_default();
        song.bpm = 170.f;
        slot_save(0), slot_save(1);
        song.chain_n = 2, song.chain_on = 1;
        song.chain_slot[0] = 0, song.chain_slot[1] = 1;
        song.chain_bars[0] = song.chain_bars[1] = 1;
        song.chain_bpm[1] = 120, song.chain_ramp[1] = CHANGE_JUMP;
        song.chain_bpm[0] = 0;
        live.chain_pos = -1;
        engine_set_playing(1);
        live.step = 0;
        while (live.step < 8)
            engine_render(lp, 64);
        int keep = near(song.bpm, 170.f);
        while (live.step < 17)
            engine_render(lp, 64);
        int jump = near(song.bpm, 120.f);
        song.chain_bpm[0] = 160, song.chain_ramp[0] = CHANGE_GLIDE;
        song.chain_bpm[1] = 0; /* then KEEP, so the glide's end stays */
        while (live.step < 40)
            engine_render(lp, 64);
        int mid = song.bpm > 121.f && song.bpm < 159.f;
        while (live.step < 49)
            engine_render(lp, 64);
        int glide = near(song.bpm, 160.f);
        engine_set_playing(0);
        /* the entry's pop-up: B + START on entry 2, TEMPO from 120 down one, B + X up 10 */
        ui_set_page(PAGE_SONG);
        ui_set_song_row(SG_CHAIN);
        TAP(BTN_RIGHT), TAP(BTN_RIGHT);
        WITH(BTN_B, BTN_START);
        song.chain_bpm[1] = 120;
        TAP(BTN_DOWN), TAP(BTN_Y);
        int popt = song.chain_bpm[1] == 119;
        WITH(BTN_B, BTN_X);
        popt &= song.chain_bpm[1] == 129 && songpop_is_open();
        WITH(BTN_B, BTN_Y);
        ui_draw(fb);
        snprintf(lpth, sizeof lpth, "%s/chain_entry.ppm", out);
        write_ppm(lpth, fb);
        TAP(BTN_B);
        ui_set_page(PAGE_PATTERN);
        printf("step locks: slice %d %d, bass note %d, chance %d, set in the pop-up %d; L1 erases %d, undone %d; pads %d, "
               "REC %d, a pad recorded %d, a MIDI note %d, closed %d; chain tempo keep %d, jump %d, glide %d %d, "
               "its pop-up %d (want 1: %d)\n",
               s0, s4, bnote, fewer, lock, erased, er_undo, pads, recon, padrec, midirec, closed, keep, jump, mid, glide,
               popt,
               s0 && s4 && bnote && fewer && lock && erased && er_undo && pads && recon && padrec && midirec && closed &&
                   keep && jump && mid && glide && popt);
    }
    /* ---- a step's condition, roll and ALT locks; a pad held repeating (and recorded) */
    {
        song_default();
        undo_forget();
        engine_set_playing(0);
        ui_set_page(PAGE_PATTERN);
        for (int b = 0; b < BTN_COUNT; b++)
            ui_button(b, 0);
        static int16_t cb[2 * 64];
        Pattern *p = &song.pat;
        pattern_set_step(p, 0, 1);
        p->cell[0][ROW_HIT].steps = 16;
        p->step_mask[0][ROW_HIT] = 1u;
        cell_step_sync(p, 0, ROW_HIT);
        p->cell[0][ROW_ROLL].on = p->cell[0][ROW_ALT].on = 0;
        p->param[0][B_MODE] = MODE_FIX, p->param[0][B_SLICE] = 0;
#define BARS(n)                                                                                                        \
    do {                                                                                                               \
        int until_ = live.step + 16 * (n);                                                                             \
        while (live.step < until_)                                                                                     \
            engine_render(cb, 64);                                                                                     \
    } while (0)
#define COUNT(c, bars, out)                                                                                            \
    do {                                                                                                               \
        p->lock[0][0].cond = (c);                                                                                      \
        engine_set_playing(0), engine_set_playing(1);                                                                  \
        live.step = -1; /* (from the top: the step it plays next is 0) */                                              \
        int t_ = live.trig_count[0];                                                                                   \
        BARS(bars);                                                                                                    \
        out = live.trig_count[0] - t_;                                                                                 \
    } while (0)
        int c12, c22, c34, first, notfirst, fill;
        COUNT(COND_1OF2, 8, c12);
        COUNT(COND_2OF2, 8, c22);
        COUNT(COND_3OF4, 8, c34);
        COUNT(COND_FIRST, 8, first);
        COUNT(COND_NOTFIRST, 8, notfirst);
        COUNT(COND_FILL, 4, fill);
        int conds = c12 == 4 && c22 == 4 && c34 == 2 && first == 1 && notfirst == 7 && fill == 0;
        p->lock[0][0].cond = 0;
        /* in a fill: a FILL step on step 12 of a break that isn't the fill's kick or snare plays then, not after */
        engine_set_playing(0), engine_set_playing(1);
        live.step = -1;
        while (live.step < 1)
            engine_render(cb, 64);
        engine_fill();
        int fv = 0;
        while (fv == live.fill_snare || fv == live.fill_kick)
            fv++;
        pattern_set_step(p, fv, 1);
        p->cell[fv][ROW_HIT].steps = 16, p->cell[fv][ROW_HIT].on = 1;
        p->step_mask[fv][ROW_HIT] = 1u << 12;
        cell_step_sync(p, fv, ROW_HIT);
        p->cell[fv][ROW_ROLL].on = p->cell[fv][ROW_ALT].on = 0;
        p->param[fv][B_MODE] = MODE_FIX;
        p->lock[fv][12].cond = COND_FILL;
        int tf = live.trig_count[fv];
        BARS(1);
        int in_fill = live.trig_count[fv] - tf;
        tf = live.trig_count[fv];
        BARS(1);
        int after = live.trig_count[fv] - tf;
        conds = conds && in_fill == 1 && after == 0;
        p->step_seq[fv] = 0, p->lock[fv][12].cond = 0;
        /* a x4 roll on step 0 (no ROLL cell), counted as the notes out */
        song.notes_out = NOTES_CH;
        NoteOut ev;
        engine_set_playing(0), engine_set_playing(1);
        live.step = -1;
        while (engine_take_note_out(&ev))
            ;
        p->lock[0][0].roll = LOCK_OFF + 1 + 2; /* x4 */
        BARS(1);
        int ons = 0;
        while (engine_take_note_out(&ev))
            ons += ev.status == 0x90 && ev.vel > 0;
        /* no roll there though the ROLL cell has the step */
        p->cell[0][ROW_ROLL].on = 1, p->cell[0][ROW_ROLL].steps = 16;
        pattern_set_step(p, 0, 1);
        p->step_mask[0][ROW_ROLL] = 1u, p->step_mask[0][ROW_HIT] = 1u;
        cell_step_sync(p, 0, ROW_ROLL), cell_step_sync(p, 0, ROW_HIT);
        p->lock[0][0].roll = LOCK_OFF;
        BARS(1);
        int ons_off = 0;
        while (engine_take_note_out(&ev))
            ons_off += ev.status == 0x90 && ev.vel > 0;
        song.notes_out = NOTES_OFF;
        int rolls = ons == 4 && ons_off == 1;
        /* ALT NEXT on the step: slice 0 plays as 1 */
        p->lock[0][0].roll = 0, p->cell[0][ROW_ROLL].on = 0;
        p->lock[0][0].alt = LOCK_OFF + 1 + ALT_NEXT;
        BARS(1);
        int alt = live.slice[0] == 1;
        p->lock[0][0].alt = 0;
        /* the pop-up: SELECT round to ROLL, X on HIT step 1: no roll; then to COND, X: 1:2 */
        while (pattern_channel() != 0)
            TAP(BTN_DOWN);
        WITH(BTN_B, BTN_START); WITH(BTN_B, BTN_START); /* (again: from STEPS to its rows) */
        TAP(BTN_DOWN), TAP(BTN_DOWN), TAP(BTN_RIGHT);
        for (int k = 0; k < 4; k++)
            TAP(BTN_SELECT);
        TAP(BTN_X);
        int b1 = cell_step_bit(p, 0, ROW_HIT, 1);
        int ui_roll = p->lock[0][b1].roll == LOCK_OFF;
        TAP(BTN_SELECT), TAP(BTN_SELECT);
        TAP(BTN_X);
        int ui_cond = p->lock[0][b1].cond == COND_1OF2;
        ui_draw(fb);
        char cpth[600];
        snprintf(cpth, sizeof cpth, "%s/step_cond.ppm", out);
        write_ppm(cpth, fb);
        TAP(BTN_SELECT); /* round to LENGTH */
        TAP(BTN_B);
        /* PADS on BRK2: R2 tapped three times is REPEAT 1/32; with REC, pad A held for a bar repeats and records */
        while (pattern_channel() != 1)
            TAP(BTN_DOWN);
        WITH(BTN_L2, BTN_R1);
        TAP(BTN_R2), TAP(BTN_R2), TAP(BTN_R2);
        TAP(BTN_SELECT);
        p->step_seq[1] = 0; /* a Euclidean lane with no hits of its own */
        p->cell[1][ROW_HIT].hits = 0;
        p->cell[1][ROW_ROLL].on = p->cell[1][ROW_ALT].on = 0;
        int t1 = live.trig_count[1];
        ui_button(BTN_A, 1);
        int until = live.step + 16;
        while (live.step < until) {
            engine_render(cb, 64);
            ui_tick(1);
        }
        ui_button(BTN_A, 0);
        int reps = live.trig_count[1] - t1;
        int set = 0, rolled = 0;
        for (int k = 0; k < MAX_STEPS; k++)
            if (p->step_mask[1][ROW_HIT] >> k & 1u)
                set++, rolled += p->lock[1][k].roll == LOCK_OFF + 1;
        p->cell[1][ROW_HIT].on = 0; /* (its steps quiet) let go: no more repeats */
        int t2 = live.trig_count[1];
        BARS(1);
        int stopped = (int)live.trig_count[1] == t2;
        p->cell[1][ROW_HIT].on = 1;
        ui_draw(fb);
        snprintf(cpth, sizeof cpth, "%s/pads_repeat.ppm", out);
        write_ppm(cpth, fb);
        TAP(BTN_R2); /* REPEAT OFF */
        TAP(BTN_SELECT), TAP(BTN_MENU);
        engine_set_playing(0);
#undef COUNT
#undef BARS
        printf("step conditions: 1:2 %d, 2:2 %d, 3:4 %d, first %d, not first %d, fill %d (in one %d, after %d); roll x4 %d, none %d; alt %d; "
               "in the pop-up roll %d, cond %d; pad repeat %d hits, %d steps recorded %d rolled, stops %d (want 1: %d)\n",
               c12, c22, c34, first, notfirst, fill, in_fill, after, ons, ons_off, alt, ui_roll, ui_cond, reps, set, rolled, stopped,
               conds && rolls && alt && ui_roll && ui_cond && reps >= 16 && reps <= 18 && set >= 14 && rolled == set && stopped);
    }
    /* ---- CHAIN REC (the slots and scenes played become the chain), choke groups, a step's locks copied and pasted */
    {
        song_default();
        undo_forget();
        engine_set_playing(0);
        static int16_t qb[2 * 64];
        song.switch_div = SW_BAR;
        slot_save(0), slot_save(1);
        slot_load(0);
        memset(song.scene_mute[0], 0, NV);
        song.scene_mute[0][0] = 1; /* M1 mutes BRK1 */
        memset(song.scene_solo[0], 0, NV);
        song.scene_used[0] = 1;
        ui_set_page(PAGE_SONG);
        for (int b = 0; b < BTN_COUNT; b++)
            ui_button(b, 0);
        ui_set_song_row(SG_CHAIN);
        WITH(BTN_B, BTN_A); /* CHAIN REC armed */
        int armed = engine_chain_rec_state(NULL) == 1;
        engine_set_playing(1);
        live.step = -1;
#define TO(st)                                                                                                         \
    while (live.step < (st))                                                                                           \
    engine_render(qb, 64)
        TO(1);
        int recording = engine_chain_rec_state(NULL) == 2;
        TO(20);
        slot_load(1); /* B from bar 2 */
        TO(81);
        TAP(BTN_F1); /* M1 on from bar 5 */
        TO(99);
        undo_forget();
        WITH(BTN_B, BTN_A); /* ended at bar 7 */
        int got = song.chain_on && song.chain_n == 3 && song.chain_slot[0] == 0 && song.chain_bars[0] == 2 &&
                  song.chain_slot[1] == 1 && song.chain_bars[1] == 3 && song.chain_scene[1] == 0 &&
                  song.chain_slot[2] == 1 && song.chain_bars[2] == 2 && song.chain_scene[2] == 1;
        ui_draw(fb);
        char qp[600];
        snprintf(qp, sizeof qp, "%s/chain_rec.ppm", out);
        write_ppm(qp, fb);
        /* played back from the top: A, then B, then B with M1 on */
        engine_set_playing(0), engine_set_playing(1);
        live.step = -1;
        TO(1);
        int e1 = live.cur_slot == 0 && !song.pat.mute[0];
        TO(33);
        int e2 = live.cur_slot == 1 && !song.pat.mute[0];
        TO(81);
        int e3 = live.cur_slot == 1 && song.pat.mute[0];
        ui_tick(1);
        int shown = ui_scene_on() == 0;
        engine_set_playing(0);
        WITH(BTN_R2, BTN_SELECT); /* one undo: the chain as it was */
        int undone = song.chain_n == 0;
        WITH(BTN_R2, BTN_START);
        int redone = song.chain_n == 3;
#undef TO
        /* choke: BRK1 runs its break (GRID, a hit on step 0), BRK2 hits on step 4; in one group BRK1 stops there */
        float lvl[2];
        for (int ck = 0; ck < 2; ck++) {
            song_default();
            Pattern *p = &song.pat;
            for (int v = 0; v < NBRK; v++) {
                pattern_set_step(p, v, 1);
                p->cell[v][ROW_HIT].steps = 16;
                p->step_mask[v][ROW_HIT] = 0;
                p->cell[v][ROW_ROLL].on = p->cell[v][ROW_ALT].on = 0;
                cell_step_sync(p, v, ROW_HIT);
            }
            p->param[0][B_MODE] = MODE_GRID, p->param[0][B_SLICE] = 0;
            p->step_mask[0][ROW_HIT] = 1u, p->step_mask[1][ROW_HIT] = 1u << 4;
            cell_step_sync(p, 0, ROW_HIT), cell_step_sync(p, 1, ROW_HIT);
            song.choke[0] = song.choke[1] = (uint8_t)ck;
            for (int v = 1; v < NV; v++) /* only BRK1 heard (BRK2 still hits: muted, it plays on unheard) */
                p->mute[v] = 1;
            engine_set_playing(0), engine_set_playing(1);
            live.step = -1;
            while (live.step < 6)
                engine_render(qb, 64);
            float e = 0.f;
            for (int k = 0; k < 8; k++) {
                engine_render(qb, 64);
                for (int f = 0; f < 128; f++)
                    e += fabsf(qb[f] / 32768.f);
            }
            lvl[ck] = e;
            engine_set_playing(0);
        }
        int choked = lvl[0] > 0.1f && lvl[1] < lvl[0] * 0.05f;
        /* the pop-up: step 0's locks (slice 3, x4) copied with R2 + A, pasted on step 2 (R2 + X), then on every
         * step set (R2 + Y) */
        song_default();
        undo_forget();
        ui_set_page(PAGE_PATTERN);
        Pattern *p = &song.pat;
        pattern_set_step(p, 0, 1);
        p->cell[0][ROW_HIT].steps = 16;
        p->step_mask[0][ROW_HIT] = 1u | 1u << 8 | 1u << 12;
        cell_step_sync(p, 0, ROW_HIT);
        p->lock[0][0].slice = 4, p->lock[0][0].roll = LOCK_OFF + 3;
        while (pattern_channel() != 0)
            TAP(BTN_DOWN);
        WITH(BTN_B, BTN_START); WITH(BTN_B, BTN_START); /* (again: from STEPS to its rows) */
        TAP(BTN_DOWN), TAP(BTN_DOWN);
        WITH(BTN_B, BTN_L1); /* the step's locks copied */
        TAP(BTN_RIGHT), TAP(BTN_RIGHT);
        WITH(BTN_B, BTN_R1); /* pasted on step 3 */
        int b2 = cell_step_bit(p, 0, ROW_HIT, 2);
        int pasted = (p->step_mask[0][ROW_HIT] >> b2 & 1u) && p->lock[0][b2].slice == 4 &&
                     p->lock[0][b2].roll == LOCK_OFF + 3;
        ui_button(BTN_B, 1);
        ui_draw(fb);
        snprintf(qp, sizeof qp, "%s/lock_paste.ppm", out);
        write_ppm(qp, fb);
        TAP(BTN_R1); /* again: on every step set */
        ui_button(BTN_B, 0);
        int still = steppop_is_open(); /* (B let go after it: no tap, the pop-up stays) */
        int all = 1;
        for (int k = 0; k < 16; k++)
            if (cell_hit(p, 0, ROW_HIT, k))
                all &= p->lock[0][cell_step_bit(p, 0, ROW_HIT, k)].slice == 4;
        WITH(BTN_R2, BTN_SELECT);
        int pundo = p->lock[0][cell_step_bit(p, 0, ROW_HIT, 8)].slice == 0;
        WITH(BTN_R2, BTN_Y); /* R2 + Y: step 3's locks cleared, the step set */
        int lclear = p->lock[0][b2].slice == 0 && (p->step_mask[0][ROW_HIT] >> b2 & 1u);
        TAP(BTN_B);
        lclear &= still && !steppop_is_open();
        /* the footer: a kept groove beside a long hint (the PATTERN page's) never over it */
        song_default();
        song.groove_lock = 80, song.groove_ghost = 39, song.swing = 58, song.breath = 30;
        ui_set_page(PAGE_PATTERN);
        ui_tick(1500);
        ui_draw(fb);
        snprintf(qp, sizeof qp, "%s/footer_groove.ppm", out);
        write_ppm(qp, fb);
        ui_set_page(PAGE_SONG);
        ui_set_song_row(SG_CHAIN);
        song.chain_n = 1;
        TAP(BTN_RIGHT);
        ui_draw(fb);
        snprintf(qp, sizeof qp, "%s/footer_groove_song.ppm", out);
        write_ppm(qp, fb);
        song_default();
        ui_set_page(PAGE_PATTERN);
        printf("chain rec: armed %d, recording %d, the chain %d, played back %d %d %d, scene shown %d, "
               "undone %d, redone %d; choke %d (%.1f to %.2f); locks pasted %d, on all %d, undone %d, "
               "cleared %d (want 1: %d)\n",
               armed, recording, got, e1, e2, e3, shown, undone, redone, choked, lvl[0], lvl[1], pasted,
               all, pundo, lclear,
               armed && recording && got && e1 && e2 && e3 && shown && undone && redone && choked && pasted && all &&
                   pundo && lclear);
    }
#define TO_(st)                                                                                                        \
    while (live.step < (st))                                                                                           \
    engine_render(qb, 64)
    /* ---- the PERFORM page (src/ui_perform.c): the app opens on it; a channel's button tapped mutes it or not, held
     * only while held, on the beat with MUTES ON THE BEAT; X / Y the ENERGY; L1 + R1 to the page edited and back,
     * the channel with it; B + START the JOURNEY pop-up */
    {
        static int16_t qb[2 * 64];
        song_default();
        engine_init(RATE);
        engine_set_playing(0);
        undo_forget();
        for (int b = 0; b < BTN_COUNT; b++)
            ui_button(b, 0);
        int opens = start_page == PAGE_PERFORM;
        ui_set_page(PAGE_PERFORM);
        ui_draw(fb);
        char qp[600];
        snprintf(qp, sizeof qp, "%s/perform.ppm", out);
        write_ppm(qp, fb);
        TAP(BTN_UP); /* BRK2 */
        int tap = song.pat.mute[1] == 1;
        TAP(BTN_UP);
        tap &= song.pat.mute[1] == 0;
        ui_button(BTN_A, 1); /* the bass held: muted while held */
        ui_tick(400);
        int held_m = song.pat.mute[V_BASS] == 1;
        ui_button(BTN_A, 0);
        int hold = held_m && song.pat.mute[V_BASS] == 0;
        /* on the beat */
        song.perf_beat = 1;
        engine_set_playing(1);
        live.step = -1;
        TO_(1);
        TAP(BTN_LEFT); /* BRK1, on the 2nd 16th: it lands on the next beat */
        int waits = !song.pat.mute[0] && live.mute_due[0] == 2;
        TO_(3);
        waits &= !song.pat.mute[0];
        TO_(4);
        int beat = waits && song.pat.mute[0] && !live.mute_due[0];
        engine_set_playing(0);
        song.perf_beat = 0;
        TAP(BTN_LEFT);
        /* ENERGY */
        TAP(BTN_X), TAP(BTN_X), TAP(BTN_X);
        int energy = fabsf(live.energy - 0.3f) < 1e-4f;
        TAP(BTN_Y), TAP(BTN_Y), TAP(BTN_Y), TAP(BTN_Y);
        energy &= fabsf(live.energy + 0.1f) < 1e-4f;
        TAP(BTN_X);
        energy &= live.energy == 0.f;
        /* L1 + R1: to the page edited (PATTERN at first) on the channel last touched, and back */
        ui_set_page(PAGE_PATTERN), ui_set_page(PAGE_PERFORM); /* PATTERN the page edited last */
        TAP(BTN_RIGHT); /* BRK3 touched */
        TAP(BTN_RIGHT);
        ui_button(BTN_L1, 1), ui_button(BTN_R1, 1), ui_button(BTN_R1, 0), ui_button(BTN_L1, 0);
        int flip = ui_page() == PAGE_PATTERN && pattern_channel() == 2;
        ui_set_page(PAGE_CHOP);
        ui_set_chop_channel(3);
        ui_button(BTN_R1, 1), ui_button(BTN_L1, 1), ui_button(BTN_L1, 0), ui_button(BTN_R1, 0);
        flip &= ui_page() == PAGE_PERFORM;
        ui_button(BTN_R1, 1), ui_button(BTN_L1, 1), ui_button(BTN_L1, 0), ui_button(BTN_R1, 0);
        flip &= ui_page() == PAGE_CHOP && chop_channel() == 3;
        ui_button(BTN_L1, 1), ui_button(BTN_R1, 1), ui_button(BTN_R1, 0), ui_button(BTN_L1, 0);
        ui_set_page(PAGE_PERFORM);
        TAP(BTN_R1);
        flip &= ui_page() == PAGE_PATTERN && pattern_channel() == 3; /* one page on: the channel along too */
        ui_set_page(PAGE_PERFORM);
        /* the JOURNEY pop-up */
        WITH(BTN_B, BTN_START);
        int pop = ui_modal();
        TAP(BTN_X); /* EVERY: 4 -> 8 bars */
        TAP(BTN_DOWN), TAP(BTN_X); /* ORDER: RANDOM */
        TAP(BTN_DOWN), TAP(BTN_X); /* MIX: BLEND */
        TAP(BTN_DOWN), TAP(BTN_Y); /* FILL: NONE */
        TAP(BTN_DOWN), TAP(BTN_X); /* MUTES: ON THE BEAT */
        pop &= song.jr_bars == JR_BARS_8 && song.jr_order == JR_ORDER_RANDOM && song.jr_mix == JR_MIX_BLEND &&
               song.jr_fill == JR_FILL_NONE && song.perf_beat == 1;
        ui_draw(fb);
        snprintf(qp, sizeof qp, "%s/journey_pop.ppm", out);
        write_ppm(qp, fb);
        TAP(BTN_B);
        pop &= !ui_modal();
        /* the CCs: 92 ENERGY, 93 the JOURNEY, 94 / 95 the anchor */
        ui_midi_cc(0, 92, 127);
        int ccs = live.energy == 1.f;
        ui_midi_cc(0, 92, 64);
        ccs &= live.energy == 0.f;
        ui_midi_cc(0, 93, 127);
        ccs &= live.journey;
        ui_midi_cc(0, 93, 0);
        ccs &= !live.journey;
        ui_midi_cc(0, 94, 127), ui_midi_cc(0, 94, 0);
        ccs &= live.anchor;
        song.pat.mute[2] = 1;
        ui_midi_cc(0, 95, 127), ui_midi_cc(0, 95, 0); /* stopped: back at once */
        ccs &= !song.pat.mute[2];
        live.anchor = 0;
        printf("perform: CCs %d; opens on it %d; a tap mutes %d, a hold only while held %d, on the beat %d; ENERGY %d; "
               "L1+R1 there and back with the channel %d; the JOURNEY pop-up %d (want 1: %d)\n",
               ccs, opens, tap, hold, beat, energy, flip, pop, ccs && opens && tap && hold && beat && energy && flip && pop);
    }
    /* ---- ENERGY (live.energy): at 0 nothing runs (session.wav); down to -1 the hits thin to the beats and the
     * ROLL goes; up, ghost notes come in and the breaks roll more */
    {
        static int16_t qb[2 * 64];
        uint32_t hits[3] = {0}, beats_kept = 1;
        float lv[3] = {0};
        for (int k = 0; k < 3; k++) {
            song_default();
            engine_init(RATE);
            live.energy = k == 0 ? 0.f : k == 1 ? -1.f : 1.f;
            uint32_t t0 = 0;
            for (int v = 0; v < NV; v++)
                t0 += live.trig_count[v];
            engine_set_playing(1);
            live.step = -1;
            double e = 0.0;
            int fr = 0;
            int kick0 = 0;
            while (live.step < 64) {
                uint32_t before = live.trig_count[0];
                int st = live.step;
                engine_render(qb, 64);
                if (live.step != st && (live.step & 3) == 0 && cell_hit(&song.pat, 0, ROW_HIT, live.step) &&
                    song.pat.cell[0][ROW_HIT].on && !song.pat.mute[0])
                    kick0 += live.trig_count[0] != before;
                for (int i = 0; i < 128; i++)
                    e += (double)qb[i] * qb[i];
                fr += 64;
            }
            (void)kick0;
            for (int v = 0; v < NV; v++)
                hits[k] += live.trig_count[v];
            hits[k] -= t0;
            lv[k] = (float)sqrt(e / (fr * 2));
            engine_set_playing(0);
        }
        live.energy = 0.f;
        int thin = hits[1] < hits[0] * 0.75, more = hits[2] > hits[0];
        printf("energy: hits in 4 bars at 0 %u, at -100 %u (fewer %d), at +100 %u (more %d); level %.0f %.0f %.0f "
               "(want 1: %d)\n",
               hits[0], hits[1], thin, hits[2], more, lv[0], lv[1], lv[2], thin && more && beats_kept);
    }
    /* ---- the ANCHOR and the JOURNEY (engine_anchor_*, engine_journey) */
    {
        static int16_t qb[2 * 64];
        song_default();
        engine_init(RATE);
        engine_set_playing(0);
        undo_forget();
        /* three slots, each its own beat */
        for (int i = 0; i < 3; i++) {
            pattern_generate(&song.pat, 1000u + (unsigned)i * 77u, NULL);
            song.pat.mute[i] = 0;
            slot_save(i);
        }
        slot_load(0);
        engine_anchor_drop();
        Pattern home = song.pat;
        pattern_generate(&song.pat, 4242u, NULL); /* somewhere else */
        song.pat.mute[3] = 1;
        live.energy = 0.5f;
        Pattern there = song.pat;
        engine_set_playing(1);
        live.step = -1;
        TO_(1);
        int back = engine_anchor_back() && live.anchor_due == 1;
        TO_(15);
        back &= !memcmp(&song.pat, &there, sizeof there); /* not till the bar line */
        TO_(16);
        back &= !memcmp(&song.pat, &home, sizeof home) && live.energy == 0.f && live.away;
        engine_anchor_back(); /* again, there since: out to where it left */
        TO_(32);
        int out_again = !memcmp(&song.pat, &there, sizeof there) && live.energy == 0.5f && !live.away;
        live.energy = 0.f;
        /* JOURNEY: WALK, WHOLE, 2 bars, the fill AUTO: A, then B in its whole with a fill in A's last bar */
        song.jr_bars = JR_BARS_2, song.jr_order = JR_ORDER_WALK, song.jr_mix = JR_MIX_WHOLE, song.jr_fill = JR_FILL_AUTO;
        engine_set_playing(0);
        slot_load(0);
        engine_journey(1);
        engine_set_playing(1);
        live.step = -1;
        TO_(1);
        int walk = live.cur_slot == 0;
        TO_(17);
        int fill_in = live.fill_to == 32 && live.fill_style >= 0; /* in A's last bar, into B */
        { /* the page as it plays (the manual's): a journey, the energy up, BRK2 muted, the anchor dropped */
            ui_set_page(PAGE_PERFORM);
            live.energy = 0.4f;
            song.pat.mute[1] = 1;
            ui_tick(2000); /* (the messages before gone) */
            for (int t = 0; t < 6; t++)
                engine_render(qb, 64), ui_tick(5);
            ui_draw(fb);
            char lp[600];
            snprintf(lp, sizeof lp, "%s/perform_live.ppm", out);
            write_ppm(lp, fb);
            live.energy = 0.f;
            song.pat.mute[1] = 0;
        }
        TO_(32);
        walk &= live.cur_slot == 1 && !memcmp(&song.pat, song_slot(&song, 1), sizeof(Pattern));
        TO_(64);
        walk &= live.cur_slot == 2;
        TO_(96);
        walk &= live.cur_slot == 0; /* round again */
        /* BLEND: one or two channels a time toward the next, then that slot whole */
        engine_set_playing(0);
        song.jr_mix = JR_MIX_BLEND, song.jr_fill = JR_FILL_NONE;
        slot_load(0);
        engine_journey(1);
        engine_set_playing(1);
        live.step = -1;
        TO_(32);
        int moved = 0, from_a = 0;
        for (int v = 0; v < NV; v++) {
            Pattern x = song.pat;
            moved += memcmp(x.cell[v], song_slot(&song, 0)->cell[v], sizeof x.cell[v]) != 0 ||
                     memcmp(x.param[v], song_slot(&song, 0)->param[v], sizeof x.param[v]) != 0;
        }
        from_a = moved >= 1 && moved <= 2;
        int steps = 0;
        while (live.cur_slot != 1 && steps++ < 6) {
            int to = live.step + 32;
            TO_(to);
        }
        int blend = from_a && live.cur_slot == 1 && !memcmp(&song.pat, song_slot(&song, 1), sizeof(Pattern)) && steps <= 4;
        /* SPLICE: each channel from a slot of its own */
        engine_set_playing(0);
        song.jr_mix = JR_MIX_SPLICE;
        slot_load(0);
        engine_journey(1);
        engine_set_playing(1);
        live.step = -1;
        int splice = 1;
        for (int k = 0; k < 4; k++) {
            TO_(32 * (k + 1));
            for (int v = 0; v < NV; v++) {
                int any = 0;
                for (int i = 0; i < 3; i++)
                    any |= !memcmp(song.pat.cell[v], song_slot(&song, i)->cell[v], sizeof song.pat.cell[v]);
                splice &= any;
            }
        }
        /* CHAIN order: the chain's entries, their own bars (C for 1 bar, A for 3) */
        engine_set_playing(0);
        song.jr_mix = JR_MIX_WHOLE, song.jr_order = JR_ORDER_CHAIN;
        song.chain_n = 2, song.chain_slot[0] = 2, song.chain_bars[0] = 1, song.chain_slot[1] = 0, song.chain_bars[1] = 3;
        song.chain_on = 1;
        slot_load(1);
        engine_journey(1);
        engine_set_playing(1);
        live.step = -1;
        TO_(32);
        int chain = live.cur_slot == 2 && live.chain_pos == 0;
        TO_(48);
        chain &= live.cur_slot == 0;
        TO_(95);
        chain &= live.cur_slot == 0;
        TO_(96);
        chain &= live.cur_slot == 2;
        /* a slot loaded by hand ends it; nothing saved: it mutates the pattern */
        engine_set_playing(0);
        song.chain_on = 0, song.chain_n = 0;
        for (int i = 0; i < NSLOT; i++)
            *song_slot_used(&song, i) = 0;
        song.jr_order = JR_ORDER_WALK;
        engine_journey(1);
        Pattern before = song.pat;
        engine_set_playing(1);
        live.step = -1;
        TO_(32);
        int mutated = memcmp(&song.pat, &before, sizeof before) != 0;
        engine_set_playing(0);
        engine_journey(0);
        live.anchor = 0;
        printf("anchor and journey: back at the bar line %d, out again %d; WALK %d with a fill into each %d; BLEND %d; "
               "SPLICE %d; CHAIN %d; none saved: mutated %d (want 1: %d)\n",
               back, out_again, walk, fill_in, blend, splice, chain, mutated,
               back && out_again && walk && fill_in && blend && splice && chain && mutated);
    }
    /* ---- the DOUBLE DROP (engine_double): A's breaks over C's bass from the bar line, then the other way round */
    {
        static int16_t qb[2 * 64];
        song_default();
        engine_init(RATE);
        engine_set_playing(0);
        undo_forget();
        for (int i = 0; i < 4; i++) {
            pattern_generate(&song.pat, 2000u + (unsigned)i * 91u, NULL);
            memset(song.pat.mute, 0, NV);
            song.pat.param[V_BASS][S_ROOT] = i, song.pat.param[0][B_PITCH] = i;
            slot_save(i);
        }
        slot_clear(1); /* A, C, D saved */
        slot_load(0);
#define FROM_(v, sl) (!memcmp(song.pat.cell[v], song_slot(&song, sl)->cell[v], sizeof song.pat.cell[v]) && \
                      !memcmp(song.pat.param[v], song_slot(&song, sl)->param[v], sizeof song.pat.param[v]))
#define SIDES_(brk, bas) (FROM_(0, brk) && FROM_(1, brk) && FROM_(2, brk) && FROM_(3, brk) && FROM_(V_BASS, bas))
        ui_set_page(PAGE_PERFORM);
        song.dd_bars = JR_BARS_2;
        engine_set_playing(1);
        live.step = -1;
        TO_(1);
        WITH(BTN_B, BTN_SELECT); /* with the next one saved: C */
        int in = live.dd_due == 1 && live.dd_next == 2 && engine_change_in() == 15;
        TO_(15);
        in &= SIDES_(0, 0);
        TO_(16);
        in &= live.dd && SIDES_(0, 2) && live.cur_slot == -1 && !live.dd_due;
        ui_tick(2000), ui_draw(fb);
        char dp[600];
        snprintf(dp, sizeof dp, "%s/perform_double.ppm", out);
        write_ppm(dp, fb);
        song.pat.param[1][B_PITCH] = 9, song.pat.mute[2] = 1; /* changed on A's side: it stays with A */
        TO_(47);
        in &= live.dd_side == 0;
        TO_(48);
        int trade = live.dd_side == 1 && SIDES_(2, 0) && !song.pat.mute[2];
        TO_(80);
        trade &= live.dd_side == 0 && song.pat.param[1][B_PITCH] == 9 && song.pat.mute[2] && FROM_(V_BASS, 2);
        WITH(BTN_B, BTN_RIGHT); /* on to D: neither C nor A */
        int next = live.dd_due == 1 && live.dd_next == 3;
        TO_(96);
        next &= live.dd_slot == 3 && FROM_(V_BASS, 3) && FROM_(0, 0);
        WITH(BTN_B, BTN_SELECT); /* out: A whole, with what was changed on it */
        int out_ok = live.dd_due == 2;
        TO_(112);
        out_ok &= !live.dd && live.cur_slot == 0 && FROM_(0, 0) && FROM_(V_BASS, 0) && song.pat.param[1][B_PITCH] == 9;
        WITH(BTN_B, BTN_SELECT); /* again (D, as last time), and called off before the bar */
        int off = live.dd_due == 1 && live.dd_next == 3;
        WITH(BTN_B, BTN_SELECT);
        off &= !live.dd_due;
        TO_(128);
        off &= !live.dd;
        song.dd_bars = DD_NEVER;
        ui_midi_cc(0, 91, 127);
        TO_(144);
        int never = live.dd;
        TO_(240);
        never &= live.dd && live.dd_side == 0;
        ui_midi_cc(0, 91, 0);
        TO_(256);
        never &= !live.dd;
        /* the chain waits; a slot loaded by hand ends it, whole; stopped, it comes in at once */
        engine_set_playing(0);
        song.dd_bars = JR_BARS_4;
        slot_load(0);
        song.chain_on = 1, song.chain_n = 2, song.chain_slot[0] = 2, song.chain_slot[1] = 3, song.chain_bars[0] = song.chain_bars[1] = 1;
        engine_double(2);
        int ends = live.dd && FROM_(V_BASS, 2) && FROM_(0, 0);
        engine_set_playing(1);
        live.step = -1;
        TO_(33);
        ends &= live.dd && live.dd_side == 0 && FROM_(0, 0);
        ui_midi_cc(0, 116, 40); /* D by its CC */
        TO_(48);
        ends &= !live.dd && live.cur_slot == 3 && SIDES_(3, 3);
        engine_set_playing(0);
        song.chain_on = 0, song.chain_n = 0;
        ends &= !engine_double(1) && !engine_double(-1); /* an empty slot; not on */
        /* its pop-up row */
        WITH(BTN_B, BTN_START);
        for (int i = 0; i < 5; i++)
            TAP(BTN_DOWN);
        TAP(BTN_X);
        int row = song.dd_bars == JR_BARS_8;
        TAP(BTN_X), TAP(BTN_X), TAP(BTN_X);
        row &= song.dd_bars == DD_NEVER;
        TAP(BTN_B);
        song.dd_bars = 0;
        printf("double drop: in at the bar line %d; the sides trade, each keeping its changes %d; on to the next slot %d; "
               "out %d; called off %d; NEVER trades, CC 91 %d; the chain waits, a slot ends it %d; its setting %d (want 1: %d)\n",
               in, trade, next, out_ok, off, never, ends, row, in && trade && next && out_ok && off && never && ends && row);
#undef FROM_
#undef SIDES_
    }
    /* ---- RANGE past 16: to the break's own slices, and ALL */
    {
        static int16_t qb[2 * 64];
        song_default();
        engine_init(RATE);
        int bk = 0, all[6], wide = 1, old = 1, few = 1;
        for (int i = 0; i < nbanks; i++)
            if (banks[i].nslices > banks[bk].nslices)
                bk = i;
        int *P = song.pat.param[0], n = banks[bk].nslices;
        P[B_BANK] = bk, P[B_SLICE] = 3;
        static const int modes[6] = {MODE_WALK, MODE_RAND, MODE_BACK, MODE_BOUNCE, MODE_SHUF, MODE_BEAT};
        for (int m = 0; m < 6; m++) { /* ALL: each mode gets to every slice, and to no other */
            engine_init(RATE);
            for (int v = 1; v < NV; v++)
                song.pat.mute[v] = 1;
            song.pat.mute[0] = 0;
            P[B_MODE] = modes[m], P[B_RANGE] = RANGE_ALL;
            song.pat.cell[0][ROW_HIT] = (Cell){.on = 1, .steps = 16, .hits = 16, .rot = 0};
            song.pat.cell[0][ROW_ROLL].on = song.pat.cell[0][ROW_ALT].on = song.pat.acc[0].on = 0;
            song.swing = 0, song.breath = 0;
            int seen[MAX_SLICES] = {0}, got = 0, first[MAX_SLICES], k = 0;
            engine_set_playing(1);
            uint32_t tc = live.trig_count[0];
            for (int hits = 0; hits < n * 12;) {
                engine_render(qb, 64);
                if (live.trig_count[0] == tc)
                    continue;
                tc = live.trig_count[0], hits++;
                if (k < n)
                    first[k++] = live.slice[0];
                got += !seen[live.slice[0]], seen[live.slice[0]] = 1;
            }
            engine_set_playing(0);
            all[m] = got == n;
            if (modes[m] == MODE_WALK) /* from SLICE on, round past the last */
                for (int i = 0; i < n; i++)
                    all[m] &= first[i] == (3 + i) % n;
        }
        P[B_MODE] = MODE_WALK;
        for (int r = 1; r <= 16; r++) /* up to 16 as before, a shorter break too */
            P[B_RANGE] = r, old &= brk_range(0) == r;
        P[B_RANGE] = n, wide &= n > 16 && brk_range(0) == n;
        for (int i = 0; i < nbanks; i++) { /* over it, another break plays what it has; the setting stays */
            P[B_BANK] = i, P[B_RANGE] = MAX_SLICES;
            few &= brk_range(0) == banks[i].nslices;
            P[B_RANGE] = RANGE_ALL;
            song_clamp();
            few &= brk_range(0) == banks[i].nslices && P[B_RANGE] == RANGE_ALL;
        }
        /* the CHOP page: X goes to the last slice, then ALL, and Y back; B + X big steps; CC 17 over the same */
        P[B_BANK] = bk, P[B_SLICE] = 0, P[B_RANGE] = 1;
        int page = 1;
        for (int i = 2; i <= n; i++)
            adjust_param(0, B_RANGE, 1, 0), page &= P[B_RANGE] == i;
        adjust_param(0, B_RANGE, 1, 0), page &= P[B_RANGE] == RANGE_ALL;
        adjust_param(0, B_RANGE, 1, 0), page &= P[B_RANGE] == RANGE_ALL;
        adjust_param(0, B_RANGE, -1, 0), page &= P[B_RANGE] == n;
        ui_midi_cc(0, 2, 0), ui_midi_cc(0, 17, 127), page &= P[B_RANGE] == RANGE_ALL;
        ui_midi_cc(0, 17, 0), page &= P[B_RANGE] == 1;
        printf("wide range: %s's %d slices; ALL reaches each: WALK %d, RAND %d, BACK %d, BOUNCE %d, SHUF %d, BEAT %d; "
               "its own count %d; up to 16 as before %d; a shorter break %d; the page and the CC %d (want 1: %d)\n",
               banks[bk].name, n, all[0], all[1], all[2], all[3], all[4], all[5], wide, old, few, page,
               all[0] && all[1] && all[2] && all[3] && all[4] && all[5] && wide && old && few && page);
        {
            char p[600];
            engine_init(RATE);
            P[B_MODE] = MODE_WALK, P[B_SLICE] = 7, P[B_RANGE] = 20;
            ui_set_page(PAGE_CHOP), ui_set_chop_channel(0), ui_set_chop_row(B_RANGE);
            for (int i = 0; i < 100; i++)
                ui_tick(100); /* (the messages before it gone) */
            memset(fb, 0, SCREEN_W * SCREEN_H * 4);
            ui_draw(fb);
            snprintf(p, sizeof p, "%s/chop_range.ppm", out), write_ppm(p, fb);
        }
        song_default();
        engine_init(RATE);
    }
    /* ---- the slices' new MODEs: BACK, BOUNCE, SHUF, BEAT, KIT */
    {
        static int16_t qb[2 * 64];
        int ok[5] = {0};
        for (int m = 0; m < 5; m++) {
            song_default();
            engine_init(RATE);
            for (int v = 1; v < NV; v++)
                song.pat.mute[v] = 1;
            song.pat.mute[0] = 0;
            int *P = song.pat.param[0];
            P[B_MODE] = MODE_BACK + m;
            P[B_SLICE] = 2, P[B_RANGE] = 4;
            Cell *c = &song.pat.cell[0][ROW_HIT];
            c->on = 1, c->hits = 16, c->steps = 16, c->rot = 0;
            song.pat.cell[0][ROW_ROLL].on = song.pat.cell[0][ROW_ALT].on = 0;
            song.pat.acc[0].on = 0;
            song.swing = 0, song.breath = 0;
            int seq[32], n = 0;
            engine_set_playing(1);
            live.step = -1;
            uint32_t tc = live.trig_count[0];
            while (n < 32) {
                engine_render(qb, 64);
                if (live.trig_count[0] != tc) {
                    tc = live.trig_count[0];
                    seq[n++] = live.slice[0];
                }
            }
            engine_set_playing(0);
            const Bank *b = &banks[P[B_BANK] < nbanks ? P[B_BANK] : 0];
            int good = 1;
            switch (MODE_BACK + m) {
            case MODE_BACK:
                for (int i = 0; i < 8; i++)
                    good &= seq[i] == 2 + 3 - i % 4;
                break;
            case MODE_BOUNCE: {
                static const int want[6] = {2, 3, 4, 5, 4, 3};
                for (int i = 0; i < 12; i++)
                    good &= seq[i] == want[i % 6];
                break;
            }
            case MODE_SHUF:
                for (int d = 0; d < 8; d++) {
                    int seen = 0;
                    for (int i = 0; i < 4; i++)
                        seen |= 1 << (seq[d * 4 + i] - 2);
                    good &= seen == 15;
                }
                break;
            case MODE_BEAT:
                for (int i = 0; i < 32; i++)
                    good &= seq[i] == 2 + (i / 4) % 4;
                break;
            case MODE_KIT:
                for (int i = 0; i < 32; i++) {
                    int st = i & 15, tag = st == 0 || st == 8 ? TAG_KICK : st == 4 || st == 12 ? TAG_SNARE : TAG_HAT;
                    good &= bank_count_tag(b, tag) ? (b->tag[seq[i]] & tag) != 0 : seq[i] == 2;
                }
                break;
            }
            ok[m] = good;
        }
        printf("sample modes: BACK %d, BOUNCE %d, SHUF %d, BEAT %d, KIT %d (want 1: %d)\n", ok[0], ok[1], ok[2], ok[3],
               ok[4], ok[0] && ok[1] && ok[2] && ok[3] && ok[4]);
    }
#undef TO_
#undef TAP
#undef WITH
    /* ---- the Brick clock link and MIDI clock-only (midi.c, link.c) */
    {
        static int16_t pcm[2048 * 2];
        const uint8_t start = 0xfa, stop = 0xfc, tick = 0xf8;
        /* clock only: START and STOP pass by, the tempo still follows */
        song_default();
        song.midi_clock_only = 1;
        engine_init(RATE);
        engine_set_playing(0);
        midi_reset();
        midi_set_latency(0.f);
        uint64_t t = 1000000;
        midi_feed(&start, 1, t);
        int start_ignored = !live.playing;
        for (int i = 0; i < 48; i++) {
            t += 20833;
            midi_feed(&tick, 1, t);
            engine_render(pcm, 1000);
        }
        int tempo = midi_following() && fabsf(song.bpm - 120.f) < 0.2f;
        engine_set_playing(1); /* started by hand */
        midi_feed(&stop, 1, t);
        int stop_ignored = live.playing;
        engine_set_playing(0);

        /* the link: a leader at 137.37 BPM sends where its sound is every 20 ms;
         * this one, stopped, joins it mid-song and holds it */
        static const double tempos[] = {137.37, 200.0, 224.5, 250.0};
        double worst_ms_at[4], worst_ms = 0.0, bpm = 0.0, lat = 512.0 / RATE, lead0 = 37.25;
        int joined = 1, exact_tempo = 1;
        uint8_t msg[16];
        for (int k = 0; k < 4; k++) {
            bpm = tempos[k];
            song_default();
            song.midi_clock_only = 0;
            engine_init(RATE);
            engine_set_playing(0);
            midi_reset();
            midi_set_latency((float)lat);
            t = 5000000;
            double worst = 0.0;
            for (int i = 0; i < 400; i++) { /* 8 s */
                double lead = lead0 + (double)(t - 5000000) * 1e-6 * bpm / 15.0;
                /* after a few seconds, how far this one's sound is from the leader's, now */
                if (i > 150) {
                    double heard = engine_position() - lat * song.bpm / 15.0;
                    double e = fabs(lead - heard);
                    worst = e > worst ? e : worst;
                }
                int n = midi_link_pos(msg, sizeof msg, lead, bpm, 1);
                /* it arrives 0.15 to 0.45 ms after it was sent (USB through the hub and
                 * the thread waking), at random, while this one plays on */
                int late = (int)(0.00015 * RATE) + rand() % (int)(0.0003 * RATE + 1);
                engine_render(pcm, late);
                midi_feed(msg, n, t + (uint64_t)late * 1000000 / RATE);
                if (i == 0)
                    joined &= live.playing;
                engine_render(pcm, RATE / 50 - late);
                t += 20000;
            }
            worst_ms_at[k] = worst * 15000.0 / bpm;
            worst_ms = fmax(worst_ms, worst_ms_at[k]);
            exact_tempo &= fabs(song.bpm - bpm) < 0.001;
        }
        /* the leader stops: so does this one */
        int n = midi_link_pos(msg, sizeof msg, 0.0, bpm, 0);
        midi_feed(msg, n, t);
        int stops = !live.playing;

        /* clock only over the link: started by hand somewhere else, it lines up the bar */
        song.midi_clock_only = 1;
        midi_reset();
        engine_init(RATE);
        engine_set_playing(0);
        engine_set_playing(1);
        engine_set_position(5.3);
        double bar_err = 99.0;
        for (int i = 0; i < 150; i++) {
            double lead = lead0 + (double)(t - 5000000) * 1e-6 * bpm / 15.0;
            n = midi_link_pos(msg, sizeof msg, lead, bpm, 1);
            midi_feed(msg, n, t);
            engine_render(pcm, RATE / 50);
            t += 20000;
            if (i == 149) {
                double heard = engine_position() - lat * song.bpm / 15.0;
                double d = lead + (20000 * 1e-6 + 0.0003) * bpm / 15.0 - heard;
                bar_err = fabs(d - 16.0 * floor((d + 8.0) / 16.0));
            }
        }
        n = midi_link_pos(msg, sizeof msg, 0.0, bpm, 0);
        midi_feed(msg, n, t);
        int no_stop = live.playing; /* the clock only: the leader stopping doesn't stop it */
        engine_set_playing(0);
        song.midi_clock_only = 0;

        /* a Brick following another clock passes it on to the ones linked to it */
        midi_reset();
        midi_set_latency(0.f);
        engine_init(RATE);
        t = 9000000;
        midi_feed(&start, 1, t);
        for (int i = 0; i < 48; i++) {
            t += 20833;
            midi_feed(&tick, 1, t);
            engine_render(pcm, 1000);
        }
        n = midi_link_step(t + 1, msg, sizeof msg);
        int relays = midi_following() && n == 14 && msg[0] == 0xf0 && msg[1] == 0x7d && msg[13] == 0xf7;
        midi_feed(&stop, 1, t);
        midi_reset();

        /* the follower's USB descriptors, and the leader finding a linked Brick
         * in a stand-in sysfs: not the test memory stick with the same ids */
        uint8_t d[256];
        int dn = link_descriptors(d, sizeof d), sn = link_strings(d + 128, 128);
        /* the head (12 bytes) and the full- and high-speed counts (8), then the
         * interface (9) and its bulk OUT endpoint (7), for each speed */
        int desc = dn == 52 && d[0] == 3 && d[20 + 5] == 0xff && d[20 + 6] == LINK_SUBCLASS &&
                   d[20 + 7] == LINK_PROTOCOL && d[29 + 2] == 0x01 && d[29 + 3] == 2 && d[45 + 4] == 0 &&
                   d[45 + 5] == 2 && sn > 16;
        char fs[600], fp[800];
        snprintf(fs, sizeof fs, "%s.fakeusb", out);
        mkdir(fs, 0755);
        const char *const tree[][2] = {
            {"1-1.3/idVendor", "1d6b"},           {"1-1.3/idProduct", "0104"},
            {"1-1.3/busnum", "1"},                {"1-1.3/devnum", "5"},
            {"1-1.3/1-1.3:1.0/bInterfaceClass", "ff"}, {"1-1.3/1-1.3:1.0/bInterfaceSubClass", "42"},
            {"1-1.3/1-1.3:1.0/bInterfaceProtocol", "4c"}, {"1-1.3/1-1.3:1.0/ep_02/direction", "out"},
            {"1-1.3/1-1.3:1.0/ep_02/type", "Bulk"}, {"1-1.3/1-1.3:1.0/ep_02/bEndpointAddress", "02"},
            {"1-1.4/idVendor", "1d6b"},           {"1-1.4/idProduct", "0104"},
            {"1-1.4/busnum", "1"},                {"1-1.4/devnum", "6"},
            {"1-1.4/1-1.4:1.0/bInterfaceClass", "08"},
        };
        for (size_t k = 0; k < sizeof tree / sizeof tree[0]; k++) {
            snprintf(fp, sizeof fp, "%s/%s", fs, tree[k][0]);
            for (char *c = fp + strlen(fs) + 1; *c; c++)
                if (*c == '/') {
                    *c = 0;
                    mkdir(fp, 0755);
                    *c = '/';
                }
            FILE *f = fopen(fp, "w");
            if (f) {
                fprintf(f, "%s\n", tree[k][1]);
                fclose(f);
            }
        }
        LinkDev ld[4];
        int found = link_find(fs, ld, 4);
        int finds = found == 1 && ld[0].bus == 1 && ld[0].dev == 5 && ld[0].ep == 0x02;
        /* plain MIDI clock from outside gear at 250 BPM (a tick every 10 ms): how close the ticks alone hold it */
        song_default();
        engine_init(RATE);
        engine_set_playing(0);
        midi_reset();
        midi_set_latency(0.f);
        t = 20000000;
        midi_feed(&start, 1, t);
        engine_render(pcm, 64);
        /* each tick arrives 0 to 2 ms late at random (USB, the thread waking) while this one plays on;
         * how much its sound wobbles around its average offset (that average is the cable's own delay) */
        static double tk_err[24 * 8];
        int ne = 0;
        for (int i = 1; i <= 24 * 32; i++) {
            int late = rand() % (int)(0.002 * RATE + 1);
            engine_render(pcm, late);
            midi_feed(&tick, 1, t + 10000 + (uint64_t)late * 1000000 / RATE);
            engine_render(pcm, RATE / 100 - late);
            t += 10000;
            if (i > 24 * 24 && ne < 24 * 8)
                tk_err[ne++] = engine_position() - i / 6.0;
        }
        midi_feed(&stop, 1, t);
        midi_reset();
        double mean = 0.0, wob = 0.0;
        for (int k = 0; k < ne; k++)
            mean += tk_err[k] / ne;
        for (int k = 0; k < ne; k++)
            wob = fmax(wob, fabs(tk_err[k] - mean));
        double tick_ms = wob * 15000.0 / 250.0;
        printf("midi clock in at 250 BPM: the tempo %.1f, the sound within %.3f ms of steady, ticks up to 2 ms late "
               "(want under 0.5: %d)\n",
               song.bpm, tick_ms, tick_ms < 0.5);
        printf("clock only: START ignored %d, STOP ignored %d, the tempo followed %d (want 1: %d)\n", start_ignored,
               stop_ignored, tempo, start_ignored && stop_ignored && tempo);
        printf("link sync: joins mid-song %d, the exact tempo %d, the sound within %.3f / %.3f / %.3f / %.3f ms of the "
               "leader's at 137.37 / 200 / 224.5 / 250 BPM (want under 0.25: %d), stops with it %d; clock only: the bar within %.3f steps %d, keeps playing %d; "
               "a follower passes the clock on %d (want 1: %d)\n",
               joined, exact_tempo, worst_ms_at[0], worst_ms_at[1], worst_ms_at[2], worst_ms_at[3], worst_ms < 0.25,
               stops, bar_err, bar_err < 0.01, no_stop, relays,
               joined && exact_tempo && worst_ms < 0.25 && stops && bar_err < 0.01 && no_stop && relays);
        printf("link usb: descriptors %d (%d bytes), strings %d, a linked Brick found %d (bus %d device %d endpoint "
               "0x%02x), the memory stick passed over %d (want 1: %d)\n",
               desc, dn, sn > 16, finds, found ? ld[0].bus : 0, found ? ld[0].dev : 0, found ? ld[0].ep : 0,
               found == 1, desc && finds);
    }
    /* ---- a save or load that fails says why */
    {
        fflush(stdout); /* the failures are logged on stderr */
        char p[700];
        snprintf(p, sizeof p, "%s/no_such_folder/x.sav", out);
        int save_fails = !song_save(p);
        char why_save[48];
        snprintf(why_save, sizeof why_save, "%s", song_error());
        snprintf(p, sizeof p, "%s/junk.sav", out);
        FILE *jf = fopen(p, "wb");
        if (jf) {
            fputs("this is not a song", jf);
            fclose(jf);
        }
        Song keep = song;
        int load_fails = !song_load(p);
        char why_load[48];
        snprintf(why_load, sizeof why_load, "%s", song_error());
        snprintf(p, sizeof p, "%s/missing.sav", out);
        int missing_fails = !song_load(p);
        int untouched = !memcmp(&keep, &song, sizeof song);
        char why_missing[48];
        snprintf(why_missing, sizeof why_missing, "%s", song_error());
        /* the songs folder: made when it's missing, and the reason when it can't be */
        snprintf(p, sizeof p, "%s/songs_made", out);
        rmdir(p);
        int made = song_folder_ready(p) && song_folder_ready(p);
        snprintf(p, sizeof p, "%s/junk.sav/songs", out);
        int blocked = !song_folder_ready(p) && !strcmp(song_error(), "A FILE IS IN THE WAY");
        snprintf(p, sizeof p, "%s/junk.sav", out);
        blocked &= !song_folder_ready(p) && !strcmp(song_error(), "A FILE IS IN THE WAY");
        int ok = save_fails && !strcmp(why_save, "NO SUCH FILE") && load_fails && !strcmp(why_load, "NOT A SONG FILE") &&
                 missing_fails && !strcmp(why_missing, "NO SUCH FILE") && untouched && made && blocked;
        printf("save errors: save into a missing folder fails %d (%s), a junk file %d (%s), a missing one %d (%s), the song "
               "untouched %d; the songs folder made %d, a file in its way said %d (want 1: %d)\n",
               save_fails, why_save, load_fails, why_load, missing_fails, why_missing, untouched, made, blocked, ok);
    }

    /* ---- a power cut during or after a save: the song or the one saved before it, never none */
    {
        fflush(stdout);
        char p[700], b[710], t[710], cmd[2200];
        snprintf(p, sizeof p, "%s/cut.sav", out);
        snprintf(b, sizeof b, "%s.bak", p), snprintf(t, sizeof t, "%s.tmp", p);
        unlink(p), unlink(b);
        const Song keep = song;
        const float bpm[3] = {101.f, 102.f, 103.f};
        for (int k = 0; k < 2; k++)
            song.bpm = bpm[k], song_save_prepare(bpm[k]), songsave_start(p, SONGSAVE_AUTO);
        songsave_wait();
        int tag, err, n = 0, oks = 1;
        char q[700];
        while (songsave_done(&tag, q, sizeof q, &err))
            n++, oks &= tag == SONGSAVE_AUTO && !err && !strcmp(p, q);
        int whole = n == 2 && oks && song_load(p) && song.bpm == 102.f && !song_from_backup() && access(t, F_OK) != 0;
        /* cut while the new one is written: a part of it in .tmp */
        snprintf(cmd, sizeof cmd, "head -c 1000 '%s' > '%s'", p, t);
        int part = system(cmd) == 0 && song_load(p) && song.bpm == 102.f;
        /* between the two renames: only the one before */
        rename(p, t);
        int between = song_load(p) && song.bpm == 101.f && song_from_backup();
        rename(t, p);
        /* the file damaged: empty, a part of it, zeros */
        int hurt = 1;
        const char *how[3] = {": > '%s'", "truncate -s 5000 '%s'", "truncate -s 0 '%1$s'; truncate -s 200000 '%1$s'"};
        for (int k = 0; k < 3; k++) {
            snprintf(cmd, sizeof cmd, how[k], p);
            hurt &= system(cmd) == 0 && song_load(p) && song.bpm == 101.f && song_from_backup();
        }
        /* saved again over the damaged one: the good one before it is kept */
        song.bpm = 103.f;
        int again = song_save(p) && song_load(p) && song.bpm == 103.f && !song_from_backup();
        unlink(p);
        again &= song_load(p) && song.bpm == 101.f;
        /* a save that can't be: said, and the old file as it was */
        snprintf(q, sizeof q, "%s/no_such_folder/x.sav", out);
        song_save_prepare(99.f), songsave_start(q, 4), songsave_wait();
        int fails = songsave_done(&tag, q, sizeof q, &err) && tag == 4 && err == ENOENT;
        song = keep;
        printf("save, power cut: whole %d, a part written %d, between the renames %d, damaged %d, saved over it %d, a failure said %d "
               "(want 1: %d)\n", whole, part, between, hurt, again, fails, whole && part && between && hurt && again && fails);
    }

    /* ---- sets of breaks: each folder in breaks/ is one, loose files one more;
     * the old copies of the curated breaks outside DIRT/ are tidied away, and
     * the CHOP page's SET stop switches set while the beat plays */
    {
        char root[600], p[900];
        snprintf(root, sizeof root, "%s/sets/breaks", out);
        snprintf(p, sizeof p, "rm -rf '%s/sets'", out);
        if (system(p) != 0)
            printf("sets: couldn't clear %s/sets\n", out);
        const char *dirs[] = {"", "/DIRT", "/DIRT/CHOP", "/CHOP", "/SETA", "/EMPTY", "/KITS", "/KITS/K1"};
        for (unsigned i = 0; i < sizeof dirs / sizeof *dirs; i++) {
            snprintf(p, sizeof p, "%s%s", root, dirs[i]);
            mkdir(p, 0755);
            if (!i) {
                char up[620];
                snprintf(up, sizeof up, "%s/sets", out);
                mkdir(up, 0755);
                mkdir(p, 0755);
            }
        }
        snprintf(p, sizeof p, "%s/LOOSE_140bpm.wav", root), write_hits(p, 140.f, 16, 0);
        snprintf(p, sizeof p, "%s/DIRT/ONE_140bpm.wav", root), write_hits(p, 140.f, 16, 0);
        snprintf(p, sizeof p, "%s/ONE_140bpm.wav", root), write_hits(p, 140.f, 16, 0); /* the old copy */
        for (int k = 1; k <= 4; k++) {
            snprintf(p, sizeof p, "%s/DIRT/CHOP/%03d.wav", root, k), write_hits(p, 0, 0, 100);
            snprintf(p, sizeof p, "%s/CHOP/%03d.wav", root, k), write_hits(p, 0, 0, 100);
            snprintf(p, sizeof p, "%s/KITS/K1/%03d.wav", root, k), write_hits(p, 0, 0, 120);
        }
        snprintf(p, sizeof p, "%s/CHOP/MINE.wav", root), write_hits(p, 0, 0, 300); /* the user's, kept */
        for (int k = 1; k <= 3; k++)
            snprintf(p, sizeof p, "%s/SETA/A%d_150bpm.wav", root, k), write_hits(p, 150.f, 8 * k, 0);
        snprintf(p, sizeof p, "%s/EMPTY/notes.txt", root);
        FILE *nf = fopen(p, "w");
        if (nf)
            fclose(nf);

        int n = breaks_scan_sets(root);
        char list[256] = "";
        for (int i = 0; i < n; i++)
            snprintf(list + strlen(list), sizeof list - strlen(list), "%s%s", i ? " " : "", breaks_set_name(i));
        snprintf(p, sizeof p, "%s/ONE_140bpm.wav", root);
        int tidied = access(p, F_OK) != 0;
        snprintf(p, sizeof p, "%s/CHOP/001.wav", root);
        tidied &= access(p, F_OK) != 0;
        snprintf(p, sizeof p, "%s/CHOP/MINE.wav", root);
        int kept = access(p, F_OK) == 0;
        int found = n == 5 && !strcmp(list, "BREAKS CHOP DIRT KITS SETA") && breaks_find_set("EMPTY") < 0 &&
                    breaks_find_set("seta") == 4 && breaks_set_current() == breaks_find_set("DIRT");
        char choice[620];
        snprintf(choice, sizeof choice, "%s/sets/breakset.txt", out);
        breaks_set_choice_file(choice);

        /* switch to SETA, then KITS, through the SET stop while playing */
        static int16_t spcm[RATE / 100 * 2];
        static uint32_t sfb[SCREEN_W * SCREEN_H];
        song_default();
        song_clamp();
        engine_set_playing(1);
        for (int k = 0; k < BTN_COUNT; k++) /* (none left held by the checks before) */
            ui_button(k, 0);
        ui_tick(2000);
        ui_set_page(PAGE_CHOP);
        ui_set_chop_row(0);
        ui_button(BTN_UP, 1), ui_button(BTN_UP, 0); /* params -> SET */
        int to_seta = 0, to_kits = 0, n_seta = 0, n_kits = 0, in_range = 1;
        double loud = 0.0;
        for (int round = 0; round < 2; round++) {
            int want = breaks_find_set(round ? "KITS" : "SETA");
            int b = round ? BTN_Y : BTN_X;
            ui_button(b, 1), ui_button(b, 0);
            if (!round) {
                ui_button(b, 1), ui_button(b, 0); /* DIRT -> KITS -> SETA */
                ui_tick(1500); /* (an earlier check's message gone, for the manual's screen) */
                ui_draw(sfb);
                snprintf(p, sizeof p, "%s/sets.ppm", out);
                write_ppm(p, sfb);
            }
            ui_button(BTN_A, 1), ui_button(BTN_A, 0);
            for (int t = 0; t < 2000 && (breaks_switch_state() != SWITCH_IDLE || breaks_set_current() != want); t++) {
                engine_render(spcm, RATE / 100);
                ui_tick(10);
                usleep(1000);
            }
            for (int v = 0; v < NBRK; v++)
                in_range &= song.pat.param[v][B_BANK] < nbanks && song.pat.param[v][B_SLICE] < banks[song.pat.param[v][B_BANK]].nslices;
            if (round)
                to_kits = breaks_set_current() == want, n_kits = nbanks;
            else
                to_seta = breaks_set_current() == want, n_seta = nbanks;
            for (int k = 0; k < 200; k++) { /* two seconds on the new set */
                engine_render(spcm, RATE / 100);
                ui_tick(10);
                for (int i = 0; i < RATE / 100 * 2; i++)
                    loud = fmax(loud, abs(spcm[i]) / 32768.0);
            }
        }
        engine_set_playing(0);
        char rem[SET_NAME + 8] = "";
        FILE *cf = fopen(choice, "r");
        if (cf) {
            if (!fgets(rem, sizeof rem, cf))
                rem[0] = 0;
            fclose(cf);
        }
        int remembered = !strcmp(rem, "KITS\n");
        int ok = found && tidied && kept && to_seta && n_seta == 3 && to_kits && n_kits == 1 && in_range && loud > 0.05 &&
                 remembered;
        /* songs keep their set: one saved on KITS, one on SETA (break 1 on A3);
         * opening each brings its set back in first, a song whose set has gone
         * (or from before sets) loads on the set in */
        int song_sets = 0;
        {
            char sdir[620], f[700];
            snprintf(sdir, sizeof sdir, "%s/sets/songs", out);
            ui_set_song_dir(sdir);
            song_folder_ready(sdir);
            int kits = breaks_find_set("KITS"), seta = breaks_find_set("SETA");
            #define WAIT_SET(want)                                                                              \
                for (int t = 0; t < 3000 && (breaks_switch_state() != SWITCH_IDLE || breaks_set_current() != (want)); \
                     t++)                                                                                       \
                    ui_tick(10), usleep(1000)
            song.bpm = 141.f;
            snprintf(f, sizeof f, "%s/song01.sav", sdir);
            int s1 = breaks_set_current() == kits && song_file_save(f, song.bpm);
            char got1[SET_NAME] = "";
            song_file_set(f, got1, sizeof got1);
            breaks_switch_start(seta);
            WAIT_SET(seta);
            song.bpm = 142.f;
            song.pat.param[0][B_BANK] = 2; /* A3 */
            snprintf(f, sizeof f, "%s/song02.sav", sdir);
            int s2 = song_file_save(f, song.bpm);
            char got2[SET_NAME] = "";
            song_file_set(f, got2, sizeof got2);
            /* song 3 from a set that has gone, song 4 from before sets */
            for (int k = 3; k <= 4; k++) {
                song.bpm = 140.f + k;
                snprintf(f, sizeof f, "%s/song%02d.sav", sdir, k);
                song_file_save(f, song.bpm);
                FILE *sf = fopen(f, "r+b");
                if (sf) {
                    char nm[SET_NAME] = "GONE";
                    if (k == 4)
                        nm[0] = 0;
                    fseek(sf, (long)offsetof(Song, break_set), SEEK_SET);
                    fwrite(nm, sizeof nm, 1, sf);
                    fclose(sf);
                }
            }
            ui_set_song_dir(sdir); /* rescan */
            breaks_switch_start(kits);
            WAIT_SET(kits);
            song.bpm = 120.f;
            ui_song_open(1); /* SETA's song while KITS is in */
            int waited = song.bpm == 120.f && breaks_switch_state() != SWITCH_IDLE;
            WAIT_SET(seta);
            ui_tick(10);
            int in2 = breaks_set_current() == seta && song.bpm == 142.f && song.pat.param[0][B_BANK] == 2 &&
                      !strcmp(banks[2].name, "A3");
            ui_song_open(0); /* and back to KITS with song 1 */
            WAIT_SET(kits);
            ui_tick(10);
            int in1 = breaks_set_current() == kits && song.bpm == 141.f;
            ui_song_open(2); /* its set GONE isn't here: on KITS */
            ui_tick(10);
            int gone = breaks_switch_state() == SWITCH_IDLE && breaks_set_current() == kits && song.bpm == 143.f;
            ui_song_open(3); /* from before sets */
            ui_tick(10);
            int old = breaks_switch_state() == SWITCH_IDLE && breaks_set_current() == kits && song.bpm == 144.f;
            #undef WAIT_SET
            song_sets = s1 && s2 && !strcmp(got1, "KITS") && !strcmp(got2, "SETA") && waited && in2 && in1 && gone && old;
            printf("song sets: saved with KITS %d (%s) and SETA %d (%s); opening SETA's song loads its set first %d, then "
                   "the song with its break by name %d; KITS's song brings KITS back %d; a song whose set has gone stays "
                   "on the set in %d, one from before sets too %d (want 1: %d)\n",
                   s1, got1, s2, got2, waited, in2, in1, gone, old, song_sets);
        }
        printf("sets: %d found (%s), empty folder skipped %d, old copies tidied %d, the user's file kept %d; switched "
               "while playing to SETA %d (%d breaks), to KITS %d (%d break), params in range %d, sound after %d, "
               "remembered %d (want 1: %d)\n",
               n, list, breaks_find_set("EMPTY") < 0, tidied, kept, to_seta, n_seta, to_kits, n_kits, in_range,
               loud > 0.05, remembered, ok);
    }
    /* the sampler: 2 bars at 170 BPM while playing, resampled (the output) and from the input (the output
     * come back 1234 frames late, a round trip), each from the next bar line, exactly 2 bars long; cut on
     * its own, swapped into BRK1 as REC1 while the music plays, kept in rec/; then cut again, live */
    {
        char rec[600];
        snprintf(rec, sizeof rec, "%s/rec", out);
        mkdir(rec, 0755);
        DIR *dd = opendir(rec);
        struct dirent *de;
        while (dd && (de = readdir(dd)))
            if (de->d_name[0] != '.') {
                char p[1200];
                snprintf(p, sizeof p, "%s/%s", rec, de->d_name);
                unlink(p);
            }
        if (dd)
            closedir(dd);
        sampler_init(RATE, rec);
        breaks_set_rec_dir(rec); /* as the app does: rec/ loaded after every set */
        sampler_sync_mode(1);
        /* on DIRT, the curated set, which takes no more breaks: recordings go to the channel's RECn */
        int on_dirt = switch_set_wait(breaks_find_set("DIRT")) && !breaks_set_takes_more();
        printf("sampler on DIRT: %d\n", on_dirt);
        song_default();
        song.bpm = 170.f;
        engine_set_playing(1);
        enum { LAG = 1234, DL = 2345, BLK = 256, MAXF = RATE * 8 };
        static int16_t s16[2 * BLK];
        static float hist[MAXF], fin[2 * BLK], ring[2 * (LAG + BLK)], lnk[2 * BLK];
        static double hpos[MAXF];
        int ok_all = 1;
        const int want = (int)llround(2 * 16 * 15.0 * RATE / 170.0);
        /* the third: the leading Brick's sound over the link, 2345 frames on the way, each block with
         * the music's position of its first frame (the sender's) */
        for (int pass = 0; pass < 3; pass++) {
            int src = pass == 2 ? SRC_LINK : pass ? SRC_IN : SRC_OUT;
            sampler_set_latency(src == SRC_IN ? LAG : 0);
            memset(ring, 0, sizeof ring);
            int nh = 0, rp = 0;
            /* a bar and a bit in, so the next bar line is ahead */
            for (int k = 0; k < 40; k++) {
                double p0 = engine_position();
                engine_render(s16, BLK);
                (void)p0;
            }
            int armed = sampler_arm(0, 2, src);
            while (sampler_state(0) != REC_CHOPPING && nh + BLK < MAXF) {
                double p0 = engine_position(), spf = engine_steps_per_frame();
                engine_render(s16, BLK);
                /* the input: what was played LAG frames ago */
                for (int i = 0; i < BLK; i++) {
                    int w = (rp + i) % (LAG + BLK);
                    ring[2 * w] = s16[2 * i] / 32768.f, ring[2 * w + 1] = s16[2 * i + 1] / 32768.f;
                    int r = (rp + i + BLK) % (LAG + BLK); /* LAG frames behind what was just written */
                    fin[2 * i] = ring[2 * r], fin[2 * i + 1] = ring[2 * r + 1];
                }
                rp = (rp + BLK) % (LAG + BLK);
                for (int i = 0; i < BLK; i++)
                    hist[nh + i] = (s16[2 * i] + s16[2 * i + 1]) * (0.5f / 32768.f), hpos[nh + i] = p0 + i * spf;
                /* the link: what was made DL frames ago, and where it falls (none yet: silence, -1) */
                double lpos = nh >= DL ? hpos[nh - DL] : -1.0;
                for (int i = 0; i < BLK; i++)
                    lnk[2 * i] = lnk[2 * i + 1] = nh + i >= DL ? hist[nh + i - DL] : 0.f;
                sampler_audio(fin, lnk, lpos, s16, BLK, p0, spf);
                nh += BLK;
            }
            char msg[64] = "";
            int in = sampler_poll(nopf, nopf, msg, sizeof msg);
            int bi = -1;
            for (int i = 0; i < nbanks; i++)
                if (!strcmp(banks[i].name, "REC1"))
                    bi = i;
            /* where it should have started: the first bar line after it was armed, as the sound made */
            int f0 = 0;
            /* (the input's: what was heard LAG frames before it came in) */
            double bar = ceil((hpos[0] - (src == SRC_IN ? LAG * (hpos[1] - hpos[0]) : 0.0)) / 16.0 - 1e-9) * 16.0;
            while (f0 < nh && hpos[f0] < bar)
                f0++;
            double c = bi >= 0 && f0 + want <= nh ? corr(banks[bi].data, hist + f0, want) : 0.0;
            double c1 = bi >= 0 && f0 + 1 + want <= nh ? corr(banks[bi].data, hist + f0 + 1, want) : 0.0;
            int ok = armed && in && bi >= 0 && banks[bi].len == want && banks[bi].steps == 32 &&
                     fabsf(banks[bi].bpm - 170.f) < 0.01f && song.pat.param[0][B_BANK] == bi && c > 0.9999 && c > c1;
            printf("sampler %s: armed %d, in %d (%s), REC1 %d frames (want %d), %d steps, %.2f BPM, on the bar line %d "
                   "(match %.5f, a frame later %.5f), BRK1 plays it %d\n",
                   src == SRC_IN ? "input, 1234 frames late" : src == SRC_LINK ? "link, 2345 frames on the way" : "resample", armed, in, msg, bi >= 0 ? banks[bi].len : 0, want,
                   bi >= 0 ? banks[bi].steps : 0, bi >= 0 ? banks[bi].bpm : 0.f, c > c1, c, c1, song.pat.param[0][B_BANK] == bi);
            ok_all &= ok;
        }
        /* playing on from it */
        float tail[RATE / 2];
        render_mono(tail, RATE / 2);
        float pk = 0.f;
        for (int i = 0; i < RATE / 2; i++)
            pk = fmaxf(pk, fabsf(tail[i]));
        char p[1200];
        snprintf(p, sizeof p, "%s/REC1_2BAR.wav", rec);
        int kept = access(p, F_OK) == 0;
        int bi = song.pat.param[0][B_BANK];
        int cut = sampler_chop(0, CHOP_16, nopf, nopf) && banks[bi].nslices == 32 && banks[bi].chop == CHOP_16;
        int n16 = banks[bi].nslices;
        snprintf(p, sizeof p, "%s/REC1_2BAR_16THS.wav", rec);
        int renamed = access(p, F_OK) == 0;
        int cut_back = sampler_chop(0, CHOP_HITS, nopf, nopf) && banks[bi].chop == CHOP_HITS;
        printf("sampler kept: %d, plays on %d (peak %.2f), cut at 16ths live %d (%d slices), kept so %d, back to its hits %d "
               "(want 1: %d)\n",
               kept, pk > 0.05f, pk, cut, n16, renamed, cut_back, ok_all && kept && pk > 0.05f && cut && renamed && cut_back);
        {
            /* RESAMPLE BRK4 (SRC_CHAN): the channel after its own processing, before its level, so BRK4 playing
             * its own input (IN THRU, 0.3, at LEVEL 50) records 0.3; the other channels' inputs none */
            static float in4[2 * BLK];
            for (int i = 0; i < 2 * BLK; i++)
                in4[i] = 0.3f;
            const float *ins[NBRK] = {NULL, NULL, NULL, in4};
            song.in_mode[3] = IN_THRU;
            song.vol[3] = 50;
            int armed4 = sampler_arm(3, 1, SRC_CHAN);
            for (int k = 0; k < 2000 && sampler_state(3) != REC_CHOPPING; k++) {
                double p0 = engine_position(), spf = engine_steps_per_frame();
                engine_input_mc(ins);
                engine_render(s16, BLK);
                sampler_audio_mc(ins, NULL, -1.0, s16, BLK, p0, spf);
            }
            char msg4[64] = "";
            int in4ok = sampler_poll(nopf, nopf, msg4, sizeof msg4);
            int b4 = song.pat.param[3][B_BANK];
            /* (a break is brought to a 0.9 peak as it loads: the input steady, so 0.9 throughout) */
            float lo = 1.f, hi = 0.f;
            for (int i = 0; i < banks[b4].len; i++)
                lo = fminf(lo, banks[b4].data[i]), hi = fmaxf(hi, banks[b4].data[i]);
            song.in_mode[3] = IN_OFF;
            int want1 = (int)llround(16 * 15.0 * RATE / 170.0);
            printf("sampler a channel: armed %d, in %d (%s), %d frames (want %d), its input steady throughout %.4f to %.4f "
                   "(want 1: %d)\n",
                   armed4, in4ok, msg4, banks[b4].len, want1, lo, hi,
                   armed4 && in4ok && banks[b4].len == want1 && lo > 0.85f && hi - lo < 0.005f);
        }
        /* the CHOP page's SAMPLE stop, by the buttons: no input here, so A says so; B to RESAMPLE, A arms
         * it (playing: from the next bar), A again calls it off. Its screen, and the CHOP stop's */
        static uint32_t rfb[SCREEN_W * SCREEN_H];
        ui_set_page(PAGE_CHOP);
        ui_set_chop_channel(0);
        ui_set_chop_row(-3);
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        int refused = sampler_state(0) == REC_IDLE;
        ui_button(BTN_B, 1), ui_button(BTN_X, 1), ui_button(BTN_X, 0), ui_button(BTN_B, 0); /* B + X: the source */
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        int armed = sampler_state(0) == REC_ARMED;
        for (int k = 0; k < 4; k++) { /* a little way in, so the screen shows it */
            double p0 = engine_position(), spf = engine_steps_per_frame();
            engine_render(s16, BLK);
            sampler_audio(NULL, NULL, -1.0, s16, BLK, p0, spf);
        }
        ui_draw(rfb);
        snprintf(p, sizeof p, "%s/sampler.ppm", out);
        write_ppm(p, rfb);
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        double p0 = engine_position(), spf = engine_steps_per_frame();
        engine_render(s16, BLK);
        sampler_audio(NULL, NULL, -1.0, s16, BLK, p0, spf);
        int off = sampler_state(0) == REC_IDLE;
        ui_button(BTN_DOWN, 1), ui_button(BTN_DOWN, 0); /* SAMPLE -> CHOP */
        ui_button(BTN_X, 1), ui_button(BTN_X, 0);       /* HITS -> 16THS, live */
        int cut16 = banks[song.pat.param[0][B_BANK]].chop == CHOP_16;
        ui_draw(rfb);
        snprintf(p, sizeof p, "%s/chop_cut.ppm", out);
        write_ppm(p, rfb);
        printf("sampler buttons: no input said 1, refused %d; resample armed %d, called off %d; CHOP X cuts at 16ths %d (want 1: %d)\n",
               refused, armed, off, cut16, refused && armed && off && cut16);
        /* the meter: the source's level before anything is recorded (a Bluebox plugged in: is
         * there sound?), from either side, falling back when it goes quiet */
        {
            static float tone[2 * BLK];
            for (int i = 0; i < BLK; i++)
                tone[2 * i] = 0.f, tone[2 * i + 1] = 0.6f * sinf(i * 0.05f); /* the right side only */
            sampler_monitor(0, SRC_IN);
            sampler_level(0);
            for (int k = 0; k < 30; k++) /* quiet first: whatever was left falls away */
                sampler_level(0);
            float quiet = sampler_level(0);
            double q0 = engine_position(), qspf = engine_steps_per_frame();
            engine_render(s16, BLK);
            sampler_audio(tone, NULL, -1.0, s16, BLK, q0, qspf);
            float heard = sampler_level(0);
            static float silence[2 * BLK];
            for (int k = 0; k < 60; k++) {
                q0 = engine_position(), qspf = engine_steps_per_frame();
                engine_render(s16, BLK);
                sampler_audio(silence, NULL, -1.0, s16, BLK, q0, qspf);
                sampler_level(0);
            }
            float after = sampler_level(0);
            int idle = !sampler_busy();
            printf("sampler meter: quiet %.3f, the input's right side %.3f, quiet again %.3f, nothing recorded %d (want 1: %d)\n",
                   quiet, heard, after, idle, quiet < 0.05f && heard > 0.55f && after < 0.05f && idle);
            sampler_monitor(0, SRC_OUT);
        }
        /* a full set: 32 breaks of its own, and a recording still goes in (room kept for REC1-REC4) */
        {
            int had = nbanks;
            while (nbanks < MAX_SET_BANKS) {
                Bank *b = &banks[nbanks];
                *b = banks[0];
                b->data = malloc((size_t)b->len * sizeof(float));
                memcpy(b->data, banks[0].data, (size_t)b->len * sizeof(float));
                snprintf(b->name, sizeof b->name, "F%02d", nbanks % 100);
                nbanks++;
            }
            int full = nbanks == MAX_SET_BANKS;
            ui_set_chop_channel(1);
            ui_set_chop_row(-3);
            engine_set_playing(0);
            int ok = sampler_arm(1, 1, SRC_OUT) && sampler_state(1) == REC_RECORDING;
            char msg[64] = "";
            int in = 0;
            for (int k = 0; k < 400 && !in; k++) {
                double f0 = engine_position(), fspf = engine_steps_per_frame();
                engine_render(s16, BLK);
                sampler_audio(NULL, NULL, -1.0, s16, BLK, f0, fspf);
                in = sampler_poll(nopf, nopf, msg, sizeof msg);
            }
            int bi = song.pat.param[1][B_BANK];
            int went = in && bi >= MAX_SET_BANKS && !strcmp(banks[bi].name, "REC2");
            printf("sampler, a full set: %d breaks (had %d), REC2 in %d (%s) at %d (want 1: %d)\n", MAX_SET_BANKS, had, went, msg, bi,
                   full && ok && went);
        }
        /* + NEW SET on the SET stop: an empty set made and loaded (a silent stand-in, the recordings);
         * two recordings go into it as breaks of its own, S01 in place of the stand-in, S02 after,
         * kept in its folder; away and back, they load as its breaks, in time */
        {
            engine_set_playing(0);
            ui_set_page(PAGE_CHOP);
            ui_set_chop_channel(0);
            ui_set_chop_row(-1);
            int n0 = breaks_nsets();
            ui_set_chop_row(0);
            ui_button(BTN_UP, 1), ui_button(BTN_UP, 0); /* params -> SET: the pick starts at the set in (DIRT) */
            int steps = n0 - breaks_set_current();
            for (int k = 0; k < steps; k++)
                ui_button(BTN_X, 1), ui_button(BTN_X, 0);
            static uint32_t nfb[SCREEN_W * SCREEN_H];
            ui_draw(nfb);
            char p[1200];
            snprintf(p, sizeof p, "%s/new_set.ppm", out);
            write_ppm(p, nfb);
            ui_button(BTN_A, 1), ui_button(BTN_A, 0);
            static int16_t pcm[2 * 480];
            for (int t = 0; t < 3000 && breaks_switch_state() != SWITCH_IDLE; t++) {
                engine_render(pcm, 480);
                ui_tick(10);
                usleep(1000);
            }
            int si = breaks_find_set("SAMPLES1");
            char sroot[1100];
            snprintf(sroot, sizeof sroot, "%s/sets/breaks/SAMPLES1", out);
            int made = si >= 0 && breaks_set_current() == si && breaks_nsets() == n0 + 1 && breaks_set_count() == 0 &&
                       nbanks >= 1 && !strcmp(banks[0].name, EMPTY_BANK) && breaks_set_takes_more();
            /* two recordings, 1 bar each, the music stopped (from the press) */
            char m1[64] = "", m2[64] = "";
            for (int r = 0; r < 2; r++) {
                sampler_arm(r, 1, SRC_OUT);
                int in = 0;
                for (int k = 0; k < 400 && !in; k++) {
                    double f0 = engine_position(), fspf = engine_steps_per_frame();
                    engine_render(s16, BLK);
                    sampler_audio(NULL, NULL, -1.0, s16, BLK, f0, fspf);
                    in = sampler_poll(nopf, nopf, r ? m2 : m1, 64);
                }
            }
            int b0 = song.pat.param[0][B_BANK], b1 = song.pat.param[1][B_BANK];
            int went = !strcmp(banks[b0].name, "S01") && b0 == 0 && !strcmp(banks[b1].name, "S02") && breaks_set_count() == 2;
            char f1[1300], f2[1300];
            snprintf(f1, sizeof f1, "%s/S01_1BAR.wav", sroot);
            snprintf(f2, sizeof f2, "%s/S02_1BAR.wav", sroot);
            int kept = access(f1, F_OK) == 0 && access(f2, F_OK) == 0;
            /* away to DIRT and back */
            int back = switch_set_wait(breaks_find_set("DIRT")) && switch_set_wait(breaks_find_set("SAMPLES1"));
            int a = -1, c = -1;
            for (int i = 0; i < nbanks; i++)
                a = !strcmp(banks[i].name, "S01") ? i : a, c = !strcmp(banks[i].name, "S02") ? i : c;
            int timed = a >= 0 && c >= 0 && fabsf(banks[a].bpm - 170.f) < 0.05f && banks[a].steps == 16 &&
                        breaks_set_count() == 2 && breaks_find_set(EMPTY_BANK) < 0;
            for (int i = 0; i < nbanks; i++)
                timed &= strcmp(banks[i].name, EMPTY_BANK) != 0;
            ui_set_chop_row(-3); /* the SAMPLE stop, in the new set: where the next goes */
            ui_draw(nfb);
            snprintf(p, sizeof p, "%s/sample_into_set.ppm", out);
            write_ppm(p, nfb);
            printf("sampler, a new set: made 1 (%s) %d, recorded into it (%s; %s) %d, kept in its folder %d, back as its own "
                   "breaks in time %d (%.2f BPM, %d steps) (want 1: %d)\n",
                   breaks_set_name(si), made, m1, m2, went, kept, timed, a >= 0 ? banks[a].bpm : 0.f, a >= 0 ? banks[a].steps : 0,
                   made && went && kept && back && timed);
        }
        /* each channel its own sampler: REC1 from one input pair (the output come back LAG frames late), REC2 from
         * another (a tone), REC3 resampling, all armed in the same bar while playing: each starts on the bar line,
         * exactly 2 bars, its own sound; the three cut one after the other and go into BRK1-BRK3 */
        {
            int dirt = switch_set_wait(breaks_find_set("DIRT"));
            song_default();
            song.bpm = 170.f;
            engine_set_playing(1);
            sampler_set_latency(LAG);
            memset(ring, 0, sizeof ring);
            static float tone[2 * BLK], ttrack[MAXF];
            const float *ins[NREC] = {fin, tone, NULL, NULL};
            for (int k = 0; k < 40; k++)
                engine_render(s16, BLK);
            int armed = sampler_arm(0, 2, SRC_IN) && sampler_arm(1, 2, SRC_IN) && sampler_arm(2, 2, SRC_OUT) &&
                        !sampler_arm(1, 2, SRC_IN); /* (that channel's busy: refused) */
            int nh = 0, rp = 0, both_armed = sampler_state(0) == REC_ARMED && sampler_state(1) == REC_ARMED;
            while ((sampler_state(0) != REC_CHOPPING || sampler_state(1) != REC_CHOPPING || sampler_state(2) != REC_CHOPPING) &&
                   nh + BLK < MAXF) {
                double p0 = engine_position(), spf = engine_steps_per_frame();
                engine_render(s16, BLK);
                for (int i = 0; i < BLK; i++) {
                    int w = (rp + i) % (LAG + BLK);
                    ring[2 * w] = s16[2 * i] / 32768.f, ring[2 * w + 1] = s16[2 * i + 1] / 32768.f;
                    int r = (rp + i + BLK) % (LAG + BLK);
                    fin[2 * i] = ring[2 * r], fin[2 * i + 1] = ring[2 * r + 1];
                    float x = 0.4f * sinf((nh + i) * 0.0123f) * (0.6f + 0.4f * sinf((nh + i) * 0.00031f));
                    tone[2 * i] = tone[2 * i + 1] = x;
                    ttrack[nh + i] = x;
                }
                rp = (rp + BLK) % (LAG + BLK);
                for (int i = 0; i < BLK; i++)
                    hist[nh + i] = (s16[2 * i] + s16[2 * i + 1]) * (0.5f / 32768.f), hpos[nh + i] = p0 + i * spf;
                sampler_audio_mc(ins, NULL, -1.0, s16, BLK, p0, spf);
                nh += BLK;
                static int shot;
                if (!shot && sampler_state(0) == REC_RECORDING && sampler_progress(0) > 0.3f) { /* the screen: three at once */
                    static uint32_t tfb[SCREEN_W * SCREEN_H];
                    char tp[1200];
                    ui_set_page(PAGE_CHOP);
                    ui_set_chop_channel(1);
                    ui_set_chop_row(-3);
                    ui_draw(tfb);
                    snprintf(tp, sizeof tp, "%s/sampler_together.ppm", out);
                    write_ppm(tp, tfb);
                    shot = 1;
                }
            }
            char m[3][64] = {"", "", ""};
            int nin = 0;
            for (int k = 0; k < 20 && nin < 3; k++)
                if (sampler_poll(nopf, nopf, m[nin], 64))
                    nin++;
            int bi[3] = {-1, -1, -1};
            for (int i = 0; i < nbanks; i++)
                for (int v = 0; v < 3; v++) {
                    char nm[8];
                    snprintf(nm, sizeof nm, "REC%d", v + 1);
                    if (!strcmp(banks[i].name, nm))
                        bi[v] = i;
                }
            double spf0 = hpos[1] - hpos[0];
            double bar_in = ceil((hpos[0] - LAG * spf0) / 16.0 - 1e-9) * 16.0, bar_out = ceil(hpos[0] / 16.0 - 1e-9) * 16.0;
            int fi = 0, fo = 0;
            while (fi < nh && hpos[fi] < bar_in)
                fi++;
            while (fo < nh && hpos[fo] < bar_out)
                fo++;
            /* REC1: what was heard from the bar line (it came in LAG frames later); REC2: the tone as it came in
             * then; REC3: the output from its bar line */
            double c[3] = {0, 0, 0}, c1[3] = {0, 0, 0};
            const float *ref[3] = {hist + fi, ttrack + fi + LAG, hist + fo};
            int room[3] = {fi + 1 + want <= nh, fi + LAG + 1 + want <= nh, fo + 1 + want <= nh};
            int ok = dirt && armed && both_armed && nin == 3;
            for (int v = 0; v < 3; v++) {
                if (bi[v] >= 0 && room[v])
                    c[v] = corr(banks[bi[v]].data, ref[v], want), c1[v] = corr(banks[bi[v]].data, ref[v] + 1, want);
                ok &= bi[v] >= 0 && banks[bi[v]].len == want && song.pat.param[v][B_BANK] == bi[v] && c[v] > 0.9999 &&
                      c[v] > c1[v];
            }
            /* and not each other's: REC2 isn't the music */
            double cross = bi[1] >= 0 && room[0] ? fabs(corr(banks[bi[1]].data, ref[0], want)) : 1.0;
            ok &= cross < 0.5;
            printf("sampler together: armed 3 in one bar %d (a busy channel refused), went in %d (%s; %s; %s), REC1 input 1-2 "
                   "%.5f, REC2 its own input %.5f, REC3 resample %.5f (a frame later %.5f %.5f %.5f), REC2 not the music %.3f "
                   "(want 1: %d)\n",
                   armed, nin, m[0], m[1], m[2], c[0], c[1], c[2], c1[0], c1[1], c1[2], cross, ok);
            sampler_set_latency(0);
        }
        /* the CHOP stop's B + A: the name pop-up. REC1 (in rec/, on DIRT) named FLIP into a new folder, SAMPLES2: its file
         * moved there as FLIP_2BAR.wav (its bars kept), the bank FLIP now, the new set listed, DIRT still in. DIRT's own
         * breaks refused. B cancels with nothing renamed. Then in SAMPLES2, FLIP renamed FLIP-2 where it is */
        {
            engine_set_playing(0);
            ui_set_page(PAGE_CHOP);
            ui_set_chop_channel(0);
            ui_set_chop_row(-2);
            int bi = song.pat.param[0][B_BANK];
            int was_rec = bi >= 0 && bi < nbanks && !strcmp(banks[bi].name, "REC1");
            ui_button(BTN_B, 1), tap(BTN_A, 1), ui_button(BTN_B, 0); /* B + A: the name pop-up */
            int opened = ui_naming();
            int r = 0, c = 0;
            tap(BTN_A, 1); /* NAME: the keyboard */
            tap(BTN_B, 4); /* REC1 deleted */
            np_type("FLIP", &r, &c);
            static uint32_t nfb2[SCREEN_W * SCREEN_H];
            char p[1300];
            ui_draw(nfb2);
            snprintf(p, sizeof p, "%s/name_popup.ppm", out);
            write_ppm(p, nfb2);
            tap(BTN_START, 1); /* done typing */
            tap(BTN_DOWN, 2);  /* FOLDER (+ NEW: SAMPLES2), SAVE */
            tap(BTN_A, 1);
            int closed = !ui_naming();
            char moved[1300], gone[1300];
            snprintf(moved, sizeof moved, "%s/sets/breaks/SAMPLES2/FLIP_2BAR.wav", out);
            snprintf(gone, sizeof gone, "%s/REC1_2BAR.wav", rec);
            int there = access(moved, F_OK) == 0 && access(gone, F_OK) != 0;
            int named = !strcmp(banks[bi].name, "FLIP") && breaks_find_set("SAMPLES2") >= 0 &&
                        !strcmp(breaks_set_name(breaks_set_current()), "DIRT");
            /* DIRT's own: refused, nothing opens */
            ui_set_chop_channel(3);
            int b3 = song.pat.param[3][B_BANK];
            ui_button(BTN_B, 1), tap(BTN_A, 1), ui_button(BTN_B, 0); /* B + A: the name pop-up */
            int dirt_kept = !ui_naming() && strncmp(banks[b3].name, "REC", 3) != 0;
            /* B cancels */
            ui_set_chop_channel(1);
            int b1 = song.pat.param[1][B_BANK];
            ui_button(BTN_B, 1), tap(BTN_A, 1), ui_button(BTN_B, 0); /* B + A: the name pop-up */
            int opened2 = ui_naming();
            tap(BTN_B, 1);
            int cancelled = opened2 && !ui_naming() && !strcmp(banks[b1].name, "REC2");
            /* in SAMPLES2: renamed where it is */
            int in2 = switch_set_wait(breaks_find_set("SAMPLES2"));
            int fi = -1;
            for (int i = 0; i < nbanks; i++)
                fi = !strcmp(banks[i].name, "FLIP") ? i : fi;
            int renamed = 0;
            if (fi >= 0) {
                ui_set_chop_channel(0);
                song.pat.param[0][B_BANK] = fi;
                ui_button(BTN_B, 1), tap(BTN_A, 1), ui_button(BTN_B, 0); /* B + A: the name pop-up */
                r = c = 0;
                tap(BTN_A, 1);
                np_type("-2", &r, &c);
                tap(BTN_START, 1);
                tap(BTN_DOWN, 2), tap(BTN_A, 1); /* FOLDER stays SAMPLES2; SAVE */
                char p2[1300];
                snprintf(p2, sizeof p2, "%s/sets/breaks/SAMPLES2/FLIP-2_2BAR.wav", out);
                renamed = !ui_naming() && access(p2, F_OK) == 0 && access(moved, F_OK) != 0;
            }
            switch_set_wait(breaks_find_set("DIRT"));
            printf("name pop-up: REC1 %d, opened %d, saved %d, FLIP_2BAR.wav in a new SAMPLES2 %d, the bank FLIP and DIRT still "
                   "in %d; DIRT's own refused %d; B cancels %d; renamed FLIP-2 in its set %d (want 1: %d)\n",
                   was_rec, opened, closed, there, named, dirt_kept, cancelled, in2 && renamed,
                   was_rec && opened && closed && there && named && dirt_kept && cancelled && in2 && renamed);
        }
        engine_set_playing(0);
    }
    /* ---- STEPS (B + START): every channel's HIT steps on one page. Opening it changes nothing; a step changed switches
     * that channel alone to steps, the rest of its beat as it was, whatever its length and turn; its locks, the shift's
     * edits, the taps and the erasing; B + START goes on to the channel's rows and back */
    {
#define TAP(b) (ui_button(b, 1), ui_button(b, 0))
#define WITH(h, b) (ui_button(h, 1), TAP(b), ui_button(h, 0))
#define LOCK_AT(v, k) (song.pat.lock[v][cell_step_bit(&song.pat, v, ROW_HIT, k)])
        static uint32_t fb[SCREEN_W * SCREEN_H];
        static int16_t sb[2 * 4096];
        char q[600];
        int same = 1, only = 1, back = 1;
        srand(7);
        ui_set_page(PAGE_PATTERN);
        for (int t = 0; t < 200; t++) { /* any pattern: a step set and cleared again, all the others and their locks as they were */
            song_default();
            Pattern *p = &song.pat;
            for (int v = 0; v < NV; v++) {
                Cell *c = &p->cell[v][ROW_HIT];
                *c = (Cell){1, (uint8_t)(2 + rand() % 31), 1, 0};
                c->hits = (uint8_t)(1 + rand() % c->steps), c->rot = (uint8_t)(rand() % c->steps);
                if (rand() % 2) {
                    pattern_set_step(p, v, 1);
                    c->rot = (uint8_t)(rand() % c->steps); /* (turned after: an older song's can be) */
                    for (int i = 0; i < MAX_STEPS; i++)
                        if (p->step_mask[v][ROW_HIT] >> i & 1u)
                            p->lock[v][i] = (StepLock){(uint8_t)(v == V_BASS ? 0 : rand() % 9), (uint8_t)(LOCK_PITCH0 + rand() % 20 - 9),
                                                       (uint8_t)(rand() % 96), (uint8_t)(rand() % NCOND), (uint8_t)(rand() % 7), (uint8_t)(rand() % 6)};
                }
            }
            int v = t % NV, n = p->cell[v][ROW_HIT].steps, k = rand() % n;
            pattern_set_channel(v);
            Pattern was = *p;
            WITH(BTN_B, BTN_START);
            ui_draw(fb);
            same &= steps_is_open() && !memcmp(&was, p, sizeof was);
            for (int i = 0; i < k; i++)
                TAP(BTN_RIGHT);
            if (cell_hit(&was, v, ROW_HIT, k)) /* (a step cleared loses its locks: not one of those) */
                TAP(BTN_L2);
            else {
                TAP(BTN_A);
                only &= p->step_seq[v] && cell_hit(p, v, ROW_HIT, k);
                TAP(BTN_A);
            }
            for (int u = 0; u < NV; u++)
                for (int i = 0; i < was.cell[u][ROW_HIT].steps; i++) {
                    only &= cell_hit(&was, u, ROW_HIT, i) == cell_hit(p, u, ROW_HIT, i);
                    if (was.step_seq[u] && cell_hit(&was, u, ROW_HIT, i))
                        only &= !memcmp(&was.lock[u][cell_step_bit(&was, u, ROW_HIT, i)], &LOCK_AT(u, i), sizeof(StepLock));
                    for (int r = ROW_ROLL; r <= ROW_ACC; r++)
                        only &= cell_hit(&was, u, r, i) == cell_hit(p, u, r, i) || !pattern_cell(&was, u, r)->on;
                }
            for (int u = 0; u < NV; u++)
                only &= u == v || p->step_seq[u] == was.step_seq[u];
            TAP(BTN_B);
            back &= !steppop_is_open() && !p->mute[v];
        }
        /* the locks: X from none is the channel's own slice, the bass's note its root; Y down again to none */
        song_default();
        undo_forget();
        Pattern *p = &song.pat;
        p->param[0][B_SLICE] = 5;
        for (int v = 0; v < NV; v++)
            p->cell[v][ROW_HIT] = (Cell){1, 16, 4, 0};
        pattern_set_channel(0);
        WITH(BTN_B, BTN_START);
        TAP(BTN_X);
        int lock = LOCK_AT(0, 0).slice == 6;
        TAP(BTN_X), TAP(BTN_Y), TAP(BTN_Y);
        lock &= LOCK_AT(0, 0).slice == 5;
        TAP(BTN_SELECT), TAP(BTN_Y), TAP(BTN_Y), TAP(BTN_SELECT), TAP(BTN_Y), TAP(BTN_SELECT), TAP(BTN_X), TAP(BTN_X), TAP(BTN_SELECT),
            TAP(BTN_X), TAP(BTN_X), TAP(BTN_SELECT), TAP(BTN_X), TAP(BTN_X);
        lock &= LOCK_AT(0, 0).pitch == LOCK_PITCH0 - 2 && LOCK_AT(0, 0).skip == 5 && LOCK_AT(0, 0).roll == LOCK_OFF + 1 &&
                LOCK_AT(0, 0).alt == LOCK_OFF + 1 && LOCK_AT(0, 0).cond == COND_2OF2;
        TAP(BTN_UP); /* round to the bass */
        TAP(BTN_SELECT), TAP(BTN_X);
        lock &= pattern_channel() == V_BASS && LOCK_AT(V_BASS, 0).pitch == LOCK_PITCH0;
        TAP(BTN_DOWN);
        /* the shift: turned, longer, even; copied and pasted; the dice; undone a press at a time */
        StepLock L = LOCK_AT(0, 0);
        WITH(BTN_B, BTN_RIGHT);
        int shift = !cell_hit(p, 0, ROW_HIT, 0) && cell_hit(p, 0, ROW_HIT, 1) && !memcmp(&L, &LOCK_AT(0, 1), sizeof L);
        WITH(BTN_B, BTN_LEFT);
        shift &= !memcmp(&L, &LOCK_AT(0, 0), sizeof L);
        WITH(BTN_B, BTN_L1), TAP(BTN_RIGHT), TAP(BTN_RIGHT), WITH(BTN_B, BTN_R1);
        shift &= cell_hit(p, 0, ROW_HIT, 2) && !memcmp(&L, &LOCK_AT(0, 2), sizeof L) && LOCK_AT(0, 4).slice == 0;
        snprintf(q, sizeof q, "%s/steps.ppm", out);
        for (int i = 0; i < 30; i++)
            ui_tick(100);
        engine_set_playing(1);
        for (int i = 0; i < 12; i++)
            engine_render(sb, 4096);
        ui_draw(fb), write_ppm(q, fb);
        engine_set_playing(0);
        WITH(BTN_B, BTN_R1);
        shift &= !memcmp(&L, &LOCK_AT(0, 4), sizeof L) && !memcmp(&L, &LOCK_AT(0, 12), sizeof L);
        WITH(BTN_R2, BTN_Y);
        shift &= cell_hit(p, 0, ROW_HIT, 2) && LOCK_AT(0, 2).slice == 0 && LOCK_AT(0, 4).slice;
        WITH(BTN_B, BTN_UP);
        shift &= p->cell[0][ROW_HIT].steps == 17 && p->cell[0][ROW_HIT].hits == 5;
        WITH(BTN_R2, BTN_SELECT);
        shift &= p->cell[0][ROW_HIT].steps == 16 && steps_is_open();
        WITH(BTN_B, BTN_A);
        shift &= !p->step_seq[0] && p->cell[0][ROW_HIT].hits == 5 && p->cell[0][ROW_HIT].on;
        WITH(BTN_R2, BTN_SELECT);
        shift &= p->step_seq[0] && LOCK_AT(0, 4).slice;
        uint32_t m0 = p->step_mask[0][ROW_HIT];
        WITH(BTN_B, BTN_SELECT);
        shift &= p->step_mask[0][ROW_HIT] != m0 && steps_is_open();
        /* a channel switched off: A brings it in first */
        p->cell[1][ROW_HIT].on = 0;
        TAP(BTN_DOWN), TAP(BTN_A);
        shift &= p->cell[1][ROW_HIT].on && !p->step_seq[1];
        /* tapped in and erased as it plays, a hold one edit */
        engine_init(RATE);
        song.bpm = 170;
        pattern_set_step(p, 1, 1);
        p->step_mask[1][ROW_HIT] = 0, cell_step_sync(p, 1, ROW_HIT);
        engine_set_playing(1);
        for (int i = 0; i < 20; i++)
            engine_render(sb, 512), ui_tick(10);
        TAP(BTN_R1);
        int live_ok = p->cell[1][ROW_HIT].hits == 1;
        /* at 1/8, a tap ten 16ths in is the channel's own step 5, not the song's 10 */
        p->rate[1] = -2, p->step_mask[1][ROW_HIT] = 0, cell_step_sync(p, 1, ROW_HIT);
        live.step = 0;
        while (live.step < 10)
            engine_render(sb, 1);
        TAP(BTN_R1);
        live_ok &= p->step_mask[1][ROW_HIT] == 1u << 5;
        p->rate[1] = 0;
        p->step_mask[1][ROW_HIT] = 0xffff, cell_step_sync(p, 1, ROW_HIT);
        undo_forget();
        ui_button(BTN_L1, 1);
        for (int i = 0; i < 400 && p->cell[1][ROW_HIT].hits; i++)
            engine_render(sb, 512), ui_tick(10);
        ui_button(BTN_L1, 0);
        live_ok &= p->cell[1][ROW_HIT].hits == 0;
        WITH(BTN_R2, BTN_SELECT);
        live_ok &= p->step_mask[1][ROW_HIT] == 0xffff;
        TAP(BTN_START);
        live_ok &= !live.playing && steps_is_open();
        /* on to its rows, and back */
        WITH(BTN_B, BTN_START);
        int rows = steppop_is_open() && !steps_is_open() && pattern_channel() == 1;
        WITH(BTN_B, BTN_START);
        rows &= steps_is_open();
        TAP(BTN_B);
        rows &= !steppop_is_open();
        printf("steps page: opening changes nothing %d, a step changes that channel alone %d, closes %d; locks %d; turned, pasted, "
               "longer, even, dice, undone %d; tapped and erased %d; its rows and back %d (want 1: %d)\n", same, only, back, lock, shift,
               live_ok, rows, same && only && back && lock && shift && live_ok && rows);
        song_default();
        engine_init(RATE);
        undo_forget();
#undef TAP
#undef WITH
#undef LOCK_AT
    }
    test_movers(out);
    /* ---- the button grammar: B tapped mutes the channel you're on (PATTERN, CHOP, BASS, MIX; SONG and PERFORM
     * nothing), B used as the shift mutes nothing, B closes a pop-up when let go; B + X / Y in big steps; every
     * footer fits beside its margin, plain and with B held */
    {
        Song was = song;
        song_default();
        undo_forget();
        int mix_was = mix_channel();
        int taps = 1;
        static const int pg[] = {PAGE_PATTERN, PAGE_CHOP, PAGE_BASS, PAGE_MIX};
        for (int i = 0; i < 4; i++) {
            ui_set_page(pg[i]);
            if (pg[i] == PAGE_MIX)
                mix_set_channel(1);
            if (pg[i] == PAGE_CHOP)
                ui_set_chop_row(0), ui_set_chop_channel(1);
            if (pg[i] == PAGE_PATTERN)
                pattern_set_channel(1);
            int v = pg[i] == PAGE_BASS ? V_BASS : 1;
            ui_button(BTN_B, 1);
            taps &= !song.pat.mute[v]; /* (not on the press) */
            ui_button(BTN_B, 0);
            taps &= song.pat.mute[v];
            ui_button(BTN_B, 1), ui_button(BTN_B, 0);
            taps &= !song.pat.mute[v];
        }
        ui_set_page(PAGE_SONG);
        Song s0 = song;
        ui_button(BTN_B, 1), ui_button(BTN_B, 0);
        taps &= !memcmp(&s0, &song, sizeof song);
        /* the shift: B + X on CHOP's PITCH, an octave; letting go of B after mutes nothing */
        ui_set_page(PAGE_CHOP);
        ui_set_chop_channel(0);
        ui_set_chop_row(B_PITCH);
        int p0 = song.pat.param[0][B_PITCH];
        ui_button(BTN_B, 1), ui_button(BTN_X, 1), ui_button(BTN_X, 0), ui_button(BTN_B, 0);
        int big = song.pat.param[0][B_PITCH] == p0 + 12 && !song.pat.mute[0];
        ui_set_page(PAGE_MIX);
        mix_set_channel(0);
        mix_set_row(0);
        int l0 = song.vol[0];
        ui_button(BTN_B, 1), ui_button(BTN_Y, 1), ui_button(BTN_Y, 0), ui_button(BTN_B, 0);
        big &= song.vol[0] == l0 - 10 && !song.pat.mute[0];
        /* MIX: A solos */
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        int solo = song.solo[0] && !song.pat.mute[0];
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        solo &= !song.solo[0];
        /* pop-ups: B + START opens, B tapped closes (and mutes nothing) */
        ui_set_page(PAGE_PATTERN);
        pattern_set_channel(0);
        ui_button(BTN_B, 1), ui_button(BTN_START, 1), ui_button(BTN_START, 0), ui_button(BTN_B, 0);
        int pops = steppop_is_open();
        ui_button(BTN_B, 1), ui_button(BTN_B, 0);
        pops &= !steppop_is_open() && !song.pat.mute[0];
        ui_set_page(PAGE_PERFORM);
        ui_button(BTN_B, 1), ui_button(BTN_START, 1), ui_button(BTN_START, 0), ui_button(BTN_B, 0);
        pops &= perfpop_is_open();
        ui_button(BTN_B, 1), ui_button(BTN_B, 0);
        pops &= !perfpop_is_open();
        /* the footers: on every page and CHOP's stops and SONG's rows, plain and with B held, inside the screen */
        int fit = 1, widest = 0;
        char wide[120] = "";
        for (int b = 0; b < 2; b++) {
            if (b)
                ui_button(BTN_B, 1);
            for (int p = 0; p < PAGE_COUNT; p++) {
                ui_set_page(p);
                int rows = p == PAGE_CHOP ? 4 : p == PAGE_SONG ? SG_N : 1;
                for (int r = 0; r < rows; r++) {
                    if (p == PAGE_CHOP)
                        ui_set_chop_row(r - 3);
                    if (p == PAGE_SONG)
                        ui_set_song_row(r);
                    int w;
                    const char *h = ui_hint(&w);
                    if (w > widest)
                        widest = w, snprintf(wide, sizeof wide, "%s", h);
                    fit &= w <= SCREEN_W - 20;
                }
            }
            if (b)
                ui_button(BTN_B, 0);
        }
        ui_set_chop_row(0);
        mix_set_channel(mix_was);
        ui_set_page(PAGE_PATTERN);
        song = was;
        printf("button grammar: B tapped mutes, not on SONG %d; B + X / Y big steps %d; MIX's A solos %d; B + START opens, "
               "B closes %d; every hint fits %d (widest %d px: %s) (want 1: %d)\n",
               taps, big, solo, pops, fit, widest, wide, taps && big && solo && pops && fit);
    }

    /* ---- the review's fixes: a chain entry out takes its scene with it (the one playing kept); a sync start plays
     * step 0's bar line (the chain's first entry in); a nudge back over a bar line doesn't run it twice; a song
     * switching in drops the old one's anchor; R2 + Y where there's nothing to clear doesn't fall through to Y; a
     * PERFORM hold ends when it's let go with B held; START plays in a pop-up, which stays open */
    {
        static int16_t rp[2 * 64];
        song_default();
        engine_set_playing(0);
        for (int k = 0; k < 3; k++)
            song.chain_slot[k] = (uint8_t)k, song.chain_bars[k] = 1, slot_save(k);
        song.chain_scene[0] = 0, song.chain_scene[1] = 1, song.chain_scene[2] = 0;
        song.chain_n = 3;
        live.chain_pos = 2;
        chain_remove(0);
        int entry_out = song.chain_n == 2 && song.chain_slot[0] == 1 && song.chain_scene[0] == 1 && song.chain_scene[1] == 0 &&
                  !song.chain_scene[2] && live.chain_pos == 1;
        /* sync start: playing, then the position just past 0 (as a leader's packet puts it) */
        song.chain_on = 1;
        engine_set_playing(1);
        engine_set_position(0.05);
        int start = live.chain_pos == 0;
        while (live.step < 16)
            engine_render(rp, 64);
        int at16 = live.chain_pos == 1;
        engine_set_position(15.6); /* a follower's nudge back */
        while (live.step < 17)
            engine_render(rp, 64);
        int nudge = at16 && live.chain_pos == 1; /* (twice would be back on entry 0) */
        engine_set_playing(0);
        song.chain_on = 0, song.chain_n = 0, live.chain_pos = -1;
        /* a song switching in: the anchor dropped in the old one goes */
        char sp[700];
        snprintf(sp, sizeof sp, "%s/review.sav", out);
        int sv = song_file_save(sp, song.bpm);
        engine_anchor_drop();
        engine_set_playing(1);
        int ld = song_file_load(sp); /* queued: in at the next switch (the bar line) */
        for (int i = 0; i < 2000 && live.queued_song; i++) /* (in at the bar line) */
            engine_render(rp, 64);
        int anchor_gone = sv && ld && !live.anchor && !live.queued_song;
        remove(sp);
        engine_set_playing(0);
        /* R2 + Y on PERFORM: not ENERGY down */
        ui_set_page(PAGE_PERFORM);
        live.energy = 0.5f;
        ui_button(BTN_R2, 1), ui_button(BTN_Y, 1), ui_button(BTN_Y, 0), ui_button(BTN_R2, 0);
        int r2y = live.energy == 0.5f;
        live.energy = 0.f;
        /* a hold of < (BRK1), B pressed during it, < let go first */
        song.pat.mute[0] = 0;
        ui_button(BTN_LEFT, 1);
        ui_tick(400);
        int held_mute = song.pat.mute[0] || live.mute_due[0] == 2;
        ui_button(BTN_B, 1), ui_button(BTN_LEFT, 0), ui_button(BTN_B, 0);
        int hold = held_mute && !song.pat.mute[0] && live.mute_due[0] != 2;
        /* START in the JOURNEY pop-up */
        ui_button(BTN_B, 1), ui_button(BTN_START, 1), ui_button(BTN_START, 0), ui_button(BTN_B, 0);
        int was_open = perfpop_is_open();
        ui_button(BTN_START, 1), ui_button(BTN_START, 0);
        int start_pop = was_open && perfpop_is_open() && live.playing;
        engine_set_playing(0);
        ui_button(BTN_B, 1), ui_button(BTN_B, 0); /* (closes it) */
        ui_set_page(PAGE_PATTERN);
        for (int k = 0; k < 3; k++)
            slot_clear(k);
        printf("review fixes: chain entry out with its scene %d; sync start plays the bar line %d, a nudge back not "
               "twice %d; a song in drops the anchor %d; R2+Y not Y %d; a hold ends with B held %d; START in a pop-up "
               "%d (want 1: %d)\n",
               entry_out, start, nudge, anchor_gone, r2y, hold, start_pop,
               entry_out && start && nudge && anchor_gone && r2y && hold && start_pop);
    }
    /* brickio's shared controls time the repeats: held Y on MIX steps once, again at 320 ms (not before), then
     * every 70 ms (320, 390 ... 600: six in all); A (MIX's solo) never repeats */
    {
        Song was = song;
        ui_set_page(PAGE_MIX);
        int steps = 0, at310 = 0;
        Song prev = song;
        ui_button(BTN_Y, 1);
        for (int t = 0; t <= 600; t += 10) {
            if (t)
                ui_tick(10);
            if (memcmp(&song, &prev, sizeof song))
                steps++, prev = song;
            if (t == 310)
                at310 = steps;
        }
        ui_button(BTN_Y, 0);
        memset(song.solo, 0, NV);
        ui_button(BTN_A, 1);
        for (int t = 0; t < 1000; t += 10)
            ui_tick(10);
        ui_button(BTN_A, 0);
        int solos = 0;
        for (int v = 0; v < NV; v++)
            solos += song.solo[v];
        printf("shared controls: Y held 600 ms %d steps (want 6), by 310 ms %d (want 1), A held solos %d (want 1 at most: %d)\n",
               steps, at310, solos, steps == 6 && at310 == 1 && solos <= 1);
        song = was;
    }
    test_routing();
    test_input(out);
    test_input_more();
    test_input_mix(out);
    test_rate(out); /* (last: it draws fills and remixes, which the ones above count) */
    breaks_free();
    return 0;
}
