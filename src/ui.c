/* The pages, the controls and the drawing: what every page shares, the buttons and the tick (the pages
 * themselves are ui_<page>.c; ui_int.h lists what they share) */
#include "ui.h"
#include "ui_int.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "gfx.h"
#include "padnav.h"
#include "namepop.h"
#include "sync.h"
#include "update.h"

const uint32_t vcol[NV] = {0xff5a46, 0xffb428, 0x5adc8c, 0x46b4ff, 0xb478ff};
static const char *const page_names[PAGE_COUNT] = {"PERFORM", "PATTERN", "CHOP", "BASS", "MIX", "SONG"};

int page;
static void nop(void) {}
void (*ui_lock)(void) = nop;
void (*ui_unlock)(void) = nop;

int held[BTN_COUNT];
unsigned presses; /* the buttons pressed so far (a tap: none other pressed while it was held) */
/* brickio's shared controls pace the repeats, the same as the other sydilaxe apps: the d-pad steady, X / Y faster
 * the longer they're held. Columbia keeps its own buttons (X up, Y down, B a shift key, L2 the fill / filter), so
 * padnav only times them */
_Static_assert((int)BTN_UP == (int)PN_UP && (int)BTN_A == (int)PN_A && (int)BTN_L2 == (int)PN_L2 &&
                   (int)BTN_START == (int)PN_START,
               "Columbia's buttons are padnav's, in its order");
static PadNav pad;
static int pad_ready;
int b_used; /* B was a modifier this press (PATTERN page) */
static int fx_order[4], fx_norder;
static int l2_sticks; /* the Brick: L2 + the d-pad / A B X Y, and R2 + the d-pad, stand in for the Brick Pro's sticks */
/* the groove R2 + the d-pad plays on the Brick: how far the left stick would be pushed */
#define BRICK_GROOVE_LOCK 0.5f
#define BRICK_GROOVE_GHOST 0.35f
static int face_order[4], face_norder; /* A B X Y held under L2, the latest last */
static int l2_tap; /* the Brick: L2 down with nothing else yet, so letting go plays the fill */
static int stick_fx = -1; /* the Brick Pro's right stick, or -1 */
static int half_on;            /* half time: song.bpm is half of half_from */
static float half_from, half_to; /* the tempo before, and the one it became */
static int left_groove = -1; /* the side switch: 1 GROOVE, 0 FILTER, -1 not read */
uint32_t now_ms;
static uint32_t taps[6];
static int ntaps;
static char toast[64];
static int toast_ms;
static int quit;
int changed;
float meter_disp[NV + 1], flash[NV];
static uint32_t seen_trig[NV], songs_seen;
static const UpdateStatus *upd;
static void (*upd_install)(void);
static int upd_open, upd_asked; /* the update prompt is up; it has been shown this session */
/* the update prompt or the name pop-up is up: the music plays on, the buttons are theirs */
int ui_modal(void)
{
    return upd_open || np_is_open() || songpop_is_open() || steppop_is_open() || padpop_is_open() || perfpop_is_open() ||
           motpop_is_open();
}
/* the mute scene switched on (0, 1) or -1, and the mutes and solos it
 * replaced, which switching it off brings back */
int scene_on = -1;
static int chain_seen = -1; /* the chain entry ui_tick last saw */
static uint8_t scene_was_mute[NV], scene_was_solo[NV];

/* the Brick Pro's left stick as last read, and what the side switch gives it;
 * R2 + the stick changes the groove kept with the pattern, at this many
 * hundredths a second all the way over */
static float lstick_x, lstick_up;
static int lstick_groove;
static float groove_acc[2];
#define GROOVE_EDIT_RATE 80.f

void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(toast, sizeof toast, fmt, ap);
    va_end(ap);
    toast_ms = 1400;
}
/* something lost or refused: long enough to be seen */
void say_long(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(toast, sizeof toast, fmt, ap);
    va_end(ap);
    toast_ms = 6000;
}

/* ----------------------------------------------------------- the groove */

/* the kept groove as words: BREAKS 40%  GHOSTS AFTER 25% */
static void groove_words(char *buf, int n)
{
    char a[24], b[32];
    int l = song.groove_lock, g = song.groove_ghost;
    if (l)
        snprintf(a, sizeof a, "%s %d%%", l > 0 ? "BREAKS" : "CLAVE", l > 0 ? l : -l);
    else
        snprintf(a, sizeof a, "NO LOCK");
    if (g)
        snprintf(b, sizeof b, "GHOSTS %s %d%%", g > 0 ? "AFTER" : "BEFORE", g > 0 ? g : -g);
    else
        snprintf(b, sizeof b, "NO GHOSTS");
    snprintf(buf, n, "%s  %s", a, b);
}

int groove_kept(void) { return song.groove_lock || song.groove_ghost || song.swing || song.breath; }

/* the kept groove, short, for the footer: B40 >25 SW58 BR30 (C for the
 * clave, < before the hits, SW the swing, BR the breath) */
static void groove_short(char *buf, int n)
{
    int l = song.groove_lock, g = song.groove_ghost, k = 0;
    buf[0] = 0;
    if (l)
        k += snprintf(buf + k, n - k, " %c%d", l > 0 ? 'B' : 'C', l > 0 ? l : -l);
    if (g && k < n)
        k += snprintf(buf + k, n - k, " %c%d", g > 0 ? '>' : '<', g > 0 ? g : -g);
    if (song.swing && k < n)
        k += snprintf(buf + k, n - k, " SW%d", 50 + song.swing);
    if (song.breath && k < n)
        snprintf(buf + k, n - k, " BR%d", song.breath);
}

void groove_say(const char *what)
{
    char w[64];
    groove_words(w, sizeof w);
    say("%s%s", what, w);
}

/* R2 + A: keep the groove playing now (the Brick's R2 + the d-pad), each part
 * that plays; R2 + B (or R2 + L3): no groove kept */
static void groove_keep(void)
{
    if (live.groove_lock != 0.f)
        song.groove_lock = (int8_t)clampi((int)lroundf(live.groove_lock * 100.f), -100, 100);
    if (live.groove_ghost != 0.f)
        song.groove_ghost = (int8_t)clampi((int)lroundf(live.groove_ghost * 100.f), -100, 100);
    groove_say("KEPT  ");
}

static void groove_clear(void)
{
    song.groove_lock = song.groove_ghost = song.swing = song.breath = 0;
    groove_acc[0] = groove_acc[1] = 0.f;
    say("GROOVE OFF");
}

/* the Brick Pro's left stick: the filter (switch down) or the groove played
 * live (switch up); with R2 held it changes the kept groove instead (ui_tick),
 * so it plays nothing live */
