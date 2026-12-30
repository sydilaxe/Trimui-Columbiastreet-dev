/* SONG: the pattern slots, the song files and the settings rows */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "breaks.h"
#include "engine.h"
#include "gfx.h"
#include "link.h"
#include "midi.h"
#include "songsave.h"
#include "sync.h"
#include "ui_int.h"

/* a row's field on this page: ROW_H high */
#define field(x, y, w, sel, ring, name, val, vc) ui_field(x, y, w, ROW_H, sel, ring, name, val, vc)

static const char *const sync_mode_names[NSYNCMODE] = {"OFF", "AUTO", "LEAD", "FOLLOW"};
static int song_cur;
int song_pending = -1; /* the song waiting for its set to load */

#define SG_COLS 5 /* of the slots */
#define on_setup() (song_cur >= SG_SONG)
static int ts_f, grv_f;
static int chain_f; /* 0 CHAIN, 1 .. song.chain_n its entries, chain_n + 1 the + after them */
static int fill_f;
static int bnc_len = 2; /* BOUNCE: 0 the chain, 1.. 4, 8, 16, 32 bars */
#define NBNC_LEN 5
#define ROW_H 36    /* a row's height */
#define ROW_STEP 41 /* from one row of a pop-up to the next */
/* song files songs/song01.sav .. song16.sav: the one picked, the one last
 * loaded or saved (-1), which exist (a bit each), and a save over one waiting
 * for a second B */
static const char *song_dir = "songs";
static int song_no, song_cur_no = -1, song_confirm = -1;
static uint32_t songs_there;
/* the SONG page's pop-ups, the deeper settings: MIDI (A on MIDI), the notes out and the clock out; FILL and REMIX (A on
 * the FILL row's two), each its style and that style's own settings; a chain entry's (B + A on it): how it ends, its
 * tempo and how the tempo changes */
enum { POP_NONE, POP_MIDI, POP_FILL, POP_REMIX, POP_CHAIN, POP_BEAT };
/* NEW BEAT's (A on it): the FEEL, the parts SELECT makes new or keeps (GEN_*), and the talking bass */
#define BP_TALK (1 + NGEN)
#define BP_N (BP_TALK + 1)
static const char *const feel_names[NFEEL] = {"TIGHT", "LOOSE", "WILD"};
static const char *const feel_what[NFEEL] = {"ONE BREAK, LOCKED TO THE BAR", "MIXES BREAKS, GHOSTS MAY DRIFT", "ANYTHING GOES"};
enum { CP_END, CP_TEMPO, CP_CHANGE, CP_SCENE, CP_N };
static int chain_pk; /* the entry POP_CHAIN is about */
enum { MP_NOTES, MP_OUTPUT, MP_SIDE, MP_PPQN, MP_PULSE, MP_N };
enum { FP_LEN, FP_STYLE, FP_SHAPE, FP_CLIMB, FP_DBASS, RP_STYLE, RP_FLAMS, RP_GHOSTS, RP_ROLL, RP_KEEP, RP_HBASS,
       FP_RRATE, FP_RKICK, FP_TAPE, RP_ECHO, RP_SPACE, RP_SWAP, RP_REVH, RP_LEN };
static int mp_open, mp_f; /* the pop-up up (POP_*), and its setting picked */

/* the FILL or REMIX pop-up's settings, top to bottom: the style's own after it */
static int pop_list(int *id)
{
    int n = 0;
    if (mp_open == POP_FILL) {
        id[n++] = FP_LEN, id[n++] = FP_STYLE;
        switch (song.fill_style) {
        case FST_DRUM: id[n++] = FP_SHAPE; break;
        case FST_CHOPS: id[n++] = FP_SHAPE, id[n++] = FP_CLIMB; break;
        case FST_DROP: id[n++] = FP_DBASS; break;
        case FST_ROLL: id[n++] = FP_RRATE, id[n++] = FP_RKICK; break;
        default: id[n++] = FP_TAPE; break;
        }
    }
    else {
        id[n++] = RP_LEN, id[n++] = RP_STYLE;
        switch (song.remix_style) {
        case RST_FUNK: id[n++] = RP_FLAMS, id[n++] = RP_GHOSTS, id[n++] = RP_ROLL; break;
        case RST_CHOPS: id[n++] = RP_KEEP; break;
        case RST_HALF: id[n++] = RP_HBASS; break;
        case RST_DUB: id[n++] = RP_ECHO, id[n++] = RP_SPACE; break;
        case RST_SWAP: id[n++] = RP_SWAP; break;
        default: id[n++] = RP_REVH; break;
        }
    }
    return n;
}

static int pop_rows(void)
{
    int id[8];
    return mp_open == POP_BEAT ? BP_N : mp_open == POP_MIDI ? MP_N : mp_open == POP_CHAIN ? CP_N : pop_list(id);
}

/* ------------------------------------------------------- song files */

static void song_path(int n, char *buf, int len) { snprintf(buf, len, "%s/song%02d.sav", song_dir, n + 1); }

void songs_scan(void)
{
    songs_there = 0;
    for (int n = 0; n < NSONG; n++) {
        char p[512];
        song_path(n, p, sizeof p);
        if (access(p, R_OK) == 0)
            songs_there |= 1u << n;
    }
}

void ui_set_song_dir(const char *dir)
{
    song_dir = dir;
    songs_scan();
}

/* the SONG page's GROOVE row: the groove kept with the pattern (and saved
 * with it into a slot): LOCK -100 (the clave) .. 100 (the breakbeats), GHOSTS
 * -100 (before the hits) .. 100 (after), SWING 50% .. 75%, BREATH 0 .. 100.
 * X / Y change it, faster held; A sets it back to none */
static void grv_action(int b, int repeats)
{
    if (b != BTN_X && b != BTN_Y && b != BTN_A)
        return;
    if (b == BTN_A && held[BTN_B]) { /* (B + A keeps, everywhere: not a clear) */
        say("R2+A KEEPS THE GROOVE WITH THE PATTERN; A OR R2+Y CLEARS ONE");
        return;
    }
    if (held[BTN_R2] && b == BTN_Y)
        b = BTN_A; /* R2 + Y clears it, as A does */
    int d = b == BTN_Y ? -1 : 1, st = held[BTN_B] ? 10 : repeats > 12 ? 5 : 1;
    switch (grv_f) {
    case 0: song.groove_lock = (int8_t)(b == BTN_A ? 0 : clampi(song.groove_lock + d * st, -100, 100)); break;
    case 1: song.groove_ghost = (int8_t)(b == BTN_A ? 0 : clampi(song.groove_ghost + d * st, -100, 100)); break;
    case 2: song.swing = (int8_t)(b == BTN_A ? 0 : clampi(song.swing + d, 0, 25)); break;
    case 3: song.breath = (int8_t)(b == BTN_A ? 0 : clampi(song.breath + d * st, 0, 100)); break;
    }
    if (grv_f < 2)
        groove_say("GROOVE  ");
    else if (grv_f == 2)
        say(song.swing ? "SWING %d%%" : "STRAIGHT (SWING 50%%)", 50 + song.swing);
    else
        say(song.breath ? "BREATH %d" : "NO BREATH", song.breath);
}

static const char *const midi_mode_names[NMIDIMODE] = {"AUTO", "SEND", "FOLLOW", "OFF"};

/* Song n in: first its set of breaks, when it was saved with another one and
 * that set is here (the song comes in once the set has, from set_poll, as its
 * breaks are found by name in it); a set that isn't here leaves the one in */

/* The song files are read and written with the sound unlocked (song_io_run, after ui_button or the set's poll lets
 * go of it): under the lock only what's wanted is noted, and the song taken in or copied out. */
