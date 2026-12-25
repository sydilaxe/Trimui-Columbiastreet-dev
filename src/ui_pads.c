/* PADS (L2 + R1, on any page): the d-pad and the face buttons as eight pads playing a channel live, its slices (a
 * break: from its SLICE on) or notes of a minor scale from its root (the bass). REC (SELECT): while it plays, what
 * the pads play, and the notes coming in over MIDI (channels 1-5), go into the channel's steps as heard, each with
 * its slice or note locked (a Euclidean lane goes to steps first). REPEAT (R2 tapped: 1/8, 1/16, 1/32, off): a pad
 * held while it plays repeats on the grid (the engine times it), and with REC each repeat goes into the steps too
 * (1/32 as a x2 roll) */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "gfx.h"
#include "ui_int.h"

#define NPAD 8
static const int pad_btn[NPAD] = {BTN_LEFT, BTN_UP, BTN_DOWN, BTN_RIGHT, BTN_Y, BTN_X, BTN_B, BTN_A};
static const char *const pad_lbl[NPAD] = {"<", "^", "v", ">", "Y", "X", "B", "A"};
static const int scale[NPAD] = {0, 2, 3, 5, 7, 8, 10, 12}; /* the bass's pads: natural minor, an octave */

static int pp_open, pp_v, rec;
static uint32_t pad_hit_ms[NPAD];
static int pad_down = -1; /* the bass's pad held (its note let go with it) */
static int rep, rep_pad = -1, rep_x, rep_last; /* REPEAT's rate, the pad held repeating, its slice / note, the step
                                                 * last recorded */
static unsigned r2_presses;
static const char *const rep_names[NREP] = {"OFF", "1/8", "1/16", "1/32"};

int padpop_is_open(void) { return pp_open; }
int ui_rec(void) { return rec; }

void padpop_open(void)
{
    pp_open = 1;
    pp_v = pattern_channel();
}

static int bass_root(void)
{
    const int *P = song.pat.param[V_BASS];
    return 12 * (P[S_OCT] + 1) + P[S_ROOT];
}

static int pad_slice(int v, int i)
{
    int n = param_max(v, B_SLICE) + 1;
    return n > 0 ? (song.pat.param[v][B_SLICE] + i) % n : 0;
}

/* a hit played live (slice, or the bass's note) into channel v's step nearest pos (in 16ths) while REC is on and it plays (roll2:
 * a x2 roll locked on it): 1 if kept */
static int rec_at(int v, int x, double pos, int roll2)
{
    if (!rec || !live.playing || v < 0 || v >= NV)
        return 0;
    Pattern *p = &song.pat;
    if (!p->step_seq[v]) {
        pattern_set_step(p, v, 1);
        say("%s TO STEPS: RECORDING", voice_names[v]);
    }
    int i = cell_step_set(p, v, ROW_HIT, (int)floor(lane_pos(p, v, pos) + 0.5));
    if (v == V_BASS)
        p->lock[v][i].pitch = (uint8_t)(LOCK_PITCH0 + clampi(x - bass_root(), RIFF_LO, RIFF_HI));
    else
        p->lock[v][i].slice = (uint8_t)(x + 1);
    if (roll2)
        p->lock[v][i].roll = LOCK_OFF + 1;
    changed = 1;
    return 1;
}
int rec_hit(int v, int x) { return rec_at(v, x, ui_heard(), 0); }

static void rep_stop(void)
{
    if (rep_pad >= 0)
        engine_pad_repeat(-1, 0, REP_OFF);
    rep_pad = -1;
}

/* while a pad repeats with REC on: each grid step heard since the last one recorded goes into the steps */
void padpop_tick(void)
{
    if (!pp_open || rep_pad < 0 || !rec || !live.playing)
        return;
    int stride = rep == REP_8 ? 2 : 1, now = (int)floor(ui_heard()); /* (steps already heard: played already) */
    if (now - rep_last > 64) /* (moved far: from here) */
        rep_last = now;
    undo_begin(); /* (ui_tick holds the lock) the repeats of one hold add to its press's edit */
    for (int g = rep_last + 1; g <= now; g++)
        if (g % stride == 0) {
            int own = rep == REP_32 && song.pat.rate[pp_v] >= 2; /* 32nds: steps of their own on a lane that has them, else a roll */
            rec_at(pp_v, rep_x, g, rep == REP_32 && !own);
            if (own)
                rec_at(pp_v, rep_x, g + 0.5, 0);
        }
    undo_end(1);
    rep_last = now > rep_last ? now : rep_last;
}

/* a note on (channel ch 0-4) from MIDI, played already: kept while REC is on */
void ui_rec_note(int ch, int note)
{
    ui_lock();
    undo_begin();
    if (ch >= 0 && ch < NV)
        rec_hit(ch, ch == V_BASS ? note : note - NOTE_SLICE0 < 0 ? 0 : (note - NOTE_SLICE0) % (param_max(ch, B_SLICE) + 1));
    undo_end(0);
    ui_unlock();
}

