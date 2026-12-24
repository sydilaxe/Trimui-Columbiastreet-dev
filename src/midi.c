/* MIDI over USB (see midi.h), on brickio (lib/brickio): its reader finds and
 * reads the ports, its musical clock (mclock, wired by mclockio) follows,
 * leads and passes on the clock over MIDI and the Brick link. What is
 * Columbia Street's own is here: the notes, the CCs, the SONG page's MIDI
 * setting, and the notices. */
#define _GNU_SOURCE
#include "midi.h"
#include "engine.h"
#include "ui.h"

#include "../lib/brickio/aclock.h"
#include "../lib/brickio/blinkauto.h"
#include "../lib/brickio/link.h"
#include "../lib/brickio/linkpos.h"
#include "../lib/brickio/mclockio.h"
#include "../lib/brickio/midi.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ------------------------------------------------------------ settings */

static int clock_out = 1, follow = 1, relay = 1;

void midi_set_latency(float seconds) { mclock_set_latency(seconds); }

/* the SONG page's MIDI setting over launch.sh's CS_MIDI_CLOCK / CS_MIDI_FOLLOW /
 * CS_MIDI_RELAY, into mclock (cheap: a few atomics; any thread) */
static void apply(void)
{
    int m = song.midi_mode;
    int f = follow && (m == MIDI_AUTO || m == MIDI_FOLLOW);
    int s = clock_out && (m == MIDI_AUTO || m == MIDI_SEND);
    mclock_set_mode(f && s ? MCLOCK_AUTO : f ? MCLOCK_FOLLOW : s ? MCLOCK_SEND : MCLOCK_OFF);
    mclock_set_transport(!song.midi_clock_only);
    /* AUTO, following a clock: it goes on to the other ports, from the sound as heard here */
    mclock_set_relay(relay && f && s);
}

/* ------------------------------------------------------------- notices */

static pthread_mutex_t nmx = PTHREAD_MUTEX_INITIALIZER;
static char notices[8][48];
static int n_head, n_tail;

void midi_notice(const char *fmt, const char *arg)
{
    pthread_mutex_lock(&nmx);
    if (n_head - n_tail < 8) {
        snprintf(notices[n_head % 8], sizeof notices[0], fmt, arg);
        n_head++;
    }
    pthread_mutex_unlock(&nmx);
}

static void notice_line(const char *msg) { midi_notice("%.46s", msg); }

int midi_take_notice(char *buf, int n)
{
    int got = 0;
    pthread_mutex_lock(&nmx);
    if (n_tail < n_head) {
        snprintf(buf, (size_t)n, "%s", notices[n_tail % 8]);
        n_tail++;
        got = 1;
    }
    pthread_mutex_unlock(&nmx);
    return got;
}

/* ------------------------------------------------------- the clock's host */

/* Called by mclock holding the audio lock (mclockio takes it around every
 * change), so these are plain reads and writes */
static float h_bpm(void) { return song.bpm; }
static void h_set_bpm(float b) { song.bpm = b; }
static double h_position(void) { return engine_position(); }
static void h_set_position(double s) { engine_set_position(s); }
static void h_set_rate(double r) { engine_set_rate(r); }
static int h_playing(void) { return live.playing; }
static void h_set_playing(int on) { engine_set_playing(on); }
static const ClockHost host = {h_bpm, h_set_bpm, h_position, h_set_position, h_set_rate, h_playing, h_set_playing};

static void lk(void) { ui_lock(); }
static void ul(void) { ui_unlock(); }

/* brickio's Wi-Fi sync (HI5S) talks to the same engine from the main thread,
 * taking the audio lock for each change (and for the position, two variables) */