static void left_stick_apply(void)
{
    if (l2_sticks)
        return;
    int edit = held[BTN_R2] && !ui_modal();
    float x = lstick_x, up = lstick_up, amount = sqrtf(x * x + up * up);
    live.sweep_hand = !edit && !lstick_groove ? fminf(1.f, amount) : 0.f;
    /* squared, so the first part of the travel is the slight variations */
    live.groove_lock = !edit && lstick_groove ? up * fabsf(up) : 0.f;
    live.groove_ghost = !edit && lstick_groove ? x * fabsf(x) : 0.f;
}

void ui_left_stick(float x, float up, int groove)
{
    ui_lock();
    lstick_x = x, lstick_up = up, lstick_groove = groove;
    left_stick_apply();
    ui_unlock();
}

/* R2 + the left stick held over: the kept groove moves, faster the further over */
static void groove_edit(int ms)
{
    static int run; /* one push of the stick, one edit to undo */
    if (l2_sticks || !held[BTN_R2] || ui_modal() || (lstick_x == 0.f && lstick_up == 0.f)) {
        run = 0;
        return;
    }
    undo_begin();
    float r = GROOVE_EDIT_RATE * ms / 1000.f;
    groove_acc[0] += lstick_up * fabsf(lstick_up) * r;
    groove_acc[1] += lstick_x * fabsf(lstick_x) * r;
    int8_t *f[2] = {&song.groove_lock, &song.groove_ghost};
    int moved = 0;
    for (int k = 0; k < 2; k++) {
        int d = (int)groove_acc[k];
        if (!d)
            continue;
        groove_acc[k] -= d;
        int x = clampi(*f[k] + d, -100, 100);
        moved |= x != *f[k];
        *f[k] = (int8_t)x;
    }
    if (moved) {
        groove_say("GROOVE  ");
        changed = 1;
    }
    undo_end(run);
    run |= moved;
}

/* the one-touch fill (R3 on the Brick Pro, a tap of L2 on the Brick) */
void fill_toggle(void)
{
    int r = engine_fill();
    static const char *const what[NFILL_STYLE] = {"FILL", "FILL: CHOPS", "FILL: DROP", "FILL: ROLL-UP",
                                                                  "FILL: TAPE"};
    say("%s", r > 0 ? what[clampi(live.fill_style, 0, NFILL_STYLE - 1)] : r < 0 ? "NO FILL" : "THE FILL PLAYS WHILE PLAYING");
}

void ui_fill(void)
{
    if (ui_modal())
        return;
    ui_lock();
    fill_toggle();
    ui_unlock();
}

/* the Brick Pro's R3: the fill, or with R2 held every break channel's
 * LENGTH at 20% (short, choked slices), and the next R2 + R3 back to the
 * lengths they had; a channel whose LENGTH has changed since (by hand, or a
 * slot or song switching in) keeps the one it has now */
#define SHORT_LEN 20
static int short_on, short_was[NBRK];
void ui_r3(void)
{
    if (ui_modal())
        return;
    ui_lock();
    undo_begin(); /* (the buttons' edits are undone in ui_button; the clicks' here) */
    if (held[BTN_R2]) {
        if (!short_on) {
            for (int v = 0; v < NBRK; v++) {
                short_was[v] = song.pat.param[v][B_LEN];
                param_set(v, B_LEN, SHORT_LEN);
            }
            say("ALL BREAKS  LENGTH %d%%  (R2+R3 AGAIN: BACK)", SHORT_LEN);
        }
        else {
            for (int v = 0; v < NBRK; v++)
                if (song.pat.param[v][B_LEN] == SHORT_LEN)
                    param_set(v, B_LEN, short_was[v]);
            say("ALL BREAKS  LENGTH BACK");
        }
        short_on = !short_on;
        changed = 1;
    }
    else
        fill_toggle();
    undo_end(0);
    ui_unlock();
}

/* half time as song.half_time has it, song.bpm being the full tempo (a song
 * just loaded) */
static void half_apply(void)
{
    half_on = song.half_time != 0;
    if (half_on) {
        half_from = song.bpm;
        song.bpm = fmaxf(40.f, roundf(song.bpm * 5.f) / 10.f);
        half_to = song.bpm;
    }
}

void ui_init(void)
{
    half_apply(); /* the last song's half time */
    for (int v = 0; v < NV; v++)
        seen_trig[v] = live.trig_count[v];
    songs_seen = live.songs_loaded;
    songs_scan();
}

void ui_set_update(const UpdateStatus *status, void (*install)(void))
{
    upd = status;
    upd_install = install;
}

void ui_notice(const char *msg) { say("%s", msg); }
void ui_warn(const char *msg) { say_long("%s", msg); }
int ui_quit_requested(void) { return quit; }
int ui_page(void) { return page; }
static int edit_page_set(int p);
void ui_set_page(int p) { page = edit_page_set(p); }


int ui_take_changed(void)
{
    int c = changed;
    changed = 0;
    return c;
}

static int is_face(int b) { return b >= BTN_A && b <= BTN_Y; }

/* L2 held as the Brick's stand-in for the sticks: the d-pad and A B X Y go to
 * it instead of the page */
static int l2_combo(int b) { return l2_sticks && held[BTN_L2] && (is_dpad(b) || is_face(b)); }

/* ---------------------------------------------------------------- input */

/* R2 + up / right / left / down; the latest direction pressed wins. The
 * Brick Pro's right stick plays them too, when R2 isn't holding one. */
static void update_fx(void)
{
    static const int fx_of[4] = {FX_REPEAT8, FX_TAPESTOP, FX_REVERSE, FX_REPEAT16};
    /* L2 + A B X Y, each where the right stick would point: X up, A right, Y left, B down */
    static const int face_fx[4] = {FX_REPEAT16, FX_TAPESTOP, FX_REPEAT8, FX_REVERSE};
    live.fx = ui_modal() ? -1 : stick_fx;
    if (l2_sticks && held[BTN_L2] && !ui_modal())
        for (int i = face_norder - 1; i >= 0; i--)
            if (held[face_order[i]]) {
                live.fx = face_fx[face_order[i] - BTN_A];
                break;
            }
    if (!held[BTN_R2] || l2_sticks) /* on the Brick, R2 + the d-pad is the groove */
        return;
    for (int i = fx_norder - 1; i >= 0; i--)
        if (held[fx_order[i]]) {
            live.fx = fx_of[fx_order[i]];
            return;
        }
}

