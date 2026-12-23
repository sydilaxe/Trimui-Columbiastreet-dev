/* The TrimUI's LEDs: see leds.h. */
#include "leds.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "engine.h"

enum { Z_F1, Z_F2, Z_M, Z_LR, NZONE };
static const char *const zone_name[NZONE] = {"f1", "f2", "m", "lr"};
/* the brightness each zone's colour is scaled by, in the driver: shared by F1 and F2 */
static const char *const scale_name[] = {"max_scale_f1f2", "max_scale", "max_scale_lr"};
#define NSCALE 3
#define LED_SCALE 60 /* bright enough to read in daylight, not glaring */

/* the channels' colours, as on screen */
static const uint32_t chan_col[NV] = {0xff5a46, 0xffb428, 0x5adc8c, 0x46b4ff, 0xb478ff};
#define COL_SCENE 0xff2030 /* a mute scene on: the screen's MUTE red */
#define COL_BAR 0xff6414   /* the bar's first beat: the wordmark's orange */
#define COL_BEAT 0xb4b4b4  /* the other beats */
#define COL_CLIP 0xff0000
#define COL_NEXT 0x30ff60 /* a change of pattern on its way: the last bar counts down to it */
#define COL_LAND 0xffffff /* and when it lands */
#define COL_HOT 0xff3c14  /* ENERGY up: the beats warmer */
#define COL_COOL 0x3c78ff /* ENERGY down: cooler */

/* the cues, worked out each update: the last bar before a change of pattern (0 none, 1-4 the beats lit so far),
 * the white flash as it lands (0..1) */
static int cue_count;
static float cue_land;
static int gen_ok; /* 0: the next update takes live.pat_gen as it is (no flash for what came before the LEDs ran) */

/* the Brick Pro, LED by LED (frame_hex): its 23 LEDs, as mapped on a Brick
 * Pro: 1-8 the top bar left to right, 9 F2, 10 F1, 11-14 the left ring and
 * 15-18 the right ring (each upper left, lower left, lower right, upper
 * right), 19 L1, 20 L2, 21 R2, 22 R1 */
#define NFRAME 23
#define F_BAR 0
#define F_F2 8
#define F_F1 9
#define F_RING_L 10
#define F_RING_R 14
#define F_SHOULDER 18
static int frame_mode;
static uint32_t want_frame[NFRAME], written_frame[NFRAME];
static int frame_written;
static volatile uint32_t out_peak[2];
static float stk[4]; /* lx, ly, rx, ry (y up) */
#define COL_FILTER 0x46b4ff
static const uint32_t fx_col[4] = {0xff6414, 0xffb428, 0xb478ff, 0xff2030}; /* repeat 1/8, 1/16, reverse, tape stop */

static char dir[256] = "/sys/class/led_anim";
static int on;
static pthread_t thread;
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static volatile int running;
static uint32_t want[NZONE], written[NZONE];
static int have_written[NZONE];
/* what was there at start, to put back; kept in SAVED_FILE until it is put
 * back, so a crash or a kill doesn't lose the user's own LED settings (the
 * next start takes them from there) */
#define SAVED_FILE "leds_saved.txt"
static char saved_col[NZONE][16], saved_eff[NZONE][8], saved_scale[NSCALE][8], saved_enable[8]; /* as read: short */

static int put(const char *name, const char *val)
{
    char p[320];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "w");
    if (!f)
        return 0;
    int ok = fputs(val, f) >= 0 && (val[0] && val[strlen(val) - 1] == '\n' ? 1 : fputc('\n', f) != EOF);
    return fclose(f) == 0 && ok;
}

static void get(const char *name, char *out, int n)
{
    char p[320];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    out[0] = 0;
    FILE *f = fopen(p, "r");
    if (!f)
        return;
    if (!fgets(out, n, f))
        out[0] = 0;
    out[strcspn(out, " \n")] = 0;
    fclose(f);
}