static int io_open = -1, io_in = -1, io_save = -1; /* the song to open, to take in (its set in), to save into */
static char io_note[48];

/* song n read (or not: rd 0), taken in (locked) */
static void song_in_read(int n, int rd, const char *note)
{
    if (!rd) { /* there, but it won't read: say why (the log has more) */
        say("SONG %d WON'T LOAD: %s", n + 1, song_error());
        return;
    }
    song_file_take();
    song_cur_no = n;
    if (live.playing)
        say("SONG %d AT THE NEXT %s%s", n + 1, switch_name(song.switch_div), note);
    else
        say("LOADED SONG %d%s", n + 1, note);
}

static void song_in(int n, const char *note)
{
    io_in = n;
    snprintf(io_note, sizeof io_note, "%s", note);
}

static void song_open(int n) { io_open = n; }

/* song n read (rd), opened (locked): in now, or once its set has loaded */
static void song_open_read(int n, int rd)
{
    char want[SET_NAME];
    if (!rd) {
        say("SONG %d WON'T LOAD: %s", n + 1, song_error());
        return;
    }
    snprintf(want, sizeof want, "%s", song_file_read_set());
    int si = want[0] ? breaks_find_set(want) : -1;
    if (!want[0] || si == breaks_set_current()) {
        song_in_read(n, 1, "");
        return;
    }
    if (si < 0) {
        char note[48];
        snprintf(note, sizeof note, " (NO SET %.12s)", want);
        song_in_read(n, 1, note);
        return;
    }
    if (breaks_switch_state() != SWITCH_IDLE) {
        say("STILL LOADING SET %.24s", breaks_set_name(breaks_switch_target()));
        return;
    }
    if (breaks_switch_start(si)) {
        song_pending = n;
        set_pick = si;
        say("SONG %d: LOADING SET %.20s...", n + 1, want);
    }
}

int ui_song_open(int n)
{
    if (n < 0 || n >= NSONG)
        return 0;
    ui_lock();
    song_open(n);
    ui_unlock();
    song_io_run();
    return 1;
}

void song_io_run(void)
{
    char p[512];
    if (io_save >= 0) {
        int n = io_save;
        io_save = -1;
        song_path(n, p, sizeof p);
        if (!song_folder_ready(song_dir))
            say_long("SONG %d NOT SAVED: %s", n + 1, song_error());
        else if (!songsave_start(p, n))
            say_long("SONG %d NOT SAVED: NO MEMORY", n + 1);
        else
            say("SAVING SONG %d...", n + 1);
    }
    for (int open = 1; open >= 0; open--) { /* a song to open (its set first, maybe), then one to take in */
        int *want = open ? &io_open : &io_in, n = *want;
        if (n < 0)
            continue;
        *want = -1;
        songsave_wait(); /* (it may be the one being written) */
        song_path(n, p, sizeof p);
        int rd = song_file_read(p), older = rd && song_from_backup();
        ui_lock();
        undo_begin(); /* (a song in while stopped is an edit to undo, as on the pages) */
        if (open)
            song_open_read(n, rd);
        else
            song_in_read(n, rd, io_note);
        undo_end(0);
        ui_unlock();
        if (older)
            say_long("SONG %d WAS DAMAGED: THIS IS THE SAVE BEFORE", n + 1);
        changed = 1;
    }
}

static int auto_state; /* the song kept by itself: 1 saved, -1 not, since song_auto_result was last asked */

/* the saves that have finished, said once the card has them */
void song_saves_poll(void)
{
    char p[512];
    int n, err;
    while (songsave_done(&n, p, sizeof p, &err)) {
        if (err)
            song_save_failed(p, err);
        if (n == SONGSAVE_AUTO)
            auto_state = err ? -1 : 1;
        else if (err)
            say_long("SONG %d NOT SAVED: %s", n + 1, song_error());
        else {
            songs_there |= 1u << n;
            song_cur_no = n;
            say("SAVED SONG %d", n + 1);
        }
    }
}

int song_auto_result(void)
{
    int r = auto_state;
    auto_state = 0;
    return r;
}

/* B + A on SONG: everything kept in the song picked (twice to save over one) */
static void song_save_here(void)
{
    if (songs_there >> song_no & 1 && song_confirm != song_no) {
        song_confirm = song_no;
        say("B+A AGAIN TO SAVE OVER SONG %d", song_no + 1);
        return;
    }
    song_confirm = -1;
    song_save_prepare(ui_full_bpm()); /* (written by song_io_run, the sound unlocked) */
    io_save = song_no;
}

/* SETUP: SONG (X / Y picks a file, A loads it, B + A saves to it), BOUNCE, NEW BEAT, SYNC, MIDI and START */
static void setup_action(int b, int repeats)
{
    int change = b == BTN_X || b == BTN_Y, d = b == BTN_Y ? -1 : 1;
    if (song_cur == SG_SONG && change) {
        song_no = clampi(song_no + d, 0, NSONG - 1);
        song_confirm = -1;
        return;
    }
    if ((!change && b != BTN_A) || repeats)
        return;
    switch (song_cur) {
    case SG_SONG:
        if (held[BTN_B])
            song_save_here();
        else if (!(songs_there >> song_no & 1))
            say(songsave_busy() ? "SONG %d: STILL SAVING" : "SONG %d IS EMPTY", song_no + 1);
        else
            song_open(song_no);
        break;
    case SG_BOUNCE:
        if (held[BTN_B] && change)
            break;
        if (!change) /* B + A: with stems */
            bounce_start(bnc_len ? 2 << bnc_len : 0, held[BTN_B]);
        else if (!bounce_busy()) {
            bnc_len = wrap(bnc_len + d, NBNC_LEN);
            char v[24];
            bounce_status(bnc_len, v, sizeof v);
            say("BOUNCE: %s  (A: GO  B+A: STEMS TOO)", bnc_len ? v : "THE CHAIN ONCE ROUND");
        }
        break;
    case SG_BEAT:
        if (!change) {
            mp_open = POP_BEAT, mp_f = 0;
            break;
        }
        song.beat.feel = (uint8_t)wrap(song.beat.feel + d, NFEEL);
        say("NEW BEAT %s: %s", feel_names[song.beat.feel], feel_what[song.beat.feel]);
        break;
    case SG_SYNC:
        song.sync_mode = wrap(song.sync_mode + d, NSYNCMODE);
        engine_set_rate(1.0);
        say(wifi_sync_held() && song.sync_mode != SYNC_OFF ? "WIFI SYNC  %s: OFF WITH USB AUDIO" : "WIFI SYNC  %s",
            sync_mode_names[song.sync_mode]);
        break;
    case SG_MIDI: /* which way the clock goes over USB; A (or B + START) the MIDI pop-up */
        if (!change) {
            mp_open = POP_MIDI, mp_f = 0;
            break;
        }
        song.midi_mode = (uint8_t)wrap(song.midi_mode + d, NMIDIMODE);
        static const char *const what[NMIDIMODE] = {"SENDS CLOCK, FOLLOWS ONE COMING IN", "SENDS CLOCK ALWAYS",
                                                    "FOLLOWS CLOCK ONLY", "NO CLOCK"};
        say("MIDI %s: %s", midi_mode_names[song.midi_mode], what[song.midi_mode]);
        break;
    case SG_START: /* follow the clock's START / STOP, or the clock only */
        song.midi_clock_only = !song.midi_clock_only;
        say(song.midi_clock_only ? "START/STOP IGNORED: THE CLOCK ONLY" : "START/STOP FOLLOWED");
        break;
    }
}