static void note_face_press(int b)
{
    int n = 0;
    for (int i = 0; i < face_norder; i++)
        if (face_order[i] != b)
            face_order[n++] = face_order[i];
    face_order[n++] = b;
    face_norder = n;
}

static void note_dpad_press(int b)
{
    int n = 0;
    for (int i = 0; i < fx_norder; i++)
        if (fx_order[i] != b)
            fx_order[n++] = fx_order[i];
    fx_order[n++] = b;
    fx_norder = n;
}

static void tap_tempo(void)
{
    if (ntaps && now_ms - taps[ntaps - 1] > 2000)
        ntaps = 0;
    if (ntaps == 6) {
        memmove(taps, taps + 1, 5 * sizeof taps[0]);
        ntaps = 5;
    }
    taps[ntaps++] = now_ms;
    if (ntaps < 2) {
        say("TAP...");
        return;
    }
    float ms = (float)(taps[ntaps - 1] - taps[0]) / (ntaps - 1);
    float bpm = 60000.f / ms;
    /* jungle lives at double time: taps on the half-time beat count double */
    if (bpm < 100.f)
        bpm *= 2.f;
    bpm = bpm < 40.f ? 40.f : bpm > 250.f ? 250.f : bpm;
    song.bpm = roundf(bpm * 10.f) / 10.f;
    say("TAP  %.1f BPM", song.bpm);
}

void ui_l2_sticks(int on)
{
    ui_lock();
    l2_sticks = on;
    live.filter_held = held[BTN_L2] && !on;
    live.groove_lock = live.groove_ghost = 0.f;
    update_fx();
    ui_unlock();
}

void ui_stick_fx(int fx)
{
    ui_lock();
    stick_fx = fx;
    update_fx();
    ui_unlock();
}

void ui_half_time(void)
{
    if (ui_modal())
        return;
    ui_lock();
    if (!half_on) {
        half_from = song.bpm;
        song.bpm = fmaxf(40.f, roundf(song.bpm * 5.f) / 10.f);
        half_to = song.bpm;
        half_on = 1;
        say("HALF TIME  %.1f BPM", song.bpm);
    }
    else {
        /* the tempo it was, unless it was changed in half time: then double that */
        song.bpm = song.bpm == half_to ? half_from : fminf(250.f, song.bpm * 2.f);
        half_on = 0;
        say("FULL TIME  %.1f BPM", song.bpm);
    }
    song.half_time = (uint8_t)half_on; /* saved with the song */
    ui_unlock();
}

int ui_set_half_time(int on)
{
    if ((on != 0) != half_on)
        ui_half_time();
    return (on != 0) == half_on;
}

float ui_full_bpm(void)
{
    if (!half_on)
        return song.bpm;
    return song.bpm == half_to ? half_from : fminf(250.f, song.bpm * 2.f);
}

void ui_left_mode(int groove, const char *msg)
{
    left_groove = groove;
    if (msg)
        say("%s", msg);
}

void ui_l3(void)
{
    if (ui_modal())
        return;
    ui_lock();
    undo_begin();
    if (held[BTN_R2]) {
        groove_clear(); /* R2 + L3 */
        changed = 1;
    }
    else
        remix_toggle();
    undo_end(0);
    ui_unlock();
}

void remix_toggle(void)
{
    int r = engine_remix();
    static const char *const what[NREMIX_STYLE] = {"REMIX", "REMIX: CHOPS", "REMIX: HALF", "REMIX: DUB",
                                                                    "REMIX: SWAP", "REMIX: REVERSE"};
    if (r > 0 && song.remix_len > RLEN_HALF)
        say("%s%s %s", what[clampi(live.remix_style, 0, NREMIX_STYLE - 1)], live.remix_style ? "," : ":", remix_len_name(song.remix_len));
    else
        say("%s", r > 0 ? what[clampi(live.remix_style, 0, NREMIX_STYLE - 1)] : r < 0 ? "NO REMIX" : "THE REMIX PLAYS WHILE PLAYING");
}

void adjust_param(int v, int p, int dir, int repeats)
{
    int lo = param_min(v, p), hi = param_max(v, p);
    int step = (repeats > 12 && hi - lo > 30) ? 4 : 1;
    if (held[BTN_B]) /* B + X / Y: big steps, an octave on a pitch */
        step = v < NBRK && p == B_PITCH ? 12 : hi - lo > 16 ? (hi - lo + 5) / 10 : 1;
    int *pp = &song.pat.param[v][p];
    int x = clampi(*pp + dir * step, lo, hi);
    if (v < NBRK && p == B_RANGE) { /* as many slices as the break has, then ALL */
        int n = range_stops(v), at = range_stop(v);
        step = held[BTN_B] ? (n > 16 ? (n + 4) / 10 : 1) : repeats > 12 && n > 30 ? 4 : 1;
        x = dir < 0 && *pp <= 16 && *pp > n - 1 ? *pp - 1 : range_at_stop(v, clampi(at + dir * step, 0, n - 1));
    }
    if (x == *pp)
        return;
    param_set(v, p, x);
    if (!live.playing && repeats == 0 && !(v == V_BASS && p == S_LEN))
        engine_audition(v);
}

/* SELECT and its undo change the beat, not the performance: the mutes
 * stay as they are (the mixer lives outside the pattern and is untouched) */
static void keep_mutes(Pattern *p, const uint8_t *mute) { memcpy(p->mute, mute, sizeof p->mute); }

void mutate(void)
{
    char what[160];
    if (pattern_mutate((unsigned)(now_ms * 2246822519u) ^ (unsigned)rand(), what, sizeof what))
        say("MUTATE: %s", what);
    else
        say("NOTHING TO MUTATE: ALL MUTED");
}

void new_beat(void)
{
    int kept = 0;
    for (int i = 0; i < NGEN; i++)
        kept += song.beat.keep[i];
    if (kept == NGEN) {
        say("NEW BEAT KEEPS EVERY PART  (SONG > SETUP)");
        return;
    }
    uint8_t mute[NV];
    uint8_t steps[NV]; /* a new beat on each lane's sequencer */
    memcpy(steps, song.pat.step_seq, sizeof steps);
    memcpy(mute, song.pat.mute, sizeof mute);
    pattern_generate(&song.pat, (unsigned)(now_ms * 2654435761u) ^ (unsigned)rand(), &song.beat);
    keep_mutes(&song.pat, mute);
    for (int v = 0; v < NV; v++)
        pattern_set_step(&song.pat, v, steps[v]);
    song_clamp();
    say("NEW BEAT  (R2+SELECT: UNDO)");
}