/* a zone's colour: the driver takes RRGGBB, and a new colour shows once the
 * effect is written again (4: static) */
static void write_zone(int z, uint32_t c)
{
    char name[32], v[16];
    snprintf(name, sizeof name, "effect_rgb_hex_%s", zone_name[z]);
    snprintf(v, sizeof v, "%06X\n", (unsigned)(c & 0xffffff));
    put(name, v);
    snprintf(name, sizeof name, "effect_%s", zone_name[z]);
    put(name, "4\n");
}

static void flush_frame(void)
{
    uint32_t f[NFRAME];
    pthread_mutex_lock(&mx);
    memcpy(f, want_frame, sizeof f);
    pthread_mutex_unlock(&mx);
    if (frame_written && !memcmp(f, written_frame, sizeof f))
        return;
    char v[NFRAME * 7 + 2];
    for (int i = 0; i < NFRAME; i++)
        snprintf(v + i * 7, 8, "%06X ", (unsigned)(f[i] & 0xffffff));
    strcat(v, "\n");
    put("frame_hex", v);
    memcpy(written_frame, f, sizeof f);
    frame_written = 1;
}

void leds_flush(void)
{
    if (frame_mode) {
        flush_frame();
        return;
    }
    uint32_t w[NZONE];
    pthread_mutex_lock(&mx);
    memcpy(w, want, sizeof w);
    pthread_mutex_unlock(&mx);
    for (int z = 0; z < NZONE; z++)
        if (!have_written[z] || w[z] != written[z]) {
            write_zone(z, w[z]);
            written[z] = w[z];
            have_written[z] = 1;
        }
}

static void *led_thread(void *arg)
{
    (void)arg;
    while (running) {
        leds_flush();
        usleep(25000);
    }
    return NULL;
}

int leds_start(void)
{
    const char *e = getenv("CS_LEDS");
    if (e && *e && !atoi(e))
        return 0;
    const char *d = getenv("CS_LED_DIR");
    if (d && *d)
        snprintf(dir, sizeof dir, "%s", d);
    char p[320];
    snprintf(p, sizeof p, "%s/effect_rgb_hex_f1", dir);
    if (access(p, W_OK) != 0)
        return 0; /* no such LEDs here (or not ours to write) */
    FILE *sf = fopen(SAVED_FILE, "r");
    int from_file = 0;
    if (sf) { /* the last run didn't get to put them back */
        int n = 0;
        for (int z = 0; z < NZONE; z++)
            n += fscanf(sf, "%15s %7s", saved_col[z], saved_eff[z]);
        for (int i = 0; i < NSCALE; i++)
            n += fscanf(sf, "%7s", saved_scale[i]);
        n += fscanf(sf, "%7s", saved_enable);
        fclose(sf);
        from_file = n == 2 * NZONE + NSCALE + 1;
    }
    if (!from_file) {
        for (int z = 0; z < NZONE; z++) {
            char name[32];
            snprintf(name, sizeof name, "effect_rgb_hex_%s", zone_name[z]);
            get(name, saved_col[z], sizeof saved_col[z]);
            snprintf(name, sizeof name, "effect_%s", zone_name[z]);
            get(name, saved_eff[z], sizeof saved_eff[z]);
            if (!saved_col[z][0])
                strcpy(saved_col[z], "-");
            if (!saved_eff[z][0])
                strcpy(saved_eff[z], "0");
        }
        for (int i = 0; i < NSCALE; i++) {
            get(scale_name[i], saved_scale[i], sizeof saved_scale[i]);
            if (!saved_scale[i][0])
                strcpy(saved_scale[i], "-");
        }
        get("effect_enable", saved_enable, sizeof saved_enable);
        if (!saved_enable[0])
            strcpy(saved_enable, "-");
        if ((sf = fopen(SAVED_FILE, "w"))) {
            for (int z = 0; z < NZONE; z++)
                fprintf(sf, "%s %s\n", saved_col[z], saved_eff[z]);
            for (int i = 0; i < NSCALE; i++)
                fprintf(sf, "%s\n", saved_scale[i]);
            fprintf(sf, "%s\n", saved_enable);
            fclose(sf);
        }
    }
    char v[16];
    snprintf(v, sizeof v, "%d\n", LED_SCALE);
    for (int i = 0; i < NSCALE; i++)
        put(scale_name[i], v);
    {
        const char *fm = getenv("CS_LED_FRAME");
        snprintf(p, sizeof p, "%s/frame_hex", dir);
#ifdef CS_BRICKPRO
        frame_mode = access(p, W_OK) == 0 && !(fm && *fm == '0');
#else
        frame_mode = fm && *fm == '1' && access(p, W_OK) == 0; /* the Brick: only on request (tests) */
#endif
    }
    put("effect_enable", frame_mode ? "0\n" : "1\n"); /* the frame shows while the named effects are off */
    memset(want_frame, 0, sizeof want_frame);
    frame_written = 0;
    for (int z = 0; z < NZONE; z++) {
        char name[32];
        snprintf(name, sizeof name, "effect_cycles_%s", zone_name[z]);
        put(name, "-1\n");
    }
    memset(want, 0, sizeof want);
    memset(have_written, 0, sizeof have_written);
    gen_ok = 0;
    on = 1;
    running = 1;
    if (pthread_create(&thread, NULL, led_thread, NULL) != 0) {
        running = 0;
        leds_flush(); /* at least dark to start with */
    }
    return 1;
}