static int wifi_held;
static int w_mode(void) { return wifi_held ? SYNC_OFF : song.sync_mode; }
void wifi_sync_hold(int on) { wifi_held = on != 0; }
int wifi_sync_held(void) { return wifi_held; }
static void w_set_bpm(float b) { lk(), song.bpm = b, ul(); }
static double w_position(void) { lk(); double p = engine_position(); ul(); return p; }
static void w_set_position(double s) { lk(), engine_set_position(s), ul(); }
static void w_set_rate(double r) { lk(), engine_set_rate(r), ul(); }
static void w_set_playing(int on) { lk(), engine_set_playing(on), ul(); }
static const SyncClock wifi = {w_mode, h_bpm, w_set_bpm, w_position, w_set_position, w_set_rate, h_playing, w_set_playing};
const SyncClock *wifi_clock(void) { return &wifi; }

static int inited;
static void init_clock(int io)
{
    McioConfig c = {.host = &host, .lock = lk, .unlock = ul, .midi = io, .links = io, .notice = notice_line};
    mcio_init(&c);
    inited = 1;
}

int midi_following(void) { return mclock_following(); }
int midi_links(void) { return mcio_links(); }
int midi_ports(void) { return midi_count() + mcio_links(); }

/* ------------------------------------------------------------- parsing */

/* the notes and CCs; the clock, song position and the link's position are
 * mclockio's (from the reader's clock hook, or mcio_feed) */
static uint8_t status, data[2];
static int ndata, skip; /* skip: inside a SysEx, or a system common message's data */

static int data_len(uint8_t st)
{
    switch (st & 0xf0) {
    case 0xc0:
    case 0xd0: return 1;
    default: return 2;
    }
}

/* CCs, for the main thread (ui_midi_cc): one writer (the MIDI thread), one
 * reader */
#define CCQ 256
static volatile uint32_t ccq[CCQ];
static volatile unsigned ccq_w, ccq_r;

int midi_take_cc(int *ch, int *cc, int *v)
{
    if (ccq_r == ccq_w)
        return 0;
    __sync_synchronize();
    uint32_t m = ccq[ccq_r % CCQ];
    __sync_synchronize();
    ccq_r++;
    *ch = (int)(m >> 16 & 15), *cc = (int)(m >> 8 & 255), *v = (int)(m & 127);
    return 1;
}

/* the note-ons (channels 1-5), for the main thread too: the riff editor takes the bass's (ui_midi_note), REC the
 * rest (ui_rec_note) */
#define NOTEQ 64
static volatile uint16_t noteq[NOTEQ];
static volatile unsigned noteq_w, noteq_r;

int midi_take_note(int *ch, int *note)
{
    if (noteq_r == noteq_w)
        return 0;
    __sync_synchronize();
    unsigned m = noteq[noteq_r % NOTEQ];
    __sync_synchronize();
    noteq_r++;
    *ch = (int)(m >> 8), *note = (int)(m & 127);
    return 1;
}

static void put_cc(int ch, int cc, int v)
{
    if (ccq_w - ccq_r >= CCQ)
        return;
    ccq[ccq_w % CCQ] = (uint32_t)ch << 16 | (uint32_t)cc << 8 | (uint32_t)(v & 127);
    __sync_synchronize();
    ccq_w++;
}

static int program = 1; /* launch.sh's CS_MIDI_PROGRAM */

static void message(uint64_t t_ns)
{
    /* notes: channels 1-4 the breaks' slices, 5 the bass (a note on at
     * velocity 0 is a note off) */
    if ((status & 0xf0) == 0x90 || (status & 0xf0) == 0x80)
        engine_note_at(status & 15, data[0], (status & 0xf0) == 0x90 ? data[1] : 0, t_ns);
    if ((status & 0xf0) == 0x90 && (status & 15) < NV && data[1] && noteq_w - noteq_r < NOTEQ) {
        noteq[noteq_w % NOTEQ] = (uint16_t)((status & 15) << 8 | (data[0] & 127));
        __sync_synchronize();
        noteq_w++;
    }
    if ((status & 0xf0) == 0xb0)
        put_cc(status & 15, data[0], data[1]);
    if ((status & 0xf0) == 0xc0 && program)
        put_cc(status & 15, CC_PROGRAM, data[0]);
}

