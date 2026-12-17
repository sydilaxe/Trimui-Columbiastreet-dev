/* SONG: the pattern slots, the song files and the settings rows */
#include <math.h>
#include <stdio.h>
#include <unistd.h>

#include "breaks.h"
#include "engine.h"
#include "gfx.h"
#include "link.h"
#include "midi.h"
#include "sync.h"
#include "ui_int.h"

static const char *const sync_mode_names[NSYNCMODE] = {"OFF", "AUTO", "LEAD", "FOLLOW"};
static int song_cur;
int song_pending = -1; /* the song waiting for its set to load */

/* song page stops: slots A..J (two rows of five), then TEMPO and SYNC */
#define SG_COLS 5
#define SG_TEMPO NSLOT       /* TEMPO, SYNC: left / right picks one */
#define SG_OUT (NSLOT + 1)   /* OUTPUT, CLOCK ON, PPQN, PULSE */
#define SG_GRV (NSLOT + 2)   /* the groove kept with the pattern: LOCK, GHOSTS, SWING, BREATH */
#define SG_PLAY (NSLOT + 3)  /* SWITCH ON, SONG */
#define SG_N (NSLOT + 4)
static int ts_f, grv_f;
static int play_f;
/* song files songs/song01.sav .. song16.sav: the one picked, the one last
 * loaded or saved (-1), which exist (a bit each), and a save over one waiting
 * for a second B */
static const char *song_dir = "songs";
static int song_no, song_cur_no = -1, song_confirm = -1;
static uint32_t songs_there;
static int out_f;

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
    int d = b == BTN_Y ? -1 : 1, st = repeats > 12 ? 5 : 1;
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

/* the SONG page's last row: SWITCH ON (when a slot or song switches in) and
 * SONG (the song files: X / Y picks one, A loads it, B saves the set to it,
 * a second B to save over one) */
static const char *const midi_mode_names[NMIDIMODE] = {"AUTO", "SEND", "FOLLOW", "OFF"};

/* Song n in: first its set of breaks, when it was saved with another one and
 * that set is here (the song comes in once the set has, from set_poll, as its
 * breaks are found by name in it); a set that isn't here leaves the one in */

static void song_in(int n, const char *note)
{
    char p[512];
    song_path(n, p, sizeof p);
    if (!song_file_load(p)) { /* there, but it won't read: say why (the log has more) */
        say("SONG %d WON'T LOAD: %s", n + 1, song_error());
        return;
    }
    song_cur_no = n;
    if (live.playing)
        say("SONG %d AT THE NEXT %s%s", n + 1, switch_name(song.switch_div), note);
    else
        say("LOADED SONG %d%s", n + 1, note);
}

