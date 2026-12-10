/* TrimUI Brick, Brick Hammer and Brick Pro front-end: SDL2 as shipped with
 * MustardOS (Allwinner A133P: four Cortex-A53 cores, 1 GB, a 1024x768
 * screen), reading the buttons of MustardOS's controller. The 640x480 pages are drawn as
 * on the Miyoo and scaled 1.6x to fill the screen. As in Jaffedrone's TrimUI port: the TrimUI's joystick
 * buttons, USB audio output with hot-plug, USB MIDI clock, memory locked.
 *
 * Built twice: CS_BRICKPRO adds the Brick Pro's two analog sticks (and makes
 * the self-updater fetch the Brick Pro's package). */
#define _GNU_SOURCE
#include <SDL2/SDL.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "aclock.h"
#include "breaks.h"
#include "engine.h"
#include "gfx.h"
#include "leds.h"
#include "link.h"
#include "midi.h"
#include "perflog.h"
#include "net.h"
#include "sync.h"
#include "ui.h"
#include "update.h"
#include "route.h"
#include "sampler.h"
#include "usbaudio.h"
#include "uapanel.h"

#ifdef CS_BRICKPRO
#define DEVICE_NAME "TrimUI Brick Pro"
#else
#define DEVICE_NAME "TrimUI Brick"
#endif

#define SAVE_PATH "columbia.sav"
#define BREAK_DIR "breaks"
#define BASS_DIR "bass"
#define SET_CHOICE "breakset.txt" /* the set of breaks picked last */
#define CA_BUNDLE "cacert.pem"
#define REC_DIR "rec"           /* the sampler's recordings */
#define AUDIO_TXT "audio.txt"   /* brickio's choices: the device, the buffer, for each interface */
#define ROUTING_TXT "routing.txt" /* the outputs on a multichannel interface (route.h), the sampler's input */

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000;
}

static volatile sig_atomic_t got_signal;
static void on_signal(int s) { got_signal = s; }

static int env_int(const char *name, int def)
{
    const char *v = getenv(name);
    return v && *v ? atoi(v) : def;
}

/* ------------------------------------------------------------- audio */

/* Two paths. brickio (lib/brickio, the default): a USB interface straight
 * through ALSA from one real-time thread, both ways on one interface (DUPLEX:
 * its input for the sampler, a period in and out), the speaker through SDL
 * otherwise; the device, buffer and latency its, kept in audio.txt. SDL
 * (CS_AUDIO_PATH=sdl): the output alone, as before brickio. The engine makes
 * 16-bit stereo either way, so it sounds the same. */
static int use_bio;
static pthread_mutex_t bio_mx;
static SDL_AudioDeviceID dev;
static char dev_name[128]; /* "" is the system's own output */
static int rate, bufsz;
/* the UI's and MIDI's edits against the audio callback; dev_mx keeps the
 * device from being swapped (USB audio plugged in) while one is held */
static pthread_mutex_t dev_mx = PTHREAD_MUTEX_INITIALIZER;
static void lock(void)
{
    if (use_bio) {
        pthread_mutex_lock(&bio_mx);
        return;
    }
    pthread_mutex_lock(&dev_mx);
    if (dev)
        SDL_LockAudioDevice(dev);
}
static void unlock(void)
{
    if (use_bio) {
        pthread_mutex_unlock(&bio_mx);
        return;
    }
    if (dev)
        SDL_UnlockAudioDevice(dev);
    pthread_mutex_unlock(&dev_mx);
}

/* one block of the engine, the audio lock held: the audio clock told where it
 * is, the sampler given the block (and each break channel's input, NULL for
 * none, and the leading Brick's sound over the link with its position).
 * stems / leave: each source on its own as well, and the ones taken out of the
 * mix (engine_render_mc) */
static int link_rx; /* a leading Brick's sound can come in on the bottom port */
static void render(const float *const *in, int16_t *s, int frames, float *stems, unsigned leave)
{
    static float lk[2 * 2048];
    double p0 = engine_position(), spf = engine_steps_per_frame(), lpos = -1.0;
    engine_input_mc(in); /* each break channel's IN plays its own input (its REC IN pair) */
    engine_render_mc(s, stems, leave, frames);
    aclock_made(frames, engine_position(), engine_steps_per_frame());
    int lrx = link_rx && frames <= 2048; /* (brickio's blocks are; the SDL path's at most CS_BUFFER) */
    if (lrx)
        midi_link_pull(lk, frames, &lpos);
    sampler_audio_mc(in, lrx ? lk : NULL, lpos, s, frames, p0, spf);
}

static void audio_cb(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    uint64_t t0 = perf_audio_begin(len / 4); /* the log's load and dropout counters */
    aclock_request(t0, len / 4);
    render(NULL, (int16_t *)stream, len / 4, NULL, 0);
    perf_audio_output((const int16_t *)stream, len / 4); /* JUMP: a click made here */
    leds_audio((const short *)stream, len / 4);          /* the top bar's level meter (Brick Pro) */
    perf_audio_end(t0);
}

/* brickio's audio thread (process_mc, brickio 0.7.2): every channel of the
 * interface in and out, routed by the table route_publish handed over (route.h):
 * multichannel off, the mix on the pop-up's pair and the input from its pair, as
 * before; on, 1-2 the mix and each source where it was sent. in_ch and out_ch
 * are read each call (a hot-plug changes them). The engine's 16-bit mix turned to
 * float at the very end (the same samples as on the SDL path). Nothing here
 * allocates, logs or touches a file; the engine's own lock (bio_mx, shared with the
 * screen's edits) is the one lock, as before */
#define BIO_MAX 2048
static RouteBox routes;
static void bio_process_mc(const float *in, int in_ch, float *out, int out_ch, int frames, int have_input, void *ud)
{
    (void)ud;
    static int16_t s[2 * BIO_MAX];
    static float st[RT_NREC][2 * BIO_MAX], stems[(size_t)BIO_MAX * STEM_W];
    const RouteTable *t = route_acquire(&routes);
    const RouteOut *o = route_out_for(t, out_ch);
    /* each break channel's sampler its own pair (the same pair copied once and shared) */
    const RouteIn *ri[RT_NREC];
    const float *ins[RT_NREC];
    int own[RT_NREC];
    for (int v = 0; v < RT_NREC; v++) {
        ri[v] = route_rec_for(t, v, in_ch);
        own[v] = v;
        for (int u = 0; u < v; u++)
            if (own[u] == u && ri[u]->l == ri[v]->l && ri[u]->r == ri[v]->r) {
                own[v] = u;
                break;
            }
        ins[v] = st[own[v]];
    }
    float *sm = o->lanes ? stems : NULL;
    int live_in = have_input && in && in_ch > 0;
    uint64_t t0 = perf_audio_begin(frames);
    aclock_request(t0, frames);
    for (int done = 0; done < frames;) {
        int n = frames - done < BIO_MAX ? frames - done : BIO_MAX;
        if (live_in)
            for (int v = 0; v < RT_NREC; v++)
                if (own[v] == v)
                    route_in(ri[v], in + (size_t)done * (size_t)in_ch, in_ch, st[v], n);
        pthread_mutex_lock(&bio_mx);
        render(live_in ? ins : NULL, s, n, sm, o->leave);
        pthread_mutex_unlock(&bio_mx);
        route_out(o, s, sm, out + (size_t)done * (size_t)(out_ch > 0 ? out_ch : 0), out_ch, n);
        perf_audio_output(s, n);
        leds_audio(s, n);
        done += n;
    }
    perf_audio_end(t0);
    route_release(&routes);
}

/* what the sound takes to be heard, and the input's lateness for the sampler:
 * brickio's figure for the interface open (measured from the driver's own
 * queues once DUPLEX has run 3 s), CS_SYNC_LATENCY (frames) over it. Each
 * Brick times its clock out, the link and the phase lock to its own heard
 * sound, so Bricks with different interfaces meet at the speakers.
 * The audio clock starts over only when the interface opens (bio_opened);
 * a later change (the measurement settling) is taken gradually
 * (aclock_set_latency), so the clock out never jumps: starting it over each
 * time made the clock out follow the callbacks' raw jitter */