/* ------------------------------------------------------- the chain
 * The CHAIN row: CHAIN (A, X or Y: on or off), then the chain's entries, each a slot played for so many bars
 * (X / Y the slot, B + X / Y the bars, A: the chain goes on from it at the next bar line, R2 + Y takes it out),
 * then + (A or X: one more, the slot playing for 4 bars, or after the last one the next slot) */
static int chain_fields(void) { return 1 + song.chain_n + (song.chain_n < NCHAIN); }

static void chain_say(int k)
{
    say("CHAIN %d: %c FOR %d BAR%s", k + 1, 'A' + song.chain_slot[k], song.chain_bars[k], song.chain_bars[k] > 1 ? "S" : "");
}

/* CHAIN REC (X on CHAIN): from the next bar line, the slots loaded and the mute scenes switched become the chain;
 * X again (or stopping) ends it at the bar line and turns the chain on */
static void chain_rec_toggle(void)
{
    if (engine_chain_rec_state(NULL)) {
        int n;
        engine_chain_rec(0, -1);
        engine_chain_rec_state(&n);
        say(n ? "CHAIN RECORDED: %d ENTRIES, ON" : "CHAIN REC OFF", n);
        return;
    }
    engine_chain_rec(1, scene_on);
    say(live.playing ? "CHAIN REC FROM THE NEXT BAR: LOAD SLOTS, SWITCH SCENES; B+A ENDS IT"
                     : "CHAIN REC: START, THEN LOAD SLOTS AND SWITCH SCENES; B+A ENDS IT");
}

void chain_toggle(void)
{
    if (engine_chain_rec_state(NULL))
        engine_chain_rec(0, -1); /* (CHAIN REC ends: what it has is the chain) */
    if (song.chain_on) {
        song.chain_on = 0;
        live.chain_pos = -1;
        say("CHAIN OFF: THE PATTERN PLAYS ON");
    }
    else if (!song.chain_n)
        say("THE CHAIN IS EMPTY: + ADDS A SLOT");
    else {
        chain_jump(-1);
        say(live.playing ? "CHAIN ON: FROM THE TOP AT THE NEXT BAR" : "CHAIN ON: START PLAYS IT FROM THE TOP");
    }
}

static void chain_action(int b, int repeats)
{
    int n = song.chain_n;
    chain_f = clampi(chain_f, 0, chain_fields() - 1);
    if (chain_f == 0) {
        if (repeats)
            return;
        if (b == BTN_A && held[BTN_B]) /* B + A: CHAIN REC, the chain kept as you play it */
            chain_rec_toggle();
        else if (b == BTN_A || b == BTN_X || b == BTN_Y)
            chain_toggle();
        return;
    }
    int k = chain_f - 1;
    if (k == n) { /* + */
        if ((b == BTN_A || b == BTN_X) && !repeats) {
            int sl = n ? (song.chain_slot[n - 1] + 1) % NSLOT : live.cur_slot >= 0 ? live.cur_slot : 0;
            chain_clear_entry(n);
            song.chain_slot[n] = (uint8_t)sl;
            song.chain_bars[n] = n ? song.chain_bars[n - 1] : 4;
            song.chain_n = (uint8_t)(n + 1);
            chain_f = n + 1;
            chain_say(n);
        }
        return;
    }
    switch (b) {
    case BTN_X:
    case BTN_Y: {
        int d = b == BTN_X ? 1 : -1;
        if (held[BTN_R2]) { /* R2 + Y: out of the chain */
            if (b != BTN_Y || repeats)
                return;
            chain_remove(k);
            say("TAKEN OUT OF THE CHAIN");
            return;
        }
        if (held[BTN_B])
            song.chain_bars[k] = (uint8_t)clampi(song.chain_bars[k] + d, 1, 16);
        else
            song.chain_slot[k] = (uint8_t)wrap(song.chain_slot[k] + d, NSLOT);
        chain_say(k);
        if (!*song_slot_used(&song, song.chain_slot[k]))
            say("CHAIN %d: %c IS EMPTY (THE PATTERN PLAYS ON)", k + 1, 'A' + song.chain_slot[k]);
        return;
    }
    case BTN_A:
        if (held[BTN_B]) /* (B + START: the entry's pop-up) */
            return;
        if (!repeats) {
            chain_jump(k);
            say(live.playing ? "CHAIN FROM %d (%c) AT THE NEXT BAR" : "CHAIN FROM %d (%c): START PLAYS IT", k + 1,
                'A' + song.chain_slot[k]);
        }
        return;
    }
}

/* the FILL row: A plays the fill or the remix picked (B + START its pop-up) */
static void fill_action(int b, int repeats)
{
    if ((b != BTN_X && b != BTN_Y && b != BTN_A) || repeats || held[BTN_B])
        return;
    if (b == BTN_A) {
        if (fill_f)
            remix_toggle();
        else
            fill_toggle();
    }
    else
        say("B+START: THE %s'S SETTINGS  (A PLAYS IT)", fill_f ? "REMIX" : "FILL");
}

/* B + START: the pop-up of what's picked: the FILL's, the REMIX's, NEW BEAT's, MIDI's, a chain entry's */
int song_pop(void)
{
    if (song_cur == SG_FILL)
        mp_open = fill_f ? POP_REMIX : POP_FILL;
    else if (song_cur == SG_BEAT)
        mp_open = POP_BEAT;
    else if (song_cur == SG_MIDI)
        mp_open = POP_MIDI;
    else if (song_cur == SG_CHAIN && chain_f >= 1 && chain_f <= song.chain_n)
        mp_open = POP_CHAIN, chain_pk = chain_f - 1;
    else
        return 0;
    mp_f = 0;
    return 1;
}

static void fill_name(int k, char *val, int n)
{
    static const char *const roll[NROLL] = {"AUTO", "ALWAYS", "NEVER"};
    switch (k) {
    case FP_LEN: snprintf(val, (size_t)n, "%s", fill_len_name(song.fill_len)); break;
    case FP_STYLE: snprintf(val, (size_t)n, "%s", fill_style_name(song.fill_style)); break;
    case FP_SHAPE:
        if (song.fill_shape)
            snprintf(val, (size_t)n, "%d", song.fill_shape);
        else
            snprintf(val, (size_t)n, "AUTO");
        break;
    case FP_CLIMB: snprintf(val, (size_t)n, "%s", song.fill_no_climb ? "OFF" : "ON"); break;
    case FP_DBASS: snprintf(val, (size_t)n, "%s", song.fill_drop_bass ? "DROPS TOO" : "PLAYS ON"); break;
    case RP_LEN: snprintf(val, (size_t)n, "%s", remix_len_name(song.remix_len)); break;
    case RP_STYLE: snprintf(val, (size_t)n, "%s", remix_style_name(song.remix_style)); break;
    case RP_FLAMS: snprintf(val, (size_t)n, "UP TO %d", REMIX_FLAMS_DEF + song.remix_flams); break;
    case RP_GHOSTS: snprintf(val, (size_t)n, "UP TO %d", REMIX_GHOSTS_DEF + song.remix_ghosts); break;
    case RP_ROLL: snprintf(val, (size_t)n, "%s", roll[clampi(song.remix_roll, 0, NROLL - 1)]); break;
    case RP_KEEP: snprintf(val, (size_t)n, "%d%%", 100 - song.remix_keep); break;
    case RP_HBASS: snprintf(val, (size_t)n, "%s", song.remix_half_bass ? "HALF TIME TOO" : "AS SET"); break;
    case FP_RRATE: {
        static const char *const r[3] = {"16THS, 32NDS LAST", "32NDS", "16THS"};
        snprintf(val, (size_t)n, "%s", r[clampi(song.fill_roll_rate, 0, 2)]);
        break;
    }
    case FP_RKICK: snprintf(val, (size_t)n, "%s", song.fill_roll_kick ? "DROPS OUT" : "PLAYS ON"); break;
    case FP_TAPE: {
        static const char *const t[3] = {"A BEAT", "2 BEATS", "THE BAR"};
        snprintf(val, (size_t)n, "%s", t[clampi(song.fill_tape, 0, 2)]);
        break;
    }
    case RP_ECHO: snprintf(val, (size_t)n, "%d", clampi(2 + song.remix_echoes, 1, 4)); break;
    case RP_SPACE: snprintf(val, (size_t)n, "%d%%", clampi(60 + 20 * song.remix_space, 20, 100)); break;
    case RP_SWAP: snprintf(val, (size_t)n, "%s", song.remix_swap ? "EVERY BREAK ROUND" : "KICK AND SNARE"); break;
    default: {
        static const char *const r[3] = {"EVERY HIT", "THE OFF-BEATS", "THE SNARE"};
        snprintf(val, (size_t)n, "%s", r[clampi(song.remix_rev, 0, 2)]);
        break;
    }
    }
}