/* ------- mute scenes
 * Two saved sets of the mixer's mutes and solos (M1, M2), to switch on and
 * off in one press while the beat plays: F1 / F2 on the TrimUI, or R2 + L1 /
 * R1 on any page but MIX. Saving: R2 + F1 / F2, or R2 + L1 / R1 on MIX. Switching
 * one on remembers the mutes and solos it replaces; switching it off (the same
 * button again) brings those back. The other scene while one is on swaps
 * straight to it, and off still goes back to how things were before either. */
static void scene_save(int k)
{
    memcpy(song.scene_mute[k], song.pat.mute, NV);
    memcpy(song.scene_solo[k], song.solo, NV);
    song.scene_used[k] = 1;
    if (scene_on >= 0 && scene_on != k)
        scene_on = -1; /* the mixer as it is now is what the next press switches from */
    say("MUTES SAVED TO M%d", k + 1);
}

void scene_toggle(int k)
{
    if (!song.scene_used[k]) {
        say("M%d IS EMPTY: R2+%s SAVES THE MUTES", k + 1, page == PAGE_MIX ? (k ? "R1" : "L1") : (k ? "F2" : "F1"));
        return;
    }
    if (scene_on == k) {
        memcpy(song.pat.mute, scene_was_mute, NV);
        memcpy(song.solo, scene_was_solo, NV);
        scene_on = -1;
        engine_chain_rec_scene(-1);
        say("M%d OFF", k + 1);
        return;
    }
    if (scene_on < 0) {
        memcpy(scene_was_mute, song.pat.mute, NV);
        memcpy(scene_was_solo, song.solo, NV);
    }
    memcpy(song.pat.mute, song.scene_mute[k], NV);
    memcpy(song.solo, song.scene_solo[k], NV);
    scene_on = k;
    engine_chain_rec_scene(k);
    say("M%d ON", k + 1);
}

int ui_scene_on(void) { return scene_on; }

/* L1 / R1 a page either way; both together flip between PERFORM and the page edited last, the channel with it */
static int edit_page = PAGE_PATTERN, turn_from = -1, turn_edit = PAGE_PATTERN;
static int edit_page_set(int p)
{
    if (p != PAGE_PERFORM)
        edit_page = p;
    return p;
}
static int chan_of(int p)
{
    switch (p) {
    case PAGE_PATTERN: return pattern_channel();
    case PAGE_CHOP: return chop_channel();
    case PAGE_BASS: return V_BASS;
    case PAGE_MIX: return mix_channel() < NV ? mix_channel() : perf_v;
    }
    return perf_v;
}
static void chan_to(int p, int v)
{
    switch (p) {
    case PAGE_PATTERN: pattern_set_channel(v); break;
    case PAGE_CHOP:
        if (v < NBRK)
            ui_set_chop_channel(v);
        break;
    case PAGE_MIX: mix_set_channel(v); break;
    }
}
static void page_turn(int b)
{
    int other = b == BTN_L1 ? BTN_R1 : BTN_L1;
    if (held[other] && turn_from >= 0) { /* both: the flip, from the page before the first of them */
        int to = turn_from == PAGE_PERFORM ? turn_edit : PAGE_PERFORM;
        if (turn_from != PAGE_PERFORM)
            perf_v = chan_of(turn_from), edit_page = turn_from; /* (the first shoulder's page turn undone) */
        page = to;
        if (to != PAGE_PERFORM) {
            chan_to(to, perf_v);
            edit_page = to;
            say("EDITING %s: %s  (L1+R1: BACK TO PERFORM)", page_names[to], voice_names[perf_v]);
        }
        else
            say("PERFORM  (L1+R1: BACK TO %s)", page_names[turn_from]);
        turn_from = -1;
        return;
    }
    turn_from = page, turn_edit = edit_page;
    if (page != PAGE_PERFORM)
        perf_v = chan_of(page);
    page = wrap(page + (b == BTN_R1 ? 1 : -1), PAGE_COUNT);
    if (page != PAGE_PERFORM) {
        if (turn_from == PAGE_PERFORM)
            chan_to(page, perf_v);
        edit_page = page;
    }
}

/* B tapped on its own: on a page, the channel you're on muted or back on (PERFORM's are its d-pad and A) */
static void b_tap(void)
{
    if (page == PAGE_PERFORM || page == PAGE_SONG)
        return;
    if (page == PAGE_MIX && mix_channel() >= NV) {
        say("B MUTES A CHANNEL (THE MASTER HAS NONE)");
        return;
    }
    int v = chan_of(page);
    song.pat.mute[v] = !song.pat.mute[v];
    say("%s %s", voice_names[v], song.pat.mute[v] ? "MUTED  (B: BACK ON)" : "ON");
    changed = 1;
}

/* a pop-up's buttons: B closes it when let go, used with nothing (held, it is the shift there too) */
static void pop_route(void (*button)(int), int b, int down)
{
    if (b == BTN_B) {
        if (down)
            b_used = 0;
        else if (!b_used)
            button(BTN_B);
        return;
    }
    if (down && b == BTN_START && held[BTN_B] && steppop_is_open()) { /* B + START: on to the other pop-up of steps */
        pattern_seq_toggle();
        changed = 1;
        return;
    }
    if (down && b == BTN_START) { /* START plays / stops in every pop-up, as on the pages */
        engine_set_playing(!live.playing);
        return;
    }
    if (down)
        button(b);
}

static void steps_press(int b) { steps_button(b, 0); }