static float lat_ms = -1.f;
static void bio_latency(void)
{
    UaStatus st;
    ua_status(&st);
    float ms = st.latency_ms;
    if (fabsf(ms - lat_ms) < 0.5f)
        return;
    int opened = lat_ms < 0.f;
    lat_ms = ms;
    int lat = env_int("CS_SYNC_LATENCY", (int)(ms * rate / 1000.f));
    if (opened) {
        lock();
        aclock_init(rate, lat);
        unlock();
    }
    else
        aclock_set_latency(lat);
    midi_set_latency((float)lat / rate);
    /* the input: the round trip (what was heard comes back in that much later), and a trim by ear */
    int in_lat = lat + env_int("CS_REC_OFFSET", 0) * rate / 1000;
    sampler_set_latency(in_lat);
    lock();
    engine_set_input_latency(in_lat); /* IN's CHOP lines its bar up the same way */
    unlock();
    perf_log("AUDIO", "latency %.1f ms (%s): the clock out and the sampler's input lined up by it", ms,
             st.duplex ? "measured, DUPLEX" : "the buffers");
}

static int bio_have_input(void)
{
    UaStatus st;
    ua_status(&st);
    return st.have_input;
}

/* ------------------------------------------- outputs and input (route.h) */

/* the settings, the main thread's (kept in routing.txt); the audio thread
 * reads only the tables route_publish builds from them */
static RouteSettings rset;
static void route_changed(void)
{
    route_publish(&routes, &rset);
    if (!route_save(&rset, ROUTING_TXT))
        perf_log("AUDIO", "routing: could not write %s", ROUTING_TXT);
}
/* the pop-up's pairs (OUT CH, IN CH) are the routing's with multichannel off:
 * followed each frame, a new table only when one moves */
static void route_follow(const UaStatus *st)
{
    if (st->in_pair == rset.pop_in_pair && st->out_pair == rset.pop_out_pair)
        return;
    rset.pop_in_pair = st->in_pair, rset.pop_out_pair = st->out_pair;
    route_publish(&routes, &rset);
}
static void route_log(void)
{
    char d[128] = "";
    for (int v = 0; v < RT_NSRC; v++)
        snprintf(d + strlen(d), sizeof d - strlen(d), "%s%s", v ? ", " : "", route_dest_name(rset.dest[v]));
    char r[96] = "";
    for (int v = 0; v < RT_NREC; v++) {
        int p = rset.rec_in[v];
        if (p >= 0)
            snprintf(r + strlen(r), sizeof r - strlen(r), "%s%d-%d", v ? ", " : "", 2 * p + 1, 2 * p + 2);
        else
            snprintf(r + strlen(r), sizeof r - strlen(r), "%ssame", v ? ", " : "");
    }
    perf_log("AUDIO", "multichannel %s: 1-2 the mix; breaks 1-4, bass, reverb: %s; %s; the sampler from %d-%d; REC1-REC4 from %s",
             rset.multichannel ? "on" : "off (the mix on OUT CH, the sampler on IN CH)", d,
             rset.leave_mix ? "out of the mix when on their own output" : "in the mix too", 2 * rset.in_pair + 1,
             2 * rset.in_pair + 2, r);
}

/* the input's interface for channel v's SAMPLE stop: "Bluebox" and the pair
 * that channel's sampler takes (its own, or SAME: multichannel on, the
 * routing's; off, the pop-up's IN CH), of how many the interface has */
static int in_pairs(const UaStatus *st)
{
    int np = st->in_ch / 2 > 0 ? st->in_ch / 2 : 1;
    return np > RT_INPAIRS ? RT_INPAIRS : np;
}
static int bio_input_info(int v, char *name, int n, int *pair, int *npairs)
{
    UaStatus st;
    ua_status(&st);
    if (!st.have_input || v < 0 || v >= RT_NREC)
        return 0;
    /* ALSA's long names ("Bluebox, USB Audio"): up to the comma */
    snprintf(name, (size_t)n, "%.*s", (int)strcspn(st.in_name, ","), st.in_name);
    *pair = route_rec_pair(&rset, v);
    *npairs = in_pairs(&st);
    return 1;
}
/* B on channel v's SAMPLE stop: that channel's own next pair (the others keep theirs) */
static void bio_next_pair(int v)
{
    if (v < 0 || v >= RT_NREC)
        return;
    UaStatus st;
    ua_status(&st);
    rset.rec_in[v] = (route_rec_pair(&rset, v) + 1) % in_pairs(&st);
    route_changed();
}

/* the pop-up's rows of Columbia Street's own (hold MENU), under brickio's */
static int pop_out_ch(void)
{
    UaStatus st;
    ua_status(&st);
    return st.out_ch;
}
/* MULTICHANNEL is a one-press preset (brickio 0.7.3), the rows for each source folded under it: OFF (the mix on
 * OUT CH), MIX ONLY, STEMS + MIX (breaks 1-4 on 3-6, the bass on 7, each in the mix too), STEMS ONLY (out of the
 * mix). Another choice in the rows under it reads CUSTOM. The sampler's input isn't part of it */
static void mc_apply(int on, int stems, int leave)
{
    rset.multichannel = on;
    if (on) {
        for (int v = 0; v < RT_NSRC; v++)
            rset.dest[v] = stems ? RD_CH3 + v : RD_MIX;
        rset.leave_mix = leave;
    }
    route_changed();
    route_log();
}
static void p_off(void *ud) { (void)ud; mc_apply(0, 0, 0); }
static void p_mix(void *ud) { (void)ud; mc_apply(1, 0, 0); }
static void p_stems(void *ud) { (void)ud; mc_apply(1, 1, 0); }
static void p_stems_only(void *ud) { (void)ud; mc_apply(1, 1, 1); }
static int p_which(void *ud)
{
    (void)ud;
    if (!rset.multichannel)
        return 0;
    int mix = 1, stems = 1;
    for (int v = 0; v < RT_NSRC; v++)
        mix &= rset.dest[v] == RD_MIX, stems &= rset.dest[v] == RD_CH3 + v;
    return mix ? 1 : stems ? (rset.leave_mix ? 3 : 2) : -1;
}
static const UapPreset mc_list[] = {{"OFF: THE MIX ON OUT CH", p_off}, {"MIX ONLY", p_mix},
                                    {"STEMS + MIX", p_stems}, {"STEMS ONLY", p_stems_only}};