static void fill_change(int k, int d)
{
    char val[32];
    if (k != FP_LEN && k != FP_STYLE && k != RP_STYLE && k != RP_LEN) {
        switch (k) {
        case FP_SHAPE: song.fill_shape = (uint8_t)wrap(song.fill_shape + d, NFILL_SHAPE + 1); break;
        case FP_CLIMB: song.fill_no_climb = !song.fill_no_climb; break;
        case FP_DBASS: song.fill_drop_bass = !song.fill_drop_bass; break;
        case RP_FLAMS:
            song.remix_flams = (int8_t)clampi(song.remix_flams + d, -REMIX_FLAMS_DEF, REMIX_FLAMS_MAX - REMIX_FLAMS_DEF);
            break;
        case RP_GHOSTS:
            song.remix_ghosts =
                (int8_t)clampi(song.remix_ghosts + d, -REMIX_GHOSTS_DEF, REMIX_GHOSTS_MAX - REMIX_GHOSTS_DEF);
            break;
        case RP_ROLL: song.remix_roll = (uint8_t)wrap(song.remix_roll + d, NROLL); break;
        case RP_KEEP: song.remix_keep = (uint8_t)clampi(song.remix_keep - 10 * d, 0, REMIX_KEEP_MAX); break;
        case RP_HBASS: song.remix_half_bass = !song.remix_half_bass; break;
        case FP_RRATE: song.fill_roll_rate = (uint8_t)wrap(song.fill_roll_rate + d, 3); break;
        case FP_RKICK: song.fill_roll_kick = !song.fill_roll_kick; break;
        case FP_TAPE: song.fill_tape = (uint8_t)wrap(song.fill_tape + d, 3); break;
        case RP_ECHO: song.remix_echoes = (int8_t)clampi(song.remix_echoes + d, -1, 2); break;
        case RP_SPACE: song.remix_space = (int8_t)clampi(song.remix_space + d, -2, 2); break;
        case RP_SWAP: song.remix_swap = !song.remix_swap; break;
        case RP_REVH: song.remix_rev = (uint8_t)wrap(song.remix_rev + d, 3); break;
        }
        static const char *const nm[] = {[FP_SHAPE] = "FILL SHAPE", [FP_CLIMB] = "CLIMB INTO THE ONE",
                                         [FP_DBASS] = "THE BASS", [RP_FLAMS] = "FLAMS", [RP_GHOSTS] = "GHOSTS",
                                         [RP_ROLL] = "A ROLL", [RP_KEEP] = "HITS CUT UP", [RP_HBASS] = "THE BASS",
                                         [FP_RRATE] = "THE ROLL", [FP_RKICK] = "THE KICK", [FP_TAPE] = "THE TAPE STOPS OVER",
                                         [RP_ECHO] = "ECHOES", [RP_SPACE] = "INTO THE REVERB", [RP_SWAP] = "SWAPS",
                                         [RP_REVH] = "REVERSED"};
        fill_name(k, val, sizeof val);
        say("%s: %s", nm[k], val);
        return;
    }
    if (k == FP_LEN) {
        static const uint8_t order[NFILL_LEN] = {FILL_HALF, FILL_BAR, FILL_2BARS}; /* shortest first */
        int i = 0;
        while (i < NFILL_LEN && order[i] != song.fill_len)
            i++;
        song.fill_len = order[wrap(i + d, NFILL_LEN)];
        say("FILL: %s", song.fill_len == FILL_HALF ? "THE BAR'S SECOND HALF"
                        : song.fill_len == FILL_2BARS ? "TO THE END OF THE NEXT BAR"
                                                      : "TO THE BAR LINE");
    }
    else if (k == FP_STYLE) {
        song.fill_style = (uint8_t)wrap(song.fill_style + d, NFILL_STYLE);
        static const char *const what[NFILL_STYLE] = {"THE DRUMMER'S, ON THE KICK AND SNARE",
                                                     "THE OTHER BREAKS CUT UP", "THE BREAKS DROP OUT TO THE ONE",
                                                     "THE SNARE ROLLS INTO THE ONE", "THE TAPE WINDS DOWN TO THE ONE"};
        say("FILL STYLE %s: %s", fill_style_name(song.fill_style), what[song.fill_style]);
    }
    else if (k == RP_LEN) {
        /* shortest first */
        static const uint8_t order[NREMIX_LEN] = {RLEN_HALF, RLEN_BAR, RLEN_2, RLEN_4, RLEN_8, RLEN_16, RLEN_32};
        int i = 0;
        while (i < NREMIX_LEN && order[i] != song.remix_len)
            i++;
        song.remix_len = order[wrap(i + d, NREMIX_LEN)];
        if (song.remix_len == RLEN_HALF)
            say("REMIX: THE BAR'S SECOND HALF");
        else if (song.remix_len == RLEN_BAR)
            say("REMIX: TO THE BAR LINE");
        else
            say("REMIX: THIS BAR AND ON, %s IN ALL", remix_len_name(song.remix_len));
    }
    else if (k == RP_STYLE) {
        song.remix_style = (uint8_t)wrap(song.remix_style + d, NREMIX_STYLE);
        static const char *const what[NREMIX_STYLE] = {"FLAMS, GHOSTS AND A ROLL ON THE SNARE",
                                                       "THE OTHER BREAKS CUT UP ON THEIR HITS", "THE BREAKS IN HALF TIME",
                                                       "THE SNARE ECHOED INTO THE REVERB", "THE KICK AND SNARE TRADE",
                                                       "THE HITS PLAYED BACKWARDS"};
        say("REMIX %s: %s", remix_style_name(song.remix_style), what[song.remix_style]);
    }
}

int songpop_is_open(void) { return mp_open != POP_NONE; }

