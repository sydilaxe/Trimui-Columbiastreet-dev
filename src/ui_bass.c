/* BASS: the bass channel's params and its riff */
#include <math.h>
#include <stdio.h>

#include "engine.h"
#include "gfx.h"
#include "ui_int.h"

static int bass_p;

void bass_action(int b, int repeats)
{
    int half = (NBASS_P + 1) / 2;
    switch (b) {
    case BTN_UP: bass_p = wrap(bass_p - 1, NBASS_P); break;
    case BTN_DOWN: bass_p = wrap(bass_p + 1, NBASS_P); break;
    case BTN_LEFT:
    case BTN_RIGHT: bass_p = bass_p < half ? bass_p + half : bass_p - half; break;
    case BTN_X: adjust_param(V_BASS, bass_p, +1, repeats); break;
    case BTN_Y: adjust_param(V_BASS, bass_p, -1, repeats); break;
    case BTN_A: engine_audition(V_BASS); break;
    case BTN_B:
        song.pat.mute[V_BASS] = !song.pat.mute[V_BASS];
        say("BASS %s", song.pat.mute[V_BASS] ? "MUTED" : "ON");
        break;
    }
}

void draw_bass(void)
{
    const int *P = song.pat.param[V_BASS];
    uint32_t col = vcol[V_BASS];
    /* the riff as note boxes, the one sounding lit */
    int n = riff_len(P[S_RIFF]);
    int bw = 70, x0 = 8, y0 = BODY_Y + 4;
    gfx_text(x0, y0, "RIFF", C_DIM, FONT_SMALL);
    gfx_text(x0 + 50, y0, riff_name(P[S_RIFF]), col, FONT_SMALL);
    static const char *const nn[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    int base = 12 * (P[S_OCT] + 1) + P[S_ROOT];
    for (int k = 0; k < n; k++) {
        int note = base + riff_note(P[S_RIFF], k);
        int x = x0 + k * (bw + 6), y = y0 + 28;
        int lit = live.note == note && flash[V_BASS] > 0.2f;
        gfx_fill(x, y, bw, 56, lit ? col : C_PANEL);
        gfx_rect(x, y, bw, 56, 1, C_LINE);
        char s[16];
        snprintf(s, sizeof s, "%s%d", nn[((note % 12) + 12) % 12], note / 12 - 1);
        text_c(x + bw / 2, y + 10, s, lit ? 0x000000 : C_TEXT, FONT_LARGE);
    }
    char s[32];
    int ln = live.note;
    snprintf(s, sizeof s, "%s%d", nn[((ln % 12) + 12) % 12], ln / 12 - 1);
    text_r(SCREEN_W - 12, y0 + 2, ln ? s : "--", gfx_mix(C_DIM, col, flash[V_BASS]), FONT_LARGE);
    float m = meter_disp[V_BASS];
    gfx_fill(8, y0 + 92, 624, 6, C_PANEL2);
    gfx_fill(8, y0 + 92, (int)(624 * fminf(1.f, m)), 6, col);
    draw_params(V_BASS, NBASS_P, NULL, bass_p, 8, y0 + 110, 316, (NBASS_P + 1) / 2, 46);
}


const char *bass_hint(void) { return "DPAD:SELECT  X/Y:+/-  A:PLAY  B:MUTE"; }
