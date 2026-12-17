/* PATTERN: a 5 x 3 grid of Euclidean cells, a row per channel */
#include <math.h>
#include <stdio.h>

#include "engine.h"
#include "gfx.h"
#include "ui_int.h"

static const char *const row_names[NROW] = {"HIT", "ROLL", "ALT"};
static int pat_v, pat_r;

void pattern_action(int b, int repeats)
{
    (void)repeats;
    Cell *c = &song.pat.cell[pat_v][pat_r];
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
    case BTN_LEFT: pat_r = wrap(pat_r - 1, NROW); break;
    case BTN_RIGHT: pat_r = wrap(pat_r + 1, NROW); break;
    case BTN_A: c->on = !c->on; break;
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
    Cell *c = &song.pat.cell[pat_v][pat_r];
    euclid_permute(c);
    say("%s %s  E(%d,%d) >%d", voice_names[pat_v], row_names[pat_r], c->hits, c->steps, c->rot);
}

/* ------- PATTERN */

static void draw_cell(int x, int y, int w, int h, int v, int r, int sel)
{
    const Cell *c = &song.pat.cell[v][r];
    uint32_t col = vcol[v];
    int on = c->on;
    gfx_fill(x, y, w, h, sel ? C_PANEL2 : C_PANEL);
    gfx_rect(x, y, w, h, sel ? 2 : 1, sel ? C_TEXT : C_LINE);
    char s[24];
    snprintf(s, sizeof s, "%s %d/%d", row_names[r], c->hits, c->steps);
    gfx_text(x + 6, y + 3, s, on ? C_TEXT : C_DIM, FONT_SMALL);
    if (c->rot) {
        snprintf(s, sizeof s, ">%d", c->rot);
        text_r(x + w - 6, y + 3, s, C_DIM, FONT_SMALL);
    }
    int n = c->steps;
    int sx = x + 6, sw = w - 12, sy = y + 30, sh = h - 38;
    int cur = live.playing ? live.step % n : -1;
    for (int i = 0; i < n; i++) {
        int x0 = sx + sw * i / n, x1 = sx + sw * (i + 1) / n - 1;
        int hit = euclid_hit(c, i);
        uint32_t fc = hit ? (on ? col : C_LINE + 0x101010) : C_PANEL2;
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
        for (int r = 0; r < NROW; r++)
            draw_cell(122 + r * 173, y + 2, 168, rh - 6, v, r, v == pat_v && r == pat_r);
    }
}


const char *pattern_hint(void) { return "A:ON  X/Y:HITS  B+^v:STEPS  B+<>:ROT  B:EUCLID"; }