static const UapPresets mc_presets = {mc_list, (int)(sizeof mc_list / sizeof mc_list[0]), p_which, NULL};
static void v_multi(char *b, int n, void *ud)
{
    uap_preset_value(b, n, ud);
    if (rset.multichannel && pop_out_ch() <= 2 && strlen(b) + 1 < (size_t)n)
        snprintf(b + strlen(b), (size_t)n - strlen(b), ": 2 CH HERE");
}
static void v_dest(char *b, int n, void *ud)
{
    int v = (int)(intptr_t)ud, d = rset.dest[v];
    if (!rset.multichannel)
        snprintf(b, (size_t)n, "%s (WHEN ON)", route_dest_name(d));
    else if (d != RD_MIX && !route_dest_fits(d, pop_out_ch()))
        snprintf(b, (size_t)n, "%s: NOT ON THIS INTERFACE", route_dest_name(d));
    else
        snprintf(b, (size_t)n, "%s", route_dest_name(d));
}
static void a_dest(int dir, void *ud)
{
    int v = (int)(intptr_t)ud;
    rset.dest[v] = ((rset.dest[v] + (dir < 0 ? -1 : 1)) % RD_COUNT + RD_COUNT) % RD_COUNT;
    route_changed();
}
static void v_leave(char *b, int n, void *ud)
{
    (void)ud;
    snprintf(b, (size_t)n, "%s", rset.leave_mix ? "NO: ITS OWN OUTPUT ONLY" : "YES");
}
static void a_leave(int dir, void *ud)
{
    (void)dir, (void)ud;
    rset.leave_mix = !rset.leave_mix;
    route_changed();
}
static void v_inpair(char *b, int n, void *ud)
{
    (void)ud;
    UaStatus st;
    ua_status(&st);
    int a = 2 * rset.in_pair + 1;
    if (!rset.multichannel)
        snprintf(b, (size_t)n, "%d-%d (WHEN ON; NOW IN CH)", a, a + 1);
    else if (!st.have_input || !route_in_fits(rset.in_pair, st.in_ch))
        snprintf(b, (size_t)n, "%d-%d: NOT ON THIS INTERFACE", a, a + 1);
    else
        snprintf(b, (size_t)n, "%d-%d", a, a + 1);
}
static void a_inpair(int dir, void *ud)
{
    (void)ud;
    rset.in_pair = ((rset.in_pair + (dir < 0 ? -1 : 1)) % (RT_LANES / 2) + RT_LANES / 2) % (RT_LANES / 2);
    route_changed();
}
#define DETAIL UAP_ROW_DETAIL
static const UapRow route_rows[] = {
    {"MULTICHANNEL", v_multi, uap_preset_adjust, NULL, (void *)&mc_presets, UAP_ROW_FOLD},
    {"BREAK 1", v_dest, a_dest, NULL, (void *)(intptr_t)0, DETAIL},
    {"BREAK 2", v_dest, a_dest, NULL, (void *)(intptr_t)1, DETAIL},
    {"BREAK 3", v_dest, a_dest, NULL, (void *)(intptr_t)2, DETAIL},
    {"BREAK 4", v_dest, a_dest, NULL, (void *)(intptr_t)3, DETAIL},
    {"BASS", v_dest, a_dest, NULL, (void *)(intptr_t)V_BASS, DETAIL},
    {"SENT ONES IN MIX", v_leave, a_leave, NULL, NULL, DETAIL},
    {"SAMPLER IN", v_inpair, a_inpair, NULL, NULL, DETAIL},
/* REC1 IN .. REC4 IN: SAME (the SAMPLER IN row's pair, or IN CH with multichannel off), or a pair of its own */
static void v_recin(char *b, int n, void *ud)
{
    int v = (int)(intptr_t)ud, p = rset.rec_in[v];
    UaStatus st;
    ua_status(&st);
    int a = 2 * route_rec_pair(&rset, v) + 1;
    if (p < 0)
        snprintf(b, (size_t)n, "SAME (%d-%d)", a, a + 1);
    else if (!st.have_input || !(route_in_fits(p, st.in_ch) || (p == 0 && st.in_ch == 1)))
        snprintf(b, (size_t)n, "%d-%d: NOT ON THIS INTERFACE", a, a + 1);
    else
        snprintf(b, (size_t)n, "%d-%d", a, a + 1);
}
static void a_recin(int dir, void *ud)
{
    int v = (int)(intptr_t)ud;
    UaStatus st;
    ua_status(&st);
    /* SAME, then the interface's pairs (none plugged in: 1-2 .. 7-8) */
    int np = st.have_input ? in_pairs(&st) : RT_LANES / 2, k = rset.rec_in[v] + 1; /* 0 SAME */
    if (k < 0 || k > np)
        k = 0;
    k = ((k + (dir < 0 ? -1 : 1)) % (np + 1) + np + 1) % (np + 1);
    rset.rec_in[v] = k - 1;
    route_changed();
}
static const UapRow route_rows[] = {
    {"MULTICHANNEL", v_multi, a_multi, NULL, NULL},
    {"BREAK 1", v_dest, a_dest, NULL, (void *)(intptr_t)0},
    {"BREAK 2", v_dest, a_dest, NULL, (void *)(intptr_t)1},
    {"BREAK 3", v_dest, a_dest, NULL, (void *)(intptr_t)2},
    {"BREAK 4", v_dest, a_dest, NULL, (void *)(intptr_t)3},
    {"BASS", v_dest, a_dest, NULL, (void *)(intptr_t)V_BASS},
    {"REVERB", v_dest, a_dest, NULL, (void *)(intptr_t)V_VERB},
    {"SENT ONES IN MIX", v_leave, a_leave, NULL, NULL},
    {"SAMPLER IN", v_inpair, a_inpair, NULL, NULL},
    {"REC1 IN", v_recin, a_recin, NULL, (void *)(intptr_t)0},
    {"REC2 IN", v_recin, a_recin, NULL, (void *)(intptr_t)1},
    {"REC3 IN", v_recin, a_recin, NULL, (void *)(intptr_t)2},
    {"REC4 IN", v_recin, a_recin, NULL, (void *)(intptr_t)3},
};
#undef DETAIL

/* Wi-Fi with a USB audio interface: off by default (the Wi-Fi sync held off with
 * it), as it was with the speaker and headphones otherwise. CS_WIFI=1 keeps it on
 * (the sync too), CS_WIFI=0 has it off from the start (brickio's audio mode). Wi-Fi
 * stays on while the update check needs it. Main thread, each frame */
static int wifi_env = -1; /* CS_WIFI: -1 not set, 0, 1 */
static void wifi_follow(const UaStatus *st, int update_auto)
{
    static int was_on = 1, held;
    int usb = st->key_out[0] != 0;
    int hold = usb && wifi_env != 1;
    if (hold != held) {
        held = hold;
        wifi_sync_hold(hold);
        perf_log("AUDIO", "Wi-Fi sync %s", hold ? "held off: a USB audio interface (CS_WIFI=1 keeps it)" : "on again");
        if (song.sync_mode != SYNC_OFF)
            ui_notice(hold ? "WIFI SYNC OFF WITH USB AUDIO" : "WIFI SYNC ON AGAIN");
    }
    if (wifi_env >= 0)
        return; /* brickio's audio mode keeps it as CS_WIFI says */
    int u = update_status()->state;
    int on = !usb || (update_auto && (u == UP_IDLE || u == UP_CHECKING || u == UP_INSTALLING));
    if (on != was_on) {
        was_on = on;
        ua_wifi(on); /* (nothing without the audio mode: Wi-Fi then stays as it is) */
    }
}

static void bio_opened(int frames, const char *device)
{

    perf_audio_open(rate, frames, device);
    lat_ms = -1.f; /* worked out again at the next frame */
}


static int is_usb_name(const char *n)
{
    return n && (strcasestr(n, "usb") || strcasestr(n, "uac") || strcasestr(n, "dac"));
}

/* CS_AUDIO picks the output: "auto" (a USB device when one is plugged in,
 * else the speaker and headphones), "internal", or part of a device's name */
static const char *pick_output(void)
{
    const char *want = getenv("CS_AUDIO");
    if (want && !strcasecmp(want, "internal"))
        return NULL;
    int n = SDL_GetNumAudioDevices(0);
    for (int i = 0; i < n; i++) {
        const char *name = SDL_GetAudioDeviceName(i, 0);
        if (!name)
            continue;
        if (want && *want && strcasecmp(want, "auto") ? strcasestr(name, want) != NULL : is_usb_name(name))
            return name;
    }
    return NULL;
}

/* the device opens paused; start: let it run at once (a device that comes
 * later, while the sequencer is already playing) */
static int open_output_locked(const char *name, int start);
static int open_output(const char *name, int start)
{
    pthread_mutex_lock(&dev_mx);
    int ok = open_output_locked(name, start);
    pthread_mutex_unlock(&dev_mx);
    return ok;
}

static int open_output_locked(const char *name, int start)
{
    if (dev) {
        SDL_CloseAudioDevice(dev);
        dev = 0;
    }
    /* the driver holds about a buffer before it's heard; CS_SYNC_LATENCY
     * (frames) lines this unit up with other apps by ear if needed. Each
     * device starts the audio clock afresh. */
    aclock_init(rate, env_int("CS_SYNC_LATENCY", bufsz));
    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof want);
    want.freq = rate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = (Uint16)bufsz;
    want.callback = audio_cb;
    /* the engine always makes 16-bit stereo at its own rate: SDL converts
     * for a device that wants something else */
    dev = SDL_OpenAudioDevice(name, 0, &want, &have, 0);
    if (!dev && name) {
        fprintf(stderr, "audio: could not open %s (%s), using the speaker\n", name, SDL_GetError());
        name = NULL;
        dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    }
    if (!dev) {
        fprintf(stderr, "audio: %s\n", SDL_GetError());
        return 0;
    }
    snprintf(dev_name, sizeof dev_name, "%s", name ? name : "");
    fprintf(stderr, "audio out: %s, %d Hz, %d frames a buffer\n", name ? name : "speaker / headphones", rate, bufsz);
    perf_audio_open(rate, have.samples, name);
    /* which way the sound goes (on MustardOS: PipeWire, or ALSA through PipeWire's plugin), and what the device took */
    perf_log("AUDIO", "SDL %s driver: %d Hz, %d channels, format 0x%x, %d frames a buffer", SDL_GetCurrentAudioDriver(),
             have.freq, (int)have.channels, (unsigned)have.format, (int)have.samples);
    if (start)
        SDL_PauseAudioDevice(dev, 0);
    return 1;
}