static void action(int b, int repeats)
{
    /* the mute scenes, before L1 / R1 change the page */
    if (b == BTN_F1 || b == BTN_F2) {
        int k = b == BTN_F2;
        if (held[BTN_R2])
            scene_save(k);
        else
            scene_toggle(k);
        changed = 1;
        return;
    }
    if (held[BTN_R2] && (b == BTN_L1 || b == BTN_R1)) {
        int k = b == BTN_R1;
        if (page == PAGE_MIX)
            scene_save(k);
        else
            scene_toggle(k);
        changed = 1;
        return;
    }
    if (held[BTN_R2] && is_dpad(b))
        return; /* the d-pad plays the punch-in effects while R2 is held */
    /* B held is the second layer, the same on every page: + L1 / R1 copy / paste, + SELECT a new rhythm,
     * + START the pop-up of what's picked, + A keeps it (the page's own, where it has one) */
    if (held[BTN_B] && (b == BTN_L1 || b == BTN_R1)) {
        b_used = 1;
        if (b == BTN_L1)
            chan_copy_here(page == PAGE_SONG ? -1 : chan_of(page));
        else
            chan_paste_here(page == PAGE_SONG || page == PAGE_PERFORM ? -1 : chan_of(page));
        changed = 1;
        return;
    }
    if (held[BTN_B] && b == BTN_A && page != PAGE_SONG && page != PAGE_PERFORM) {
        b_used = 1;
        if (!repeats && !(page == PAGE_CHOP && chop_pop()))
            pattern_keep();
        changed = 1;
        return;
    }
    if (held[BTN_R2] && b == BTN_X) {
        tap_tempo();
        changed = 1;
        return;
    }
    if (held[BTN_L2] && b == BTN_R1) { /* L2 + R1: the PADS */
        padpop_open();
        return;
    }
    switch (b) {
    case BTN_L1:
    case BTN_R1:
        page_turn(b);
        return;
    case BTN_START:
        if (held[BTN_R2])
            undo_step(1);
        else if (held[BTN_B]) { /* B + START: the pop-up of what's picked, its deeper settings */
            b_used = 1;
            changed = 1;
            if (page == PAGE_PATTERN)
                pattern_seq_toggle(); /* every channel's steps */
            else if (page == PAGE_PERFORM)
                perfpop_open(); /* the JOURNEY */
            else if (page == PAGE_SONG) {
                if (!song_pop())
                    say("B+START: ON FILL, REMIX, MIDI OR A CHAIN ENTRY, ITS SETTINGS");
            }
            else if (!(page == PAGE_CHOP && chop_pop())) { /* (on the CHOP stop: the break's name) */
                int p = page == PAGE_MIX ? -1 : page == PAGE_CHOP ? chop_param() : bass_param();
                motpop_open(chan_of(page), page == PAGE_MIX ? TG_LEVEL : p < 0 ? TG_NONE : TG_PARAM + p);
            }
        }
        else
            engine_set_playing(!live.playing);
        return;
    case BTN_MENU: quit = 1; return;
    case BTN_SELECT:
        if (held[BTN_R2])
            undo_step(0);
        else if (held[BTN_L2]) /* L2 + SELECT: a few small changes */
            mutate();
        else if (held[BTN_B]) { /* B + SELECT: a new rhythm for the cell picked */
            b_used = 1;
            if (page == PAGE_PATTERN)
                pattern_roll();
            else if (page == PAGE_PERFORM) {
                if (!repeats)
                    double_toggle();
            }
            else
                say("B+SELECT ON PATTERN: A NEW RHYTHM FOR THE CELL (SELECT: A NEW BEAT)");
        }
        else
            new_beat();
        changed = 1;
        return;
    }
    if (held[BTN_R2] && b == BTN_Y && !(page == PAGE_BASS && bass_on_riff()) && !(page == PAGE_SONG && song_clears())) {
        say("R2+Y CLEARS: A SLOT, A CHAIN ENTRY OR THE GROOVE (SONG), A RIFF NOTE (BASS)");
        return; /* (not Y: nothing here to clear) */
    }
    changed = 1;
    switch (page) {
    case PAGE_PERFORM: perform_button(b, 1, repeats); break;
    case PAGE_PATTERN: pattern_action(b, repeats); break;
    case PAGE_CHOP: chop_action(b, repeats); break;
    case PAGE_BASS: bass_action(b, repeats); break;
    case PAGE_MIX: mix_action(b, repeats); break;
    case PAGE_SONG: song_action(b, repeats); break;
    }
}

/* the update prompt takes the buttons while it is up; the music keeps playing */
static void update_action(int b)
{
    int st = upd->state;
    if (st == UP_INSTALLING || st == UP_INSTALLED)
        return;
    if (b == BTN_A && (st == UP_AVAILABLE || st == UP_FAILED))
        upd_install();
    else if (b == BTN_B || b == BTN_MENU) {
        upd_open = 0;
        if (st == UP_AVAILABLE)
            say("V%s IS OFFERED AGAIN NEXT TIME", upd->latest);
    }
}

static int repeatable(int b)
{
    if (l2_combo(b))
        return 0;
    if (is_dpad(b))
        return !held[BTN_R2];
    if (held[BTN_R2])
        return 0;
    if (b == BTN_X || b == BTN_Y)
        return page != PAGE_SONG || song_repeatable(b);
    return 0;
}

void ui_button(int b, int down)
{
    if (b < 0 || b >= BTN_COUNT || held[b] == down)
        return;
    held[b] = down;
    presses += (unsigned)down;
    if (!pad_ready) {
        pn_init(&pad);
        pad.tap_mods = 0; /* L2's tap is the fill, handled below */
        pad.repeats = PN_BIT(PN_UP) | PN_BIT(PN_DOWN) | PN_BIT(PN_LEFT) | PN_BIT(PN_RIGHT) | PN_BIT(PN_X) | PN_BIT(PN_Y);
        pad_ready = 1;
    }
    if (down && b != BTN_B && held[BTN_B])
        b_used = 1; /* B was the shift: letting it go is no tap */
    PnAction pa;
    pn_button(&pad, b, down, (unsigned)now_ms, &pa); /* F1 / F2 are past padnav's buttons: it lets them be */
    ui_lock();
    undo_begin();
    if (l2_sticks) {
        /* L2 tapped alone plays the fill */
        if (b == BTN_L2) {
            if (down)
                l2_tap = 1;
            else if (l2_tap && !ui_modal())
                fill_toggle();
        }
        if (b != BTN_L2 && down)
            l2_tap = 0;
        /* the left stick: L2 + any way on the d-pad closes the filter; R2 + the
         * d-pad plays the groove, as the stick does with the switch up: up locks
         * toward the breakbeats, down the clave family, right / left ghost notes
         * after / before the hits (two at once, the diagonal) */
        live.filter_held = held[BTN_L2] && (held[BTN_UP] || held[BTN_DOWN] || held[BTN_LEFT] || held[BTN_RIGHT]);
        int r2 = held[BTN_R2] && !ui_modal();
        live.groove_lock = r2 ? BRICK_GROOVE_LOCK * (held[BTN_UP] - held[BTN_DOWN]) : 0.f;
        live.groove_ghost = r2 ? BRICK_GROOVE_GHOST * (held[BTN_RIGHT] - held[BTN_LEFT]) : 0.f;
    }
    else if (b == BTN_L2)
        live.filter_held = down;
    else if ((b == BTN_SELECT || b == BTN_R1) && down && held[BTN_L2])
        live.filter_held = 0; /* L2 + SELECT is mutate and L2 + R1 the PADS, not the sweep: it opens again */
    if (b == BTN_R2) /* R2 + the Brick Pro's left stick edits the kept groove rather than playing */
        left_stick_apply();
    if (down && is_dpad(b) && !ui_modal())
        note_dpad_press(b);
    if (!down)
        perform_release(b); /* a PERFORM hold ends on its release, whatever took the button since */
    if (np_is_open()) { /* the name pop-up takes the buttons while it is up; the music keeps playing */
        if (down)
            name_button(b);
        if (b == BTN_B)
            b_used = 1;
    }
    else if (down && held[BTN_R2] && (b == BTN_SELECT || b == BTN_START) &&
             (padpop_is_open() || steppop_is_open() || songpop_is_open() || perfpop_is_open() ||
              motpop_is_open()))
        undo_step(b == BTN_START); /* undo and redo work in the pop-ups as on the pages */
    else if (padpop_is_open()) { /* the pads take every button, up and down */
        padpop_button(b, down);
        if (b == BTN_B)
            b_used = 1;
    }
    else if (steppop_is_open())
        pop_route(steps_is_open() ? steps_press : steppop_button, b, down);
    else if (motpop_is_open())
        pop_route(motpop_button, b, down);
    else if (perfpop_is_open())
        pop_route(perfpop_button, b, down);
    else if (songpop_is_open())
        pop_route(songpop_button, b, down);
    else if (upd_open) {
        if (down)
            update_action(b);
        if (b == BTN_B)
            b_used = 1; /* so letting go of B doesn't roll a rhythm on PATTERN */
    }
    else if (l2_combo(b)) {
        if (down && is_face(b))
            note_face_press(b);
        if (b == BTN_B)
            b_used = 1;
    }
    else if (down && held[BTN_R2] && (b == BTN_A || b == BTN_B)) {
        /* R2 + A keeps the groove playing, R2 + B lets it go, on any page */
        if (b == BTN_A)
            groove_keep();
        else
            groove_clear(), b_used = 1;
        changed = 1;
    }
    else if (b == BTN_B) { /* B tapped (let go, used with nothing): the channel muted */
        if (down)
            b_used = 0;
        else if (!b_used && !held[BTN_R2] && !held[BTN_L2])
            b_tap();
    }
    else if (page == PAGE_PERFORM && perform_takes(b))
        perform_button(b, down, 0); /* its buttons down and up: a hold mutes only while held */
    else if (down)
        action(b, 0);
    undo_end(0);
    update_fx();
    ui_unlock();
    song_io_run(); /* a song file to read or write: now, with the sound unlocked */
}


