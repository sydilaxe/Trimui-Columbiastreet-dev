/* PATTERN: a 5 x 4 grid of Euclidean cells, a row per channel: HIT, ROLL and ALT, and ACC (the accents) */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "gfx.h"
#include "ui_int.h"

#define NCOL (NROW + 1) /* the three rows, then ACC */
#define COL_ACC NROW
static const char *const row_names[NCOL] = {"HIT", "ROLL", "ALT", "ACC"};
static int pat_v, pat_r;

static Cell *cell_at(int v, int r) { return r == COL_ACC ? &song.pat.acc[v] : &song.pat.cell[v][r]; }

/* B + X / Y: a cell's chance (PROB, in 5s), or the ACC cell's depth (how much softer the hits off it play) */
static void chance_adjust(int dir)
{
    if (pat_r == COL_ACC) {
        uint8_t *d = &song.pat.acc_depth[pat_v];
        *d = (uint8_t)clampi(*d + 5 * dir, 0, 100);
        say(*d ? "%s ACC  THE HITS OFF IT %d%% SOFTER" : "%s ACC  NO DEPTH: EVERY HIT FULL", voice_names[pat_v], *d);
        return;
    }
    uint8_t *k = &song.pat.skip[pat_v][pat_r];
    *k = (uint8_t)clampi(*k - 5 * dir, 0, 95); /* X: likelier */
    say("%s %s  PROB %d%%", voice_names[pat_v], row_names[pat_r], 100 - *k);
}

/* a channel copied (B + A), to paste (B + SELECT) on another channel or into a slot: to a channel of its kind
 * (break to break, bass to bass) everything, its settings too; across, its cells only */
static struct {
    int have, v;
    Cell cell[NROW], acc;
    uint8_t skip[NROW], acc_depth;
    int param[NP];
    int8_t riff[RIFF_MAX];
    uint8_t riff_n;
} clip;

static void chan_copy(int v)
{
    const Pattern *p = &song.pat;
    clip.have = 1, clip.v = v;
    memcpy(clip.cell, p->cell[v], sizeof clip.cell);
    clip.acc = p->acc[v];
    memcpy(clip.skip, p->skip[v], sizeof clip.skip);
    clip.acc_depth = p->acc_depth[v];
    memcpy(clip.param, p->param[v], sizeof clip.param);
    memcpy(clip.riff, p->riff, sizeof clip.riff);
    clip.riff_n = p->riff_n;
    say("%s COPIED  B+SELECT: PASTE ON A CHANNEL OR A SLOT", voice_names[v]);
}

/* into channel v of p: 1 all of it, 2 the cells only */
static int chan_paste(Pattern *p, int v)
{
    memcpy(p->cell[v], clip.cell, sizeof clip.cell);
    p->acc[v] = clip.acc;
    memcpy(p->skip[v], clip.skip, sizeof clip.skip);
    p->acc_depth[v] = clip.acc_depth;
    if ((v == V_BASS) != (clip.v == V_BASS))
        return 2;
    memcpy(p->param[v], clip.param, sizeof clip.param);
    if (v == V_BASS)
        memcpy(p->riff, clip.riff, sizeof clip.riff), p->riff_n = clip.riff_n;
    return 1;
}

int chan_clip_have(void) { return clip.have; }
int pattern_channel(void) { return pat_v; }

void chan_paste_here(void)
{
    if (!clip.have) {
        say("NOTHING COPIED: B+A ON THE PATTERN PAGE COPIES A CHANNEL");
        return;
    }
    int r, sl = page == PAGE_SONG ? song_slot_picked() : -1;
    if (sl >= 0) { /* into the slot, on the channel it came from (an empty slot starts as the pattern playing) */
        if (!*song_slot_used(&song, sl))
            slot_save(sl);
        r = chan_paste(song_slot(&song, sl), clip.v);
        say("%s PASTED INTO SLOT %c%s", voice_names[clip.v], 'A' + sl, r == 2 ? ": ITS CELLS" : "");
    }
    else if (page == PAGE_PATTERN) {
        r = chan_paste(&song.pat, pat_v);
        song_clamp();
        say("%s PASTED ON %s%s", voice_names[clip.v], voice_names[pat_v], r == 2 ? ": ITS CELLS" : "");
    }
    else
        say("PASTE ON THE PATTERN PAGE OR ON A SLOT");
}