static void song_open(int n)
{
    char p[512], want[SET_NAME];
    song_path(n, p, sizeof p);
    if (!song_file_set(p, want, sizeof want)) {
        say("SONG %d WON'T LOAD: %s", n + 1, song_error());
        return;
    }
    int si = want[0] ? breaks_find_set(want) : -1;
    if (!want[0] || si == breaks_set_current()) {
        song_in(n, "");
        return;
    }
    if (si < 0) {
        char note[48];
        snprintf(note, sizeof note, " (NO SET %.12s)", want);
        song_in(n, note);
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
    return 1;
}

static void play_action(int b, int repeats)
{
    if (play_f == 3) { /* START: follow the clock's START / STOP, or the clock only */
        if ((b == BTN_X || b == BTN_Y || b == BTN_A) && !repeats) {
            song.midi_clock_only = !song.midi_clock_only;
            say(song.midi_clock_only ? "START/STOP IGNORED: THE CLOCK ONLY" : "START/STOP FOLLOWED");
        }
        return;
    }
    if (play_f == 2) { /* MIDI: which way the clock goes over USB */
        if ((b == BTN_X || b == BTN_Y || b == BTN_A) && !repeats) {
            song.midi_mode = (uint8_t)wrap(song.midi_mode + (b == BTN_Y ? -1 : 1), NMIDIMODE);
            static const char *const what[NMIDIMODE] = {"SENDS CLOCK, FOLLOWS ONE COMING IN", "SENDS CLOCK ALWAYS",
                                                        "FOLLOWS CLOCK ONLY", "NO CLOCK"};
            say("MIDI %s: %s", midi_mode_names[song.midi_mode], what[song.midi_mode]);
        }
        return;
    }
    if (play_f == 0) {
        if ((b == BTN_X || b == BTN_Y || b == BTN_A) && !repeats) {
            song.switch_div = (uint8_t)clampi(song.switch_div + (b == BTN_Y ? -1 : 1), 0, NSWITCH - 1);
            say("SLOTS AND SONGS SWITCH ON THE NEXT %s", switch_name(song.switch_div));
        }
        return;
    }
    char p[512];
    song_path(song_no, p, sizeof p);
    switch (b) {
    case BTN_X:
    case BTN_Y:
        song_no = clampi(song_no + (b == BTN_X ? 1 : -1), 0, NSONG - 1);
        song_confirm = -1;
        break;
    case BTN_A:
        if (repeats)
            break;
        if (!(songs_there >> song_no & 1)) {
            say("SONG %d IS EMPTY", song_no + 1);
            break;
        }
        song_open(song_no);
        break;
    case BTN_B:
        if (repeats)
            break;
        if (songs_there >> song_no & 1 && song_confirm != song_no) {
            song_confirm = song_no;
            say("B AGAIN TO SAVE OVER SONG %d", song_no + 1);
            break;
        }
        song_confirm = -1;
        if (song_folder_ready(song_dir) && song_file_save(p, ui_full_bpm())) {
            songs_there |= 1u << song_no;
            song_cur_no = song_no;
            say("SAVED SONG %d", song_no + 1);
        }
        else
            say("SONG %d NOT SAVED: %s", song_no + 1, song_error());
        break;
    }
}

void song_action(int b, int repeats)
{
    if (b == BTN_UP || b == BTN_DOWN) {
        int d = b == BTN_DOWN ? 1 : -1;
        if (song_cur < NSLOT) {
            int r = song_cur / SG_COLS + d;
            song_cur = r < 0 ? SG_N - 1 : r < NSLOT / SG_COLS ? r * SG_COLS + song_cur % SG_COLS : SG_TEMPO;
        }
        else {
            int s = song_cur + d;
            song_cur = s < SG_TEMPO ? NSLOT - SG_COLS : s >= SG_N ? 0 : s;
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
        else if (song_cur == SG_OUT)
            out_f = wrap(out_f + d, 4);
        else if (song_cur == SG_GRV)
            grv_f = wrap(grv_f + d, 4);
        else if (song_cur == SG_PLAY)
            play_f = wrap(play_f + d, 4);
        song_confirm = -1;
        return;
    }
    if (song_cur == SG_PLAY) {
        play_action(b, repeats);
        return;
    }
    if (song_cur == SG_GRV) {
        grv_action(b, repeats);
        return;
    }
    if (song_cur == SG_TEMPO && ts_f == 0) {
        if (b == BTN_X || b == BTN_Y) {
            float st = repeats > 12 ? 2.f : repeats ? 1.f : 0.5f;
            song.bpm = fminf(250.f, fmaxf(40.f, song.bpm + (b == BTN_X ? st : -st)));
        }
        return;
    }
    if (song_cur == SG_TEMPO) {
        if ((b == BTN_X || b == BTN_Y || b == BTN_A) && !repeats) {
            song.sync_mode = wrap(song.sync_mode + (b == BTN_Y ? -1 : 1), NSYNCMODE);
            engine_set_rate(1.0);
            if (wifi_sync_held() && song.sync_mode != SYNC_OFF)
                say("WIFI SYNC  %s: OFF WITH USB AUDIO", sync_mode_names[song.sync_mode]);
            else
                say("WIFI SYNC  %s", sync_mode_names[song.sync_mode]);
        }
        return;
    }
    if (song_cur == SG_OUT) {
        if (b != BTN_X && b != BTN_Y && b != BTN_A)
            return;
        int d = b == BTN_Y ? -1 : 1;
        if (out_f == 0 && !repeats) {
            song.out_mode = !song.out_mode;
            say("%s", song.out_mode == OUT_MONO_CLOCK ? "MONO AUDIO + CLOCK OUT" : "STEREO OUT");
        }
        else if (out_f == 1 && !repeats) {
            song.clk_side = !song.clk_side;
            say("CLOCK ON THE %s", song.clk_side ? "LEFT" : "RIGHT");
        }
        else if (out_f == 2 && b != BTN_A) {
            song.clk_ppqn = clampi(song.clk_ppqn + d, 0, NPPQN - 1);
            int q = clk_ppqn_value(song.clk_ppqn);
            say("%d PPQN%s", q, q == 2 ? "  POCKET OPERATOR / VOLCA" : q == 24 ? "  DIN SYNC" : "");
        }
        else if (out_f == 3 && b != BTN_A)
            song.clk_width = clampi(song.clk_width + d, 1, 20);
        return;
    }
    int i = song_cur;
    switch (b) {
    case BTN_A:
        if (!*song_slot_used(&song, i))
            say("SLOT %c IS EMPTY", 'A' + i);
        else {
            slot_load_say(i);
        }
        break;
    case BTN_X:
        slot_save(i);
        say("SAVED PATTERN TO %c", 'A' + i);
        break;
    case BTN_Y:
        if (held[BTN_R2]) {
            slot_clear(i);
            say("CLEARED %c", 'A' + i);
        }
        else
            say("R2+Y CLEARS %c", 'A' + i);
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
}

void draw_song(void)
{
    for (int i = 0; i < NSLOT; i++) {
        int x = 8 + (i % SG_COLS) * 125, y = BODY_Y + 6 + (i / SG_COLS) * 92, w = 120, h = 84;
        int sel = song_cur == i, used = *song_slot_used(&song, i);
        int cur = live.cur_slot == i, queued = live.queued_slot == i;
        gfx_fill(x, y, w, h, cur ? gfx_mix(C_PANEL, C_ACCENT, 0.35f) : C_PANEL);
        gfx_rect(x, y, w, h, sel ? 3 : 1, sel ? C_TEXT : queued ? C_ACCENT : C_LINE);
        char s[4] = {(char)('A' + i), 0};
        gfx_text(x + 8, y + 4, s, used ? C_TEXT : C_DIM, FONT_LARGE);
        if (used) {
            /* a sketch of the stored hit cells, and a G when it keeps a groove */
            for (int v = 0; v < NV; v++) {
                const Cell *c = &song_slot(&song, i)->cell[v][ROW_HIT];
                for (int k = 0; k < 16; k++)
                    if (c->on && euclid_hit(c, k))
                        gfx_fill(x + 34 + k * 5, y + 14 + v * 12, 4, 9, vcol[v]);
            }
            if (song.slot_groove[i][0] || song.slot_groove[i][1] || song.slot_feel[i][0] || song.slot_feel[i][1])
                gfx_text(x + 10, y + h - 50, "G", 0x7ad87a, FONT_SMALL);
        }
        else
            text_c(x + w / 2 + 12, y + 30, "EMPTY", C_DIM, FONT_SMALL);
        if (queued)
            gfx_text(x + 8, y + h - 26, "NEXT", C_ACCENT, FONT_SMALL);
    }
    int y = BODY_Y + 200;
    /* TEMPO and SYNC in one row */
    for (int k = 0; k < 2; k++) {
        int x = 8 + k * 316, w = 308, sel = song_cur == SG_TEMPO && ts_f == k;
        gfx_fill(x, y, w, 38, sel ? C_PANEL2 : C_PANEL);
        gfx_rect(x, y, w, 38, sel ? 2 : 1, sel ? C_ACCENT : C_LINE);
        gfx_text(x + 10, y + 8, k ? "SYNC" : "TEMPO", sel ? C_TEXT : C_DIM, FONT_SMALL);
        char val[48];
        if (k == 0)
            snprintf(val, sizeof val, "%.1f BPM", song.bpm);
        else {
            const SyncStatus *ss = sync_status();
            if (song.sync_mode == SYNC_OFF)
                snprintf(val, sizeof val, "OFF");
            else if (wifi_sync_held())
                snprintf(val, sizeof val, "%s  OFF: USB AUDIO", sync_mode_names[song.sync_mode]);
            else if (ss->following)
                snprintf(val, sizeof val, "%s  FOLLOWING %+.0fMS", sync_mode_names[song.sync_mode], ss->offset_ms);
            else if (ss->leading && ss->peers)
                snprintf(val, sizeof val, "%s  LEADING %d", sync_mode_names[song.sync_mode], ss->peers);
            else
                snprintf(val, sizeof val, "%s  ALONE", sync_mode_names[song.sync_mode]);
        }
        text_r(x + w - 10, y + 8, val, C_TEXT, FONT_SMALL);
    }
    y -= 44; /* the rows below as they were, one row up */
    /* the output: four settings in one row */
    {
        int yy = y + 88, row = song_cur == SG_OUT, clk = song.out_mode == OUT_MONO_CLOCK;
        /* (y + 132 below is the GROOVE row, y + 176 SWITCH and SONG) */
        static const char *const nm[4] = {"OUTPUT", "CLOCK ON", "PPQN", "PULSE"};
        for (int k = 0; k < 4; k++) {
            int x = 8 + k * 157, w = 150, sel = row && out_f == k, on = k == 0 || clk;
            gfx_fill(x, yy, w, 38, sel ? C_PANEL2 : C_PANEL);
            gfx_rect(x, yy, w, 38, sel ? 2 : 1, sel ? C_ACCENT : C_LINE);
            gfx_text(x + 10, yy + 8, nm[k], sel ? C_TEXT : C_DIM, FONT_SMALL);
            char val[24];
            if (k == 0)
                snprintf(val, sizeof val, "%s", clk ? "MONO+CLK" : "STEREO");
            else if (k == 1)
                snprintf(val, sizeof val, "%s", song.clk_side ? "LEFT" : "RIGHT");
            else if (k == 2)
                snprintf(val, sizeof val, "%d", clk_ppqn_value(song.clk_ppqn));
            else
                snprintf(val, sizeof val, "%dMS", song.clk_width);
            text_r(x + w - 10, yy + 8, val, on ? (k == 0 && clk ? C_ACCENT : C_TEXT) : C_DIM, FONT_SMALL);
        }
    }
    /* the groove kept with the pattern */
    {
        int yy = y + 132, row = song_cur == SG_GRV;
        static const char *const nm[4] = {"LOCK", "GHOSTS", "SWING", "BREATH"};
        for (int k = 0; k < 4; k++) {
            int x = 8 + k * 157, w = 150, sel = row && grv_f == k;
            gfx_fill(x, yy, w, 38, sel ? C_PANEL2 : C_PANEL);
            gfx_rect(x, yy, w, 38, sel ? 2 : 1, sel ? 0x7ad87a : C_LINE);
            gfx_text(x + 10, yy + 8, nm[k], sel ? C_TEXT : C_DIM, FONT_SMALL);
            char val[16];
            int l = song.groove_lock, g = song.groove_ghost, on;
            if (k == 0)
                on = l != 0, snprintf(val, sizeof val, l ? "%c%d" : "OFF", l > 0 ? 'B' : 'C', l > 0 ? l : -l);
            else if (k == 1)
                on = g != 0, snprintf(val, sizeof val, g ? "%c%d" : "OFF", g > 0 ? '>' : '<', g > 0 ? g : -g);
            else if (k == 2)
                on = song.swing != 0, snprintf(val, sizeof val, "%d%%", 50 + song.swing);
            else
                on = song.breath != 0, snprintf(val, sizeof val, song.breath ? "%d" : "OFF", song.breath);
            text_r(x + w - 10, yy + 8, val, on ? 0x7ad87a : C_DIM, FONT_SMALL);
        }
    }
    /* when a slot or song switches in, and the song files */
    {
        int yy = y + 176, row = song_cur == SG_PLAY;
        for (int k = 0; k < 4; k++) {
            int x = 8 + k * 157, w = 150, sel = row && play_f == k;
            int next = k == 1 && live.queued_song;
            gfx_fill(x, yy, w, 38, sel ? C_PANEL2 : C_PANEL);
            gfx_rect(x, yy, w, 38, sel ? 2 : 1, sel ? C_ACCENT : next ? C_ACCENT : C_LINE);
            char val[24];
            if (k == 3) {
                gfx_text(x + 10, yy + 8, "START", sel ? C_TEXT : C_DIM, FONT_SMALL);
                text_r(x + w - 10, yy + 8, song.midi_clock_only ? "IGNORE" : "FOLLOW",
                       song.midi_clock_only ? C_ACCENT : C_TEXT, FONT_SMALL);
            }
            else if (k == 2) {
                /* LINK while Bricks follow this one (or it follows one); the mode blue
                 * while following a clock, green while sending one */
                int links = midi_links(), lf = link_follow_state();
                int in = midi_following(), out = live.playing && midi_ports() && !in &&
                                                  (song.midi_mode == MIDI_AUTO || song.midi_mode == MIDI_SEND);
                gfx_text(x + 10, yy + 8, links || lf == 2 ? "LINK" : "MIDI", sel ? C_TEXT : C_DIM, FONT_SMALL);
                text_r(x + w - 10, yy + 8, midi_mode_names[clampi(song.midi_mode, 0, NMIDIMODE - 1)],
                       in ? 0x46b4ff : out ? C_PLAY : song.midi_mode == MIDI_OFF || !midi_ports() ? C_DIM : C_TEXT,
                       FONT_SMALL);
            }
            else if (k == 0) {
                gfx_text(x + 10, yy + 8, "SWITCH", sel ? C_TEXT : C_DIM, FONT_SMALL);
                snprintf(val, sizeof val, "%s", switch_name(song.switch_div));
                text_r(x + w - 10, yy + 8, val, C_TEXT, FONT_SMALL);
            }
            else {
                gfx_text(x + 10, yy + 8, next ? "NEXT" : "SONG", next ? C_ACCENT : sel ? C_TEXT : C_DIM, FONT_SMALL);
                /* orange: the song last loaded or saved; dim: nothing saved there yet */
                int there = songs_there >> song_no & 1;
                snprintf(val, sizeof val, "%d", song_no + 1);
                text_r(x + w - 10, yy + 8, val, song_no == song_cur_no ? C_ACCENT : there ? C_TEXT : C_DIM, FONT_SMALL);
            }
        }
    }
}


void slot_load_say(int i)
{
    slot_load(i);
    if (live.playing)
        say("%c AT THE NEXT %s", 'A' + i, switch_name(song.switch_div));
    else
        say("LOADED %c", 'A' + i);
}

int song_repeatable(int b)
{
    (void)b;
    return (song_cur == SG_TEMPO && ts_f == 0) || (song_cur == SG_OUT && out_f >= 2) || (song_cur == SG_GRV && grv_f != 2) ||
           (song_cur == SG_PLAY && play_f == 1);
}

const char *song_hint(void)
{
    if (song_cur < NSLOT)
        return "A:LOAD  X:SAVE  R2+Y:CLEAR  HOLD MENU:AUDIO";
    if (song_cur == SG_TEMPO)
        return ts_f == 0 ? "<>:SETTING  X/Y:TEMPO  R2+X:TAP" : "<>:SETTING  X/Y:SYNC MODE";
    if (song_cur == SG_OUT)
        return "<>:SETTING  X/Y:+/-";
    if (song_cur == SG_GRV)
        return "<>:SETTING  X/Y:+/-  A:OFF";
    static const char *const play[4] = {"<>:SETTING  X/Y:SWITCH ON", "<>:SETTING  X/Y:SONG  A:LOAD  B:SAVE",
                                        "<>:SETTING  X/Y:MIDI CLOCK", "<>:SETTING  X/Y:FOLLOW / IGNORE START"};
    return play[play_f];
}