/* a USB device came or went: follow it (unless CS_AUDIO names one) */
static void audio_hotplug(void)
{
    const char *want = getenv("CS_AUDIO");
    if (want && *want && strcasecmp(want, "auto"))
        return;
    const char *name = pick_output();
    if (!strcmp(name ? name : "", dev_name))
        return;
    open_output(name, 1);
    char msg[48];
    snprintf(msg, sizeof msg, "AUDIO: %.38s", name ? name : "SPEAKER");
    ui_notice(msg);
}

/* ------------------------------------------------------------- input */

/* The buttons, as SDL sees them: MustardOS's "muOS-Keys" controller,
 * numbered as in MustardOS's own controller maps (device/tui-brick*), which
 * differ between the Brick and the Brick Pro. The d-pad is hat 0, L2 and R2
 * are buttons, the Brick Pro's sticks are axes 0, 1 and 2, 3. Any other
 * controller (the TrimUI's own one underneath it) is not read, so a press
 * can't arrive twice.
 * F1 and F2 (the function buttons on the front, mute scenes M1 and M2): on
 * the Brick they are the buttons MustardOS calls L3 and R3 (it has no sticks
 * to click). MustardOS's Brick Pro sends them as 0 and 1 (its keys F1 and F2,
 * which SDL numbers first); 2 and 3 are volume down and up, left to
 * MustardOS, 4 is HOME (half time here), 16 and 17 the sticks' clicks
 * (MustardOS's input/devices/tui-brick-pro). CS_JOYMAP=F1=n,F2=n sets others
 * (log.txt names the buttons it doesn't know). */
enum { PAD_MUOS_BRICK, PAD_MUOS_BRICKPRO, PAD_KINDS };
static const char *const pad_names[PAD_KINDS] = {"MustardOS (Brick)", "MustardOS (Brick Pro)"};

/* each pad's button numbers, in the order of the BTN_ enum (ending F1, F2),
 * then L3 and R3, then HALF: half time on and off. HALF is the HOME key on
 * the Brick Pro under MustardOS (button 4, on the left under the volume
 * keys); elsewhere
 * CS_JOYMAP=HALF=n gives it a button (log.txt names the unused ones). */
#define JB_L3 BTN_COUNT
#define JB_R3 (BTN_COUNT + 1)
#define JB_HALF (BTN_COUNT + 2)
#define JB_COUNT (BTN_COUNT + 3)
static const signed char pad_buttons[PAD_KINDS][JB_COUNT] = {
#ifdef CS_BRICKPRO
    /*                     UP  DN  LT  RT  A  B  X  Y  L1  R1  L2  R2  SEL STA MENU F1  F2  L3  R3  HALF */
    [PAD_MUOS_BRICK]    = {-1, -1, -1, -1, 5, 4, 6, 7, 8,  9,  10, 11, 12, 13, 14,  15, 16, -1, -1, -1},
    [PAD_MUOS_BRICKPRO] = {-1, -1, -1, -1, 6, 5, 7, 8, 9,  10, 11, 12, 13, 14, 15,  0,  1,  16, 17, 4},
#else
    [PAD_MUOS_BRICK]    = {-1, -1, -1, -1, 5, 4, 6, 7, 8,  9,  10, 11, 12, 13, 14,  15, 16, -1, -1, -1},
    [PAD_MUOS_BRICKPRO] = {-1, -1, -1, -1, 6, 5, 7, 8, 9,  10, 11, 12, 13, 14, 15,  0,  1,  16, 17, 4},
#endif
};

#ifdef CS_BRICKPRO
/* what each pad's axes do: the Brick Pro's sticks */
enum { AX_NONE, AX_LX, AX_LY, AX_RX, AX_RY };
#define PAD_AXES 4
static const unsigned char pad_axes[PAD_KINDS][PAD_AXES] = {
    [PAD_MUOS_BRICK] = {AX_NONE},
    [PAD_MUOS_BRICKPRO] = {AX_LX, AX_LY, AX_RX, AX_RY},
};
#endif

/* joy_map[pad][SDL button]: a BTN_, JB_L3 / JB_R3, or -1 */
static int joy_map[PAD_KINDS][32];

static void joy_map_default(void)
{
    for (int p = 0; p < PAD_KINDS; p++) {
        for (int i = 0; i < 32; i++)
            joy_map[p][i] = -1;
        for (int b = 0; b < JB_COUNT; b++)
            if (pad_buttons[p][b] >= 0)
                joy_map[p][(int)pad_buttons[p][b]] = b;
    }
    /* CS_JOYMAP=A=1,B=0,...: another firmware's numbering (for every pad) */
    const char *m = getenv("CS_JOYMAP");
    static const char *const names[JB_COUNT] = {"UP", "DOWN", "LEFT",  "RIGHT", "A",    "B",  "X",  "Y",  "L1",  "R1",
                                                "L2", "R2",   "SELECT", "START", "MENU", "F1", "F2", "L3", "R3", "HALF"};
    while (m && *m) {
        char key[16];
        int num;
        if (sscanf(m, "%15[^=]=%d", key, &num) == 2 && num >= 0 && num < 32)
            for (int b = 0; b < JB_COUNT; b++)
                if (!strcasecmp(key, names[b]))
                    for (int p = 0; p < PAD_KINDS; p++) {
                        for (int i = 0; i < 32; i++)
                            if (joy_map[p][i] == b)
                                joy_map[p][i] = -1;
                        joy_map[p][num] = b;
                    }
        m = strchr(m, ',');
        if (m)
            m++;
    }
}

/* the open controllers, by SDL instance id, and which kind each is */
#define MAX_PADS 8
static struct {
    SDL_JoystickID id;
    int kind;
} pads[MAX_PADS];
static int npads;

/* vendor and product from the GUID (Linux: bytes 4-5 and 8-9, little-endian),
 * which every SDL2 has, unlike SDL_JoystickGetVendor */
static int pad_vendor(SDL_Joystick *j)
{
    SDL_JoystickGUID g = SDL_JoystickGetGUID(j);
    return g.data[4] | g.data[5] << 8;
}
static int pad_product(SDL_Joystick *j)
{
    SDL_JoystickGUID g = SDL_JoystickGetGUID(j);
    return g.data[8] | g.data[9] << 8;
}

/* MustardOS's controller: named muOS-Keys, vendor 0x756d ("mu"); product 2 on
 * the Brick and Brick Hammer, 3 on the Brick Pro. -1 for any other. */
static int pad_kind(SDL_Joystick *j)
{
    const char *name = SDL_JoystickName(j);
    if (!(name && strcasestr(name, "muos")) && pad_vendor(j) != 0x756d)
        return -1;
    switch (pad_product(j)) {
    case 2: return PAD_MUOS_BRICK;
    case 3: return PAD_MUOS_BRICKPRO;
    }
#ifdef CS_BRICKPRO
    return PAD_MUOS_BRICKPRO;
#else
    return PAD_MUOS_BRICK;
#endif
}

/* which map an event uses, or -1 to ignore it (not MustardOS's controller) */
static int event_pad(SDL_JoystickID id)
{
    for (int i = 0; i < npads; i++)
        if (pads[i].id == id)
            return pads[i].kind;
    return -1;
}

static int map_key(SDL_Keycode k)
{
    switch (k) { /* a keyboard, for trying it on a computer */
    case SDLK_UP: return BTN_UP;
    case SDLK_DOWN: return BTN_DOWN;
    case SDLK_LEFT: return BTN_LEFT;
    case SDLK_RIGHT: return BTN_RIGHT;
    case SDLK_SPACE: return BTN_A;
    case SDLK_LCTRL: return BTN_B;
    case SDLK_LSHIFT: return BTN_X;
    case SDLK_LALT: return BTN_Y;
    case SDLK_e: return BTN_L1;
    case SDLK_t: return BTN_R1;
    case SDLK_TAB: return BTN_L2;
    case SDLK_BACKSPACE: return BTN_R2;
    case SDLK_RCTRL: return BTN_SELECT;
    case SDLK_RETURN: return BTN_START;
    case SDLK_ESCAPE: return BTN_MENU;
    case SDLK_F1: return BTN_F1;
    case SDLK_F2: return BTN_F2;
    default: return -1;
    }
}