void ui_tick(int ms)
{
    now_ms += ms;
    song_set_poll();
    ui_lock();
    bounce_poll();
    song_saves_poll();
    groove_edit(ms);
    steppop_tick();
    steps_tick();
    padpop_tick();
    if (live.chain_pos != chain_seen) { /* a chain entry with a scene of its own: the scene shown as on */
        chain_seen = live.chain_pos;
        int k = chain_seen, any = 0;
        for (int i = 0; i < song.chain_n; i++)
            any |= song.chain_scene[i] != 0;
        if (any && song.chain_on && k >= 0 && k < song.chain_n) {
            int sc = song.chain_scene[k] - 1;
            if (sc >= 0) { /* off brings back the slot's mutes */
                memcpy(scene_was_mute, song_slot(&song, song.chain_slot[k])->mute, NV);
                memset(scene_was_solo, 0, NV);
            }
            scene_on = sc;
            changed = 1;
        }
    }
    if (live.songs_loaded != songs_seen) {
        /* a song switched in: its mutes and solos replace any scene's, and
         * it comes in at the half or full time it was saved with; the edits of the one before can't be undone in it */
        songs_seen = live.songs_loaded;
        undo_forget();
        scene_on = -1;
        half_apply();
        changed = 1;
    }
    ui_unlock();
    if (toast_ms > 0)
        toast_ms -= ms;
    if (upd && upd->state == UP_AVAILABLE && !upd_asked)
        upd_asked = upd_open = 1;
    if (pad_ready) {
        PnAction r[8];
        int n = pn_tick(&pad, (unsigned)now_ms, r, 8);
        for (int i = 0; i < n; i++) {
            int b = r[i].button;
            int sp = (steppop_is_open() || motpop_is_open()) && (is_dpad(b) || b == BTN_X || b == BTN_Y); /* its steps and length repeat */
            if (!held[b] || !repeatable(b) || (ui_modal() && !sp))
                continue;
            ui_lock();
            undo_begin();
            if (sp && motpop_is_open())
                motpop_button(b);
            else if (sp && steps_is_open())
                steps_button(b, r[i].repeat);
            else if (sp)
                steppop_button(b);
            else
                action(b, r[i].repeat);
            undo_end(r[i].repeat);
            update_fx();
            ui_unlock();
        }
    }
    float k = expf(-ms / 120.f);
    for (int v = 0; v <= NV; v++) {
        float m = live.meter[v];
        meter_disp[v] = m > meter_disp[v] * k ? m : meter_disp[v] * k;
    }
    for (int v = 0; v < NV; v++) {
        uint32_t t = live.trig_count[v];
        if (t != seen_trig[v]) {
            seen_trig[v] = t;
            flash[v] = 1.f;
        }
        else
            flash[v] *= expf(-ms / 90.f);
    }
}

/* -------------------------------------------------------------- drawing */

void text_c(int cx, int y, const char *s, uint32_t c, int font)
{
    gfx_text(cx - gfx_text_w(s, font) / 2, y, s, c, font);
}

void text_r(int rx, int y, const char *s, uint32_t c, int font)
{
    gfx_text(rx - gfx_text_w(s, font), y, s, c, font);
}

static void play_icon(int x, int y, int h, uint32_t c)
{
    for (int j = 0; j < h; j++) {
        int w = (j < h / 2 ? j : h - 1 - j) + 1;
        gfx_fill(x, y + j, w, 1, c);
    }
}

static int badge_min; /* where the page tabs end: a badge that would cover them is left out */
static void badge(int *bx, const char *s, uint32_t bg, uint32_t fg)
{
    int w = gfx_text_w(s, FONT_SMALL) + 10;
    if (*bx - w < badge_min)
        return;
    *bx -= w;
    gfx_fill(*bx, 11, w, 22, bg);
    gfx_text(*bx + 5, 11, s, fg, FONT_SMALL);
    *bx -= 6;
}