void leds_stop(void)
{
    if (!on)
        return;
    if (running) {
        running = 0;
        pthread_join(thread, NULL);
    }
    if (frame_mode) { /* dark, then the named effects started again below */
        char v[NFRAME * 7 + 2];
        for (int i = 0; i < NFRAME; i++)
            memcpy(v + i * 7, "000000 ", 7);
        v[NFRAME * 7] = '\n', v[NFRAME * 7 + 1] = 0;
        put("frame_hex", v);
        frame_mode = 0;
    }
    /* back as they were: colour, then effect (which shows it), brightness */
    for (int z = 0; z < NZONE; z++) {
        char name[32];
        if (strcmp(saved_col[z], "-")) {
            snprintf(name, sizeof name, "effect_rgb_hex_%s", zone_name[z]);
            put(name, saved_col[z]);
        }
        snprintf(name, sizeof name, "effect_%s", zone_name[z]);
        put(name, saved_eff[z]);
    }
    for (int i = 0; i < NSCALE; i++)
        if (strcmp(saved_scale[i], "-"))
            put(scale_name[i], saved_scale[i]);
    if (strcmp(saved_enable, "-"))
        put("effect_enable", saved_enable);
    remove(SAVED_FILE);
    on = 0;
}

/* a colour at a brightness 0..1 */
static uint32_t scale(uint32_t c, float k)
{
    k = k < 0.f ? 0.f : k > 1.f ? 1.f : k;
    uint32_t r = (uint32_t)(((c >> 16) & 255) * k), g = (uint32_t)(((c >> 8) & 255) * k), b = (uint32_t)((c & 255) * k);
    return r << 16 | g << 8 | b;
}

static uint64_t ms_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

/* a colour at an intensity 0..1, on a curve so that halfway looks about half as bright, in eighths */
static uint32_t glow(uint32_t c, float t)
{
    t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
    return scale(c, powf(floorf(t * 8.f + 0.5f) / 8.f, 1.8f));
}

/* a ring's four corners (upper left, lower left, lower right, upper right) lit toward where the stick points */
static void ring(float x, float y, uint32_t c, uint32_t *out)
{
    static const float cx[4] = {-1.f, -1.f, 1.f, 1.f}, cy[4] = {1.f, -1.f, -1.f, 1.f};
    for (int k = 0; k < 4; k++)
        out[k] = glow(c, x * cx[k] + y * cy[k]);
}