/* ---- brickio's audio pop-up (uapanel): hold MENU over any page for the sound settings, the same in every app.
 * A tap of MENU is still the page's (quit, or closing the update prompt), now on release. While the pop-up is up
 * the buttons are its own, but START still starts and stops, and a button let go always reaches the page */
static int pop_held_menu;
static void pop_ui_button(int b, int down)
{
    if (b < 0 || b >= BTN_COUNT)
        return;
    Uint32 now = SDL_GetTicks();
    if (b == BTN_MENU) {
        if (down == pop_held_menu)
            return;
        pop_held_menu = down;
        if (down)
            uap_menu_press(now);
        else if (uap_menu_release(now) == UAP_MENU_QUIT)
            ui_button(BTN_MENU, 1), ui_button(BTN_MENU, 0); /* the tap, as the page has always had it */
        return;
    }
    if (down && pop_held_menu)
        uap_menu_combo();
    if (down && uap_is_open() && b != BTN_START) {
        static const int map[BTN_COUNT] = {[BTN_UP] = UAP_UP + 1, [BTN_DOWN] = UAP_DOWN + 1, [BTN_LEFT] = UAP_LEFT + 1,
                                           [BTN_RIGHT] = UAP_RIGHT + 1, [BTN_A] = UAP_A + 1, [BTN_B] = UAP_B + 1,
                                           [BTN_X] = UAP_X + 1, [BTN_Y] = UAP_Y + 1, [BTN_L1] = UAP_L1 + 1,
                                           [BTN_R1] = UAP_R1 + 1};
        if (map[b])
            uap_button(map[b] - 1);
        return;
    }
    ui_button(b, down);
}

static void pop_fill(int x, int y, int w, int h, unsigned rgb, void *ud) { (void)ud, gfx_fill(x, y, w, h, rgb); }
static void pop_text(int x, int y, const char *t, unsigned rgb, void *ud) { (void)ud, gfx_text(x, y, t, rgb, FONT_SMALL); }
static void pop_draw(uint32_t *frame)
{
    /* Columbia Street's colours (ui.c): panel, line, text, dim, brick orange */
    const UapDraw d = {pop_fill, pop_text, gfx_text_w("M", FONT_SMALL), gfx_font_h(FONT_SMALL), 0, 0x15171e, 0x323644, 0xff5a2a,
                              0xeceef4, 0x6d7286, 0x20232d, 0x3cdc78, 0xff3c50, NULL};
    gfx_target(frame);
    gfx_fill_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 150);
    uap_draw(&d, 8, 8, SCREEN_W - 16, SCREEN_H - 16);
}

static int hat_was;
static void on_hat(int v)
{
    static const int bits[4] = {SDL_HAT_UP, SDL_HAT_DOWN, SDL_HAT_LEFT, SDL_HAT_RIGHT};
    static const int btn[4] = {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT};
    for (int i = 0; i < 4; i++)
        if ((v ^ hat_was) & bits[i])
            pop_ui_button(btn[i], (v & bits[i]) != 0);
    hat_was = v;
}

#ifdef CS_BRICKPRO
/* the side switch (above the power button) up: the groove, see switch_open */
static int groove_mode;

/* The Brick Pro's sticks: live performance, springing back when let go;
 * only the groove R2 + the left stick sets is saved (with the pattern).
 *   left stick   with the side switch down (FILTER), pushed any way: the L2
 *                low-pass, closed by hand, darker the further it goes; let
 *                go, it opens again. With the switch up (GROOVE): up locks
 *                the Euclidean cells toward breakbeat patterns, down toward
 *                the clave family, right adds ghost notes after the hits,
 *                left before them; the further, the more. With R2 held, in
 *                either position, it sets the groove kept with the pattern
 *                the same ways, which stays when let go (ui_left_stick)
 *   right stick  the punch-in effects, as R2 + the d-pad: up repeats the
 *                last 1/8, right the last 1/16, left reverses, down stops
 *                the tape
 *   L3           the remix (R2 + L3: no kept groove);  R3  the fill (R2 + R3:
 *                every break channel's LENGTH at 20%, again back; ui_r3)
 * Axes: pad_axes above. */
static float stick[AX_RY + 1]; /* by AX_LX .. AX_RY: -1 .. 1, centre dead zone removed */
static int stick_fx_now = -1;

static float deadzone(int v)
{
    float x = v / 32767.f, dz = 0.12f;
    if (x > -dz && x < dz)
        return 0.f;
    x = x > 0.f ? (x - dz) / (1.f - dz) : (x + dz) / (1.f - dz);
    return x > 1.f ? 1.f : x < -1.f ? -1.f : x;
}

static void sticks_apply(void)
{
    float lx = stick[AX_LX], ly = stick[AX_LY];
    /* the filter or the groove, or with R2 held the groove kept with the pattern */
    ui_left_stick(lx, -ly, groove_mode); /* up is negative from SDL */
    /* the right stick: the way it is pushed furthest, engaged past 60%,
     * let go below 40% */
    float rx = stick[AX_RX], ry = stick[AX_RY];
    float ax = fabsf(rx), ay = fabsf(ry), m = ax > ay ? ax : ay;
    int fx = stick_fx_now;
    if (m < 0.4f)
        fx = -1;
    else if (m > 0.6f)
        fx = ay >= ax ? (ry < 0.f ? FX_REPEAT8 : FX_TAPESTOP) : (rx > 0.f ? FX_REPEAT16 : FX_REVERSE);
    if (fx != stick_fx_now) {
        stick_fx_now = fx;
        ui_stick_fx(fx);
    }
    leds_sticks(lx, -ly, rx, -ry); /* the rings point where the sticks do (up is negative from SDL) */
}
#endif

/* The side switch, above the power button (TrimUI's FN switch).
 * On the Brick Pro it picks what the left stick plays: up the GROOVE, down
 * the FILTER. On the Brick, which has no sticks, it is half time: up halves
 * the tempo, down brings back the full one (as HOME does on the Brick Pro).
 * It is GPIO 243 on both (0 up, 1 down on the Brick Pro under MustardOS;
 * MustardOS's input daemon reads the same pin on the Brick, and nothing in
 * MustardOS acts on it), read as NextUI reads it; if no one has exported it, it is exported here and given
 * back at quit. CS_SWITCH=0 leaves it alone, CS_SWITCH=/path reads another
 * file holding 0 or 1, CS_SWITCH_FLIP=1 swaps the two positions. */
#define SWITCH_GPIO "243"
#define SWITCH_PATH "/sys/class/gpio/gpio" SWITCH_GPIO "/value"
static int sw_fd = -1, sw_exported, sw_state = -1, sw_flip;

static int write_sys(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    int ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
    close(fd);
    return ok;
}

static void switch_open(void)
{
    const char *want = getenv("CS_SWITCH");
    if (want && !strcmp(want, "0")) {
        fprintf(stderr, "switch: not read (CS_SWITCH=0)\n");
        return;
    }
    const char *path = want && *want ? want : SWITCH_PATH;
    sw_fd = open(path, O_RDONLY | O_CLOEXEC);
    if (sw_fd < 0 && !(want && *want) && write_sys("/sys/class/gpio/export", SWITCH_GPIO)) {
        sw_exported = 1;
        write_sys("/sys/class/gpio/gpio" SWITCH_GPIO "/direction", "in");
        sw_fd = open(path, O_RDONLY | O_CLOEXEC);
    }
    sw_flip = env_int("CS_SWITCH_FLIP", 0);
    if (sw_fd < 0)
        fprintf(stderr, "switch: %s not found, %s (CS_SWITCH=/path names another)\n", path,
#ifdef CS_BRICKPRO
                "the left stick stays on the filter"
#else
                "no half time from it"
#endif
        );
    else
        fprintf(stderr, "switch: %s%s%s\n", path, sw_exported ? " (exported here)" : "",
                sw_flip ? ", positions swapped" : "");
}

static void switch_close(void)
{
    if (sw_fd >= 0)
        close(sw_fd);
    sw_fd = -1;
    if (sw_exported)
        write_sys("/sys/class/gpio/unexport", SWITCH_GPIO);
}

