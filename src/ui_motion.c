/* The MOTION pop-up (B + START on CHOP, BASS and MIX): the channel's two modulators (motion.h), side by side. What it
 * moves, its shape, its rate and how far; the settings themselves are never changed. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "ui_int.h"

enum { MO_MOVES, MO_SHAPE, MO_RATE, MO_DEPTH, NMOROW };
static int mo_open, mo_v, mo_k, mo_r;
static int mo_pick; /* the setting picked on the page as it opened: the first one offered */

int motpop_is_open(void) { return mo_open; }

void motpop_open(int v, int target)
{
    mo_open = 1, mo_v = v, mo_pick = target;
    mo_k = mo_r = 0;
    for (int k = NMOVE - 1; k >= 0; k--) /* on the one that moves it already, if one does */
        if (target && song.pat.mv[v][k].target == target)
            mo_k = k;
}

static void mover_adjust(Mover *m, int dir, int big)
{
    switch (mo_r) {
    case MO_MOVES:
        if (!m->target && dir > 0 && mo_pick && move_target_next(mo_v, mo_pick - 1, 1) == mo_pick)
            m->target = (uint8_t)mo_pick; /* off: the page's own setting first */
        else
            m->target = (uint8_t)move_target_next(mo_v, m->target, dir);
        if (m->target && !m->depth) /* heard at once */
            m->depth = 30, m->rate = m->rate ? m->rate : 2;
        break;
    case MO_SHAPE: m->shape = (uint8_t)wrap(m->shape + dir, NMSHAPE); break;
    case MO_RATE: m->rate = (uint8_t)clampi(m->rate + dir * (big ? 4 : 1), 0, NRATE - 1); break;
    case MO_DEPTH: m->depth = (int8_t)clampi(m->depth + dir * (big ? 10 : 1), -100, 100); break;
    }
}

void motpop_button(int b)
{
    Mover *m = &song.pat.mv[mo_v][mo_k];
    switch (b) {
    case BTN_B:
    case BTN_MENU: mo_open = 0; break;
    case BTN_UP:
    case BTN_DOWN: mo_r = wrap(mo_r + (b == BTN_DOWN ? 1 : -1), NMOROW); break;
    case BTN_LEFT:
    case BTN_RIGHT: mo_k = wrap(mo_k + 1, NMOVE); break;
    case BTN_L1:
    case BTN_R1: mo_v = wrap(mo_v + (b == BTN_R1 ? 1 : -1), NV), mo_pick = 0; break;
    case BTN_X:
    case BTN_Y:
        if (held[BTN_R2]) {
            if (b == BTN_Y)
                *m = (Mover){0}, say("OFF");
        }
        else
            mover_adjust(m, b == BTN_X ? 1 : -1, held[BTN_B]);
        break;
    case BTN_A:
        if (mo_r == MO_DEPTH)
            m->depth = (int8_t)-m->depth;
        else if (mo_r == MO_SHAPE) {
            m->seed++;
            say(m->shape >= SH_RANDOM && m->shape <= SH_PATTERN ? "NEW NUMBERS" : "A: NEW NUMBERS FOR RANDOM, DRIFT AND PATTERN");
        }
        else if (mo_r == MO_RATE)
            m->rate = (uint8_t)(rand() % NRATE);
        else
            for (int i = 1 + rand() % 30; i > 0 || !m->target; i--)
                mover_adjust(m, 1, 0);
        break;
    }
    changed = 1;
}

/* the shape as it runs, and where it is now */
static void draw_shape(int x, int y, int w, int h, const Mover *m, float now)
{
    int on = m->target != 0, runs = m->shape == SH_RANDOM || m->shape == SH_DRIFT;
    uint32_t col = on ? vcol[mo_v] : C_LINE;
    float mid = y + h * 0.5f, amp = h * 0.36f * (m->depth < 0 ? -1.f : 1.f), last = 0.f;
    gfx_fill(x, y, w, h, C_PANEL);
    gfx_fill(x + 6, (int)mid, w - 24, 1, C_LINE);
    if (m->shape < SH_FOLLOW)
        for (int i = 0; i <= w - 30; i++) {
            float yy = mid - amp * move_shape(m, (double)i / (w - 29) * (runs ? 8 : 1));
            if (i)
                gfx_fill(x + 6 + i, (int)fminf(yy, last), 2, (int)fabsf(yy - last) + 2, col);
            last = yy;
        }
    else
        gfx_text(x + 10, y + 6, voice_names[m->shape - SH_FOLLOW], on ? vcol[m->shape - SH_FOLLOW] : C_DIM, FONT_SMALL);
    if (on)
        gfx_disc((float)(x + w - 12), mid - amp * now, 5.f, C_TEXT);
}

void draw_motpop(void)
{
    if (!mo_open)
        return;
    const int x = 20, y = 54, w = 600, h = 372, cw = 284;
    uint32_t c = vcol[mo_v];
    char s[48];
    pop_frame(x, y, w, h, c);
    snprintf(s, sizeof s, "MOTION  %s", voice_names[mo_v]);
    gfx_text(x + 12, y + 8, s, c, FONT_SMALL);
    text_r(x + w - 12, y + 8, "L1/R1: CHANNEL", C_DIM, FONT_SMALL);
    for (int k = 0; k < NMOVE; k++) {
        const Mover *m = &song.pat.mv[mo_v][k];
        int cx = x + 12 + k * (cw + 8), on = m->target != 0;
        draw_shape(cx, y + 36, cw, 62, m, live.move_out[mo_v][k]);
        for (int r = 0; r < NMOROW; r++) {
            const char *name = r == MO_MOVES ? "MOVES" : r == MO_SHAPE ? "SHAPE" : r == MO_DEPTH ? "DEPTH" : m->shape >= SH_FOLLOW ? "FALL" : "RATE";
            if (r == MO_MOVES)
                snprintf(s, sizeof s, "%s", on ? move_target_name(mo_v, m->target) : "OFF");
            else if (r == MO_SHAPE)
                snprintf(s, sizeof s, "%s", move_shape_name(m->shape));
            else if (r == MO_RATE)
                move_rate_name(m, s, sizeof s);
            else
                snprintf(s, sizeof s, m->depth ? "%+d%%" : "%d%%", m->depth);
            ui_field(cx, y + 104 + r * 50, cw, 46, mo_k == k && mo_r == r, c, name, s, !on ? C_DIM : r == MO_MOVES ? c : C_TEXT);
        }
    }
    static const char *const does[NMOROW] = {"A: ANY SETTING", "A: NEW NUMBERS", "A: ANY RATE", "A: TURNED ROUND"};
    snprintf(s, sizeof s, "X/Y:CHANGE  %s", does[mo_r]);
    gfx_text(x + 12, y + 308, s, C_DIM, FONT_SMALL);
    gfx_text(x + 12, y + 336, "B+X/Y:BIG STEPS  R2+Y:OFF  START:PLAY  B:CLOSE", C_DIM, FONT_SMALL);
}