/* a pop-up's buttons: up / down a setting, X / Y (or left / right) change it, A or B closes it */
void songpop_button(int b)
{
    if (b == BTN_A || b == BTN_B || b == BTN_MENU) {
        mp_open = POP_NONE;
        return;
    }
    if (b == BTN_SELECT && mp_open == POP_BEAT && !held[BTN_B] && !held[BTN_L2]) { /* hear it as it is set */
        new_beat();
        changed = 1;
        return;
    }
    if (b == BTN_UP || b == BTN_DOWN) {
        mp_f = wrap(mp_f + (b == BTN_DOWN ? 1 : -1), pop_rows());
        return;
    }
    if (b != BTN_X && b != BTN_Y && b != BTN_LEFT && b != BTN_RIGHT)
        return;
    int d = b == BTN_Y || b == BTN_LEFT ? -1 : 1;
    changed = 1;
    if (mp_open == POP_BEAT) { /* (what each does is on the pop-up's last line) */
        if (mp_f == 0)
            song.beat.feel = (uint8_t)wrap(song.beat.feel + d, NFEEL);
        else if (mp_f == BP_TALK)
            song.beat.talk = !song.beat.talk;
        else
            song.beat.keep[mp_f - 1] = !song.beat.keep[mp_f - 1];
        return;
    }
    if (mp_open == POP_CHAIN) {
        int k = clampi(chain_pk, 0, NCHAIN - 1);
        switch (mp_f) {
        case CP_END: {
            song.chain_end[k] = (uint8_t)wrap(song.chain_end[k] + d, NCHAIN_END);
            static const char *const what[NCHAIN_END] = {"ENDS AS IT PLAYS", "ENDS IN THE FILL", "ENDS IN THE REMIX"};
            say("CHAIN %d %s", k + 1, what[song.chain_end[k]]);
            break;
        }
        case CP_TEMPO: { /* KEEP, then 40..250 (from KEEP: the tempo now) */
            int t = song.chain_bpm[k];
            int now = (int)lroundf(song.half_time ? song.bpm * 2.f : song.bpm);
            t = !t ? clampi(now, 40, 250) : t + d * (held[BTN_B] ? 10 : 1);
            song.chain_bpm[k] = (uint8_t)(t < 40 ? 0 : clampi(t, 40, 250));
            break;
        }
        case CP_CHANGE: song.chain_ramp[k] = (uint8_t)wrap(song.chain_ramp[k] + d, NCHANGE); break;
        default: song.chain_scene[k] = (uint8_t)wrap(song.chain_scene[k] + d, NSCENE + 1); break;
        }
        return;
    }
    if (mp_open != POP_MIDI) {
        int id[8], n = pop_list(id);
        fill_change(id[clampi(mp_f, 0, n - 1)], d);
        mp_f = clampi(mp_f, 0, pop_rows() - 1); /* another style: fewer settings, maybe */
        return;
    }
    switch (mp_f) {
    case MP_NOTES: {
        song.notes_out = (uint8_t)wrap(song.notes_out + d, NNOTES);
        static const char *const what[NNOTES] = {"NO NOTES OUT", "BREAKS ON CH 1-4, BASS ON 5",
                                                 "BREAKS AS A DRUM KIT ON CH 10, BASS ON 5"};
        say("NOTES OUT %s: %s", notes_out_name(song.notes_out), what[song.notes_out]);
        break;
    }
    case MP_OUTPUT:
        song.out_mode = !song.out_mode;
        say("%s", song.out_mode == OUT_MONO_CLOCK ? "MONO AUDIO + CLOCK OUT" : "STEREO OUT");
        break;
    case MP_SIDE:
        song.clk_side = !song.clk_side;
        say("CLOCK ON THE %s", song.clk_side ? "LEFT" : "RIGHT");
        break;
    case MP_PPQN: {
        song.clk_ppqn = clampi(song.clk_ppqn + d, 0, NPPQN - 1);
        int q = clk_ppqn_value(song.clk_ppqn);
        say("%d PPQN%s", q, q == 2 ? "  POCKET OPERATOR / VOLCA" : q == 24 ? "  DIN SYNC" : "");
        break;
    }
    case MP_PULSE: song.clk_width = clampi(song.clk_width + d, 1, 20); break;
    }
}

static void draw_beatpop(void)
{
    static const char *const nm[NGEN] = {"RHYTHM", "BREAKS", "SOUND", "BASS LINE", "BASS SOUND", "KEY"};
    static const char *const what[NGEN] = {"THE BREAK CHANNELS' CELLS AND STEPS", "BREAK, SLICE, MODE AND RANGE",
                                           "PITCH, FILTER, BITS, COMP, MOTION...", "ITS CELLS, RIFF, LENGTH AND GLIDE",
                                           "WAVE, OSC 2, CUTOFF, WOBBLE...", "THE BASS'S ROOT NOTE"};
    int w = 420, rh = 32, st = 35, h = 40 + BP_N * st + 28, x = (SCREEN_W - w) / 2, y = 54;
    pop_frame(x, y, w, h, C_ACCENT);
    gfx_text(x + 14, y + 10, "NEW BEAT", C_TEXT, FONT_SMALL);
    text_r(x + w - 14, y + 10, "SELECT MAKES ONE", C_DIM, FONT_SMALL);
    for (int k = 0; k < BP_N; k++) {
        const char *name = "FEEL", *val = feel_names[song.beat.feel];
        uint32_t c = C_TEXT;
        if (k == BP_TALK)
            name = "TALKING BASS", val = song.beat.talk ? "SOMETIMES" : "OFF", c = song.beat.talk ? C_TEXT : C_DIM;
        else if (k)
            name = nm[k - 1], val = song.beat.keep[k - 1] ? "KEEP" : "NEW", c = song.beat.keep[k - 1] ? C_SOLO : C_TEXT;
        ui_field(x + 12, y + 38 + k * st, w - 24, rh, mp_f == k, C_ACCENT, name, val, c);
    }
    text_c(x + w / 2, y + 38 + BP_N * st + 1,
           mp_f == 0 ? feel_what[song.beat.feel] : mp_f == BP_TALK ? "FORMANTS, THE WOBBLE AS A MOUTH" : what[mp_f - 1], C_DIM,
           FONT_SMALL);
}