void pattern_action(int b, int repeats)
{
    (void)repeats;
    Cell *c = cell_at(pat_v, pat_r);
    if (held[BTN_B] && b == BTN_A) {
        b_used = 1;
        if (!repeats)
            chan_copy(pat_v);
        return;
    }
    if (held[BTN_B] && (b == BTN_X || b == BTN_Y)) {
        b_used = 1;
        chance_adjust(b == BTN_X ? 1 : -1);
        return;
    }
    /* B held is a modifier: up / down for the length, left / right rotate */
    if (held[BTN_B] && is_dpad(b)) {
        b_used = 1;
        switch (b) {
        case BTN_UP: c->steps = (uint8_t)clampi(c->steps + 1, 1, MAX_STEPS); break;
        case BTN_DOWN: c->steps = (uint8_t)clampi(c->steps - 1, 1, MAX_STEPS); break;
        case BTN_LEFT: c->rot = (uint8_t)((c->rot + c->steps - 1) % c->steps); break;
        case BTN_RIGHT: c->rot = (uint8_t)((c->rot + 1) % c->steps); break;
        }
        if (c->hits > c->steps)
            c->hits = c->steps;
        c->rot %= c->steps;
        say("%s %s  E(%d,%d) >%d", voice_names[pat_v], row_names[pat_r], c->hits, c->steps, c->rot);
        return;
    }
    switch (b) {
    case BTN_UP: pat_v = wrap(pat_v - 1, NV); break;
    case BTN_DOWN: pat_v = wrap(pat_v + 1, NV); break;
    case BTN_LEFT: pat_r = wrap(pat_r - 1, NCOL); break;
    case BTN_RIGHT: pat_r = wrap(pat_r + 1, NCOL); break;
    case BTN_A:
        c->on = !c->on;
        if (pat_r == COL_ACC && c->on) { /* the first time: on the beats, 40% softer off them */
            if (!c->hits)
                c->hits = 4, c->steps = 16, c->rot = 0;
            if (!song.pat.acc_depth[pat_v])
                song.pat.acc_depth[pat_v] = ACC_DEPTH_DEF;
            say("%s ACC ON  E(%d,%d), THE HITS OFF IT %d%% SOFTER", voice_names[pat_v], c->hits, c->steps,
                song.pat.acc_depth[pat_v]);
        }
        break;
    case BTN_X:
    case BTN_Y:
        c->hits = (uint8_t)clampi(c->hits + (b == BTN_X ? 1 : -1), 0, c->steps);
        say("%s %s  %d/%d", voice_names[pat_v], row_names[pat_r], c->hits, c->steps);
        break;
    }
}

void pattern_b_released(void)
{
    if (b_used)
        return;
    Cell *c = cell_at(pat_v, pat_r);
    int was = c->on;
    euclid_permute(c);
    if (pat_r == COL_ACC) { /* an ACC cell rolled stays as it was, on or off */
        c->on = (uint8_t)was;
        if (!song.pat.acc_depth[pat_v])
            song.pat.acc_depth[pat_v] = ACC_DEPTH_DEF;
    }
    say("%s %s  E(%d,%d) >%d", voice_names[pat_v], row_names[pat_r], c->hits, c->steps, c->rot);
}

/* ------- PATTERN */