/* the top bar: each channel's level from the centre out over -42 .. 0 dB, green, then amber and red */
static void meter(float l, float r, uint32_t *bar)
{
    static const uint32_t col[4] = {0x20d040, 0x20d040, 0xffb020, 0xff2010};
    float lv[2] = {l, r};
    for (int c = 0; c < 2; c++) {
        float db = lv[c] > 1e-6f ? 20.f * log10f(lv[c]) : -120.f, lit = (db + 42.f) / 42.f * 4.f;
        for (int k = 0; k < 4; k++)
            bar[c ? 4 + k : 3 - k] = glow(col[k], lit - k);
    }
}

/* a colour mixed toward another, 0..1 */
static uint32_t mix(uint32_t a, uint32_t b, float t)
{
    t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
    uint32_t o = 0;
    for (int sh = 0; sh <= 16; sh += 8)
        o |= (uint32_t)((float)(a >> sh & 255) * (1.f - t) + (float)(b >> sh & 255) * t + 0.5f) << sh;
    return o;
}

static void frame_compose(uint32_t *f, uint32_t f1, uint32_t f2, uint32_t beat_col, float beat_k)
{
    f[F_F1] = f1, f[F_F2] = f2;
    static float lev[2];
    for (int c = 0; c < 2; c++) { /* falls back over about a third of a second (called every ~33 ms) */
        float p = __atomic_exchange_n(&out_peak[c], 0, __ATOMIC_RELAXED) / 32000.f;
        lev[c] = p > lev[c] ? p : lev[c] * 0.82f;
    }
    meter(lev[0], lev[1], f + F_BAR);
    if (cue_land > 0.f) /* a change landing: the whole bar white, fading */
        for (int k = 0; k < 8; k++)
            f[F_BAR + k] = glow(COL_LAND, cue_land);
    else if (cue_count) /* the bar before it: green from the edges in, two more each beat */
        for (int k = 0; k < 4; k++)
            f[F_BAR + k] = f[F_BAR + 7 - k] = k < cue_count ? COL_NEXT : 0;
    for (int k = 0; k < 4; k++)
        f[F_SHOULDER + k] = cue_land > 0.f ? glow(COL_LAND, cue_land) : scale(beat_col, beat_k);
    ring(stk[0], stk[1], COL_FILTER, f + F_RING_L);
    /* the right ring in the colour of the effect the stick points to: up repeat 1/8, right 1/16, left
     * reverse, down tape stop */
    float rx = stk[2], ry = stk[3];
    int fx = fabsf(ry) >= fabsf(rx) ? (ry > 0.f ? FX_REPEAT8 : FX_TAPESTOP) : (rx > 0.f ? FX_REPEAT16 : FX_REVERSE);
    ring(rx, ry, fx_col[fx], f + F_RING_R);
}