void draw_songpop(void)
{
    if (!mp_open)
        return;
    if (mp_open == POP_BEAT) {
        draw_beatpop();
        return;
    }
    int w = 420, h = 52 + pop_rows() * ROW_STEP, x = (SCREEN_W - w) / 2, y = 70;
    uint32_t ring = mp_open == POP_FILL ? C_SOLO : mp_open == POP_REMIX ? C_PLAY : C_ACCENT;
    pop_frame(x, y, w, h, ring);
    if (mp_open == POP_CHAIN) {
        int k = clampi(chain_pk, 0, NCHAIN - 1);
        char t[40];
        snprintf(t, sizeof t, "CHAIN %d  (%c, %d BARS)", k + 1, 'A' + song.chain_slot[k], song.chain_bars[k]);
        gfx_text(x + 14, y + 12, t, C_TEXT, FONT_SMALL);
        static const char *const ends[NCHAIN_END] = {"AS IT PLAYS", "THE FILL", "THE REMIX"};
        static const char *const chg[NCHANGE] = {"JUMP", "GLIDE"};
        char tv[16];
        if (song.chain_bpm[k])
            snprintf(tv, sizeof tv, "%d BPM", song.chain_bpm[k]);
        else
            snprintf(tv, sizeof tv, "KEEP");
        field(x + 12, y + 40, w - 24, mp_f == CP_END, C_ACCENT, "ENDS IN", ends[song.chain_end[k]],
              song.chain_end[k] ? C_TEXT : C_DIM);
        field(x + 12, y + 40 + ROW_STEP, w - 24, mp_f == CP_TEMPO, C_ACCENT, "TEMPO", tv,
              song.chain_bpm[k] ? C_TEXT : C_DIM);
        field(x + 12, y + 40 + 2 * ROW_STEP, w - 24, mp_f == CP_CHANGE, C_ACCENT, "CHANGE",
              song.chain_bpm[k] ? chg[song.chain_ramp[k]] : "-", song.chain_bpm[k] ? C_TEXT : C_DIM);
        static const char *const scn[NSCENE + 1] = {"THE SLOT'S MUTES", "M1", "M2"};
        field(x + 12, y + 40 + 3 * ROW_STEP, w - 24, mp_f == CP_SCENE, C_ACCENT, "SCENE", scn[song.chain_scene[k]],
              song.chain_scene[k] ? C_MUTE : C_DIM);
        return;
    }
    if (mp_open != POP_MIDI) {
        uint32_t c = ring;
        gfx_text(x + 14, y + 12, mp_open == POP_FILL ? "THE FILL" : "THE REMIX", C_TEXT, FONT_SMALL);
        static const char *const nm[] = {[FP_LEN] = "LENGTH", [FP_STYLE] = "STYLE", [FP_SHAPE] = "SHAPE",
                                         [FP_CLIMB] = "CLIMB", [FP_DBASS] = "BASS", [RP_STYLE] = "STYLE",
                                         [RP_FLAMS] = "FLAMS", [RP_GHOSTS] = "GHOSTS", [RP_ROLL] = "ROLL",
                                         [RP_KEEP] = "CUT UP", [RP_HBASS] = "BASS", [FP_RRATE] = "ROLL",
                                         [FP_RKICK] = "KICK", [FP_TAPE] = "OVER", [RP_ECHO] = "ECHOES",
                                         [RP_SPACE] = "REVERB", [RP_SWAP] = "SWAP", [RP_REVH] = "REVERSE", [RP_LEN] = "LENGTH"};
        int id[8], n = pop_list(id);
        for (int k = 0; k < n; k++) {
            char val[32];
            fill_name(id[k], val, sizeof val);
            field(x + 12, y + 40 + k * ROW_STEP, w - 24, mp_f == k, c, nm[id[k]], val, C_TEXT);
        }
        return;
    }
    gfx_text(x + 14, y + 12, "MIDI AND CLOCK OUT", C_TEXT, FONT_SMALL);
    int clk = song.out_mode == OUT_MONO_CLOCK;
    static const char *const nm[MP_N] = {"NOTES OUT", "OUTPUT", "CLOCK ON", "PPQN", "PULSE"};
    for (int k = 0; k < MP_N; k++) {
        char val[24];
        uint32_t vc = C_TEXT;
        switch (k) {
        case MP_NOTES:
            snprintf(val, sizeof val, "%s", notes_out_name(song.notes_out));
            vc = song.notes_out ? (midi_ports() ? C_PLAY : C_TEXT) : C_DIM;
            break;
        case MP_OUTPUT:
            snprintf(val, sizeof val, "%s", clk ? "MONO+CLOCK" : "STEREO");
            vc = clk ? C_ACCENT : C_TEXT;
            break;
        case MP_SIDE: snprintf(val, sizeof val, "%s", song.clk_side ? "LEFT" : "RIGHT"); break;
        case MP_PPQN: snprintf(val, sizeof val, "%d", clk_ppqn_value(song.clk_ppqn)); break;
        default: snprintf(val, sizeof val, "%dMS", song.clk_width); break;
        }
        if (k > MP_OUTPUT && !clk)
            vc = C_DIM; /* the clock's settings, unused with stereo out */
        field(x + 12, y + 40 + k * ROW_STEP, w - 24, mp_f == k, C_ACCENT, nm[k], val, vc);
    }
}

void song_action(int b, int repeats)
{
    if (b == BTN_UP || b == BTN_DOWN) {
        int d = b == BTN_DOWN ? 1 : -1;
        if (song_cur < NSLOT) {
            int r = song_cur / SG_COLS + d;
            song_cur = r < 0 ? SG_N - 1 : r < NSLOT / SG_COLS ? r * SG_COLS + song_cur % SG_COLS : SG_CHAIN;
        }
        else {
            int s = song_cur + d;
            song_cur = s < SG_CHAIN ? NSLOT - SG_COLS : s >= SG_N ? 0 : s;
        }
        song_confirm = -1;
        return;
    }
    if (b == BTN_LEFT || b == BTN_RIGHT) {
        int d = b == BTN_RIGHT ? 1 : -1;
        if (song_cur < NSLOT)
            song_cur = (song_cur / SG_COLS) * SG_COLS + wrap(song_cur % SG_COLS + d, SG_COLS);
        else if (song_cur == SG_TEMPO)
            ts_f = wrap(ts_f + d, 2);
        else if (song_cur == SG_GRV)
            grv_f = wrap(grv_f + d, 4);
        else if (song_cur == SG_FILL)
            fill_f = wrap(fill_f + d, 2);
        else if (song_cur == SG_CHAIN)
            chain_f = wrap(chain_f + d, chain_fields());
        song_confirm = -1;
        return;
    }
    if (song_cur == SG_CHAIN) {
        chain_action(b, repeats);
        return;
    }
    if (song_cur == SG_FILL) {
        fill_action(b, repeats);
        return;
    }
    if (on_setup()) {
        setup_action(b, repeats);
        return;
    }
    if (song_cur == SG_GRV) {
        grv_action(b, repeats);
        return;
    }
    if (song_cur == SG_TEMPO && ts_f == 0) {
        if (b == BTN_X || b == BTN_Y) {
            float st = held[BTN_B] ? 10.f : repeats > 12 ? 2.f : repeats ? 1.f : 0.5f;
            song.bpm = fminf(250.f, fmaxf(40.f, song.bpm + (b == BTN_X ? st : -st)));
        }
        return;
    }
    if (song_cur == SG_TEMPO) {
        if ((b == BTN_X || b == BTN_Y || b == BTN_A) && !repeats) {
            song.switch_div = (uint8_t)clampi(song.switch_div + (b == BTN_Y ? -1 : 1), 0, NSWITCH - 1);
            say("SLOTS AND SONGS SWITCH ON THE NEXT %s", switch_name(song.switch_div));
        }
        return;
    }
    int i = song_cur;
    switch (b) {
    case BTN_A:
        if (held[BTN_B]) { /* B + A: the pattern kept here */
            slot_save(i);
            say("SAVED PATTERN TO %c", 'A' + i);
        }
        else if (!*song_slot_used(&song, i))
            say("SLOT %c IS EMPTY  (B+A SAVES THE PATTERN HERE)", 'A' + i);
        else
            slot_load_say(i);
        break;
    case BTN_X:
        say("SLOT %c: A LOADS, B+A SAVES, R2+Y CLEARS", 'A' + i);
        break;
    case BTN_Y:
        if (held[BTN_R2]) {
            slot_clear(i);
            say("CLEARED %c", 'A' + i);
        }
        else
            say("SLOT %c: A LOADS, B+A SAVES, R2+Y CLEARS", 'A' + i);
        break;
    }
}

/* a set of breaks finished loading: swapped in with the sound locked, the old
 * samples freed after */
void song_set_poll(void)
{
    if (breaks_switch_state() != SWITCH_READY)
        return;
    ui_lock();
    int r = breaks_switch_commit();
    if (r > 0)
        engine_banks_changed();
    if (r > 0)
        say("SET %.24s: %d BREAKS", breaks_set_name(breaks_set_current()), nbanks);
    else
        say("NO BREAKS WOULD LOAD FROM THAT SET");
    if (song_pending >= 0) { /* the song that asked for the set: in now (or on the set in, if it failed) */
        int n = song_pending;
        song_pending = -1;
        song_in(n, r > 0 ? "" : " (ITS SET WOULDN'T LOAD)");
    }
    ui_unlock();
    breaks_switch_cleanup();
    changed = 1;
    song_io_run(); /* (the song that waited for the set) */
}