static void draw_header(void)
{
    gfx_fill(0, 0, SCREEN_W, HEADER_H, C_PANEL);
    /* the wordmark: a brick-orange block with COL ST */
    gfx_fill(8, 8, 6, 28, C_ACCENT);
    gfx_text(20, 2, "COL", C_TEXT, FONT_LARGE);
    gfx_text(20 + gfx_text_w("COL", FONT_LARGE) + 4, 2, "ST", C_ACCENT, FONT_LARGE);

    int x = 118;
    for (int p = 0; p < PAGE_COUNT; p++) {
        int w = gfx_text_w(page_names[p], FONT_SMALL) + 10;
        if (p == page)
            gfx_fill(x, 10, w, 24, C_ACCENT);
        else
            gfx_rect(x, 10, w, 24, 1, C_LINE);
        gfx_text(x + 5, 11, page_names[p], p == page ? 0x000000 : C_DIM, FONT_SMALL);
        x += w + 3;
    }
    badge_min = x + 1;

    char bpm[16];
    snprintf(bpm, sizeof bpm, "%.1f", song.bpm);
    int bw = gfx_text_w(bpm, FONT_LARGE);
    gfx_text(SCREEN_W - 8 - bw, 2, bpm, C_TEXT, FONT_LARGE);
    int ix = SCREEN_W - 8 - bw - 22, bx = ix - 8;
    /* the mute scenes: lit while on, dim while saved and off */
    for (int k = NSCENE - 1; k >= 0; k--)
        if (song.scene_used[k]) {
            char m[4];
            snprintf(m, sizeof m, "M%d", k + 1);
            badge(&bx, m, scene_on == k ? C_MUTE : C_PANEL2, scene_on == k ? 0x000000 : C_DIM);
        }
    if (half_on)
        badge(&bx, "1/2", 0x46b4ff, 0x000000);
    /* the Brick Pro's side switch up (the left stick plays the groove), or the
     * Brick's R2 + the d-pad playing it */
    {
        /* lit while a groove plays, live or kept with the pattern (the footer shows the kept one) */
        int on = live.groove_lock != 0.f || live.groove_ghost != 0.f || groove_kept();
        if (left_groove == 1 || on)
            badge(&bx, "GRV", on ? 0x7ad87a : C_PANEL2, on ? 0x000000 : C_DIM);
    }
    if (song.sync_mode != SYNC_OFF) {
        const SyncStatus *ss = sync_status();
        int linked = ss->leading || ss->following;
        badge(&bx, ss->leading ? "LEAD" : ss->following ? "FLW" : "SYNC", linked ? 0x46b4ff : C_PANEL2,
              linked ? 0x000000 : C_DIM);
    }
    if (live.playing)
        play_icon(ix, 12, 20, C_PLAY);
    else {
        gfx_fill(ix, 12, 5, 20, C_DIM);
        gfx_fill(ix + 9, 12, 5, 20, C_DIM);
    }

    int cur = live.step % 16, bar = live.step - cur;
    for (int i = 0; i < 16; i++) {
        uint32_t c = i % 4 == 0 ? C_LINE + 0x141414 : C_LINE;
        if (engine_step_rgb(bar + i))
            c = engine_step_rgb(bar + i); /* where the fill or the remix plays, in its style's colour */
        if (i == cur && live.playing)
            c = C_ACCENT;
        gfx_fill(i * 40 + 1, HEADER_H + 3, 38, 5, c);
    }
}

static const char *(*const hints[PAGE_COUNT])(void) = {perform_hint, pattern_hint, chop_hint, bass_hint, mix_hint, song_hint};

/* the footer's hint as it is now, and its width (the tests check every one fits) */
const char *ui_hint(int *w)
{
    const char *h = hints[page]();
    if (w)
        *w = gfx_text_w(h, FONT_SMALL);
    return h;
}

static void draw_footer(void)
{
    const char *hint = hints[page]();
    gfx_fill(0, FOOTER_Y, SCREEN_W, SCREEN_H - FOOTER_Y, C_PANEL);
    gfx_text(10, FOOTER_Y + 3, hint, C_DIM, FONT_SMALL);
    /* on the right what is on (REC, the groove kept) or SEL's new beat, as long as it fits beside the hint: else
     * its short form, else nothing (the hint comes first) */
    int room = SCREEN_W - 10 - (10 + gfx_text_w(hint, FONT_SMALL) + 18);
    const char *full, *brief;
    uint32_t c;
    char g[40];
    if (ui_rec())
        full = "REC  L2+R1:PADS", brief = "REC", c = C_MUTE;
    else if (groove_kept()) {
        /* the groove kept with the pattern: B80 >39 (C the clave, < before the hits) */
        char k[32];
        groove_short(k, sizeof k);
        snprintf(g, sizeof g, "GRV%s", k);
        full = g, brief = "GRV", c = 0x7ad87a;
    }
    else
        full = "SEL:NEW BEAT", brief = NULL, c = C_DIM;
    const char *r = gfx_text_w(full, FONT_SMALL) <= room ? full : brief && gfx_text_w(brief, FONT_SMALL) <= room ? brief : NULL;
    if (r)
        text_r(SCREEN_W - 10, FOOTER_Y + 3, r, c, FONT_SMALL);
}

static void draw_toast(void)
{
    if (toast_ms <= 0)
        return;
    int w = gfx_text_w(toast, FONT_SMALL) + 28, h = 34;
    int x = (SCREEN_W - w) / 2, y = FOOTER_Y - h - 8;
    gfx_fill_a(x, y, w, h, 0x000000, 220);
    gfx_rect(x, y, w, h, 2, C_ACCENT);
    text_c(SCREEN_W / 2, y + 6, toast, C_TEXT, FONT_SMALL);
}

/* a pop-up's frame: the page dimmed behind it, its panel and its border */
void pop_frame(int x, int y, int w, int h, uint32_t ring)
{
    gfx_fill_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 150);
    gfx_fill(x, y, w, h, C_PANEL);
    gfx_rect(x, y, w, h, 2, ring);
}

/* a row's field: its box (ringed when picked), its name and its value (none: NULL) */
void ui_field(int x, int y, int w, int h, int sel, uint32_t ring, const char *name, const char *val, uint32_t vc)
{
    int ty = y + (h - 22) / 2; /* (the small font is 22 high) */
    gfx_fill(x, y, w, h, sel ? C_PANEL2 : C_PANEL);
    gfx_rect(x, y, w, h, sel ? 2 : 1, sel ? ring : C_LINE);
    gfx_text(x + 8, ty, name, sel ? C_TEXT : C_DIM, FONT_SMALL);
    if (val)
        text_r(x + w - 8, ty, val, vc, FONT_SMALL);
}