#ifndef CS_BRICKPRO
static int half_want = -1; /* the switch's half time, until the UI takes it */
#endif

/* a few times a second, from the main loop */
static void switch_poll(void)
{
#ifndef CS_BRICKPRO
    if (half_want >= 0 && ui_set_half_time(half_want)) /* waits out the update prompt */
        half_want = -1;
#endif
    char c[4];
    if (sw_fd < 0 || pread(sw_fd, c, sizeof c, 0) < 1 || (c[0] != '0' && c[0] != '1'))
        return;
    int s = (c[0] == '0') ^ sw_flip; /* 0 is up */
    if (s == sw_state)
        return;
#ifdef CS_BRICKPRO
    int first = sw_state < 0;
    sw_state = groove_mode = s;
    fprintf(stderr, "switch: %s (the left stick plays the %s)\n", s ? "up" : "down", s ? "groove" : "filter");
    ui_left_mode(s, first ? NULL : s ? "LEFT STICK: GROOVE" : "LEFT STICK: FILTER");
    sticks_apply();
#else
    sw_state = s;
    fprintf(stderr, "switch: %s (%s time)\n", s ? "up" : "down", s ? "half" : "full");
    half_want = s;
    if (ui_set_half_time(s))
        half_want = -1;
#endif
}

/* the song is saved at its full tempo, half time or not; a failure is shown
 * once (until a save works again) and logged each time */
static void save_song(void)
{
    static int warned;
    ui_lock();
    float bpm = song.bpm;
    song.bpm = ui_full_bpm();
    int ok = song_save(SAVE_PATH);
    song.bpm = bpm;
    ui_unlock();
    if (ok)
        warned = 0;
    else if (!warned) {
        warned = 1;
        char msg[80];
        snprintf(msg, sizeof msg, "NOT SAVING: %s", song_error());
        ui_notice(msg);
    }
}

/* where the song and the song files live, and whether they can be written there */
static void log_save_place(void)
{
    char cwd[512];
    if (!getcwd(cwd, sizeof cwd))
        snprintf(cwd, sizeof cwd, "?");
    struct statvfs vf;
    long long free_mb = statvfs(".", &vf) == 0 ? (long long)vf.f_bavail * vf.f_frsize / (1024 * 1024) : -1;
    int songs = 0;
    for (int n = 1; n <= NSONG; n++) {
        char p[64];
        snprintf(p, sizeof p, "songs/song%02d.sav", n);
        songs += access(p, F_OK) == 0;
    }
    fprintf(stderr, "saves: in %s, %lld MB free, the folder %s, %s %s, %d song files in songs/%s\n", cwd, free_mb,
            access(".", W_OK) == 0 ? "writable" : "NOT writable", SAVE_PATH,
            access(SAVE_PATH, F_OK) == 0 ? "there" : "not there", songs,
            access("songs", F_OK) == 0 && access("songs", W_OK) != 0 ? " (NOT writable)" : "");
}

static void open_joysticks(void)
{
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        SDL_Joystick *j = SDL_JoystickOpen(i);
        if (!j)
            continue;
        SDL_JoystickID id = SDL_JoystickInstanceID(j);
        int known = 0;
        for (int k = 0; k < npads; k++)
            known |= pads[k].id == id;
        if (known) {
            SDL_JoystickClose(j); /* already open: drop the extra reference */
            continue;
        }
        int kind = pad_kind(j);
        if (npads < MAX_PADS)
            pads[npads].id = id, pads[npads].kind = kind, npads++;
        fprintf(stderr, "controller %d: %s (%04x:%04x), %d buttons, %d axes, %d hats: %s\n", i,
                SDL_JoystickName(j), pad_vendor(j), pad_product(j), SDL_JoystickNumButtons(j),
                SDL_JoystickNumAxes(j), SDL_JoystickNumHats(j), kind >= 0 ? pad_names[kind] : "not read");
    }
}

static int screen_reset; /* set by SDL's reset events: 1 the picture, 2 the renderer and picture */

static void on_event(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        if (!e->key.repeat)
            pop_ui_button(map_key(e->key.keysym.sym), e->type == SDL_KEYDOWN);
        break;
    case SDL_JOYBUTTONDOWN:
    case SDL_JOYBUTTONUP: {
        int pad = event_pad(e->jbutton.which);
        if (pad < 0)
            break;
        int b = e->jbutton.button, down = e->type == SDL_JOYBUTTONDOWN;
        int m = b < 32 ? joy_map[pad][b] : -1;
        if (m >= 0 && m < BTN_COUNT)
            pop_ui_button(m, down);
        else if (m == JB_HALF) {
            if (down)
                ui_half_time();
        }
#ifdef CS_BRICKPRO
        else if (m == JB_L3) {
            if (down)
                ui_l3();
        }
        else if (m == JB_R3) {
            if (down)
                ui_r3();
        }
#endif
        else if (down) /* worth knowing on a new firmware */
            fprintf(stderr, "button %d (not used)\n", b);
        break;
    }
    case SDL_JOYHATMOTION:
        if (e->jhat.hat == 0 && event_pad(e->jhat.which) >= 0)
            on_hat(e->jhat.value);
        break;
#ifdef CS_BRICKPRO
    case SDL_JOYAXISMOTION: {
        int pad = event_pad(e->jaxis.which);
        int role = pad >= 0 && e->jaxis.axis < PAD_AXES ? pad_axes[pad][e->jaxis.axis] : AX_NONE;
        if (role != AX_NONE) {
            stick[role] = deadzone(e->jaxis.value);
            sticks_apply();
        }
        break;
    }
#endif
    case SDL_JOYDEVICEADDED:
        open_joysticks();
        break;
    case SDL_JOYDEVICEREMOVED:
        for (int i = 0; i < npads; i++)
            if (pads[i].id == e->jdevice.which) {
                pads[i] = pads[--npads];
                break;
            }
        break;
    case SDL_AUDIODEVICEADDED:
    case SDL_AUDIODEVICEREMOVED:
        if (use_bio) {
            ua_event(e); /* brickio follows the interfaces itself */
            break;
        }
        if (!e->adevice.iscapture)
            audio_hotplug();
        break;
    case SDL_RENDER_TARGETS_RESET:
    case SDL_RENDER_DEVICE_RESET:
        fprintf(stderr, "screen: SDL says the %s was reset\n", e->type == SDL_RENDER_DEVICE_RESET ? "renderer" : "picture");
        screen_reset = e->type == SDL_RENDER_DEVICE_RESET ? 2 : (screen_reset ? screen_reset : 1);
        break;
    case SDL_QUIT:
        got_signal = 1;
        break;
    }
}

/* ------------------------------------------------------------- screen */

/* A display that is switched off and on (wake_screen.sh does that, as waking
 * from sleep does) can take the renderer's picture with it: SDL then reports
 * a reset, or drawing fails, and the screen stays black while the app runs
 * on. So the texture (or the renderer and texture) is made again when SDL
 * says so, when drawing fails, and once after the screen wake has had time to
 * finish (CS_SCREEN_REBUILD=0: not). Each is logged. As in Jaffedrone. */
static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_Rect dst;
static int rot;
static uint32_t fb[SCREEN_W * SCREEN_H];
static int draw_fails;
static Uint32 last_rebuild;

static void make_renderer(void)
{
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    if (!ren)
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
}

static void make_texture(void)
{
    tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H)
              : NULL;
    if (tex) /* copied as it is, alpha and all (the pixels are opaque) */
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
}

static void screen_rebuild(int renderer, const char *why)
{
    if (tex)
        SDL_DestroyTexture(tex);
    tex = NULL;
    if (renderer) {
        if (ren)
            SDL_DestroyRenderer(ren);
        ren = NULL;
        make_renderer();
    }
    make_texture();
    last_rebuild = SDL_GetTicks();
    fprintf(stderr, "screen: %s made again (%s)%s%s\n", renderer ? "renderer and picture" : "picture", why,
            tex ? "" : ": failed, ", tex ? "" : SDL_GetError());
}

/* CS_SCREEN_WAKE: a command to run once the window is on show. MustardOS's
 * mux_launch.sh points it at wake_screen.sh: the screen can stay dark when an
 * app opens its window there, until waking from sleep sets the display up
 * again, so the script does what waking does. Run in the background (a double
 * fork, so nothing is left to reap), never waited for. */