static void draw_chain(int y)
{
    int row = song_cur == SG_CHAIN, n = song.chain_n, on = song.chain_on;
    int rn, rs = engine_chain_rec_state(&rn);
    char rv[16];
    snprintf(rv, sizeof rv, rs == 2 ? "REC%d" : "REC", clampi(rn + 1, 1, NCHAIN));
    field(8, y, 92, row && chain_f == 0, rs ? C_MUTE : C_ACCENT, "CHAIN", rs ? rv : on ? "ON" : "OFF",
          rs ? C_MUTE : on ? C_ACCENT : C_DIM);
    for (int k = 0; k < NCHAIN && k <= n; k++) {
        int x = 104 + k * 33, w = 31, sel = row && chain_f == k + 1;
        if (k == n) { /* + */
            gfx_rect(x, y, w, ROW_H, sel ? 2 : 1, sel ? C_ACCENT : C_LINE);
            text_c(x + w / 2, y + 7, "+", sel ? C_TEXT : C_DIM, FONT_SMALL);
            break;
        }
        int sl = song.chain_slot[k], used = *song_slot_used(&song, sl), now = on && live.chain_pos == k;
        gfx_fill(x, y, w, ROW_H, now ? gfx_mix(C_PANEL, C_ACCENT, 0.45f) : sel ? C_PANEL2 : C_PANEL);
        gfx_rect(x, y, w, ROW_H, sel ? 2 : 1, sel ? C_TEXT : C_LINE);
        char t[4] = {(char)('A' + sl), 0};
        gfx_text(x + 3, y - 1, t, used ? C_TEXT : C_DIM, FONT_SMALL);
        char b[4];
        snprintf(b, sizeof b, "%d", song.chain_bars[k]);
        text_r(x + w - 3, y + ROW_H - 23, b, on ? C_ACCENT : C_DIM, FONT_SMALL);
        if (song.chain_bpm[k]) /* a tempo of its own: a mark low on the left */
            gfx_fill(x + 3, y + ROW_H - 9, 6, 6, C_GROOVE);
        if (song.chain_scene[k]) /* a mute scene on with it: a red mark low in the middle */
            gfx_fill(x + 12, y + ROW_H - 9, 6, 6, C_MUTE);
        if (song.chain_end[k]) /* it ends in the fill (yellow) or the remix (green) */
            gfx_fill(x + 2, y + 2, w - 4, 3, song.chain_end[k] == CHAIN_END_FILL ? C_SOLO : C_PLAY);
        if (now) { /* the bars it has left */
            int bars = song.chain_bars[k] > 0 ? song.chain_bars[k] : 1;
            gfx_fill(x + 2, y + ROW_H - 4, (w - 4) * clampi(live.chain_left, 0, bars) / bars, 2, C_ACCENT);
        }
    }
}

static void sync_status_name(char *val, int n)
{
    const SyncStatus *ss = sync_status();
    const char *mode = sync_mode_names[song.sync_mode];
    if (song.sync_mode == SYNC_OFF)
        snprintf(val, n, "OFF");
    else if (wifi_sync_held())
        snprintf(val, n, "%s  OFF: USB AUDIO", mode);
    else if (ss->following)
        snprintf(val, n, "%s  FOLLOWING %+.0fMS", mode, ss->offset_ms);
    else if (ss->leading && ss->peers)
        snprintf(val, n, "%s  LEADING %d", mode, ss->peers);
    else
        snprintf(val, n, "%s  ALONE", mode);
}

/* the clock over MIDI: blue while following one, green while sending one */
static uint32_t midi_colour(void)
{
    int in = midi_following();
    int out = live.playing && midi_ports() && !in && (song.midi_mode == MIDI_AUTO || song.midi_mode == MIDI_SEND);
    return in ? 0x46b4ff : out ? C_PLAY : song.midi_mode == MIDI_OFF || !midi_ports() ? C_DIM : C_TEXT;
}

static void draw_slot(int i, int x, int y, int w, int h)
{
    int sel = song_cur == i, cur = live.cur_slot == i, queued = live.queued_slot == i, used = *song_slot_used(&song, i);
    if (used || cur) /* an empty one is its outline */
        gfx_fill(x, y, w, h, cur ? gfx_mix(C_PANEL, C_ACCENT, 0.35f) : C_PANEL);
    gfx_rect(x, y, w, h, sel ? 3 : 1, sel ? C_TEXT : queued ? C_ACCENT : C_LINE);
    char s[4] = {(char)('A' + i), 0};
    gfx_text(x + 8, y + 2, s, used ? C_TEXT : C_DIM, FONT_LARGE);
    if (used) {
        /* a sketch of the stored hit cells, and a G when it keeps a groove */
        const Pattern *sp = song_slot(&song, i);
        for (int v = 0; v < NV; v++)
            for (int k = 0; k < 16; k++)
                if (sp->cell[v][ROW_HIT].on && lane_hit_in(sp, v, k))
                    gfx_fill(x + 34 + k * 5, y + 7 + v * 10, 4, 8, vcol[v]);
        if (song.slot_groove[i][0] || song.slot_groove[i][1] || song.slot_feel[i][0] || song.slot_feel[i][1])
            gfx_text(x + 10, y + h - 24, "G", C_GROOVE, FONT_SMALL);
    }
    if (queued) {
        gfx_fill_a(x + w - 48, y + h - 24, 44, 22, 0x000000, 200);
        text_r(x + w - 6, y + h - 24, "NEXT", C_ACCENT, FONT_SMALL);
    }
}

/* ARRANGE: the slots, the chain, and what plays with them */
#define AR_STEP 44
static void draw_arrange(void)
{
    for (int i = 0; i < NSLOT; i++)
        draw_slot(i, 8 + (i % SG_COLS) * 125, BODY_Y + 4 + (i / SG_COLS) * 66, 120, 62);
    char val[48];
    int y = BODY_Y + 142, row = song_cur == SG_FILL;
    draw_chain(y);
    y += AR_STEP; /* the fill and the remix, as set in their pop-up */
    snprintf(val, sizeof val, "%s  %s", fill_len_name(song.fill_len), fill_style_name(song.fill_style));
    field(8, y, 308, row && fill_f == 0, C_SOLO, "FILL", val, C_TEXT);
    snprintf(val, sizeof val, "%s  %s", remix_len_name(song.remix_len), remix_style_name(song.remix_style));
    field(324, y, 308, row && fill_f == 1, C_SOLO, "REMIX", val, C_TEXT);
    y += AR_STEP, row = song_cur == SG_TEMPO;
    snprintf(val, sizeof val, "%.1f BPM", song.bpm);
    field(8, y, 308, row && ts_f == 0, C_ACCENT, "TEMPO", val, C_TEXT);
    field(324, y, 308, row && ts_f == 1, C_ACCENT, "SWITCH", switch_name(song.switch_div), C_TEXT);
    y += AR_STEP, row = song_cur == SG_GRV; /* the groove kept with the pattern */
    static const char *const nm[4] = {"LOCK", "GHOSTS", "SWING", "BREATH"};
    for (int k = 0; k < 4; k++) {
        int l = song.groove_lock, g = song.groove_ghost, on;
        if (k == 0)
            on = l != 0, snprintf(val, sizeof val, l ? "%c%d" : "OFF", l > 0 ? 'B' : 'C', l > 0 ? l : -l);
        else if (k == 1)
            on = g != 0, snprintf(val, sizeof val, g ? "%c%d" : "OFF", g > 0 ? '>' : '<', g > 0 ? g : -g);
        else if (k == 2)
            on = song.swing != 0, snprintf(val, sizeof val, "%d%%", 50 + song.swing);
        else
            on = song.breath != 0, snprintf(val, sizeof val, song.breath ? "%d" : "OFF", song.breath);
        field(8 + k * 157, y, 153, row && grv_f == k, C_GROOVE, nm[k], val, on ? C_GROOVE : C_DIM);
    }
    /* what is below: a word on it, and a bounce going on */
    y += AR_STEP;
    gfx_text(16, y, "v SETUP", C_DIM, FONT_SMALL);
    if (bounce_busy()) {
        char bv[24];
        bounce_status(bnc_len, bv, sizeof bv);
        snprintf(val, sizeof val, "BOUNCE %s", bv);
        text_r(SCREEN_W - 16, y, val, C_MUTE, FONT_SMALL);
    }
    else {
        snprintf(val, sizeof val, live.queued_song ? "NEXT: SONG %d" : "SONG %d", (live.queued_song || song_cur_no < 0 ? song_no : song_cur_no) + 1);
        if (live.queued_song || song_cur_no >= 0)
            text_r(SCREEN_W - 16, y, val, live.queued_song ? C_ACCENT : C_DIM, FONT_SMALL);
    }
}