static pthread_mutex_t pmx = PTHREAD_MUTEX_INITIALIZER;

static void feed_notes(const uint8_t *b, int n, uint64_t t_ns)
{
    pthread_mutex_lock(&pmx);
    for (int i = 0; i < n; i++) {
        uint8_t c = b[i];
        if (c >= 0xf8) /* real time: anywhere, even inside another message */
            continue;
        if (c >= 0xf0) { /* SysEx, system common: their data isn't a channel message's */
            status = 0;
            skip = c != 0xf7;
            continue;
        }
        if (c & 0x80) {
            skip = 0;
            status = c;
            ndata = 0;
            continue;
        }
        if (skip || !status)
            continue;
        data[ndata++] = c;
        if (ndata >= data_len(status)) {
            message(t_ns);
            ndata = 0; /* running status: the same kind again */
        }
    }
    pthread_mutex_unlock(&pmx);
}

void midi_feed(const uint8_t *b, int n, uint64_t t)
{
    if (!inited)
        init_clock(0);
    apply();
    mcio_feed(b, n, t);
    feed_notes(b, n, t * 1000);
}

/* a port's bytes, on brickio's reader thread (its clock hook has had the clock already) */
static void on_raw(int dev, const uint8_t *b, int n, uint64_t t_ns, void *ud)
{
    (void)dev, (void)ud;
    feed_notes(b, n, t_ns);
}

void midi_reset(void)
{
    if (!inited)
        init_clock(0);
    else
        mclock_reset();
    pthread_mutex_lock(&pmx);
    status = 0, ndata = 0, skip = 0;
    pthread_mutex_unlock(&pmx);
    ccq_r = ccq_w;
}

/* ------------------------------------------------------- clock out, link */

int midi_link_pos(uint8_t *out, int max, double heard, double bpm, int playing)
{
    return linkpos_encode(out, max, heard, bpm, playing);
}

int midi_clock_step(uint64_t t, uint8_t *out, int max)
{
    if (!inited)
        init_clock(0);
    apply();
    return mclock_step(t, out, max);
}

int midi_link_step(uint64_t t, uint8_t *out, int max) { return mclock_link_step(t, out, max); }

/* ------------------------------------------------------------ notes out
 * The engine's hits as notes (song.notes_out), each sent as its position is heard (the audio clock), so they
 * land with the sound as the clock out does; kept in time order until then. Ons and offs are 3-byte messages */
#define NPEND 256
static NoteOut pend[NPEND];
static int npend;

int midi_notes_step(double heard, uint8_t *out, int max)
{
    NoteOut ev;
    while (engine_take_note_out(&ev)) {
        if (npend == NPEND) { /* (nothing heard for a long while) the oldest goes */
            memmove(pend, pend + 1, sizeof pend[0] * (NPEND - 1));
            npend--;
        }
        int k = npend;
        while (k > 0 && pend[k - 1].pos > ev.pos) /* after the ones at the same time: an off before the next on */
            k--;
        memmove(pend + k + 1, pend + k, sizeof pend[0] * (size_t)(npend - k));
        pend[k] = ev;
        npend++;
    }
    /* the position went back (a new start, a jump): what is waiting goes now */
    int flush = npend && heard < pend[0].pos - 64.0;
    int n = 0, k = 0;
    for (; k < npend && (flush || pend[k].pos <= heard) && n + 3 <= max; k++) {
        const NoteOut *e = &pend[k];
        out[n++] = e->vel ? e->status : (uint8_t)(0x80 | (e->status & 15));
        out[n++] = e->note & 127;
        out[n++] = e->vel ? e->vel & 127 : 64;
    }
    memmove(pend, pend + k, sizeof pend[0] * (size_t)(npend - k));
    npend -= k;
    return n;
}

static volatile int notes_run;
static pthread_t notes_th;

static uint64_t mono_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000ull + (uint64_t)t.tv_nsec / 1000;
}