#define SCREEN_WAKE_FRAME 10 /* about a third of a second of frames */
#define SCREEN_REBUILD_AFTER 75 /* frames after the wake: 2.5 s, past its second pass */
static void screen_wake(void)
{
    const char *cmd = getenv("CS_SCREEN_WAKE");
    if (!cmd || !*cmd)
        return;
    fprintf(stderr, "screen wake: %s\n", cmd);
    fflush(stderr);
    pid_t p = fork();
    if (p == 0) {
        if (fork() == 0) {
            /* a script's own path is run as a file: the app's folder on
             * MustardOS is "Columbia Street", and sh -c splits at the space */
            if (access(cmd, R_OK) == 0)
                execl("/bin/sh", "sh", cmd, (char *)NULL);
            execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (p > 0)
        waitpid(p, NULL, 0);
}

static void present(void)
{
    static int frames;
    /* opaque: the page is drawn with the alpha byte left at 0, and SDL copies
     * it to the screen as it is. MustardOS's display shows the screen's
     * alpha, so a picture with alpha 0 is black there (other firmwares ignore it). */
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++)
        fb[i] |= 0xff000000u;
    if (screen_reset) {
        screen_rebuild(screen_reset == 2, "SDL reset it");
        screen_reset = 0;
    }
    int bad = !tex || SDL_UpdateTexture(tex, NULL, fb, SCREEN_W * 4) < 0;
    if (ren) {
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        bad |= !tex || SDL_RenderCopyEx(ren, tex, NULL, &dst, rot, NULL, SDL_FLIP_NONE) < 0;
        SDL_RenderPresent(ren);
    }
    else
        bad = 1;
    if (bad) {
        if (draw_fails++ < 5)
            fprintf(stderr, "screen: drawing failed: %s\n", SDL_GetError());
        /* at most once a second: the texture first, then everything */
        if (SDL_GetTicks() - last_rebuild > 1000)
            screen_rebuild(draw_fails > 2 || !ren, "drawing failed");
    }
    if (++frames == SCREEN_WAKE_FRAME)
        screen_wake();
    /* the wake has finished (it runs twice, a second apart): the renderer is
     * made again in case the display took its picture with it */
    const char *wake = getenv("CS_SCREEN_WAKE");
    if (frames == SCREEN_WAKE_FRAME + SCREEN_REBUILD_AFTER && wake && *wake && env_int("CS_SCREEN_REBUILD", 1))
        screen_rebuild(1, "after the screen wake");
}

/* The samples load on their own thread while the main one keeps the loading
 * screen on show: a frame drawn once can be lost on its way to the screen
 * (the first after a window opens often is), and the load takes seconds on
 * the A53s. Nothing else runs yet, so the loader has the engine to itself. */
typedef struct {
    volatile int stage; /* 0 breaks, 1 basses, 2 done */
    int nb, ns;
} Loader;

static void *load_samples(void *arg)
{
    Loader *ld = arg;
    breaks_scan_sets(BREAK_DIR);
    breaks_set_choice_file(SET_CHOICE);
    breaks_set_rec_dir(REC_DIR); /* the recordings (REC1-REC4) come back with every set, start-up's too */
    /* the set the last song was saved with, so its breaks are found by name;
     * else the one picked last */
    char want[SET_NAME] = "";
    int si = song_file_set(SAVE_PATH, want, sizeof want) && want[0] ? breaks_find_set(want) : -1;
    ld->nb = si >= 0 ? breaks_load_set(si) : breaks_load_chosen();
    __sync_synchronize();
    ld->stage = 1;
    ld->ns = bass_load_dir(BASS_DIR);
    __sync_synchronize();
    ld->stage = 2;
    return NULL;
}

/* ------------------------------------------------------------- update */

static void install_update(void) { update_install_start("."); }

/* Ask GitHub for the latest release 5 s after starting (so Wi-Fi is up), then
 * every minute until it answers, five tries in all. */
static void update_watch(Uint32 now, Uint32 *next_check, int *tries)
{
    static int logged;
    UpdateStatus *u = update_status();
    if ((u->state == UP_CURRENT || u->state == UP_AVAILABLE) && !logged) {
        logged = 1;
        fprintf(stderr, "update: the latest release is v%s, this is v%s\n", u->latest, CS_VERSION);
    }
    if ((u->state == UP_IDLE || u->state == UP_CHECK_FAILED) && *tries < 5 && (Sint32)(now - *next_check) >= 0) {
        if (u->state == UP_CHECK_FAILED)
            fprintf(stderr, "%s\n", u->err);
        ++*tries;
        *next_check = now + 60000;
        update_check_start();
    }
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    srand((unsigned)time(NULL));
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    uint64_t t_start = now_us();
    fprintf(stderr, "columbia street v%s for %s\n", CS_VERSION, DEVICE_NAME);
#ifdef CS_BRICKPRO
    perf_init("CS", "brickpro"); /* the performance log, in log.txt (CS_LOG) */
#else
    perf_init("CS", "brick");
#endif

    rate = env_int("CS_RATE", 48000);
    bufsz = env_int("CS_BUFFER", 512); /* the SDL path's; the A53s have the time: half the Miyoo's delay */
    {
        const char *p = getenv("CS_AUDIO_PATH");
        use_bio = !(p && !strcasecmp(p, "sdl"));
    }
    /* the Wi-Fi sync (HI5S) needs Wi-Fi: brickio's audio mode leaves it on with the speaker and headphones, and
     * turns it off with a USB audio interface (wifi_follow); CS_WIFI=1 keeps it on, CS_WIFI=0 off */
    {
        const char *w = getenv("CS_WIFI");
        wifi_env = w && *w ? *w == '1' : -1;
    }
    if (use_bio) {
        uap_set_title("Columbia Street");
        ua_settings(AUDIO_TXT); /* the pop-up's audio mode and driver, read before they start */
        ua_pin("CS");
    } /* the audio threads get cores of their own: before SDL's threads, the loader's and MIDI's */
    pthread_mutexattr_t ma;
    pthread_mutexattr_init(&ma);
    pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT); /* the screen holding it lends the sound its priority */
    pthread_mutex_init(&bio_mx, &ma);
    pthread_mutexattr_destroy(&ma);

    /* 1 GB: the whole program and its samples stay in memory, so the sound
     * never waits for a page to be read back in */
    if (env_int("CS_MLOCK", 1) && mlockall(MCL_CURRENT | MCL_FUTURE) != 0)
        fprintf(stderr, "could not lock memory\n");

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, getenv("CS_SCALE") ? getenv("CS_SCALE") : "linear");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK) < 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_ShowCursor(SDL_DISABLE);
    SDL_DisplayMode dm;
    int sw = 1024, sh = 768;
    if (SDL_GetCurrentDisplayMode(0, &dm) == 0 && dm.w > 0 && dm.h > 0)
        sw = dm.w, sh = dm.h;
    win = SDL_CreateWindow("Columbia Street", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, sw, sh,
                           SDL_WINDOW_SHOWN | (env_int("CS_WINDOWED", 0) ? 0 : SDL_WINDOW_FULLSCREEN));
    if (win)
        make_renderer();
    make_texture();
    if (!tex) {
        fprintf(stderr, "video: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    {
        SDL_RendererInfo ri;
        SDL_GetRendererInfo(ren, &ri);
        SDL_GetRendererOutputSize(ren, &sw, &sh);
        fprintf(stderr, "%s: screen %dx%d, drawn by %s, %d cores\n", DEVICE_NAME, sw, sh, ri.name,
                (int)sysconf(_SC_NPROCESSORS_ONLN));
    }
    /* CS_ROTATE=90/180/270, for a firmware whose screen is turned */
    rot = env_int("CS_ROTATE", 0);
    int side = rot == 90 || rot == 270;
    float scale = side ? fminf((float)sw / SCREEN_H, (float)sh / SCREEN_W) : fminf((float)sw / SCREEN_W, (float)sh / SCREEN_H);
    dst.w = (int)(SCREEN_W * scale + 0.5f), dst.h = (int)(SCREEN_H * scale + 0.5f);
    dst.x = (sw - dst.w) / 2, dst.y = (sh - dst.h) / 2;

    uint64_t t_window = now_us();
    engine_init(rate);
    Loader ld = {0};
    pthread_t loader;
    if (pthread_create(&loader, NULL, load_samples, &ld) == 0) {
        while (ld.stage < 2) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) /* controllers are opened after: only a quit counts now */
                if (e.type == SDL_QUIT)
                    got_signal = 1;
            ui_draw_loading(fb, ld.stage ? "LOADING BASSES..." : "LOADING BREAKS...");
            present();
            SDL_Delay(30);
        }
        pthread_join(loader, NULL);
    }
    else {
        ui_draw_loading(fb, "LOADING...");
        present();
        load_samples(&ld);
    }
    int nb = ld.nb, ns = ld.ns;
    fprintf(stderr, "startup: window after %.2f s, samples loaded in %.2f s\n", (t_window - t_start) / 1e6,
            (now_us() - t_window) / 1e6);
    if (!nbanks) {
        breaks_fallback();
        fprintf(stderr, "no breaks in %s/: using the fallback kit\n", BREAK_DIR);
    }
    fprintf(stderr, "%d break banks, %d bass samples\n", nb, ns);
    song_default();
    log_save_place();
    if (song_load(SAVE_PATH))
        fprintf(stderr, "restored %s\n", SAVE_PATH);
    else if (access(SAVE_PATH, F_OK) == 0) {
        char msg[80];
        snprintf(msg, sizeof msg, "LAST SONG WON'T LOAD: %s", song_error());
        ui_notice(msg);
    }

    joy_map_default();
    open_joysticks();
    switch_open();

    sampler_init(rate, REC_DIR);
    int have_audio = 0;
    if (use_bio) {
        /* both ways: a USB interface's input is the sampler's (DUPLEX on one interface). Every channel comes to
         * the app (process_mc), routed by route.h: multichannel off, as before */
        route_default(&rset);
        route_load(&rset, ROUTING_TXT);
        route_box_init(&routes, &rset);
        uap_set_rows("COLUMBIA STREET'S OUTPUTS", route_rows, (int)(sizeof route_rows / sizeof route_rows[0]));
        UaConfig ac = {.app = "CS", .process_mc = bio_process_mc, .log = perf_log, .settings = AUDIO_TXT,
                       .opened = bio_opened, .rate = rate};
        ui_lock = lock;
        ui_unlock = unlock;
        ui_audio_input = bio_have_input;
        ui_input_info = bio_input_info;
        ui_input_next_pair = bio_next_pair;
        ua_start(&ac);
        {
            UaStatus st;
            ua_status(&st);
            route_follow(&st); /* the pop-up's pairs, as audio.txt had them */
        }
        route_log();
        have_audio = 1;
        perf_log("AUDIO", "path: brickio (lib/brickio %s); CS_AUDIO_PATH=sdl for the old one", CS_BRICKIO);
    }
    else {
        have_audio = open_output(pick_output(), 0);
        if (have_audio) {
            ui_lock = lock;
            ui_unlock = unlock;
            SDL_PauseAudioDevice(dev, 0);
            sampler_set_latency(bufsz); /* no input on this path: only resampling */
        }
        else
            fprintf(stderr, "no audio: %s\n", SDL_GetError());
        perf_log("AUDIO", "path: SDL (CS_AUDIO_PATH=sdl)");
    }
    /* the screen below the sound */
    if (setpriority(PRIO_PROCESS, 0, 10) != 0)
        fprintf(stderr, "could not lower the screen's priority\n");

    ui_init();