/* SETUP: a setting to a row, its name and value over a line on what it does */
static void draw_setup(void)
{
    static const char *const what[SG_N - SG_SONG] = {
        "SLOTS, MIXER, TEMPO AND SET, KEPT ON THE CARD",
        "THE SOUND AS A WAV   B+A: AND EACH PART",
        "WHAT SELECT MAKES   A: WHAT IT KEEPS",
        "TEMPO AND BEAT OVER WI-FI WITH THE OTHER APPS",
        "CLOCK OVER USB   A: NOTES OUT AND CLOCK OUT",
        "WHAT A MIDI CLOCK'S START AND STOP DO HERE",
    };
    for (int k = 0; k < SG_N - SG_SONG; k++) {
        int y = BODY_Y + 4 + k * 58, h = 54, sel = song_cur == SG_SONG + k;
        const char *name = "SONG";
        char val[48];
        uint32_t c = C_TEXT;
        switch (SG_SONG + k) {
        case SG_SONG: /* orange: the song last loaded or saved; dim: nothing saved there yet */
            snprintf(val, sizeof val, "%d%s", song_no + 1,
                     live.queued_song ? "  NEXT" : song_no == song_cur_no ? "  THIS ONE" : songs_there >> song_no & 1 ? "" : "  EMPTY");
            c = live.queued_song || song_no == song_cur_no ? C_ACCENT : songs_there >> song_no & 1 ? C_TEXT : C_DIM;
            break;
        case SG_BOUNCE: name = "BOUNCE", bounce_status(bnc_len, val, sizeof val), c = bounce_busy() ? C_MUTE : C_TEXT; break;
        case SG_BEAT: {
            int kept = 0;
            for (int i = 0; i < NGEN; i++)
                kept += song.beat.keep[i];
            name = "NEW BEAT", snprintf(val, sizeof val, kept ? "%s  KEEPS %d" : "%s", feel_names[song.beat.feel], kept);
            break;
        }
        case SG_SYNC: name = "SYNC", sync_status_name(val, sizeof val); break;
        case SG_MIDI: /* LINK while Bricks follow this one (or it follows one) */
            name = midi_links() || link_follow_state() == 2 ? "LINK" : "MIDI";
            snprintf(val, sizeof val, "%s", midi_mode_names[clampi(song.midi_mode, 0, NMIDIMODE - 1)]), c = midi_colour();
            break;
        default:
            name = "START", snprintf(val, sizeof val, "%s", song.midi_clock_only ? "IGNORE" : "FOLLOW");
            c = song.midi_clock_only ? C_ACCENT : C_TEXT;
        }
        gfx_fill(8, y, SCREEN_W - 16, h, sel ? C_PANEL2 : C_PANEL);
        gfx_rect(8, y, SCREEN_W - 16, h, sel ? 2 : 1, sel ? C_ACCENT : C_LINE);
        gfx_text(20, y + 4, name, C_TEXT, FONT_SMALL);
        text_r(SCREEN_W - 20, y + 4, val, c, FONT_SMALL);
        gfx_text(20, y + 28, what[k], C_DIM, FONT_SMALL);
    }
}

void draw_song(void)
{
    if (on_setup())
        draw_setup();
    else
        draw_arrange();
}

void ui_set_song_row(int i) { song_cur = clampi(i, 0, SG_N - 1), mp_open = POP_NONE, chain_f = 0; }

int song_slot_picked(void) { return song_cur < NSLOT && !mp_open ? song_cur : -1; }

/* R2 + Y clears what's picked: a slot, a chain entry, the groove */
int song_clears(void)
{
    return song_cur < NSLOT || (song_cur == SG_CHAIN && chain_f >= 1 && chain_f <= song.chain_n) || song_cur == SG_GRV;
}

void slot_load_say(int i)
{
    if (song.chain_on) { /* a slot by hand: the chain lets go */
        song.chain_on = 0;
        live.chain_pos = -1;
    }
    if (live.journey) /* and the journey (a slot queued waits for neither) */
        engine_journey(0);
    slot_load(i);
    if (live.playing)
        say("%c AT THE NEXT %s", 'A' + i, switch_name(song.switch_div));
    else
        say("LOADED %c", 'A' + i);
}

int song_repeatable(int b)
{
    (void)b;
    return (song_cur == SG_TEMPO && ts_f == 0) || (song_cur == SG_GRV && grv_f != 2) ||
           song_cur == SG_SONG || (song_cur == SG_CHAIN && chain_f >= 1 && chain_f <= song.chain_n);
}

const char *song_hint(void)
{
    if (mp_open == POP_BEAT)
        return "^v:SETTING  X/Y:CHANGE  SELECT:NEW BEAT  A/B:CLOSE";
    if (mp_open)
        return "^v:SETTING  X/Y:CHANGE  A/B:CLOSE";
    if (song_cur < NSLOT)
        return "A:LOAD  B+A:SAVE  R2+Y:CLEAR  B+R1:PASTE";
    if (song_cur == SG_TEMPO)
        return ts_f == 0 ? "<>:SETTING  X/Y:TEMPO  B+X/Y:10s  R2+X:TAP" : "<>:SETTING  X/Y:SWITCH ON";
    if (song_cur == SG_GRV)
        return "<>:SETTING  X/Y:+/-  B+X/Y:10s  A:OFF";
    if (song_cur == SG_FILL)
        return "<>:SETTING  A:PLAY IT  B+START:SETTINGS";
    if (song_cur == SG_CHAIN) {
        if (chain_f == 0)
            return engine_chain_rec_state(NULL) ? "B+A:END CHAIN REC" : "<>:ENTRY  A:CHAIN ON / OFF  B+A:REC";
        if (chain_f > song.chain_n)
            return "<>:ENTRY  A:ADD A SLOT";
        return "X/Y:SLOT  B+X/Y:BARS  A:PLAY HERE  B+START:MORE  R2+Y:OUT";
    }
    static const char *const setup[SG_N - SG_SONG] = {
        "^v:SETTING  X/Y:SONG  A:LOAD  B+A:SAVE", "^v:SETTING  X/Y:LENGTH  A:GO / STOP  B+A:+ STEMS", "^v:SETTING  X/Y:FEEL  A:MORE", "^v:SETTING  X/Y:SYNC MODE",
        "^v:SETTING  X/Y:MIDI CLOCK  A:MORE", "^v:SETTING  X/Y:FOLLOW / IGNORE START"};
    return setup[song_cur - SG_SONG];
}