void leds_update(int scene_on)
{
    if (!on)
        return;
    uint32_t w[NZONE];
    w[Z_F1] = scene_on == 0 ? COL_SCENE : 0;
    w[Z_F2] = scene_on == 1 ? COL_SCENE : 0;

    /* the tempo: each beat (four 16ths) starts a flash that fades over the
     * beat, in steps so the driver isn't written every frame */
    static int last_step = -1;
    static uint64_t beat_at;
    static int bar_beat;
    uint64_t now = ms_now();
    int step = live.step;
    if (live.playing && step != last_step && step % 4 == 0) {
        beat_at = now;
        bar_beat = step % 16 == 0;
    }
    last_step = step;
    float beat_ms = 60000.f / (song.bpm > 1.f ? song.bpm : 120.f);
    float t = live.playing && beat_at ? (float)(now - beat_at) / beat_ms : 1.f;
    float k = t < 1.f ? floorf((1.f - t) * (1.f - t) * 6.f + 0.5f) / 6.f : 0.f;
    uint32_t beat_col = bar_beat ? COL_BAR : COL_BEAT;
    /* ENERGY: the beats between the bar's first warmer up, cooler down */
    if (!bar_beat && live.energy != 0.f)
        beat_col = mix(COL_BEAT, live.energy > 0.f ? COL_HOT : COL_COOL, fabsf(live.energy));
    /* a change of pattern: the last bar before it counts down (a beat at a time), then a white flash as it lands */
    static uint32_t gen_seen;
    static uint64_t land_at;
    uint32_t gen = live.pat_gen;
    if (!gen_ok || !live.playing)
        gen_seen = gen, gen_ok = 1, land_at = 0;
    else if (gen != gen_seen) {
        gen_seen = gen;
        land_at = now;
    }
    float lt = land_at ? (float)(now - land_at) / (beat_ms * 0.75f) : 1.f;
    cue_land = live.playing && lt < 1.f ? 1.f - lt : 0.f;
    int left = engine_change_in();
    cue_count = left > 0 && left <= 16 ? 4 - (left - 1) / 4 : 0;
    uint32_t cue_fx = 0; /* a fill or a remix in the bar the countdown has: its colour goes to the triggers */
    /* a fill or a remix playing: the beat in its style's colour, never fully dark */
    if (live.playing && live.fill_to > 0 && step >= live.fill_from && step < live.fill_to)
        beat_col = cue_fx = fill_style_rgb(live.fill_style), k = 0.35f + 0.65f * k;
    else if (live.playing && live.remix_to > 0 && step >= live.remix_from && step < live.remix_to)
        beat_col = cue_fx = remix_style_rgb(live.remix_style), k = 0.35f + 0.65f * k;
    w[Z_M] = scale(beat_col, k);
    if (cue_land > 0.f) /* the Brick's bar: white as it lands, green building through the bar before */
        w[Z_M] = glow(COL_LAND, cue_land);
    else if (cue_count)
        w[Z_M] = scale(COL_NEXT, (0.25f + 0.75f * k) * (float)cue_count / 4.f);

    /* the sound: the master's level, in the loudest channel's colour */
    int loud = 0;
    for (int v = 1; v < NV; v++)
        if (live.meter[v] > live.meter[loud])
            loud = v;
    float lvl = live.meter[NV];
    if (lvl > 0.98f)
        w[Z_LR] = COL_CLIP;
    else
        w[Z_LR] = scale(chan_col[loud], floorf(fminf(1.f, lvl * 1.25f) * 8.f + 0.5f) / 8.f);
    if (cue_land > 0.f)
        w[Z_LR] = glow(COL_LAND, cue_land);
    else if (cue_count && cue_fx) /* the bar has the countdown: the fill's colour on the triggers instead */
        w[Z_LR] = scale(cue_fx, k);

    uint32_t f[NFRAME] = {0};
    if (frame_mode)
        frame_compose(f, w[Z_F1], w[Z_F2], beat_col, k);
    pthread_mutex_lock(&mx);
    memcpy(want, w, sizeof want);
    memcpy(want_frame, f, sizeof want_frame);
    pthread_mutex_unlock(&mx);
}

void leds_sticks(float lx, float ly, float rx, float ry) { stk[0] = lx, stk[1] = ly, stk[2] = rx, stk[3] = ry; }

void leds_audio(const short *s, int frames)
{
    int m[2] = {0, 0};
    for (int i = 0; i < frames; i++)
        for (int c = 0; c < 2; c++) {
            int a = s[i * 2 + c] < 0 ? -s[i * 2 + c] : s[i * 2 + c];
            if (a > m[c])
                m[c] = a;
        }
    for (int c = 0; c < 2; c++) {
        uint32_t want_p = (uint32_t)m[c], was = __atomic_load_n(&out_peak[c], __ATOMIC_RELAXED);
        while (want_p > was &&
               !__atomic_compare_exchange_n(&out_peak[c], &was, want_p, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            ;
    }
}