/* every millisecond, at real-time priority below the clock's: the notes heard by now go out */
static void *notes_loop(void *arg)
{
    (void)arg;
    struct sched_param sp = {.sched_priority = 38};
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp); /* refused: as other threads */
    while (notes_run) {
        double heard;
        if (!aclock_position(mono_us(), &heard))
            heard = 1e18; /* no sound running: at once */
        uint8_t out[96];
        int n = midi_notes_step(heard, out, sizeof out);
        for (int i = 0; i + 3 <= n; i += 3)
            midi_send(out + i, 3);
        struct timespec d = {0, 1000000};
        while (nanosleep(&d, &d) == -1 && errno == EINTR) {}
    }
    return NULL;
}

/* ------------------------------------------------------------- running */

static int running, link_on, link_audio;

static int env_on(const char *name)
{
    const char *v = getenv(name);
    return !(v && *v == '0');
}

void midi_io_start(void)
{
    clock_out = env_on("CS_MIDI_CLOCK");
    follow = env_on("CS_MIDI_FOLLOW");
    relay = env_on("CS_MIDI_RELAY");
    program = env_on("CS_MIDI_PROGRAM");
    init_clock(1); /* the reader's clock and SysEx hooks, the links */
    midi_reset();
    apply();
    /* the readers at real-time priority (below the sound, above the screen): each byte's time is taken as it arrives */
    midi_set_priority(40);
    midi_set_raw(on_raw, NULL);
    midi_start(NULL, NULL);
    /* the bottom port as a clock link: a Brick with a hub can lead this one (CS_LINK=0: left alone);
     * with the data channel beside it, for the leader's sound (the sampler's LINK; CS_LINK_AUDIO=0: not) */
    link_audio = env_on("CS_LINK_AUDIO");
    link_follow_data(link_audio);
    link_follow_priority(40);
    link_on = link_follow_start("CS", mcio_link_bytes, NULL, notice_line);
    if (link_on && link_audio) {
        BlConfig bc = {.app = "CS", .name = "Columbia Street", .rate = 48000, .nports = 1};
        bc.ports[0] = (BlinkPort){BLINK_PORT_AUDIO_IN, 0, 2, "SAMPLE"};
        link_audio = bla_follow_start(&bc) == 0;
    }
    else
        link_audio = 0;
    mcio_start();
    notes_run = 1;
    if (pthread_create(&notes_th, NULL, notes_loop, NULL) != 0)
        notes_run = 0;
    running = 1;
}

void midi_io_stop(void)
{
    if (!running)
        return;
    running = 0;
    if (notes_run) { /* the notes held out let go */
        notes_run = 0;
        pthread_join(notes_th, NULL);
        uint8_t out[96];
        int n;
        while ((n = midi_notes_step(1e18, out, sizeof out)) > 0)
            for (int i = 0; i + 3 <= n; i += 3)
                midi_send(out + i, 3);
    }
    mcio_stop(); /* STOP out if the clock was going */
    if (link_audio)
        bla_stop();
    if (link_on)
        link_follow_stop(); /* the bottom port given back */
    midi_set_raw(NULL, NULL);
    midi_stop();
}

int midi_link_audio(BlinkName *name)
{
    if (!link_audio)
        return 0;
    BlinkHello h;
    int n = bla_peers(&h);
    if (n && name)
        snprintf(name->s, sizeof name->s, "%s", h.name);
    return n > 0;
}

void midi_link_pull(float *dst, int frames, double *pos)
{
    if (!link_audio || !bla_pull(0, dst, frames, pos))
        *pos = -1.0, memset(dst, 0, sizeof(float) * 2 * (size_t)frames);
}

/* main thread, each frame: the settings into the clock, and MIDI ports coming and going */
void midi_tick(void)
{
    static int ports_was;
    apply();
    if (!running)
        return;
    int n = midi_count();
    if (n > ports_was)
        midi_notice("MIDI: %.40s", n == 1 ? midi_name() : "ANOTHER PORT");
    else if (n < ports_was)
        midi_notice("MIDI: %.40s", "A PORT WENT");
    ports_was = n;
}