static void draw_cell(int x, int y, int w, int h, int v, int r, int sel)
{
    const Cell *c = cell_at(v, r);
    int acc = r == COL_ACC;
    uint32_t col = acc ? gfx_mix(vcol[v], 0xffffff, 0.5f) : vcol[v];
    int on = c->on;
    gfx_fill(x, y, w, h, sel ? C_PANEL2 : C_PANEL);
    gfx_rect(x, y, w, h, sel ? 2 : 1, sel ? C_TEXT : C_LINE);
    char s[24];
    snprintf(s, sizeof s, "%s %d/%d", row_names[r], c->hits, c->steps);
    gfx_text(x + 5, y + 3, s, on ? C_TEXT : C_DIM, FONT_SMALL);
    /* top right: a chance under 100% (or ACC's depth), else the rotation */
    int k = acc ? song.pat.acc_depth[v] : song.pat.skip[v][r];
    if (acc ? on && k : k) {
        snprintf(s, sizeof s, acc ? "-%d" : "%d%%", acc ? k : 100 - k);
        text_r(x + w - 4, y + h - 24, s, C_SOLO, FONT_SMALL);
    }
    if (c->rot) {
        snprintf(s, sizeof s, ">%d", c->rot);
        text_r(x + w - 4, y + 3, s, C_DIM, FONT_SMALL);
    }
    int n = c->steps;
    int sx = x + 6, sw = w - 12, sy = y + 30, sh = h - 38;
    int cur = live.playing ? live.step % n : -1;
    for (int i = 0; i < n; i++) {
        int x0 = sx + sw * i / n, x1 = sx + sw * (i + 1) / n - 1;
        int hit = euclid_hit(c, i);
        uint32_t fc = hit ? (on ? (k && !acc ? gfx_mix(C_PANEL2, col, 0.35f + 0.0065f * (100 - k)) : col) : C_LINE + 0x101010)
                          : C_PANEL2;
        if (i == cur)
            fc = hit && on ? 0xffffff : C_DIM;
        gfx_fill(x0, sy + (hit ? 0 : sh / 3), x1 - x0, hit ? sh : sh / 3, fc);
    }
}

static void voice_summary(int v, char *s, int n)
{
    char a[16], b[16];
    if (v == V_BASS) {
        param_format(v, S_WAVE, a, sizeof a);
        param_format(v, S_ROOT, b, sizeof b);
        snprintf(s, n, "%s %s", a, b);
        return;
    }
    param_format(v, B_BANK, a, sizeof a);
    const int *P = song.pat.param[v];
    if (P[B_MODE] == MODE_GRID)
        snprintf(s, n, "%s GRID", a);
    else
        snprintf(s, n, "%s %d", a, P[B_SLICE] + 1);
}

void draw_pattern(void)
{
    int rh = 78;
    for (int v = 0; v < NV; v++) {
        int y = BODY_Y + v * rh;
        uint32_t col = vcol[v];
        int muted = song.pat.mute[v];
        gfx_fill(4, y + 2, 112, rh - 6, C_PANEL);
        gfx_fill(4, y + 2, 5, rh - 6, gfx_mix(C_PANEL, col, 0.35f + 0.65f * flash[v]));
        gfx_text(16, y + 6, voice_names[v], muted ? C_DIM : col, FONT_SMALL);
        if (muted)
            gfx_text(62, y + 6, "MUTE", C_MUTE, FONT_SMALL);
        char s[40];
        voice_summary(v, s, sizeof s);
        gfx_text(16, y + 30, s, C_DIM, FONT_SMALL);
        float m = meter_disp[v];
        gfx_fill(16, y + rh - 14, 92, 4, C_PANEL2);
        gfx_fill(16, y + rh - 14, (int)(92 * fminf(1.f, m)), 4, col);
        for (int r = 0; r < NCOL; r++)
            draw_cell(122 + r * 129, y + 2, 125, rh - 6, v, r, v == pat_v && r == pat_r);
    }
}


const char *pattern_hint(void)
{
    return pat_r == COL_ACC ? "A:ON  X/Y:HITS  B+X/Y:DEPTH  B+^v/<>:STEPS/ROT  B+A:COPY"
                            : "A:ON  X/Y:HITS  B+X/Y:PROB  B+^v/<>:STEPS/ROT  B+A:COPY";
}
