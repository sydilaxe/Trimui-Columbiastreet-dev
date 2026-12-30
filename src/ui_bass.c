/* BASS: the bass channel's params, and its riff: the presets, or its own (USER), edited on the RIFF stop above
 * the params */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "gfx.h"
#include "ui_int.h"

#define RIFF_STOP -1 /* bass_p on the riff's notes */
static int bass_p, riff_k;

static const char *const nn[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

static int bass_base(void)
{
    const int *P = song.pat.param[V_BASS];
    return 12 * (P[S_OCT] + 1) + P[S_ROOT];
}

static void note_name(int note, char *s, int n) { snprintf(s, (size_t)n, "%s%d", nn[((note % 12) + 12) % 12], note / 12 - 1); }

/* the riff made the pattern's own (RIFF USER) before it is edited: a preset's notes copied in */
static void riff_own(void)
{
    int *P = song.pat.param[V_BASS];
    if (P[S_RIFF] == riff_user())
        return;
    int was = P[S_RIFF], n = riff_len(was);
    for (int k = 0; k < RIFF_MAX; k++)
        song.pat.riff[k] = (int8_t)(k < n ? riff_note(was, k) : 0);
    song.pat.riff_n = (uint8_t)n;
    P[S_RIFF] = riff_user();
    say("RIFF USER, FROM %s", riff_name(was));
}

static void riff_say(void)
{
    int x = song.pat.riff[riff_k];
    char s[16];
    if (x == RIFF_REST)
        snprintf(s, sizeof s, "REST");
    else
        note_name(bass_base() + x, s, sizeof s);
    say("RIFF %d/%d  %s  (%+d)", riff_k + 1, song.pat.riff_n, s, x == RIFF_REST ? 0 : x);
}

/* the RIFF stop: left / right a note (and + after them), X / Y a semitone (below the lowest, a rest), B + X / Y
 * an octave, A plays it (on +: one more note), R2 + Y takes it out */
static void riff_action(int b, int repeats)
{
    int user = song.pat.param[V_BASS][S_RIFF] == riff_user();
    int n = user ? song.pat.riff_n : riff_len(song.pat.param[V_BASS][S_RIFF]);
    if (n < 1)
        n = 1;
    int fields = n + (n < RIFF_MAX);
    switch (b) {
    case BTN_LEFT:
    case BTN_RIGHT: riff_k = wrap(riff_k + (b == BTN_RIGHT ? 1 : -1), fields); return;
    case BTN_X:
    case BTN_Y:
    case BTN_A: break;
    default: return;
    }
    riff_own();
    if (!song.pat.riff_n) /* (a USER riff with no notes yet plays the root) */
        song.pat.riff_n = 1, song.pat.riff[0] = 0;
    n = song.pat.riff_n;
    if (riff_k >= n) { /* + */
        if ((b == BTN_A || b == BTN_X) && !repeats && n < RIFF_MAX) {
            song.pat.riff[n] = song.pat.riff[n - 1];
            song.pat.riff_n = (uint8_t)(n + 1);
            riff_k = n;
            riff_say();
        }
        return;
    }
    int8_t *x = &song.pat.riff[riff_k];
    if (b == BTN_A) {
        if (!repeats && *x != RIFF_REST && !live.playing)
            engine_audition_note(bass_base() + *x);
        return;
    }
    int d = b == BTN_X ? 1 : -1;
    if (held[BTN_R2]) { /* R2 + Y: the note out (one stays) */
        if (b == BTN_Y && !repeats && n > 1) {
            memmove(x, x + 1, (size_t)(n - riff_k - 1));
            song.pat.riff_n = (uint8_t)(n - 1);
            riff_k = clampi(riff_k, 0, n - 2);
            say("RIFF: %d NOTES", n - 1);
        }
        return;
    }
    int step = held[BTN_B] ? 12 : 1; /* B + X / Y: an octave */
    /* REST sits below the lowest note */
    int v = *x == RIFF_REST ? RIFF_LO - 1 : *x;
    v = clampi(v + d * step, RIFF_LO - 1, RIFF_HI);
    *x = (int8_t)(v < RIFF_LO ? RIFF_REST : v);
    riff_say();
    if (*x != RIFF_REST && !live.playing && !repeats)
        engine_audition_note(bass_base() + *x);
}

/* a note played on channel 5 while the RIFF stop is up: it takes the note picked (or + adds one), and the next is
 * picked, so a riff plays in note by note; the riff's range folds it in by octaves */
int ui_midi_note(int note)
{
    ui_lock();
    if (page != PAGE_BASS || bass_p != RIFF_STOP || ui_modal()) {
        ui_unlock();
        return 0;
    }
    undo_begin();
    riff_own();
    if (!song.pat.riff_n)
        song.pat.riff_n = 1, song.pat.riff[0] = 0;
    int n = song.pat.riff_n;
    if (riff_k >= n) { /* +: one more, after the last */
        if (n >= RIFF_MAX)
            riff_k = 0;
        else
            riff_k = n, song.pat.riff_n = (uint8_t)++n;
    }
    int x = note - bass_base();
    while (x > RIFF_HI)
        x -= 12;
    while (x < RIFF_LO)
        x += 12;
    song.pat.riff[riff_k] = (int8_t)x;
    riff_say();
    riff_k++;
    if (riff_k >= RIFF_MAX)
        riff_k = 0;
    changed = 1;
    undo_end(0);
    ui_unlock();
    return 1;
}

/* the params as laid out: the notes, the tone, and the mouth and what moves it */
#define BASS_ROWS 8
static const int8_t bass_order[NBASS_P] = {
    S_WAVE,  S_ROOT,  S_OCT, S_RIFF, S_LEN, S_GLIDE, S_ROLL,  S_ALT,
    S_OSC2,  S_DETUNE, S_WIDTH, S_CUT, S_RES,  S_ENV, S_DECAY, S_DRIVE,
    S_FORMANT, S_VOWEL, S_TALK,  S_DEPTH, S_WOBBLE, S_SHAPE, S_STEPS,
};

static int bass_at(int p)
{
    int i = 0;
    while (i < NBASS_P - 1 && bass_order[i] != p)
        i++;
    return i;
}

void ui_set_bass_row(int p)
{
    bass_p = clampi(p, RIFF_STOP, NBASS_P - 1);
    riff_k = 0;
}

int bass_param(void) { return bass_p == RIFF_STOP ? -1 : bass_p; }
int bass_on_riff(void) { return bass_p == RIFF_STOP; }

void bass_action(int b, int repeats)
{
    int at = bass_p == RIFF_STOP ? RIFF_STOP : bass_at(bass_p);
    if (bass_p == RIFF_STOP && b != BTN_UP && b != BTN_DOWN) {
        riff_action(b, repeats);
        return;
    }
    switch (b) {
    case BTN_UP:
        /* above the first row of a column: the riff's notes */
        bass_p = at == RIFF_STOP ? bass_order[NBASS_P - 1] : at % BASS_ROWS == 0 ? RIFF_STOP : bass_order[at - 1];
        break;
    case BTN_DOWN: bass_p = at == NBASS_P - 1 ? RIFF_STOP : bass_order[at + 1]; break;
    case BTN_LEFT:
    case BTN_RIGHT: { /* the column beside it, and round; past the end of a short one, its last */
        int cols = (NBASS_P + BASS_ROWS - 1) / BASS_ROWS, col = wrap(at / BASS_ROWS + (b == BTN_RIGHT ? 1 : -1), cols);
        bass_p = bass_order[clampi(col * BASS_ROWS + at % BASS_ROWS, 0, NBASS_P - 1)];
        break;
    }
    case BTN_X: adjust_param(V_BASS, bass_p, +1, repeats); break;
    case BTN_Y: adjust_param(V_BASS, bass_p, -1, repeats); break;
    case BTN_A: engine_audition(V_BASS); break;
    }
}

void draw_bass(void)
{
    const int *P = song.pat.param[V_BASS];
    uint32_t col = vcol[V_BASS];
    int edit = bass_p == RIFF_STOP, user = P[S_RIFF] == riff_user();
    /* the riff as note boxes, the one sounding lit; on the RIFF stop the one picked framed */
    int n = riff_len(P[S_RIFF]);
    int bw = 70, x0 = 8, y0 = BODY_Y + 4;
    gfx_text(x0, y0, "RIFF", edit ? C_TEXT : C_DIM, FONT_SMALL);
    gfx_text(x0 + 50, y0, riff_name(P[S_RIFF]), col, FONT_SMALL);
    if (edit)
        gfx_text(x0 + 110, y0, user ? "EDITING" : "(EDIT: MAKES IT USER)", C_DIM, FONT_SMALL);
    int base = bass_base();
    for (int k = 0; k < n; k++) {
        int off = riff_note(P[S_RIFF], k), note = base + off, rest = off == RIFF_REST;
        int x = x0 + k * (bw + 6), y = y0 + 28;
        int lit = !rest && live.note == note && flash[V_BASS] > 0.2f, sel = edit && riff_k == k;
        gfx_fill(x, y, bw, 56, lit ? col : sel ? C_PANEL2 : C_PANEL);
        gfx_rect(x, y, bw, 56, sel ? 2 : 1, sel ? col : C_LINE);
        char s[16];
        if (rest)
            snprintf(s, sizeof s, "--");
        else
            note_name(note, s, sizeof s);
        text_c(x + bw / 2, y + 10, s, lit ? 0x000000 : rest ? C_DIM : C_TEXT, FONT_LARGE);
    }
    if (edit && n < RIFF_MAX) { /* + */
        int x = x0 + n * (bw + 6), y = y0 + 28, sel = riff_k >= n;
        gfx_rect(x, y, bw, 56, sel ? 2 : 1, sel ? col : C_LINE);
        text_c(x + bw / 2, y + 10, "+", sel ? C_TEXT : C_DIM, FONT_LARGE);
    }
    char s[32];
    int ln = live.note;
    note_name(ln, s, sizeof s);
    text_r(SCREEN_W - 12, y0 + 2, ln ? s : "--", gfx_mix(C_DIM, col, flash[V_BASS]), FONT_LARGE);
    float m = meter_disp[V_BASS];
    gfx_fill(8, y0 + 92, 624, 6, C_PANEL2);
    gfx_fill(8, y0 + 92, (int)(624 * fminf(1.f, m)), 6, col);
    draw_params(V_BASS, NBASS_P, bass_order, bass_p, 8, y0 + 110, 211, BASS_ROWS, 34);
}

const char *bass_hint(void)
{
    if (bass_p == RIFF_STOP)
        return riff_k >= riff_len(song.pat.param[V_BASS][S_RIFF]) ? "<>:NOTE  A:ONE MORE NOTE"
                                                                  : "<>:NOTE  X/Y:+/-1  B+X/Y:OCTAVE  R2+Y:REMOVE";
    return held[BTN_B] ? "B+ X/Y:BIG STEPS  A:KEEP  L1/R1:COPY/PASTE  START:MOTION" : "DPAD:PICK  X/Y:+/-  A:PLAY  B:MUTE  HOLD B:MORE";
}