static void pad_play(int i)
{
    int v = pp_v, x;
    pad_hit_ms[i] = now_ms ? now_ms : 1;
    if (v == V_BASS) {
        x = bass_root() + scale[i];
        engine_note(V_BASS, x, 110);
        pad_down = i;
    }
    else {
        x = pad_slice(v, i);
        engine_note(v, NOTE_SLICE0 + x, 110);
    }
    rec_hit(v, x);
    if (rep && live.playing) { /* held, it repeats from the next step on the grid */
        engine_pad_repeat(v, v == V_BASS ? x : NOTE_SLICE0 + x, rep);
        rep_pad = i, rep_x = x, rep_last = (int)floor(ui_heard() + 0.5);
    }
}

/* the pop-up's buttons (down and up): the pads; L1 / R1 the channel, SELECT REC, START plays, MENU or L2 + R1 closes */
void padpop_button(int b, int down)
{
    if (b == BTN_R2) { /* R2 tapped: REPEAT's rate */
        if (down)
            r2_presses = presses;
        else if (presses == r2_presses) {
            rep = (rep + 1) % NREP;
            if (!rep)
                rep_stop();
            say(rep ? "REPEAT %s: HOLD A PAD AS IT PLAYS" : "REPEAT OFF", rep_names[rep]);
        }
        return;
    }
    if (!down) {
        if (rep_pad >= 0 && b == pad_btn[rep_pad])
            rep_stop();
        if (pad_down >= 0 && b == pad_btn[pad_down]) {
            engine_note(V_BASS, bass_root() + scale[pad_down], 0);
            pad_down = -1;
        }
        return;
    }
    if (b == BTN_MENU || (b == BTN_R1 && held[BTN_L2])) {
        if (pad_down >= 0)
            engine_note(V_BASS, bass_root() + scale[pad_down], 0), pad_down = -1;
        rep_stop();
        pp_open = 0;
        return;
    }
    switch (b) {
    case BTN_L1:
    case BTN_R1: rep_stop(), pp_v = wrap(pp_v + (b == BTN_R1 ? 1 : -1), NV); return;
    case BTN_SELECT:
        rec = !rec;
        say(rec ? "REC ON: THE PADS AND MIDI NOTES GO INTO THE STEPS AS IT PLAYS" : "REC OFF");
        return;
    case BTN_START: rep_stop(), engine_set_playing(!live.playing); return;
    }
    for (int i = 0; i < NPAD; i++)
        if (b == pad_btn[i])
            pad_play(i);
}

void draw_padpop(void)
{
    if (!pp_open)
        return;
    int v = pp_v, x = 40, y = 70, w = SCREEN_W - 80, h = 320;
    uint32_t col = vcol[v];
    pop_frame(x, y, w, h, rec ? C_MUTE : col);
    char s[48];
    snprintf(s, sizeof s, "PADS  < %s >", voice_names[v]);
    gfx_text(x + 14, y + 10, s, col, FONT_SMALL);
    snprintf(s, sizeof s, "R2: REPEAT %s", rep_names[rep]);
    text_c(x + w / 2 + 20, y + 10, s, rep ? C_SOLO : C_DIM, FONT_SMALL);
    text_r(x + w - 14, y + 10, rec ? (live.playing ? "REC" : "REC (START)") : "SEL: REC", rec ? C_MUTE : C_DIM,
           FONT_SMALL);
    int pw = (w - 28 - 3 * 10) / 4, ph = 110;
    for (int i = 0; i < NPAD; i++) {
        int px = x + 14 + (i % 4) * (pw + 10), py = y + 42 + (i / 4) * (ph + 10);
        float lit = pad_hit_ms[i] && now_ms - pad_hit_ms[i] < 160 ? 1.f - (now_ms - pad_hit_ms[i]) / 160.f : 0.f;
        gfx_fill(px, py, pw, ph, gfx_mix(C_PANEL2, col, 0.15f + 0.75f * lit));
        gfx_rect(px, py, pw, ph, 1, C_LINE);
        gfx_text(px + 8, py + 6, pad_lbl[i], C_DIM, FONT_SMALL);
        if (v == V_BASS)
            snprintf(s, sizeof s, "+%d", scale[i]);
        else
            snprintf(s, sizeof s, "%d", pad_slice(v, i) + 1);
        text_c(px + pw / 2, py + ph / 2 - 14, s, C_TEXT, FONT_LARGE);
    }
    gfx_text(x + 14, y + h - 26, "PADS PLAY  L1/R1:CHANNEL  SEL:REC  R2:REPEAT  MENU:CLOSE", C_DIM, FONT_SMALL);
}
