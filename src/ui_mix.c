/* MIX: a column per channel, and the master */
#include <math.h>
#include <stdio.h>

#include "engine.h"
#include "gfx.h"
#include "ui_int.h"

static int mix_v, mix_r;
int mix_channel(void) { return mix_v; }
static int mix_rows(int v);
void mix_set_channel(int v) /* (NV: the master); the row kept to the ones it has */
{
    mix_v = clampi(v, 0, NV);
    if (mix_r >= mix_rows(mix_v))
        mix_r = mix_rows(mix_v) - 1;
}
void mix_set_row(int r) { mix_r = r; } /* (the tests: 0 LEVEL) */
/* mix page rows: voices have LEVEL, PAN, SEND, and the break channels IN (the live input through the channel:
 * OFF, THRU, GATED, CHOP, DUCK, RING, GMIX), TRIM (its level in dB, with its meter) and CHOKE (its group, OFF, A or B: a hit
 * cuts the others of its group still sounding); the master column has more */
enum { MX_LEVEL, MX_PAN, MX_SEND, MX_INPUT, MX_TRIM, MX_CHOKE, NMXV };
static const char *const choke_names[NCHOKE] = {"OFF", "A", "B"};
enum { MM_LEVEL, MM_GLUE, MM_DRIVE, MM_VERB, MM_TONE, MM_SWEEP, NMXM };
static int mix_rows(int v) { return v == NV ? NMXM : v < NBRK ? NMXV : MX_INPUT; }
static const char *const mxv_names[NMXV] = {"LEVEL", "PAN", "SEND", "IN", "TRIM", "CHOKE"};
static const char *const mxm_names[NMXM] = {"LEVEL", "GLUE", "DRIVE", "VERB", "TONE", "L2"};

static const char *in_mode_say(int m)
{
    switch (m) {
    case IN_THRU: return "THRU: ALWAYS, THROUGH ITS FX";
    case IN_GATED: return "GATED: OPENS ON ITS HITS";
    case IN_CHOP: return "CHOP: ITS HITS PLAY THE LAST BAR";
    case IN_DUCK: return "DUCK: DIPS UNDER ITS SLICES";
    case IN_RING: return "RING: IT RING MODULATES ITS SLICES";
    case IN_GMIX: return "GMIX: OPENS ON ITS HITS, OVER ITS SLICES";
    default: return "OFF: ITS SLICES PLAY";
    }
}

static void mix_adjust(int dir, int repeats)
{
    int st = held[BTN_B] ? 10 : repeats > 12 ? 4 : 2; /* B + X / Y: in 10s */
    if (mix_v == NV) {
        switch (mix_r) {
        case MM_LEVEL: song.master = clampi(song.master + st * dir, 0, 100); break;
        case MM_GLUE: song.glue = clampi(song.glue + st * dir, 0, 100); break;
        case MM_DRIVE: song.master_drive = clampi(song.master_drive + st * dir, 0, 100); break;
        case MM_VERB: song.verb_time = clampi(song.verb_time + st * dir, 0, 100); break;
        case MM_TONE: song.verb_tone = clampi(song.verb_tone + st * dir, 0, 100); break;
        case MM_SWEEP:
            if (!repeats)
                song.sweep_rate = wrap(song.sweep_rate + dir, nsweep());
            break;
        }
        return;
    }
    switch (mix_r) {
    case MX_LEVEL: song.vol[mix_v] = clampi(song.vol[mix_v] + st * dir, 0, 100); break;
    case MX_PAN: song.pan[mix_v] = clampi(song.pan[mix_v] + (held[BTN_B] ? 25 : 5) * dir, -100, 100); break;
    case MX_SEND: song.send[mix_v] = clampi(song.send[mix_v] + st * dir, 0, 100); break;
    case MX_INPUT:
        if (repeats || mix_v >= NBRK)
            break;
        song.in_mode[mix_v] = (uint8_t)wrap(song.in_mode[mix_v] + dir, NINMODE);
        if (song.in_mode[mix_v] != IN_OFF && !(ui_audio_input && ui_audio_input()))
            say("%s INPUT %s: PLUG IN A USB INTERFACE", voice_names[mix_v], in_mode_name(song.in_mode[mix_v]));
        else
            say("%s INPUT %s", voice_names[mix_v], in_mode_say(song.in_mode[mix_v]));
        break;
    case MX_TRIM:
        if (mix_v < NBRK)
            song.in_trim[mix_v] = (int8_t)clampi(song.in_trim[mix_v] + dir * (repeats > 12 ? 3 : 1), IN_TRIM_MIN, IN_TRIM_MAX);
        break;
    case MX_CHOKE:
        if (repeats || mix_v >= NBRK)
            break;
        song.choke[mix_v] = (uint8_t)wrap(song.choke[mix_v] + dir, NCHOKE);
        if (song.choke[mix_v])
            say("%s IN CHOKE GROUP %s: ITS HITS CUT THE OTHERS IN %s", voice_names[mix_v], choke_names[song.choke[mix_v]],
                choke_names[song.choke[mix_v]]);
        else
            say("%s: NO CHOKE GROUP", voice_names[mix_v]);
        break;
    }
}