#ifndef CS_BRICKPRO
    ui_l2_sticks(1); /* no sticks: L2 + the d-pad, L2 + A B X Y and R2 + the d-pad play them */
#endif
#ifdef CS_BRICKPRO
    fprintf(stderr, "leds: %s\n", leds_start() ? "F1/F2 show the mute scenes, the top bar the level, the shoulders the beat, "
                                                 "each ring its stick (CS_LED_FRAME=0: the named zones)"
                                                : "not driven (no led_anim, or CS_LEDS=0)");
#else
    fprintf(stderr, "leds: %s\n", leds_start() ? "F1/F2 show the mute scenes, the top bar the beat, lr the level"
                                                : "not driven (no led_anim, or CS_LEDS=0)");
#endif
    sync_init(wifi_clock()); /* brickio's Wi-Fi sync, on the engine */
    /* the clock out leaves as the sound is heard, the device's buffer behind the engine (brickio's
     * path: its own figure, bio_latency) */
    midi_set_latency((float)bufsz / rate);
    if (use_bio)
        bio_latency();
    if (env_int("CS_MIDI", 1)) {
        midi_io_start(); /* brickio's reader, the clock thread, and the Brick link on the bottom port */
        link_rx = 1;
    }
    int update_auto = env_int("CS_UPDATE", 1) != 0, update_tries = 0;
    if (update_auto) {
        net_init(CA_BUNDLE);
        ui_set_update(update_status(), install_update);
        fprintf(stderr, "updates from %s\n", update_asset());
    }
    fprintf(stderr, "update check %s\n", update_auto ? "on" : "off");
    fprintf(stderr, "startup: running after %.2f s\n", (now_us() - t_start) / 1e6);
    Uint32 last = SDL_GetTicks(), last_save = last, update_next = last + 5000, relaunch_at = 0, next_draw = last;
    while (!ui_quit_requested() && !got_signal) {
        SDL_Event e;
        while (SDL_PollEvent(&e))
            on_event(&e);
        char note[48];
        while (midi_take_notice(note, sizeof note))
            ui_notice(note);
        int mch, mcc, mv;
        while (midi_take_cc(&mch, &mcc, &mv))
            ui_midi_cc(mch, mcc, mv);
        midi_tick();
        char rmsg[64];
        if (sampler_poll(lock, unlock, rmsg, sizeof rmsg))
            ui_notice(rmsg);
        Uint32 now = SDL_GetTicks();
        ui_tick((int)(now - last));
        last = now;
        if (uap_menu_tick(now) == UAP_MENU_OPEN && !use_bio) {
            uap_open(0);
            ui_notice("THE AUDIO POP-UP NEEDS BRICKIO");
        }
        /* the buttons are read every few milliseconds, the screen drawn 30 times a second */
        if ((Sint32)(now - next_draw) < 0) {
            SDL_Delay(2);
            continue;
        }
        sync_poll(now_us());
        if (use_bio) {
            int notes = ua_tick(); /* the watchdog, hot-plug, the buffer */
            char nb[96];
            for (int bit = 1; bit <= UA_NOTE_LAST; bit <<= 1) /* every note, the clock's (0.7.2) and later ones too */
                if ((notes & bit) && ua_note_text(bit, nb, sizeof nb))
                    ui_notice(nb);
            bio_latency();
            UaStatus st;
            ua_status(&st);
            route_follow(&st);
            wifi_follow(&st, update_auto);
        }
        static int sw_frame;
        if (sw_frame++ % 3 == 0) /* the side switch, 10 times a second */
            switch_poll();
        if (update_auto)
            update_watch(now, &update_next, &update_tries);
        if (update_status()->state == UP_INSTALLED && !relaunch_at) {
            fprintf(stderr, "update: v%s installed, relaunching\n", update_status()->latest);
            relaunch_at = now + 1200; /* long enough to read "restarting" */
        }
        if (relaunch_at && (Sint32)(now - relaunch_at) >= 0)
            break;
        uint64_t f0 = now_us();
        ui_draw(fb);
        if (uap_is_open())
            pop_draw(fb);
        leds_update(ui_scene_on());
        present();
        perf_frame(now_us() - f0);
        perf_tick();

        if (now - last_save > 15000) {
            last_save = now;
            if (ui_take_changed())
                save_song();
        }
        Uint32 spent = SDL_GetTicks() - now;
        next_draw = now + (spent + 2 < 33 ? 33 : spent + 2);
        SDL_Delay(2);
    }

    save_song();
    switch_close();
    leds_stop();
    midi_io_stop(); /* STOP out, the bottom port given back */
    sync_close();
    if (use_bio)
        ua_stop();
    else if (dev)
        SDL_CloseAudioDevice(dev);
    SDL_Quit();
    breaks_free();
    perf_close();
    return update_status()->state == UP_INSTALLED ? RELAUNCH_STATUS : 0; /* launch.sh starts the new version */
}