/* a setting that does nothing as the others stand: GRAIN with no STRETCH, DECAY with no ENV, an LFO with no DEPTH */
static int param_idle(int v, int p)
{
    const int *P = song.pat.param[v];
    if (v == V_BASS)
        return (p == S_DECAY && !P[S_ENV]) || (p == S_OSC2 && P[S_WAVE] >= NWAVE_SYNTH) ||
               (p == S_DETUNE && (P[S_WAVE] >= NWAVE_SYNTH || !P[S_OSC2])) ||
               ((p == S_VOWEL || p == S_TALK) && !P[S_FORMANT]) ||
               ((p == S_WOBBLE || p == S_SHAPE || p == S_STEPS) && !P[S_DEPTH] && !(P[S_FORMANT] && P[S_TALK]) &&
                !(P[S_WAVE] == WAVE_GROWL && P[S_STEPS])) ||
               (p == S_WOBBLE && P[S_STEPS]);
    return (p == B_GRAIN && P[B_FIT] != FIT_STRETCH) || (p == B_DECAY && !P[B_ENV]) ||
           ((p == B_LFO || p == B_SHAPE || p == B_TO) && !P[B_DEPTH]);
}

void draw_params(int v, int n, const int8_t *order, int sel, int x0, int y0, int colw, int rows, int rowh)
{
    for (int i = 0; i < n; i++) {
        int p = order ? order[i] : i;
        int x = x0 + (i / rows) * colw, y = y0 + (i % rows) * rowh;
        int s = p == sel;
        if (s)
            gfx_fill(x, y, colw - 10, rowh - 4, C_PANEL2);
        gfx_rect(x, y, colw - 10, rowh - 4, s ? 2 : 1, s ? vcol[v] : C_LINE);
        gfx_text(x + 8, y + (rowh - 4 - 22) / 2, param_def(v, p)->name, s ? C_TEXT : C_DIM, FONT_SMALL);
        char val[24];
        param_format(v, p, val, sizeof val);
        text_r(x + colw - 18, y + (rowh - 4 - 22) / 2, val, param_idle(v, p) && !s ? C_DIM : C_TEXT, FONT_SMALL);
        /* the compressor's gain reduction under its value */
        if (v < NBRK && p == B_COMP && song.pat.param[v][B_COMP]) {
            float gr = fminf(1.f, live.gr[v] / 18.f);
            gfx_fill(x + 8, y + rowh - 9, (int)((colw - 26) * gr), 3, C_SOLO);
        }
    }
}

static void draw_fx_overlay(void)
{
    static const char *const names[] = {"REPEAT 1/8", "REPEAT 1/16", "REVERSE", "TAPE STOP"};
    if (live.fx >= 0) {
        int w = gfx_text_w(names[live.fx], FONT_LARGE) + 30;
        int x = (SCREEN_W - w) / 2, y = 190;
        gfx_fill_a(x, y, w, 52, 0x000000, 200);
        gfx_rect(x, y, w, 52, 2, C_ACCENT);
        text_c(SCREEN_W / 2, y + 8, names[live.fx], C_ACCENT, FONT_LARGE);
    }
    if (live.cutoff_norm < 0.99f) {
        int w = (int)(SCREEN_W * live.cutoff_norm);
        gfx_fill(0, HEADER_H + 9, w, 3, C_SOLO);
    }
}

static void draw_update(void)
{
    if (!upd_open)
        return;
    int st = upd->state, w = 500, h = 230, x = (SCREEN_W - w) / 2, y = 120;
    char s[200];
    pop_frame(x, y, w, h, C_ACCENT);
    snprintf(s, sizeof s, "V%s IS OUT", upd->latest);
    text_c(SCREEN_W / 2, y + 16, s, C_ACCENT, FONT_LARGE);
    text_c(SCREEN_W / 2, y + 58, "THIS IS V" CS_VERSION, C_DIM, FONT_SMALL);
    if (st == UP_INSTALLING || st == UP_INSTALLED) {
        int bw = 360, bx = (SCREEN_W - bw) / 2, p = st == UP_INSTALLED ? 100 : clampi(upd->progress, 0, 100);
        gfx_rect(bx, y + 104, bw, 16, 1, C_LINE);
        gfx_fill(bx + 2, y + 106, (bw - 4) * p / 100, 12, C_ACCENT);
        if (st == UP_INSTALLED)
            snprintf(s, sizeof s, "UPDATED - RESTARTING...");
        else
            snprintf(s, sizeof s, "DOWNLOADING... %d%%", p);
        text_c(SCREEN_W / 2, y + 136, s, C_TEXT, FONT_SMALL);
        return;
    }
    if (st == UP_FAILED) {
        int n = snprintf(s, sizeof s, "%s", upd->err);
        for (int i = 0; s[i]; i++)
            s[i] = (char)toupper((unsigned char)s[i]);
        while (n > 3 && gfx_text_w(s, FONT_SMALL) > w - 24) /* a long path: cut it short */
            memcpy(s + (n -= 4), "...", 4);
        text_c(SCREEN_W / 2, y + 100, s, C_MUTE, FONT_SMALL);
        text_c(SCREEN_W / 2, y + 126, "NOTHING WAS CHANGED", C_DIM, FONT_SMALL);
        text_c(SCREEN_W / 2, y + h - 40, "A:TRY AGAIN  B:CLOSE", C_TEXT, FONT_SMALL);
        return;
    }
    text_c(SCREEN_W / 2, y + 100, "DOWNLOAD IT AND RESTART?", C_TEXT, FONT_SMALL);
    text_c(SCREEN_W / 2, y + 126, "YOUR SONG AND BREAKS STAY AS THEY ARE", C_DIM, FONT_SMALL);
    text_c(SCREEN_W / 2, y + h - 40, "A:UPDATE AND RESTART  B:NOT NOW", C_TEXT, FONT_SMALL);
}

void ui_draw(uint32_t *fb)
{
    gfx_target(fb);
    gfx_clear(C_BG);
    draw_header();
    switch (page) {
    case PAGE_PERFORM: draw_perform(); break;
    case PAGE_PATTERN: draw_pattern(); break;
    case PAGE_CHOP: draw_chop(); break;
    case PAGE_BASS: draw_bass(); break;
    case PAGE_MIX: draw_mix(); break;
    case PAGE_SONG: draw_song(); break;
    }
    draw_footer();
    draw_fx_overlay();
    draw_update();
    draw_name();
    draw_songpop();
    draw_steppop();
    draw_motpop();
    draw_steps();
    draw_padpop();
    draw_toast();
}

void ui_draw_loading(uint32_t *fb, const char *msg)
{
    gfx_target(fb);
    gfx_clear(C_BG);
    gfx_fill(250, 200, 10, 60, C_ACCENT);
    gfx_text(270, 196, "COLUMBIA", C_TEXT, FONT_LARGE);
    gfx_text(270, 230, "STREET", C_ACCENT, FONT_LARGE);
    text_c(SCREEN_W / 2, 300, msg, C_DIM, FONT_SMALL);
}