void mix_action(int b, int repeats)
{
    int nrows = mix_rows(mix_v);
    switch (b) {
    case BTN_UP: mix_r = wrap(mix_r - 1, nrows); break;
    case BTN_DOWN: mix_r = wrap(mix_r + 1, nrows); break;
    case BTN_LEFT:
    case BTN_RIGHT:
        mix_v = wrap(mix_v + (b == BTN_RIGHT ? 1 : -1), NV + 1);
        if (mix_r >= mix_rows(mix_v))
            mix_r = mix_rows(mix_v) - 1;
        break;
    case BTN_X: mix_adjust(+1, repeats); break;
    case BTN_Y: mix_adjust(-1, repeats); break;
    case BTN_A: /* A solos (B, as on every page, mutes) */
        if (mix_v < NV && !repeats) {
            song.solo[mix_v] = !song.solo[mix_v];
            say("%s %s", voice_names[mix_v], song.solo[mix_v] ? "SOLO" : "SOLO OFF");
        }
        break;
    }
}

void draw_mix(void)
{
    int cw = 104;
    for (int v = 0; v <= NV; v++) {
        int x = 6 + v * cw, sel = v == mix_v;
        uint32_t col = v < NV ? vcol[v] : C_TEXT;
        gfx_fill(x, BODY_Y, cw - 6, 388, sel ? C_PANEL2 : C_PANEL);
        if (sel)
            gfx_rect(x, BODY_Y, cw - 6, 388, 2, col);
        text_c(x + (cw - 6) / 2, BODY_Y + 4, v < NV ? voice_names[v] : "MASTER", col, FONT_SMALL);
        /* the fader and its meter */
        int lvl = v < NV ? song.vol[v] : song.master;
        int fx0 = x + 22, fy = BODY_Y + 34, fh = 160;
        gfx_fill(fx0, fy, 18, fh, C_BG);
        gfx_fill(fx0, fy + fh - fh * lvl / 100, 18, fh * lvl / 100, gfx_mix(C_LINE, col, 0.6f));
        float m = fminf(1.f, meter_disp[v]);
        gfx_fill(fx0 + 26, fy + fh - (int)(fh * m), 8, (int)(fh * m), m > 0.95f ? C_MUTE : C_PLAY);
        if (v == NV || (v < NBRK && song.pat.param[v][B_COMP])) {
            float gr = fminf(1.f, live.gr[v] / 18.f);
            gfx_fill(fx0 + 40, fy, 6, (int)(fh * gr), C_SOLO); /* gain reduction falls from the top */
        }
        int muted = v < NV && song.pat.mute[v], solo = v < NV && song.solo[v];
        if (muted)
            text_c(x + (cw - 6) / 2, fy + fh + 4, "MUTE", C_MUTE, FONT_SMALL);
        else if (solo)
            text_c(x + (cw - 6) / 2, fy + fh + 4, "SOLO", C_SOLO, FONT_SMALL);
        int nrows = mix_rows(v);
        for (int r = 0; r < nrows; r++) {
            int y = BODY_Y + 226 + r * 26;
            int s = sel && r == mix_r;
            if (s)
                gfx_fill(x + 4, y, cw - 14, 24, C_BG);
            const char *nm = v < NV ? mxv_names[r] : mxm_names[r];
            char val[16];
            if (v < NV && r == MX_INPUT)
                snprintf(val, sizeof val, "%s", in_mode_name(song.in_mode[v]));
            else if (v < NV && r == MX_CHOKE)
                snprintf(val, sizeof val, "%s", choke_names[song.choke[v]]);
            else if (v < NV && r == MX_TRIM) {
                snprintf(val, sizeof val, "%+d", song.in_trim[v]);
                if (song.in_trim[v] == 0)
                    snprintf(val, sizeof val, "0");
                /* the input's level after the trim: red at full scale (the bits and comp would clip) */
                float m = fminf(1.f, live.in_meter[v]);
                gfx_fill(x + 8, y + 21, (int)((cw - 22) * m), 3, m >= 0.99f ? C_MUTE : C_PLAY);
            }
            else if (v < NV) {
                int x2 = r == MX_LEVEL ? song.vol[v] : r == MX_PAN ? song.pan[v] : song.send[v];
                if (r == MX_PAN && song.out_mode == OUT_MONO_CLOCK)
                    x2 = 0; /* mono + clock: every channel from the centre (the pan is kept) */
                if (r == MX_PAN)
                    snprintf(val, sizeof val, x2 == 0 ? "C" : x2 < 0 ? "L%d" : "R%d", x2 < 0 ? -x2 : x2);
                else
                    snprintf(val, sizeof val, "%d", x2);
            }
            else {
                switch (r) {
                case MM_LEVEL: snprintf(val, sizeof val, "%d", song.master); break;
                case MM_GLUE: snprintf(val, sizeof val, "%d", song.glue); break;
                case MM_DRIVE: snprintf(val, sizeof val, "%d", song.master_drive); break;
                case MM_VERB: snprintf(val, sizeof val, "%d", song.verb_time); break;
                case MM_TONE: snprintf(val, sizeof val, "%d", song.verb_tone); break;
                default: snprintf(val, sizeof val, "%s", sweep_rate_name(song.sweep_rate)); break;
                }
            }
            gfx_text(x + 8, y + 1, nm, s ? C_TEXT : C_DIM, FONT_SMALL);
            text_r(x + cw - 14, y + 1, val, s ? col : C_TEXT, FONT_SMALL);
        }
    }
}


const char *mix_hint(void)
{
    if (held[BTN_R2])
        return "R2+ L1/R1:SAVE THE MUTES AS M1/M2";
    return held[BTN_B] ? "B+ X/Y:IN 10s  A:KEEP  L1/R1:COPY/PASTE  START:MOTION" : "X/Y:+/-  A:SOLO  B:MUTE  HOLD B:MORE";
}
