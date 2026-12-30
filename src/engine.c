#include "engine.h"

#include <errno.h>
#include <sys/stat.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aclock.h"
#include "breaks.h"
#include "songsave.h"

/* "CST2" from v0.12, when the patterns grew ATTACK and RELEASE, "CST3" from v0.13, when they grew the ACC
 * cells, the chances and the bass's own riff, "CST4" from v0.16 (released as v0.9.0), when they grew the step
 * sequencer, and "CST5" after it, when the steps grew their locks (and Song the chain's tempos, scenes and the choke
 * groups after it), "CST6" from v0.19, when the channels grew the stretch, the filter's envelope and the LFO, "CST7" from v0.22,
 * when the lanes grew their rates, "CST8" after it, when the channels grew MOTION: older builds then refuse a newer song rather than misread it. An older song loads, brought up to the new layout (song_upgrade) */
#define SONG_MAGIC 0x38545343u    /* "CST8": MOTION */
#define SONG_MAGIC_V7 0x37545343u /* "CST7": v0.22, the lanes' rates but no MOTION */
#define SONG_MAGIC_V6 0x36545343u /* "CST6": up to v0.21, NP params a channel */
#define SONG_MAGIC_V5 0x35545343u /* "CST5": up to v0.18, NP_V18 params a channel */
#define SONG_MAGIC_V4 0x34545343u /* "CST4": v0.9.0, the steps without their locks */
#define SONG_MAGIC_V3 0x33545343u /* "CST3": v0.13 .. v0.15 */
#define SONG_MAGIC_V2 0x32545343u /* "CST2": v0.12 */
#define SONG_MAGIC_V1 0x31545343u /* "CST1": up to v0.11 */
/* a v0.1 save: the same song without the output settings at the end */
#define SONG_SIZE_V1 offsetof(Song, out_mode)
#define SONG_SIZE_V2 offsetof(Song, scene_mute) /* up to v0.3: no mute scenes */

Song song;
Live live = {.fx = -1, .queued_slot = -1, .cur_slot = -1, .chain_pos = -1};

const char *const voice_names[NV] = {"BRK1", "BRK2", "BRK3", "BRK4", "BASS"};

static float sr = 48000.f;

static int clampi(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }

/* ---------------------------------------------------------------- params */

static const ParamDef brk_defs[NP] = {
    {"BREAK", 0, 0, 0},   {"SLICE", 0, 0, 0},  {"MODE", 0, NMODE - 1, MODE_FIX},
    {"RANGE", 1, RANGE_ALL, 4},  {"PITCH", -24, 24, 0}, {"FIT", 0, NFIT - 1, FIT_ON},
    {"LENGTH", 5, 100, 100}, {"ROLL", 0, 4, 1}, {"ALT", 0, NALT - 1, ALT_REV},
    {"FILTER", -50, 50, 0}, {"BITS", 1, 24, 24}, {"RATE", 0, 40, 0},
    {"COMP", 0, 100, 0},     {"ATTACK", 0, 100, 0}, {"RELEASE", 0, 100, 0},
    {"GATE", 0, NGATE - 1, GATE_OFF}, {"GRAIN", 0, NGRAIN - 1, GRAIN_SMOOTH}, {"RESO", 0, 100, 0},
    {"ENV", -100, 100, 0},   {"DECAY", 0, 100, 50},  {"LFO", 0, NLFO - 1, LFO_1_4},
    {"SHAPE", 0, NSHAPE - 1, SHAPE_SINE}, {"DEPTH", 0, 100, 0}, {"TO", 0, NTO - 1, TO_FILTER},
};
static const ParamDef bass_defs[NP] = {
    {"WAVE", 0, 0, WAVE_SUB}, {"ROOT", 0, 11, 5},   {"OCTAVE", 0, 3, 1},
    {"RIFF", 0, 0, 0},        {"LENGTH", 1, 17, 6}, {"GLIDE", 0, 100, 20},
    {"CUTOFF", 0, 100, 60},   {"RESO", 0, 100, 20}, {"WIDTH", 0, 100, 40},
    {"DRIVE", 0, 100, 20},    {"ROLL", 0, 4, 0},    {"ALT", 0, NBALT - 1, BALT_OCTUP},
    {"ENV", -100, 100, 0},    {"DECAY", 0, 100, 50}, {"WOBBLE", 0, NLFO - 1, LFO_1_8},
    {"DEPTH", 0, 100, 0},     {"OSC 2", 0, NOSC2 - 1, OSC2_OFF}, {"FORMANT", 0, 100, 0},
    {"VOWEL", 0, 100, 50},    {"TALK", 0, 100, 0},  {"SHAPE", 0, NSHAPE - 1, SHAPE_SINE},
    {"STEPS", 0, NBSTEPS - 1, 0}, {"DETUNE", -50, 50, 0},
};

static const char *const in_names[NINMODE] = {"OFF", "THRU", "GATED", "CHOP", "DUCK", "RING", "GMIX"};
const char *in_mode_name(int m) { return in_names[clampi(m, 0, NINMODE - 1)]; }
static const char *const mode_names[NMODE] = {"FIX", "WALK", "GRID", "RAND", "BACK", "BOUNCE", "SHUF", "BEAT", "KIT"};
static const char *const alt_names[NALT] = {"REV", "OCT+", "OCT-", "NEXT", "RAND", "STOP"};
static const char *const balt_names[NBALT] = {"OCT+", "FIFTH", "OCT-", "SLIDE", "REST"};
static const char *const wave_names[NWAVE_SYNTH] = {"SUB", "REESE", "808", "GROWL"};
static const char *const osc2_names[NOSC2] = {"OFF", "SAME", "+5TH", "+OCT", "-OCT"};
static const float osc2_ratio[NOSC2] = {0.f, 1.0052f, 1.4983f * 1.002f, 2.004f, 0.5f * 1.003f}; /* each a little sharp, so it beats */
/* DETUNE counts from there (0: as it was before there was one), and shows how far OSC 2 is from its interval, in cents */
static const int8_t osc2_cents[NOSC2] = {0, 9, 3, 3, 5};
static const float osc2_part[NOSC2] = {0.f, -0.021f, 0.463f, 0.459f, 0.186f}; /* ratio's cents over those, gone from 1 on */
static float osc2_mult(int o, float detune)
{
    return o ? osc2_ratio[o] * powf(2.f, (detune - osc2_part[o] * fminf(1.f, fabsf(detune))) / 1200.f) : 0.f;
}
static const char *const vowel_names[5] = {"OO", "OH", "AH", "EH", "EE"};
static const char *const steps_names[NBSTEPS] = {"OFF", "BUILD", "FALL", "CALL", "SKIP", "STUTTER", "RANDOM"};
static const uint8_t steps_rate[NBSTEPS - 2][4] = { /* a beat holds a whole number of cycles of each: no jumps */
    {LFO_1_4, LFO_1_8, LFO_1_8T, LFO_1_16}, {LFO_1_16, LFO_1_8T, LFO_1_8, LFO_1_4}, {LFO_1_4, LFO_1_4, LFO_1_8T, LFO_1_16},
    {LFO_1_8T, LFO_1_4, LFO_1_16, LFO_1_8}, {LFO_1_16, LFO_1_32, LFO_1_8, LFO_1_32},
};
static const char *const note_names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const int roll_counts[5] = {2, 3, 4, 6, 8};
static const char *const gate_names[NGATE] = {"OFF", "1/32", "1/16", "1/8"};
static const float gate_steps[NGATE] = {0.f, 0.5f, 1.f, 2.f}; /* in 16ths */
static const char *const fit_names[NFIT] = {"OFF", "ON", "STRETCH"};
static const char *const lfo_names[NLFO] = {"4 BARS", "2 BARS", "1 BAR", "1/2", "1/4", "1/8", "1/8T", "1/16", "1/32"};
static const float lfo_steps[NLFO] = {64.f, 32.f, 16.f, 8.f, 4.f, 2.f, 4.f / 3.f, 1.f, 0.5f}; /* in 16ths */
static const char *const shape_names[NSHAPE] = {"SINE", "TRI", "SAW", "SQUARE", "RANDOM"};
static const char *const to_names[NTO] = {"FILTER", "PITCH", "LEVEL", "PAN", "CRUSH"};
static const float grain_ms[NGRAIN] = {40.f, 6.f, 10.f, 16.f, 25.f, 40.f, 60.f, 90.f}; /* half a grain; SMOOTH first */
static float decay_ms(int x) { return 10.f * powf(200.f, clampi(x, 0, 100) / 100.f); }
static void decay_format(int x, char *b, int n)
{
    float ms = decay_ms(x);
    snprintf(b, n, ms < 999.5f ? "%.0fms" : "%.1fs", ms < 999.5f ? ms : ms / 1000.f);
}

/* bass riffs in semitones from the root; a hit plays the next note, and the
 * riff starts again every two bars */
typedef struct {
    const char *name;
    int n;
    int8_t note[8];
} Riff;
static const Riff riffs[] = {
    {"ROOT", 1, {0}},
    {"OCTAVE", 2, {0, 12}},
    {"DUB", 4, {0, 0, 7, 5}},
    {"MINOR", 4, {0, 3, 7, 3}},
    {"DROP", 4, {0, -2, -5, -7}},
    {"RISE", 4, {0, 3, 5, 7}},
    {"SIREN", 4, {0, 10, 7, 3}},
    {"DREAD", 4, {0, 1, 0, -2}},
    {"FIFTHS", 4, {0, 7, 0, -5}},
    {"ROLLER", 8, {0, 0, 12, 0, 10, 0, 7, 5}},
};
#define NRIFF ((int)(sizeof riffs / sizeof riffs[0]))
/* after the presets, RIFF USER: the pattern's own (song.pat.riff, edited on the BASS page) */
#define RIFF_USER NRIFF
const char *riff_name(int i) { return i >= RIFF_USER ? "USER" : riffs[clampi(i, 0, NRIFF - 1)].name; }
int riff_len(int i)
{
    if (i >= RIFF_USER)
        return song.pat.riff_n ? clampi(song.pat.riff_n, 1, RIFF_MAX) : 1;
    return riffs[clampi(i, 0, NRIFF - 1)].n;
}
int riff_note(int i, int k)
{
    if (i >= RIFF_USER)
        return song.pat.riff_n ? song.pat.riff[k % riff_len(i)] : 0;
    const Riff *r = &riffs[clampi(i, 0, NRIFF - 1)];
    return r->note[k % r->n];
}
int riff_user(void) { return RIFF_USER; }

static const char *const fill_len_names[NFILL_LEN] = {"BAR", "1/2 BAR", "2 BARS"};
static const char *const fill_style_names[NFILL_STYLE] = {"DRUMMER", "CHOPS", "DROP", "ROLL-UP", "TAPE"};
static const char *const notes_out_names[NNOTES] = {"OFF", "CH 1-5", "GM DRUMS"};
const char *fill_len_name(int i) { return fill_len_names[clampi(i, 0, NFILL_LEN - 1)]; }
const char *fill_style_name(int i) { return fill_style_names[clampi(i, 0, NFILL_STYLE - 1)]; }
static const char *const remix_style_names[NREMIX_STYLE] = {"FUNK", "CHOPS", "HALF", "DUB", "SWAP", "REVERSE"};
const char *remix_style_name(int i) { return remix_style_names[clampi(i, 0, NREMIX_STYLE - 1)]; }
static const uint32_t fill_style_rgbs[NFILL_STYLE] = {0xffd23c, 0x46b4ff, 0xff3c50, 0xff8c28, 0xb478ff};
static const char *const remix_len_names[NREMIX_LEN] = {"BAR", "1/2 BAR", "2 BARS", "4 BARS", "8 BARS", "16 BARS", "32 BARS"};
int remix_len_bars(int i) { return i <= RLEN_HALF ? 1 : 1 << (clampi(i, 0, NREMIX_LEN - 1) - RLEN_HALF); }
const char *remix_len_name(int i) { return remix_len_names[clampi(i, 0, NREMIX_LEN - 1)]; }

static const uint32_t remix_style_rgbs[NREMIX_STYLE] = {0x3cdc78, 0x46b4ff, 0x5adcc8, 0x8c78ff, 0xff78c8, 0xb478ff};
uint32_t fill_style_rgb(int i) { return fill_style_rgbs[clampi(i, 0, NFILL_STYLE - 1)]; }
uint32_t remix_style_rgb(int i) { return remix_style_rgbs[clampi(i, 0, NREMIX_STYLE - 1)]; }
const char *notes_out_name(int i) { return notes_out_names[clampi(i, 0, NNOTES - 1)]; }

/* the L2 sweep: how long the filter takes to close */
static const char *const sweep_names[] = {"1/4", "1/2", "1BAR", "2BAR"};
static const float sweep_steps[] = {4.f, 8.f, 16.f, 32.f};
const char *sweep_rate_name(int i) { return sweep_names[clampi(i, 0, 3)]; }
int nsweep(void) { return 4; }

const ParamDef *param_def(int v, int p) { return v == V_BASS ? &bass_defs[p] : &brk_defs[p]; }
int nparam(int v) { return v == V_BASS ? NBASS_P : NP; }
int param_min(int v, int p) { return param_def(v, p)->min; }

static const Bank *chan_bank(int v)
{
    int b = song.pat.param[v][B_BANK];
    return nbanks ? &banks[clampi(b, 0, nbanks - 1)] : NULL;
}

int param_max(int v, int p)
{
    if (v == V_BASS) {
        if (p == S_WAVE)
            return NWAVE_SYNTH + nbass - 1;
        if (p == S_RIFF)
            return RIFF_USER;
        return bass_defs[p].max;
    }
    if (p == B_BANK)
        return nbanks > 0 ? nbanks - 1 : 0;
    if (p == B_SLICE) {
        const Bank *b = chan_bank(v);
        return b && b->nslices > 0 ? b->nslices - 1 : 0;
    }
    return brk_defs[p].max;
}

void param_set(int v, int p, int x)
{
    song.pat.param[v][p] = clampi(x, param_min(v, p), param_max(v, p));
    if (v < NBRK && p == B_BANK)
        song.pat.param[v][B_SLICE] = clampi(song.pat.param[v][B_SLICE], 0, param_max(v, B_SLICE));
}

static int range_of(int v, int x)
{
    const Bank *b = chan_bank(v);
    int n = song.in_mode[v] == IN_CHOP ? 16 : b && b->nslices > 0 ? b->nslices : 1; /* (CHOP: the input's bar in 16) */
    return x >= RANGE_ALL ? n : x > 16 && x > n ? n : x < 1 ? 1 : x;
}
int brk_range(int v) { return range_of(v, song.pat.param[v][B_RANGE]); }

/* MOTION moves any setting but the ones that say what the channel is: its break, its MODE and FIT, the bass's WAVE and
 * ROOT, and what the LFOs do */
static int move_target_ok(int v, int t)
{
    int p = t - TG_PARAM;
    if (p < 0)
        return t >= TG_NONE;
    if (v == V_BASS)
        return p < NBASS_P && p != S_WAVE && p != S_ROOT && p != S_SHAPE;
    return p < NP && p != B_BANK && p != B_MODE && p != B_FIT && p != B_SHAPE && p != B_TO;
}
int move_target_next(int v, int t, int dir)
{
    int n = TG_PARAM + nparam(v);
    do
        t = ((t + dir) % n + n) % n;
    while (!move_target_ok(v, t));
    return t;
}
const char *move_target_name(int v, int t)
{
    static const char *const names[TG_PARAM] = {"-", "LEVEL", "PAN", "SEND"};
    return t < TG_PARAM ? names[clampi(t, 0, TG_PARAM - 1)] : param_def(v, t - TG_PARAM)->name;
}

int brk_ranged(int v)
{
    int m = song.pat.param[v][B_MODE];
    return m == MODE_WALK || m == MODE_RAND || m == MODE_BACK || m == MODE_BOUNCE || m == MODE_SHUF || m == MODE_BEAT;
}

int brk_in_play(int v, int s)
{
    const Bank *b = chan_bank(v);
    int n = b ? b->nslices : 0, at = song.pat.param[v][B_SLICE];
    if (s < 0 || s >= n)
        return 0;
    if (song.pat.param[v][B_MODE] == MODE_GRID)
        return 1;
    return brk_ranged(v) ? ((s - at) % n + n) % n < brk_range(v) : s == at;
}

int range_stops(int v) { return param_max(v, B_SLICE) + 2; }
int range_stop(int v)
{
    int x = song.pat.param[v][B_RANGE], n = range_stops(v);
    return x >= RANGE_ALL ? n - 1 : clampi(x, 1, n - 1) - 1;
}
int range_at_stop(int v, int i) { return i >= range_stops(v) - 1 ? RANGE_ALL : i < 0 ? 1 : i + 1; }

static float rate_khz(int x) { return sr / 1000.f / powf(2.f, x / 8.f); }

void param_format(int v, int p, char *b, int n)
{
    int x = song.pat.param[v][p];
    if (v == V_BASS) {
        switch (p) {
        case S_WAVE:
            if (x < NWAVE_SYNTH)
                snprintf(b, n, "%s", wave_names[x]);
            else if (x - NWAVE_SYNTH < nbass)
                snprintf(b, n, "%s", bass_smp[x - NWAVE_SYNTH].name);
            else
                snprintf(b, n, "?");
            return;
        case S_ROOT: snprintf(b, n, "%s", note_names[clampi(x, 0, 11)]); return;
        case S_RIFF: snprintf(b, n, "%s", riff_name(x)); return;
        case S_LEN:
            if (x >= 17)
                snprintf(b, n, "HOLD");
            else
                snprintf(b, n, "%d/16", x);
            return;
        case S_ROLL: snprintf(b, n, "x%d", roll_counts[clampi(x, 0, 4)]); return;
        case S_ALT: snprintf(b, n, "%s", balt_names[clampi(x, 0, NBALT - 1)]); return;
        case S_ENV: snprintf(b, n, x ? "%+d" : "OFF", x); return;
        case S_DECAY: decay_format(x, b, n); return;
        case S_WOBBLE: snprintf(b, n, "%s", lfo_names[clampi(x, 0, NLFO - 1)]); return;
        case S_DEPTH:
        case S_FORMANT:
        case S_TALK: snprintf(b, n, x ? "%d" : "OFF", x); return;
        case S_OSC2: snprintf(b, n, "%s", osc2_names[clampi(x, 0, NOSC2 - 1)]); return;
        case S_DETUNE:
            x += osc2_cents[clampi(song.pat.param[v][S_OSC2], 0, NOSC2 - 1)];
            snprintf(b, n, x ? "%+dc" : "%dc", x);
            return;
        case S_VOWEL: snprintf(b, n, "%s %d", vowel_names[clampi((x + 12) / 25, 0, 4)], x); return;
        case S_SHAPE: snprintf(b, n, "%s", shape_names[clampi(x, 0, NSHAPE - 1)]); return;
        case S_STEPS: snprintf(b, n, "%s", steps_names[clampi(x, 0, NBSTEPS - 1)]); return;
        default: snprintf(b, n, "%d", x); return;
        }
    }
    switch (p) {
    case B_BANK: snprintf(b, n, "%s", nbanks ? banks[clampi(x, 0, nbanks - 1)].name : "-"); return;
    case B_SLICE: snprintf(b, n, "%d", x + 1); return;
    case B_MODE: snprintf(b, n, "%s", mode_names[clampi(x, 0, NMODE - 1)]); return;
    case B_RANGE:
        if (x >= RANGE_ALL)
            snprintf(b, n, "ALL");
        else
            snprintf(b, n, "%d", x > 16 ? brk_range(v) : x);
        return;
    case B_PITCH: snprintf(b, n, "%+d", x); return;
    case B_FIT: snprintf(b, n, "%s", fit_names[clampi(x, 0, NFIT - 1)]); return;
    case B_GRAIN:
        if (x == GRAIN_SMOOTH)
            snprintf(b, n, "SMOOTH");
        else
            snprintf(b, n, "%.0fms", grain_ms[clampi(x, 0, NGRAIN - 1)]);
        return;
    case B_ENV: snprintf(b, n, x ? "%+d" : "OFF", x); return;
    case B_DECAY: decay_format(x, b, n); return;
    case B_LFO: snprintf(b, n, "%s", lfo_names[clampi(x, 0, NLFO - 1)]); return;
    case B_SHAPE: snprintf(b, n, "%s", shape_names[clampi(x, 0, NSHAPE - 1)]); return;
    case B_DEPTH: snprintf(b, n, x ? "%d" : "OFF", x); return;
    case B_TO: snprintf(b, n, "%s", to_names[clampi(x, 0, NTO - 1)]); return;
    case B_LEN: snprintf(b, n, "%d%%", x); return;
    case B_ROLL: snprintf(b, n, "x%d", roll_counts[clampi(x, 0, 4)]); return;
    case B_ALT: snprintf(b, n, "%s", alt_names[clampi(x, 0, NALT - 1)]); return;
    case B_TONE:
        if (x == 0)
            snprintf(b, n, "OPEN");
        else
            snprintf(b, n, "%s %d", x < 0 ? "LP" : "HP", x < 0 ? -x : x);
        return;
    case B_BITS: snprintf(b, n, "%d BIT", x); return;
    case B_RATE:
        if (x == 0)
            snprintf(b, n, "FULL");
        else
            snprintf(b, n, "%.1fK", rate_khz(x));
        return;
    case B_GATE: snprintf(b, n, "%s", gate_names[clampi(x, 0, NGATE - 1)]); return;
    case B_ATK:
    case B_REL:
        if (x)
            snprintf(b, n, "%d%%", x);
        else
            snprintf(b, n, "OFF");
        return;
    case B_COMP:
        if (x == 0)
            snprintf(b, n, "OFF");
        else
            snprintf(b, n, "%d", x);
        return;
    default: snprintf(b, n, "%d", x); return;
    }
}

/* ------------------------------------------------------------- euclid */

int euclid_hit(const Cell *c, int step)
{
    int n = c->steps;
    if (n < 1 || c->hits < 1)
        return 0;
    int i = ((step - c->rot) % n + n) % n;
    return (i * c->hits) % n < c->hits;
}

Cell *pattern_cell(Pattern *p, int v, int r) { return r == ROW_ACC ? &p->acc[v] : &p->cell[v][r]; }

int cell_hit(const Pattern *p, int v, int r, int step)
{
    const Cell *c = r == ROW_ACC ? &p->acc[v] : &p->cell[v][r];
    if (!p->step_seq[v])
        return euclid_hit(c, step);
    int n = c->steps;
    if (n < 1)
        return 0;
    return (int)(p->step_mask[v][r] >> (((step - c->rot) % n + n) % n) & 1u);
}

/* the lanes' rates: a lane's steps in eight of the song's 16ths */
const char *const lane_rate_names[NLRATE] = {"1/2", "1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64"};
static int rate_num(const Pattern *p, int v)
{
    static const uint8_t num[NLRATE] = {1, 2, 3, 4, 6, 8, 12, 16, 32};
    return num[clampi(p->rate[v] - RATE_SLOW, 0, NLRATE - 1)];
}
/* a triplet lane: off the grid of 16ths, so it isn't swung, and has no ghost notes or groove (they are 16ths) */
static int lane_trip(int v) { return rate_num(&song.pat, v) % 3 == 0; }
/* the engine counts time in twelfths of a 16th, which every rate's steps fall on: the lane's step that t is in, and
 * whether it begins there */
static int lane_floor(const Pattern *p, int v, int t)
{
    long long n = (long long)t * rate_num(p, v);
    return (int)(n >= 0 ? n / 96 : -((95 - n) / 96));
}
static int lane_begins(const Pattern *p, int v, int t) { return (long long)t * rate_num(p, v) % 96 == 0; }

double lane_pos(const Pattern *p, int v, double steps) { return steps * rate_num(p, v) / 8.0; }
int lane_now(int v)
{
    return song.pat.rate[v] && live.playing ? (int)floor(lane_pos(&song.pat, v, engine_position()) + 1e-6)
                                            : (int)lane_pos(&song.pat, v, live.step);
}
int lane_hit_in(const Pattern *p, int v, int k)
{
    for (int t = 12 * k; t < 12 * k + 12; t++)
        if (lane_begins(p, v, t) && cell_hit(p, v, ROW_HIT, lane_floor(p, v, t)))
            return 1;
    return 0;
}

static int popcount32(uint32_t x)
{
    int n = 0;
    for (; x; x &= x - 1)
        n++;
    return n;
}

static uint32_t low_bits(int n) { return n >= 32 ? 0xffffffffu : (1u << n) - 1u; }

void cell_step_sync(Pattern *p, int v, int r)
{
    Cell *c = pattern_cell(p, v, r);
    c->hits = (uint8_t)popcount32(p->step_mask[v][r] & low_bits(c->steps));
    c->on = c->hits > 0;
}

void cell_spread(Pattern *p, int v, int r, int hits)
{
    Cell *c = pattern_cell(p, v, r);
    Cell e = {1, c->steps, (uint8_t)clampi(hits, 0, c->steps), c->rot};
    uint32_t m = 0;
    for (int i = 0; i < e.steps; i++)
        if (euclid_hit(&e, i))
            m |= 1u << i;
    p->step_mask[v][r] = m;
    c->rot = 0;
    cell_step_sync(p, v, r);
}

void cell_step_turn(Pattern *p, int v, int r, int dir)
{
    Cell *c = pattern_cell(p, v, r);
    int n = c->steps < 1 ? 1 : c->steps;
    uint32_t m = p->step_mask[v][r] & low_bits(n), t = 0;
    StepLock lk[MAX_STEPS];
    for (int i = 0; i < n; i++) {
        int j = ((i + dir) % n + n) % n;
        if (m >> i & 1u)
            t |= 1u << j;
        lk[j] = p->lock[v][i];
    }
    p->step_mask[v][r] = (p->step_mask[v][r] & ~low_bits(n)) | t;
    if (r == ROW_HIT) /* its locks go round with the steps */
        memcpy(p->lock[v], lk, sizeof lk[0] * (size_t)n);
    cell_step_sync(p, v, r);
}

int cell_step_bit(const Pattern *p, int v, int r, int pos)
{
    const Cell *c = r == ROW_ACC ? &p->acc[v] : &p->cell[v][r];
    int n = c->steps < 1 ? 1 : c->steps;
    return ((pos - c->rot) % n + n) % n;
}

void step_locks_clear(Pattern *p, int v, int bit)
{
    if (bit < 0 || bit >= MAX_STEPS)
        return;
    memset(&p->lock[v][bit], 0, sizeof p->lock[v][bit]);
}

int cell_step_flip(Pattern *p, int v, int r, int pos)
{
    int i = cell_step_bit(p, v, r, pos);
    p->step_mask[v][r] ^= 1u << i;
    cell_step_sync(p, v, r);
    int on = (int)(p->step_mask[v][r] >> i & 1u);
    if (!on && r == ROW_HIT)
        step_locks_clear(p, v, i);
    return on;
}

int cell_step_set(Pattern *p, int v, int r, int pos)
{
    int i = cell_step_bit(p, v, r, pos);
    p->step_mask[v][r] |= 1u << i;
    cell_step_sync(p, v, r);
    return i;
}

void pattern_set_step(Pattern *p, int v, int on)
{
    if (!p->step_seq[v] == !on)
        return;
    for (int r = 0; r <= ROW_ACC; r++) {
            Cell *c = pattern_cell(p, v, r);
            if (on && r == ROW_HIT) /* no locks to start with */
                memset(p->lock[v], 0, sizeof p->lock[v]);
            if (on) { /* what it plays now, as steps, turned as it was (a cell off: none) */
                uint32_t m = 0;
                for (int i = 0; i < c->steps && c->on; i++)
                    if (euclid_hit(c, i))
                        m |= 1u << i;
                p->step_mask[v][r] = m;
                c->rot = 0;
                cell_step_sync(p, v, r);
            }
        /* back: the cell keeps its hits (and on), spread evenly again */
    }
    p->step_seq[v] = (uint8_t)(on != 0);
}

static uint32_t grng = 0x2545f491u;
static uint32_t gen_rand(void)
{
    grng ^= grng << 13;
    grng ^= grng >> 17;
    grng ^= grng << 5;
    return grng;
}
static int rnd(int n) { return n > 0 ? (int)(gen_rand() % (uint32_t)n) : 0; }

void euclid_permute(Cell *c)
{
    static const uint8_t lens[] = {5, 6, 7, 8, 9, 11, 12, 13, 16, 16, 16, 32};
    int n = lens[rnd((int)sizeof lens)];
    int kmax = n * 2 / 3 > 1 ? n * 2 / 3 : 1;
    c->steps = (uint8_t)n;
    c->hits = (uint8_t)(1 + rnd(kmax));
    c->rot = (uint8_t)rnd(n);
    c->on = 1;
}

/* ---------------------------------------------------------------- groove */

/* Traditional rhythms over a bar of 16ths (bit i = step i), for the groove's
 * lock: each channel follows the one closest to what its HIT cell plays in
 * that bar, so a snare-like channel finds the backbeat and a kick-like one
 * the two-step. Plain ones are in both lists, so a sparse channel has a
 * match too. */
#define B16(a) (1u << (a))
static const uint16_t tpl_breaks[] = {
    B16(0),                                             /* the one */
    B16(0) | B16(8),                                    /* half notes */
    B16(4) | B16(12),                                   /* backbeat */
    B16(8),                                             /* half-time snare */
    B16(0) | B16(10),                                   /* two-step kick */
    B16(0) | B16(2) | B16(10),                          /* two-step, doubled */
    B16(0) | B16(2) | B16(10) | B16(11),                /* amen kick */
    B16(4) | B16(7) | B16(9) | B16(12) | B16(15),       /* amen snare */
    B16(4) | B16(10) | B16(12),                         /* backbeat with a pickup */
    B16(0) | B16(4) | B16(8) | B16(12),                 /* four on the floor */
    B16(2) | B16(6) | B16(10) | B16(14),                /* offbeat hats */
    0x5555,                                             /* eighths */
};
static const uint16_t tpl_clave[] = {
    B16(0),                                             /* the one */
    B16(4) | B16(12),                                   /* backbeat */
    B16(0) | B16(6) | B16(12),                          /* 3-3-2 over the bar */
    B16(0) | B16(3) | B16(6) | B16(8) | B16(11) | B16(14), /* tresillo, twice */
    B16(0) | B16(3) | B16(6) | B16(10) | B16(12),       /* son clave 3-2 */
    B16(2) | B16(4) | B16(8) | B16(11) | B16(14),       /* son clave 2-3 */
    B16(0) | B16(3) | B16(7) | B16(10) | B16(12),       /* rumba clave 3-2 */
    B16(0) | B16(3) | B16(6) | B16(10) | B16(13),       /* bossa nova */
    B16(0) | B16(2) | B16(3) | B16(5) | B16(6) | B16(8) | B16(10) | B16(11) | B16(13) | B16(14), /* cinquillo */
};

/* a fixed number in 0..1 for each channel, step of the bar and use, so the
 * groove is the same every pass rather than random */
static float groove_hash(int v, int i, unsigned salt)
{
    uint32_t x = (uint32_t)(v * 16 + i) * 0x9e3779b1u ^ salt;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return (x >> 8) * (1.f / 16777216.f);
}

/* the rhythm channel v locks to in the bar holding step, or -1 for none (its
 * HIT cell is off or empty) */
static int groove_template(int v, int step, int clave)
{
    const Cell *c = &song.pat.cell[v][ROW_HIT];
    if (!c->on || c->hits < 1)
        return -1;
    int bar = step - (step & 15);
    unsigned m = 0;
    for (int i = 0; i < 16; i++)
        if (lane_begins(&song.pat, v, 12 * (bar + i)) &&
            cell_hit(&song.pat, v, ROW_HIT, lane_floor(&song.pat, v, 12 * (bar + i))))
            m |= 1u << i;
    const uint16_t *t = clave ? tpl_clave : tpl_breaks;
    int n = clave ? (int)(sizeof tpl_clave / sizeof tpl_clave[0]) : (int)(sizeof tpl_breaks / sizeof tpl_breaks[0]);
    int best = 0, best_score = -99;
    for (int k = 0; k < n; k++) {
        int score = 2 * popcount32(m & t[k]) - popcount32(m ^ t[k]);
        if (score > best_score)
            best = k, best_score = score;
    }
    return t[best];
}

float groove_lock_now(void) { return live.groove_lock != 0.f ? live.groove_lock : song.groove_lock / 100.f; }
float groove_ghost_now(void) { return live.groove_ghost != 0.f ? live.groove_ghost : song.groove_ghost / 100.f; }

/* what lane v plays `when` twelfths of a 16th in: its cells where a step of its own begins there, and on the 16ths the
 * groove's lock */
static int lane_flags(int v, int when)
{
    int flags = 0;
    if (lane_begins(&song.pat, v, when))
        for (int r = 0, at = lane_floor(&song.pat, v, when); r < NROW; r++)
            if (song.pat.cell[v][r].on && cell_hit(&song.pat, v, r, at))
                flags |= 1 << r;
    float lock = groove_lock_now();
    if (lock == 0.f || when < 0 || when % 12 || lane_trip(v))
        return flags;
    int step = when / 12;
    int t = groove_template(v, step, lock < 0.f);
    if (t < 0)
        return flags;
    int i = step & 15, want = t >> i & 1;
    if (want == (flags != 0) || groove_hash(v, i, 0x51ed270bu) >= fabsf(lock))
        return flags;
    return want ? flags | TRIG_HIT : 0;
}
int groove_flags(int v, int step) { return lane_flags(v, 12 * step); }

/* Ghost notes, as a drummer plays them around the pattern's own hits: quiet
 * hits on the empty 16ths just after a hit (g > 0) or just before one, as a
 * drag into it (g < 0). They go on the e and the a of the beat (the odd 16ths);
 * from 0.6 up they also reach two 16ths from the hit and take the 8th
 * offbeats; never on a beat, where they would blur the kick and the backbeat.
 * Bars 1 and 3 of each four play one set and bars 2 and 4 another, so the
 * variation answers itself, and the second half of bar 4 is a fill: more of
 * them, louder toward the next bar. The same every four bars, never random. */
static float ghost_at(int v, int step, float g, int fill)
{
    if (g == 0.f || v >= NBRK || step < 0 || lane_trip(v) || groove_flags(v, step))
        return 0.f;
    int i = step & 15, bar = step >> 4 & 3;
    float a = fabsf(g);
    if ((i & 3) == 0 || ((i & 1) == 0 && a < 0.6f))
        return 0.f;
    int toward = g > 0.f ? -1 : 1, reach = a >= 0.6f ? 2 : 1, dist = 0;
    for (int d = 1; d <= reach && !dist; d++) {
        int n = step + toward * d;
        if (n >= 0 && groove_flags(v, n))
            dist = d;
    }
    if (!dist)
        return 0.f;
    float p = 0.75f * a * (dist == 1 ? 1.f : 0.6f);
    if (fill)
        p = p * 1.6f + 0.15f;
    unsigned salt = (g > 0.f ? 0x2c1b3c6du : 0x297a2d39u) ^ (bar & 1 ? 0x6a09e667u : 0u);
    if (groove_hash(v, i, salt) >= p)
        return 0.f;
    float vel = 0.22f + 0.12f * groove_hash(v, i, salt ^ 0xbb67ae85u);
    if (g < 0.f && dist == 1)
        vel += 0.06f; /* a drag leans into its hit */
    if (fill)
        vel += 0.1f * (i - 8) / 7.f;
    return vel;
}

float groove_ghost_at(int v, int step)
{
    return ghost_at(v, step, groove_ghost_now(), (step >> 4 & 3) == 3 && (step & 15) >= 8);
}

/* ------------------------------------------------------------------- dsp */

static uint32_t arng = 0x9e3779b9u;
static inline float frand(void)
{
    arng ^= arng << 13;
    arng ^= arng >> 17;
    arng ^= arng << 5;
    return (arng >> 8) * (1.f / 16777216.f);
}

static inline float softclip(float x)
{
    if (x > 3.f)
        return 1.f;
    if (x < -3.f)
        return -1.f;
    float x2 = x * x;
    return x * (27.f + x2) / (27.f + 9.f * x2);
}

static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline float db_to_lin(float db) { return expf(db * 0.11512925f); }
static inline float lin_to_db(float x) { return 8.6858896f * logf(x > 1e-9f ? x : 1e-9f); }

/* Zavalishin's state-variable filter */
typedef struct {
    float ic1, ic2;
} Svf;
typedef struct {
    float a1, a2, a3, k;
} SvfK;

static SvfK svf_coef(float hz, float q)
{
    SvfK c;
    float nyq = sr * 0.49f;
    hz = hz < 10.f ? 10.f : hz > nyq ? nyq : hz;
    float g = tanf((float)M_PI * hz / sr);
    c.k = 1.f / q;
    c.a1 = 1.f / (1.f + g * (g + c.k));
    c.a2 = g * c.a1;
    c.a3 = g * c.a2;
    return c;
}

/* returns the low-pass; *hp gets the high-pass */
static inline float svf_tick(Svf *s, const SvfK *c, float x, float *hp)
{
    float v3 = x - s->ic2;
    float v1 = c->a1 * s->ic1 + c->a2 * v3;
    float v2 = s->ic2 + c->a2 * s->ic1 + c->a3 * v3;
    s->ic1 = 2.f * v1 - s->ic1;
    s->ic2 = 2.f * v2 - s->ic2;
    if (hp)
        *hp = x - c->k * v1 - v2;
    return v2;
}

/* the band-pass, 1 at its peak */
static inline float svf_band(Svf *s, const SvfK *c, float x)
{
    float lp = s->ic2, v1 = c->a1 * s->ic1 + c->a2 * (x - lp);
    s->ic2 = 2.f * (lp + c->a2 * s->ic1 + c->a3 * (x - lp)) - lp;
    s->ic1 = 2.f * v1 - s->ic1;
    return c->k * v1;
}

/* 4-point Hermite read */
static inline float hermite(const float *d, int len, double pos)
{
    int i = (int)pos;
    float f = (float)(pos - i);
    float xm = d[i > 0 ? i - 1 : 0];
    float x0 = d[i];
    float x1 = d[i + 1 < len ? i + 1 : len - 1];
    float x2 = d[i + 2 < len ? i + 2 : len - 1];
    float c1 = 0.5f * (x1 - xm);
    float c2 = xm - 2.5f * x0 + 2.f * x1 - 0.5f * x2;
    float c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
    return ((c3 * f + c2) * f + c1) * f + x0;
}

/* a feed-forward compressor; amount 0..100 sets threshold and ratio together */
typedef struct {
    float env, gr_db;
} Comp;

typedef struct {
    float thr, slope, makeup, ka, kr;
} CompK;

static CompK comp_coef(int amount, float max_thr, float max_ratio, float att_ms, float rel_ms)
{
    CompK k;
    float a = amount / 100.f;
    k.thr = -max_thr * a;
    float ratio = 1.f + (max_ratio - 1.f) * a;
    k.slope = 1.f - 1.f / ratio;
    k.makeup = db_to_lin(-k.thr * k.slope * 0.7f);
    k.ka = 1.f - expf(-1.f / (att_ms * 0.001f * sr));
    k.kr = 1.f - expf(-1.f / (rel_ms * 0.001f * sr));
    return k;
}

static inline float comp_gain(Comp *c, const CompK *k, float level)
{
    c->env += (level > c->env ? k->ka : k->kr) * (level - c->env);
    float over = lin_to_db(c->env) - k->thr;
    c->gr_db = over > 0.f ? over * k->slope : 0.f;
    return db_to_lin(-c->gr_db) * k->makeup;
}

/* --------------------------------------------------------- break channels */

typedef struct {
    int on;
    const Bank *b;
    double pos, inc, end; /* end: where the slice (or its LENGTH) runs out */
    int slice;
    float att, rel, vel;  /* attack ramp, release gain (1 = not releasing) */
    /* ATTACK and RELEASE (env 0 when both are off): the output samples the
     * slice plays for, and how many of them rise and fall */
    int env;
    double env_tot;
    float env_a, env_r;
    int in;               /* 0 a slice; HEAD_LIVE an opening of the live input (GATED: pos counts output samples,
                           * inc 1); HEAD_RING a slice of the input's ring (CHOP: pos a frame of it, b NULL) */
    /* STRETCH: pos goes through the slice (lo..hi) in time with the song, and the sound is read by two grains at
     * the slice's own pitch, rr a sample: the old one (g0) giving way to the new (g1) over hop samples (ph 0..1), when
     * the new one is the old and another starts at pos */
    int stretch, smooth;
    double g0, g1, rr;
    float ph, dph;
    int lo, hi;
} Head;

enum { HEAD_SLICE, HEAD_LIVE, HEAD_RING };

/* the AR envelope over what is left of the slice from here */
static void head_env(Head *h, const int *P)
{
    h->env = P[B_ATK] > 0 || P[B_REL] > 0;
    if (!h->env)
        return;
    double tot = (h->end - h->pos) / h->inc;
    double a = tot * P[B_ATK] / 100.0, r = tot * P[B_REL] / 100.0;
    if (a + r > tot) { /* they meet: a peak where the attack turns into the release */
        double k = tot / (a + r);
        a *= k;
        r *= k;
    }
    h->env_tot = tot;
    h->env_a = (float)a;
    h->env_r = (float)r;
}

static inline float head_env_gain(const Head *h, double remain)
{
    float e = 1.f, el = (float)(h->env_tot - remain);
    if (el < h->env_a)
        e = el / h->env_a;
    if (remain < h->env_r) {
        float r = (float)remain / h->env_r;
        e *= r * r; /* a decay rather than a straight fade */
    }
    return e;
}

/* a sample of the slice, held at its ends */
static inline float grain_read(const Head *h, double pos)
{
    if (pos < h->lo)
        pos = h->lo;
    else if (pos > h->hi - 1)
        pos = h->hi - 1;
    return hermite(h->b->data, h->b->len, pos);
}

/* where near at, from lo to hi, a new grain runs on from the old one with the least of a seam: the best match, within
 * 10 ms, of the next 11 ms of the old one (every 8th sample: about 9000 multiplies, every 40 ms a head) */
static double grain_match(const Head *h, double at, double lo, double hi)
{
    enum { N = 64 };
    const float *d = h->b->data;
    float want[N];
    int off[N], reach = (int)(0.010f * sr), best = 0;
    double room = (h->rr > 0 ? h->hi - 1 - at : at - h->lo) / fabs(h->rr) / (N - 1), every = room < 8 ? room : 8;
    for (int i = 0; i < N; i++) {
        off[i] = (int)(h->rr * every * i);
        want[i] = grain_read(h, h->g0 + off[i]);
    }
    int last = off[N - 1];
    if (lo < h->lo - last)
        lo = h->lo - last;
    if (hi > h->hi - 1 - last)
        hi = h->hi - 1 - last;
    float top = 0.f;
    for (int step = 8, from = -reach, to = reach; step; step = step == 8 ? 2 : step == 2 ? 1 : 0) {
        for (int k = from; k <= to; k += step) {
            int p = (int)at + k;
            if (k && (p < lo || p > hi))
                continue;
            float dot = 0.f, own = 1e-9f;
            for (int i = 0; i < N; i++) {
                float x = d[p + off[i]];
                dot += x * want[i];
                own += x * x;
            }
            float score = dot > 0.f ? dot * dot / own : 0.f;
            if (score > top)
                top = score, best = k;
        }
        from = best - step + 1, to = best + step - 1;
    }
    return at + best;
}

/* the next grain, inside the slice for as long as it is heard: what comes after the slice is another hit */
static void grain_next(Head *h)
{
    h->ph -= 1.f;
    h->g0 = h->g1;
    double at = h->pos + h->inc; /* (the sample after this one) */
    double len = h->rr * fmin(2.0 / h->dph, (h->end - at) / h->inc - 1.0);
    double lo = h->lo + (len < 0 ? -len : 0), hi = h->hi - 1 - (len > 0 ? len : 0);
    at = at > hi ? hi : at < lo ? lo : at;
    h->g1 = h->smooth ? grain_match(h, at, lo, hi) : at;
}

static void head_stretch(Head *h, double pitch, int grain, int lo, int hi)
{
    h->stretch = 1;
    h->smooth = grain == GRAIN_SMOOTH;
    h->lo = lo, h->hi = hi;
    h->rr = h->inc < 0 ? -pitch : pitch;
    double hop = grain_ms[clampi(grain, 0, NGRAIN - 1)] * 0.001 * sr, most = (hi - lo - 1) / pitch * 0.5;
    if (hop > most) /* a short slice, or a high pitch: smaller grains */
        hop = most;
    h->dph = 1.f / (float)(hop < 16 ? 16 : hop);
    h->ph = 0.f;
    h->g0 = h->g1 = h->pos; /* the hit itself is played as it is */
}

static inline float stretch_tick(Head *h, double pm)
{
    float w = h->ph * h->ph * (3.f - 2.f * h->ph);
    float x = grain_read(h, h->g0) * (1.f - w) + grain_read(h, h->g1) * w;
    h->g0 += h->rr * pm, h->g1 += h->rr * pm;
    h->ph += h->dph;
    if (h->ph >= 1.f)
        grain_next(h);
    return x;
}

typedef struct {
    Head h[2]; /* the hit, and the previous one fading out under it */
    Svf flt;
    float hold, hold_ph;
    Comp comp;
    int walk;
    uint8_t deck[MAX_SLICES], deck_n; /* SHUF: the order the RANGE is dealt out in */
    /* ratchets */
    int rat_left, rat_cd, rat_int, rat_slice, rat_rev;
    float rat_semis, rat_vel;
    float env;             /* the filter's envelope, falling from each hit's loudness */
    double pm;             /* the LFO on the pitch: how much faster it plays, 1 none */
    float lev, pan;        /* and on the level and the pan, followed within 2 ms */
    float lev_to, pan_to;
} BrkCh;

static BrkCh brk[NBRK];

/* ---------------------------------------------------------------- MOTION (after HI5's) */

#define MOD_N 16 /* samples between looks: here, and the LFOs' */
static double mod_pos; /* the LFOs' and the modulators' place in the song in 16ths, going on while it is stopped */
static double mv_sec;  /* for the rates in Hz */
static float mv_pk[NV]; /* each channel's loudest since the last look, before its level: what FOLLOW follows */
static float mv_env[NV][NMOVE], mv_out[NV][NMOVE]; /* FOLLOW's envelope; the value, with a step's edge rounded off */
static int mv_p[NV][NP];   /* a moving channel's settings as they stand, never the song's own */
static float mv_f[NV][NP]; /* and between whole numbers, for what glides */

static int move_on(int v) { return song.pat.mv[v][0].target || song.pat.mv[v][1].target; }
static int moves(int v, int t) { return song.pat.mv[v][0].target == t || song.pat.mv[v][1].target == t; }

static float move_now(int v, int k, double pos)
{
    const Mover *m = &song.pat.mv[v][k];
    return m->shape >= SH_FOLLOW ? mv_env[v][k] : move_shape(m, move_cycles(m, pos, mv_sec));
}

/* what the channel's modulators add to a setting of the mix */
static float move_add(int v, int target, const float *x)
{
    float a = 0.f;
    for (int k = 0; k < NMOVE; k++)
        if (song.pat.mv[v][k].target == target)
            a += x[k] * song.pat.mv[v][k].depth;
    return a;
}

/* LEVEL's factor on the fader */
static float move_level(int v)
{
    float at = (float)song.vol[v], add = move_add(v, TG_LEVEL, mv_out[v]);
    if (at <= 0.f || add == 0.f)
        return 1.f;
    float r = clampf(at + add, 0.f, 100.f) / at;
    return r * r;
}

/* channel v's settings with its modulators at x[], into mv_p and mv_f */
static void move_params(int v, const float *x)
{
    int n = nparam(v);
    for (int p = 0; p < n; p++)
        mv_f[v][p] = (float)(mv_p[v][p] = song.pat.param[v][p]);
    for (int k = 0; k < NMOVE; k++) {
        const Mover *m = &song.pat.mv[v][k];
        int p = m->target - TG_PARAM;
        if (p < 0 || p >= n)
            continue;
        int lo = param_min(v, p), hi = param_max(v, p);
        if (v < NBRK && p == B_RANGE) {
            int all = range_of(v, RANGE_ALL);
            hi = all > 16 ? all : 16;
            if (mv_p[v][p] > hi)
                mv_f[v][p] = (float)hi;
        }
        else if (v == V_BASS && p == S_LEN) {
            if (mv_p[v][p] >= hi) /* HOLD holds */
                continue;
            hi--;
        }
        mv_f[v][p] = clampf(mv_f[v][p] + x[k] * m->depth / 100.f * (float)(lo < 0 ? hi : hi - lo), (float)lo, (float)hi);
        mv_p[v][p] = (int)lrintf(mv_f[v][p]);
    }
}

/* the settings a hit on channel v is struck with, now: the song's, or as its modulators have them */
static const int *hit_params(int v)
{
    if (!move_on(v))
        return song.pat.param[v];
    float x[NMOVE];
    double pos = live.playing ? engine_position() : mod_pos;
    for (int k = 0; k < NMOVE; k++)
        x[k] = song.pat.mv[v][k].target ? move_now(v, k, pos) : 0.f;
    move_params(v, x);
    return mv_p[v];
}

/* every MOD_N samples: the modulators on. What goes on moving follows mv_out */
static void move_tick(void)
{
    mv_sec += MOD_N / (double)sr;
    for (int v = 0; v < NV; v++) {
        for (int k = 0; k < NMOVE; k++) {
            const Mover *m = &song.pat.mv[v][k];
            if (!m->target) {
                live.move_out[v][k] = mv_out[v][k] = mv_env[v][k] = 0.f;
                continue;
            }
            if (m->shape >= SH_FOLLOW)
                mv_env[v][k] = fmaxf(fminf(1.f, mv_pk[m->shape - SH_FOLLOW]), mv_env[v][k] * expf(-MOD_N / (sr * move_release(m))));
            float x = move_now(v, k, mod_pos);
            mv_out[v][k] += (x - mv_out[v][k]) * (move_stepped(m) || m->shape >= SH_FOLLOW ? 0.2f : 1.f);
            live.move_out[v][k] = mv_out[v][k];
        }
    }
    memset(mv_pk, 0, sizeof mv_pk);
}
static float sps; /* samples per 16th */

static void head_release(Head *h)
{
    if (h->on && h->rel >= 1.f)
        h->rel = 0.999f;
}

/* CHOP: each break channel's input, mono and untrimmed, kept in a ring (RING_N frames, over 20 s at 48 kHz: two
 * bars at the slowest tempo, and the latency); in_w the frame being written. chop_bar0 is the ring's frame where
 * the bar before the one playing starts (set at each step), in_lat how late the input is */
#define RING_N (1 << 20)
#define RING_M (RING_N - 1)
static float ring[NBRK][RING_N]; /* 16 MB, touched as it is written */
static long in_w;
static double chop_bar0;
static int in_lat;
void engine_set_input_latency(int frames) { in_lat = frames < 0 ? 0 : frames; }

static inline float ring_read(const float *d, double pos)
{
    double fl = floor(pos);
    long i = (long)fl;
    float f = (float)(pos - fl);
    float xm = d[(i - 1) & RING_M], x0 = d[i & RING_M], x1 = d[(i + 1) & RING_M], x2 = d[(i + 2) & RING_M];
    float c1 = 0.5f * (x1 - xm);
    float c2 = xm - 2.5f * x0 + 2.f * x1 - 0.5f * x2;
    float c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
    return ((c3 * f + c2) * f + c1) * f + x0;
}

/* an input head's gain now, without its velocity (where a new opening takes over from it) */
static float in_env(const Head *h)
{
    if (!h->on || h->in != HEAD_LIVE)
        return 0.f;
    double remain = h->end - h->pos;
    float g = h->att < 1.f ? h->att : 1.f;
    float tail = (float)(remain / (0.003 * sr));
    if (tail < 1.f)
        g *= tail > 0.f ? tail : 0.f;
    if (h->env)
        g *= head_env_gain(h, remain);
    return g * (h->rel < 1.f ? h->rel : 1.f);
}

/* GATE: the input opens for len output samples, shaped by the channel's ATTACK and RELEASE as a slice is.
 * With no ATTACK, an opening still open hands over to the new one, which starts from its gain, rather than
 * both playing the same input at once (a bump); otherwise, and under a slice still sounding, the old one
 * fades under the new as under a new slice */
static void in_open(BrkCh *c, double len, float vel, const int *P)
{
    Head n = {0};
    n.on = 1;
    n.in = HEAD_LIVE;
    n.vel = vel;
    n.rel = 1.f;
    n.inc = 1.0;
    n.end = len < 32 ? 32 : len;
    n.att = 0.2f;
    head_env(&n, P);
    if (c->h[0].on && c->h[0].in == HEAD_LIVE && !(n.env && n.env_a > 0.f)) {
        float from = in_env(&c->h[0]) * c->h[0].vel / (vel > 1e-6f ? vel : 1e-6f);
        if (from > n.att)
            n.att = from > 1.f ? 1.f : from;
        if (c->h[1].on && c->h[1].in == HEAD_LIVE)
            c->h[1].on = 0;
    }
    else {
        c->h[1] = c->h[0];
        head_release(&c->h[1]);
    }
    c->h[0] = n;
}

/* ------------------------------------------------- the hits as MIDI notes
 * (song.notes_out). The audio thread queues each hit the sequencer plays (its pattern, ghosts, rolls, fills,
 * the remix: not MIDI notes coming in, nor an audition) with the engine's position, and the note off when the
 * channel's note lets go: a break's after a 16th or at its next hit, the bass's after its LENGTH or at its next
 * note. midi.c sends them as that position is heard. One writer (the audio thread), one reader */
#define NOTEOQ 512
static NoteOut noteoq[NOTEOQ];
static volatile unsigned noteo_w, noteo_r;
static int out_ok; /* the hit playing now is the sequencer's: it goes out as a note */
static struct {
    int note;     /* the note channel v holds out, or -1 */
    uint8_t status;
    double off;   /* when it lets go */
} out_held[NV] = {{-1, 0, 0}, {-1, 0, 0}, {-1, 0, 0}, {-1, 0, 0}, {-1, 0, 0}};

static void note_push(double pos, int status, int note, int vel)
{
    if (noteo_w - noteo_r >= NOTEOQ)
        return; /* nobody is taking them */
    noteoq[noteo_w % NOTEOQ] = (NoteOut){pos, (uint8_t)status, (uint8_t)clampi(note, 0, 127), (uint8_t)clampi(vel, 0, 127)};
    __sync_synchronize();
    noteo_w++;
}

int engine_take_note_out(NoteOut *ev)
{
    if (noteo_r == noteo_w)
        return 0;
    __sync_synchronize();
    *ev = noteoq[noteo_r % NOTEOQ];
    __sync_synchronize();
    noteo_r++;
    return 1;
}

/* channel v's note lets go at pos (if it holds one) */
static void note_release(int v, double pos)
{
    if (out_held[v].note < 0)
        return;
    note_push(pos, out_held[v].status, out_held[v].note, 0);
    out_held[v].note = -1;
}

/* the notes due to let go by pos (each block's end), or all of them (stopping) */
static void notes_release_due(double pos, int all)
{
    for (int v = 0; v < NV; v++)
        if (out_held[v].note >= 0 && (all || out_held[v].off <= pos))
            note_release(v, all && out_held[v].off > pos ? pos : out_held[v].off);
}

/* a hit out as a note: channel v (V_BASS: note is its pitch; a break: the slice), for len 16ths */
static void note_out(int v, int note, float vel, double len)
{
    if (!out_ok || song.notes_out == NOTES_OFF || song.notes_out >= NNOTES || !live.playing)
        return;
    double now = engine_position();
    note_release(v, now);
    int status = 0x90 | v;
    if (v < NBRK) {
        const Bank *b = chan_bank(v);
        if (song.notes_out == NOTES_GM) {
            int t = b && note < b->nslices ? b->tag[note] : 0;
            status = 0x99, note = t & TAG_KICK ? 36 : t & TAG_SNARE ? 38 : 42;
        }
        else
            note = 36 + note % 92; /* as engine_note takes them in, 36 (C1) the first slice */
    }
    int v127 = (int)lroundf(vel * 127.f);
    note_push(now, status, note, v127 < 1 ? 1 : v127);
    out_held[v].note = note, out_held[v].status = (uint8_t)status, out_held[v].off = now + len;
}

static void brk_play_ex(int v, int slice, int rev, float semis, float vel, int grid)
{
    BrkCh *c = &brk[v];
    const Bank *b = chan_bank(v);
    if (!b || b->nslices < 1)
        return;
    if (song.choke[v]) /* its choke group: the others' hits let go (and their rolls stop) */
        for (int w = 0; w < NBRK; w++)
            if (w != v && song.choke[w] == song.choke[v]) {
                head_release(&brk[w].h[0]);
                head_release(&brk[w].h[1]);
                brk[w].rat_left = 0;
            }
    slice = ((slice % b->nslices) + b->nslices) % b->nslices;
    note_out(v, slice, vel, 1.0);
    const int *P = hit_params(v);
    int im = song.in_mode[v];
    c->env = vel; /* (with the input through the channel too: the hits play its filter) */
    if (im == IN_THRU) { /* the input plays all the time; the hit plays nothing */
        live.slice[v] = slice;
        return;
    }
    double lo = b->start[slice], hi = grid ? bank_slice_end(b, slice) : b->start[slice + 1];
    double len = (hi - lo) * P[B_LEN] / 100.0;
    if (len < 32)
        len = 32;
    double pitch = pow(2.0, semis / 12.0), rate = P[B_FIT] == FIT_STRETCH ? 1.0 : pitch;
    if (P[B_FIT])
        rate *= song.bpm / b->bpm;
    int gate = clampi(P[B_GATE], 0, NGATE - 1);
    if (im == IN_GATED) { /* as long as the slice would have played, GATE capping it the same way */
        double out = len / rate;
        if (gate && out > sps * gate_steps[gate])
            out = sps * gate_steps[gate];
        in_open(c, out, vel, P);
        live.slice[v] = slice;
        return;
    }
    if (im == IN_CHOP) { /* a 16th of the bar before, from the ring, as a slice of a loop at the tempo */
        c->h[1] = c->h[0];
        head_release(&c->h[1]);
        Head *h = &c->h[0];
        int k = ((slice % 16) + 16) % 16;
        double clo = chop_bar0 + in_lat + k * (double)sps, clen = sps * P[B_LEN] / 100.0, crate = pow(2.0, semis / 12.0);
        if (clen < 32)
            clen = 32;
        *h = (Head){.on = 1, .in = HEAD_RING, .slice = k, .vel = vel, .rel = 1.f};
        if (rev)
            h->pos = clo + clen - 1, h->inc = -crate, h->end = clo, h->att = 0.f;
        else
            h->pos = clo, h->inc = crate, h->end = clo + clen, h->att = 0.2f;
        if (gate && (h->end - h->pos) / h->inc > sps * gate_steps[gate])
            h->end = h->pos + sps * gate_steps[gate] * h->inc;
        head_env(h, P);
        live.slice[v] = k;
        return;
    }
    /* the old hit fades under the new one rather than clicking off */
    c->h[1] = c->h[0];
    head_release(&c->h[1]);
    Head *h = &c->h[0];
    h->in = h->stretch = 0;
    h->on = 1;
    h->b = b;
    h->slice = slice;
    h->vel = vel;
    h->rel = 1.f;
    if (rev) {
        h->pos = lo + len - 1;
        h->inc = -rate;
        h->end = lo;
        h->att = 0.f; /* a reversed slice swells in from its tail */
    }
    else {
        h->pos = lo;
        h->inc = rate;
        h->end = lo + len;
        h->att = 0.2f;
    }
    if (gate) { /* GATE: at most so many 16ths of output */
        double most = sps * gate_steps[gate] * h->inc;
        if ((h->end - h->pos) / h->inc > sps * gate_steps[gate])
            h->end = h->pos + most;
    }
    if (P[B_FIT] == FIT_STRETCH)
        head_stretch(h, pitch, P[B_GRAIN], b->start[slice], grid ? (int)hi : b->start[slice + 1]);
    head_env(h, P);
    live.slice[v] = slice;
}

double brk_shape(int v, int slice, float *atk, float *rel)
{
    const Bank *b = chan_bank(v);
    const int *P = song.pat.param[v];
    *atk = *rel = 0.f;
    if (!b || b->nslices < 1)
        return 0.0;
    slice = clampi(slice, 0, b->nslices - 1);
    double len = (b->start[slice + 1] - b->start[slice]) * P[B_LEN] / 100.0;
    if (len < 32)
        len = 32;
    double rate = (P[B_FIT] == FIT_STRETCH ? 1.0 : pow(2.0, P[B_PITCH] / 12.0)) * (P[B_FIT] ? song.bpm / b->bpm : 1.0);
    int gate = clampi(P[B_GATE], 0, NGATE - 1);
    double most = sr * 15.0 / song.bpm * gate_steps[gate] * rate;
    if (gate && len > most)
        len = most;
    float a = P[B_ATK] / 100.f, r = P[B_REL] / 100.f;
    if (a + r > 1.f) {
        float k = 1.f / (a + r);
        a *= k;
        r *= k;
    }
    *atk = a, *rel = r;
    return len;
}

static void brk_play(int v, int slice, int rev, float semis, float vel)
{
    brk_play_ex(v, slice, rev, semis, vel, 0);
}

static int brk_pick(int v, int step)
{
    const int *P = hit_params(v);
    const Bank *b = chan_bank(v);
    int n = b ? b->nslices : 1, r = range_of(v, P[B_RANGE]);
    switch (P[B_MODE]) {
    case MODE_WALK: return P[B_SLICE] + (brk[v].walk++ % r);
    case MODE_GRID: return song.in_mode[v] == IN_CHOP ? step % 16 : b ? bank_slice_at(b, step) : 0;
    case MODE_RAND: return P[B_SLICE] + (int)(frand() * r) % (r < n ? r : n);
    case MODE_BACK: return P[B_SLICE] + r - 1 - brk[v].walk++ % r;
    case MODE_BOUNCE: {
        int per = r > 1 ? 2 * r - 2 : 1, k = brk[v].walk++ % per;
        return P[B_SLICE] + (k < r ? k : per - k);
    }
    case MODE_SHUF: { /* a deck of the RANGE, dealt out and shuffled again when it is all played */
        int k = brk[v].walk++ % r;
        uint8_t *d = brk[v].deck;
        if (!k || brk[v].deck_n != r) {
            int last = brk[v].deck_n == r ? d[r - 1] : -1;
            for (int i = 0; i < r; i++)
                d[i] = (uint8_t)i;
            for (int i = r - 1; i > 0; i--) {
                int j = (int)(frand() * (float)(i + 1)) % (i + 1);
                uint8_t t = d[i];
                d[i] = d[j], d[j] = t;
            }
            if (r > 1 && d[0] == last) { /* never the same slice twice running across decks */
                uint8_t t = d[0];
                d[0] = d[1], d[1] = t;
            }
            brk[v].deck_n = r;
        }
        return P[B_SLICE] + d[k];
    }
    case MODE_BEAT: return P[B_SLICE] + (step < 0 ? 0 : step >> 2) % r;
    case MODE_KIT: {
        int i = step & 15, tag = i == 0 || i == 8 ? TAG_KICK : i == 4 || i == 12 ? TAG_SNARE : TAG_HAT;
        int c = b ? bank_count_tag(b, tag) : 0;
        if (c < 1)
            return P[B_SLICE];
        int sl = bank_find_tag(b, tag, (step < 0 ? 0 : step >> 4) % c);
        return sl < 0 ? P[B_SLICE] : sl;
    }
    default: return P[B_SLICE];
    }
}

static float step_gain = 1.f; /* BREATH's dynamics for the step playing (engine_step_gain) */

/* when the step playing is, in twelfths of a 16th (HALF's: where in the pattern), and between two 16ths, which twelfth */
static int hit_t, hit_sub;
/* how long a step of lane v is, no longer than a 16th: what its rolls fit in */
static double lane_len(int v)
{
    int n = rate_num(&song.pat, v);
    return n > 8 ? sps * 8.0 / n : sps;
}

/* the ACC cell: 1 on its steps, 1 - depth off them; 1 everywhere while it is off or has no hits */
static float acc_gain(int v)
{
    const Cell *a = &song.pat.acc[v];
    int d = song.pat.acc_depth[v];
    if (!a->on || a->hits < 1 || d <= 0)
        return 1.f;
    return cell_hit(&song.pat, v, ROW_ACC, lane_floor(&song.pat, v, hit_t)) ? 1.f : 1.f - clampi(d, 0, 100) / 100.f;
}

/* each cell's chance (PROB): a hit left out skip % of the time, from a generator of its own so the
 * others' (RAND, ALT's RAND) run as before */
static uint32_t prng = 0x6a09e667u;
static int chance(int v, int flags)
{
    for (int r = 0; r < NROW; r++) {
        int k = song.pat.skip[v][r];
        if (!(flags >> r & 1) || k <= 0)
            continue;
        prng ^= prng << 13, prng ^= prng >> 17, prng ^= prng << 5;
        if ((int)(prng % 100u) < k)
            flags &= ~(1 << r);
    }
    return flags;
}

static int force_rev; /* the REVERSE remix: this hit reversed */
/* a step lane's locks on the hit playing (lock_at): the slice (-1 none) and the semitones (LOCK_PITCH0 + , 0 none) */
static int lk_slice = -1, lk_pitch;

/* the HIT step's bit on step lane v at its own step s when that step is set, else -1 */
static int lock_at(int v, int s)
{
    if (!song.pat.step_seq[v] || !song.pat.cell[v][ROW_HIT].on || !cell_hit(&song.pat, v, ROW_HIT, s))
        return -1;
    return cell_step_bit(&song.pat, v, ROW_HIT, s);
}
static float dub_vel[64]; /* the DUB remix's snare echoes due, by step (mod 64) */
/* a step's condition: whether it plays on the lane's step s (the lane's pass counted from the start) */
const char *const cond_names[NCOND] = {"ALWAYS", "1:2", "2:2", "1:3", "2:3", "3:3", "1:4", "2:4", "3:4", "4:4",
                                       "FILL", "NOT FILL", "FIRST", "NOT FIRST"};
static int cond_ok(int v, int s, int fill, int c)
{
    int n = clampi(song.pat.cell[v][ROW_HIT].steps, 1, MAX_STEPS), pass = (s < 0 ? 0 : s) / n;
    switch (c) {
    case COND_1OF2: return pass % 2 == 0;
    case COND_2OF2: return pass % 2 == 1;
    case COND_1OF3: return pass % 3 == 0;
    case COND_2OF3: return pass % 3 == 1;
    case COND_3OF3: return pass % 3 == 2;
    case COND_1OF4: return pass % 4 == 0;
    case COND_2OF4: return pass % 4 == 1;
    case COND_3OF4: return pass % 4 == 2;
    case COND_4OF4: return pass % 4 == 3;
    case COND_FILL: return fill;
    case COND_NOFILL: return !fill;
    case COND_FIRST: return pass == 0;
    case COND_NOTFIRST: return pass > 0;
    }
    return 1;
}
static int lk_roll, lk_alt = -1; /* a step's own roll count and ALT action (0 / -1: the lane's) */

/* ENERGY (live.energy, the PERFORM page): a hit on break or bass channel v at step s. Below 0 the 16ths go first,
 * then the 8th offbeats (the beats stay), the ALT from a quarter down and the ROLL from half; the bass keeps its
 * beats only at the very bottom. Above 0 the breaks' hits roll more. The same every four bars, never random */
static int energy_flags(int v, int s, int flags)
{
    float e = live.energy;
    int i = s & 15;
    float h = groove_hash(v, i, 0x7f4a7c15u ^ (unsigned)(s >> 4 & 3) * 0x3c6ef372u ^ (unsigned)hit_sub * 0x9e3779b1u);
    if (hit_sub)
        i |= 1; /* between the 16ths: with those between the 8ths, the first to go */
    if (e < 0.f) {
        float a = -e;
        if (a > 0.25f)
            flags &= ~TRIG_ALT;
        if (a > 0.5f)
            flags &= ~TRIG_ROLL;
        if (v == V_BASS)
            return a > 0.85f && (i & 3) ? 0 : flags;
        if (!(i & 3))
            return flags;
        return h < ((i & 1) ? a * 1.4f : (a - 0.3f) * 1.4f) ? 0 : flags;
    }
    if (v < NBRK && (flags & TRIG_HIT) && (i & 3) && !hit_sub && h < e * 0.4f)
        flags |= TRIG_ROLL;
    return flags;
}
/* and the ghost notes: above 0 as many as the energy (or the groove's, if more), below fewer, none from half */
static float ghost_at(int v, int step, float g, int fill);
static float energy_ghost(int v, int s, float g, float gv)
{
    float e = live.energy;
    if (e < 0.f)
        return e < -0.5f ? 0.f : gv * (1.f + 2.f * e);
    if (v >= NBRK || fabsf(g) >= e * 0.8f)
        return gv;
    return ghost_at(v, s, e * 0.8f, (s >> 4 & 3) == 3 && (s & 15) >= 8);
}
static void brk_trigger(int v, int flags, int step)
{
    BrkCh *c = &brk[v];
    const int *P = hit_params(v);
    const Bank *b = chan_bank(v);
    if (!b)
        return;
    int slice = brk_pick(v, step), rev = 0;
    float semis = (float)P[B_PITCH];
    if (lk_slice >= 0)
        slice = lk_slice;
    if (lk_pitch)
        semis += (float)(lk_pitch - LOCK_PITCH0);
    if (flags & TRIG_ALT) {
        switch (lk_alt >= 0 ? lk_alt : P[B_ALT]) {
        case ALT_REV: rev = 1; break;
        case ALT_OCTUP: semis += 12.f; break;
        case ALT_OCTDN: semis -= 12.f; break;
        case ALT_NEXT: slice++; break;
        case ALT_RAND: slice = (int)(frand() * b->nslices); break;
        case ALT_STOP:
            head_release(&c->h[0]);
            head_release(&c->h[1]);
            c->rat_left = 0;
            live.trig_count[v]++;
            return;
        }
    }
    /* GRID with a plain hit lets the slice that is already playing run on
     * when no new one starts on this step, so a full HIT cell plays the
     * break straight */
    slice = ((slice % b->nslices) + b->nslices) % b->nslices;
    int grid = P[B_MODE] == MODE_GRID;
    if (grid && flags == TRIG_HIT && c->h[0].on && c->h[0].rel >= 1.f && c->h[0].b == b && c->h[0].inc > 0 &&
        (c->h[0].slice == slice || !bank_slice_exact(b, step)))
        return;
    float vel = (flags & TRIG_ROLL ? 0.7f : 1.f) * step_gain * acc_gain(v);
    if (force_rev)
        rev = !rev, grid = 0;
    brk_play_ex(v, slice, rev, semis, vel, grid);
    c->rat_left = 0;
    if (flags & TRIG_ROLL) {
        int r = lk_roll ? lk_roll : roll_counts[clampi(P[B_ROLL], 0, 4)];
        c->rat_left = r - 1;
        c->rat_int = (int)(lane_len(v) / r);
        if (c->rat_int < 32)
            c->rat_int = 32;
        c->rat_cd = c->rat_int;
        c->rat_slice = slice;
        c->rat_rev = rev;
        c->rat_semis = semis;
        c->rat_vel = vel;
    }
    live.trig_count[v]++;
}

/* a ghost note: the slice the channel last played, quiet and at most a 16th
 * long. Not over a ratchet, nor over a GRID channel's break running on. */
static void brk_ghost(int v, float vel)
{
    BrkCh *c = &brk[v];
    const int *P = hit_params(v);
    if (!chan_bank(v) || c->rat_left > 0 || (P[B_MODE] == MODE_GRID && c->h[0].on && c->h[0].rel >= 1.f))
        return;
    brk_play_ex(v, live.slice[v], 0, (float)P[B_PITCH], vel * step_gain, 0);
    Head *h = &c->h[0];
    if (h->on && h->end - h->pos > sps * h->inc) {
        h->end = h->pos + sps * h->inc;
        head_env(h, P);
    }
    live.trig_count[v]++;
}

/* one sample of a head: a slice, an opening of the live input (lx, the channel's this frame, trimmed) or a slice
 * of its ring (rg, trimmed by trim), its pitch moved by pm (the LFO's; 1 none); its gain in *g_out (DUCK dips the input by it, GMIX opens it) */
static inline float head_tick(Head *h, float lx, const float *rg, float trim, double pm, float *g_out)
{
    if (!h->on)
        return 0.f;
    const Bank *b = h->b;
    double remain = (h->end - h->pos) / h->inc; /* output samples left */
    float x;
    if (h->in == HEAD_LIVE) {
        if (remain <= 0.0) {
            h->on = 0;
            return 0.f;
        }
        x = lx;
        pm = 1.0;
    }
    else if (h->in == HEAD_RING) {
        if (remain <= 0.0) {
            h->on = 0;
            return 0.f;
        }
        x = ring_read(rg, h->pos) * trim;
    }
    else {
        if (remain <= 0.0 || h->pos < 0 || h->pos >= b->len) {
            h->on = 0;
            return 0.f;
        }
        if (h->stretch) {
            x = stretch_tick(h, pm);
            pm = 1.0; /* (its time goes on as it was) */
        }
        else
            x = hermite(b->data, b->len, h->pos);
    }
    h->pos += h->inc * pm;
    float g = h->vel;
    float tail = (float)(remain / (0.003 * sr)); /* 3 ms fade at the slice end */
    if (tail < 1.f)
        g *= tail;
    if (h->env)
        g *= head_env_gain(h, remain);
    if (h->att < 1.f) {
        g *= h->att;
        h->att += h->inc > 0 ? 1.f / (0.0005f * sr) : 1.f / (0.004f * sr);
    }
    if (h->rel < 1.f) {
        g *= h->rel;
        h->rel *= 0.9965f; /* ~3 ms at 48 kHz */
        if (h->rel < 1e-3f)
            h->on = 0;
    }
    *g_out = g;
    return x * g;
}

/* the LFOs and the filters they and the envelopes move, every MOD_N samples (mod_n) */
#define ENV_OCT 6.f /* how far ENV and the LFO move a filter at their most, in octaves */
#define LFO_OCT 3.f
static unsigned mod_n;

/* -1..1 */
static float lfo_at(int shape, int rate)
{
    double c = mod_pos / lfo_steps[clampi(rate, 0, NLFO - 1)], n = floor(c);
    float p = (float)(c - n);
    switch (shape) {
    case SHAPE_TRI: return p < 0.25f ? 4.f * p : p < 0.75f ? 2.f - 4.f * p : 4.f * p - 4.f;
    case SHAPE_SAW: return 1.f - 2.f * p;
    case SHAPE_SQUARE: return p < 0.5f ? 1.f : -1.f;
    case SHAPE_RANDOM: { /* one a cycle, the same at the same place in the song */
        uint32_t h = (uint32_t)(int64_t)n * 0x9e3779b1u + 0x7f4a7c15u;
        h = (h ^ (h >> 15)) * 0x85ebca6bu;
        h ^= h >> 13;
        return (h & 0xffff) / 32767.5f - 1.f;
    }
    default: return sinf(2.f * (float)M_PI * p);
    }
}

/* --------------------------------------------------------------- bass */

typedef struct {
    int gate;
    long gate_left;     /* samples until the note lets go, -1 for HOLD */
    float env;
    float lf, lf_target, glide_k; /* frequency in log2 Hz */
    double ph[3];
    float pitch_env, fenv; /* the 808's, and the filter's */
    double spos, srate;
    const BassSample *smp;
    float lfo, wob;     /* GROWL's own growl; the wobble now, -1 .. 1 */
    double ph2[3];      /* OSC 2 */
    Svf flt, low, f1, f2;
    int riff_pos;
    int rat_left, rat_cd, rat_int;
    int rat_note;
    float soft; /* how much softer the note plays: an unaccented hit (ACC), 0 otherwise */
} BassV;

static BassV bass;

static float note_hz(int note) { return 440.f * powf(2.f, (note - 69) / 12.f); }

static void bass_note(int note, int legato_ok, int slide)
{
    const int *P = hit_params(V_BASS);
    float hz = note_hz(note);
    float lt = log2f(hz);
    float glide_ms = slide ? 120.f : P[S_GLIDE] * 1.5f;
    int legato = legato_ok && bass.gate && bass.env > 0.05f && glide_ms > 0.f;
    bass.lf_target = lt;
    if (legato)
        bass.glide_k = 1.f - expf(-1.f / (glide_ms * 0.001f * sr));
    else {
        bass.lf = lt;
        bass.glide_k = 1.f;
        bass.pitch_env = 1.f;
        bass.fenv = 1.f - bass.soft;
    }
    int w = P[S_WAVE];
    if (w >= NWAVE_SYNTH && w - NWAVE_SYNTH < nbass) {
        const BassSample *s = &bass_smp[w - NWAVE_SYNTH];
        if (!legato || bass.smp != s) {
            bass.smp = s;
            bass.spos = 0.0;
        }
    }
    else
        bass.smp = NULL;
    bass.gate = 1;
    bass.gate_left = P[S_LEN] >= 17 ? -1 : (long)(P[S_LEN] * sps);
    live.note = note;
    note_out(V_BASS, note, 1.f - bass.soft, P[S_LEN] >= 17 ? 1e9 : P[S_LEN]);
}

static float acc_gain(int v);

/* the bass's note out stops: a rest */
static void bass_rest(void)
{
    bass.gate = 0;
    bass.rat_left = 0;
    note_release(V_BASS, live.playing ? engine_position() : 0.0);
    live.trig_count[V_BASS]++;
}

static void bass_trigger(int flags)
{
    const int *P = hit_params(V_BASS);
    int off = riff_note(P[S_RIFF], bass.riff_pos);
    bass.riff_pos++;
    if (lk_pitch) /* a step's own note, from the root (the riff's note, or rest, left out) */
        off = lk_pitch - LOCK_PITCH0;
    if (off == RIFF_REST) { /* a rest in the USER riff */
        bass_rest();
        return;
    }
    int note = 12 * (P[S_OCT] + 1) + P[S_ROOT] + off;
    bass.soft = 1.f - acc_gain(V_BASS);
    int slide = 0;
    if (flags & TRIG_ALT) {
        switch (lk_alt >= 0 ? lk_alt : P[S_ALT]) {
        case BALT_OCTUP: note += 12; break;
        case BALT_FIFTH: note += 7; break;
        case BALT_OCTDN: note -= 12; break;
        case BALT_SLIDE: slide = 1; break;
        case BALT_REST: bass_rest(); return;
        }
    }
    if (note < 12)
        note += 12;
    bass_note(note, 1, slide);
    bass.rat_left = 0;
    if (flags & TRIG_ROLL) {
        int r = lk_roll ? lk_roll : roll_counts[clampi(P[S_ROLL], 0, 4)];
        bass.rat_left = r - 1;
        bass.rat_int = (int)(lane_len(V_BASS) / r);
        if (bass.rat_int < 32)
            bass.rat_int = 32;
        bass.rat_cd = bass.rat_int;
        bass.rat_note = note;
        if (P[S_LEN] < 17)
            bass.gate_left = bass.rat_int * 3 / 4;
    }
    live.trig_count[V_BASS]++;
}

static inline float polyblep(double t, double dt)
{
    if (t < dt) {
        t /= dt;
        return (float)(t + t - t * t - 1.0);
    }
    if (t > 1.0 - dt) {
        t = (t - 1.0) / dt;
        return (float)(t * t + t + t + 1.0);
    }
    return 0.f;
}

static inline float saw(double *ph, double dt)
{
    float y = (float)(2.0 * *ph - 1.0) - polyblep(*ph, dt);
    *ph += dt;
    if (*ph >= 1.0)
        *ph -= 1.0;
    return y;
}

static inline float sine_ph(double *ph, double dt)
{
    float y = sinf(2.f * (float)M_PI * (float)*ph);
    *ph += dt;
    if (*ph >= 1.0)
        *ph -= 1.0;
    return y;
}

typedef struct {
    SvfK flt;
    float width, drive, drive_norm, att_k, rel_k, lfo_inc, env_k;
    int osc2_same; /* OSC 2 in tune with the first, on the same note */
    float osc2, formant, g2; /* OSC 2's pitch over the first's (0: none); how much of the mouth, its 2nd formant's gain */
    SvfK low, f1, f2;
    float wob_k;
    int wave, mod, steps;
} BassK;

/* the wobble's rate now: WOBBLE's, or this beat's of STEPS */
static int bass_rate(const float *P)
{
    int s = clampi((int)P[S_STEPS], 0, NBSTEPS - 1);
    if (!s)
        return (int)P[S_WOBBLE];
    int64_t beat = (int64_t)floor(mod_pos / 4.0);
    if (s < NBSTEPS - 1)
        return steps_rate[s - 1][beat & 3];
    uint32_t h = (uint32_t)beat * 0x9e3779b1u + 0x3c6ef372u; /* the same at the same place in the song */
    h = (h ^ (h >> 15)) * 0x85ebca6bu;
    return LFO_1_4 + (int)((h ^ (h >> 13)) % (NLFO - LFO_1_4));
}

/* the mouth at x (0 OO .. 1 EE): its two formants, slid by ear between the vowels */
static void bass_mouth(BassK *k, float x)
{
    static const float f[5][2] = {{300, 700}, {450, 850}, {700, 1150}, {480, 1750}, {290, 2250}};
    x = clampf(x, 0.f, 1.f) * 4.f;
    k->g2 = 6.f + 5.f * fmaxf(0.f, x - 1.f); /* the higher it goes, the less a bass has there to ring */
    int i = x >= 4.f ? 3 : (int)x;
    x -= (float)i;
    k->f1 = svf_coef(f[i][0] * powf(f[i + 1][0] / f[i][0], x), 5.f);
    k->f2 = svf_coef(f[i][1] * powf(f[i + 1][1] / f[i][1], x), 8.f);
}

/* every MOD_N samples: its filter where its envelope and wobble have it */
static void bass_mod(BassK *k, const float *P)
{
    float w = lfo_at(clampi((int)P[S_SHAPE], 0, NSHAPE - 1), bass_rate(P));
    bass.wob = P[S_SHAPE] ? bass.wob + (w - bass.wob) * k->wob_k : w; /* (a square's edges rounded: no clicks) */
    if (k->formant > 0.f)
        bass_mouth(k, P[S_VOWEL] / 100.f + 0.5f * P[S_TALK] / 100.f * bass.wob);
    float oct = P[S_CUT] / 100.f * 7.5f + bass.fenv * P[S_ENV] / 100.f * ENV_OCT;
    if (P[S_DEPTH])
        oct += P[S_DEPTH] / 100.f * LFO_OCT * bass.wob;
    k->flt = svf_coef(40.f * exp2f(clampf(oct, -1.f, 8.8f)), 0.6f + P[S_RES] * 0.08f);
}

float engine_bass_wobble(void) { return bass.wob; } /* (for the tests) */

/* one oscillator of the bass: a synth wave at dt cycles a sample. pe the 808's pitch envelope, idx GROWL's FM */
static inline float bass_osc(const BassK *k, double *ph, double dt, float pe, float idx)
{
    float x;
    switch (k->wave) {
    case WAVE_SUB:
        x = sine_ph(&ph[0], dt);
        return x + k->width * 0.35f * sinf(4.f * (float)M_PI * (float)ph[0]);
    case WAVE_REESE: {
        double d = k->width * 0.012;
        x = 0.5f * saw(&ph[0], dt * (1.0 + d)) + 0.5f * saw(&ph[1], dt * (1.0 - d));
        return x + 0.6f * sine_ph(&ph[2], dt);
    }
    case WAVE_808: return softclip(sine_ph(&ph[0], dt * (1.0 + 1.5 * pe * pe)) * (1.5f + 2.f * k->width));
    default: { /* GROWL */
        float m = sine_ph(&ph[1], dt * 2.0);
        double p = ph[0] + idx * m / (2.0 * M_PI);
        ph[0] += dt;
        if (ph[0] >= 1.0)
            ph[0] -= 1.0;
        return sinf(2.f * (float)M_PI * (float)p);
    }
    }
}

static inline float bass_tick(const BassK *k)
{
    /* envelope: 2 ms attack, 40 ms release (808 and samples ring out longer) */
    if (bass.gate && bass.gate_left >= 0 && --bass.gate_left < 0)
        bass.gate = 0;
    float target = bass.gate ? 1.f : 0.f;
    bass.env += (target - bass.env) * (bass.gate ? k->att_k : k->rel_k);
    if (bass.env < 1e-4f && !bass.gate)
        return 0.f;
    bass.lf += (bass.lf_target - bass.lf) * bass.glide_k;
    float hz = exp2f(bass.lf);
    double dt = hz / sr;
    float x;
    if (k->wave < NWAVE_SYNTH) {
        float pe = bass.pitch_env, idx = 0.f;
        if (k->wave == WAVE_808)
            bass.pitch_env *= 0.9993f;
        else if (k->wave == WAVE_GROWL) { /* its growl: 1/8s of its own, or STEPS' */
            bass.lfo += k->lfo_inc;
            if (bass.lfo >= 1.f)
                bass.lfo -= 1.f;
            idx = 0.5f + 4.f * k->width * (0.5f + 0.5f * (k->steps ? bass.wob : sinf(2.f * (float)M_PI * bass.lfo)));
        }
        x = bass_osc(k, bass.ph, dt, pe, idx);
        if (k->osc2_same) /* in tune, they'd stay as far apart as they happened to be, half cancelled: drawn together */
            for (int i = 0; i < 3; i++) {
                double d = bass.ph[i] - bass.ph2[i];
                bass.ph2[i] += 0.001 * (d - floor(d + 0.5));
                bass.ph2[i] -= floor(bass.ph2[i]);
            }
        if (k->osc2 > 0.f) /* (never as loud as the first, so the two can't cancel) */
            x = 0.65f * x + 0.45f * bass_osc(k, bass.ph2, dt * k->osc2, pe, idx);
    }
    else {
        const BassSample *s = bass.smp;
        if (!s || bass.spos >= s->len - 1) {
            bass.gate = 0;
            bass.env = 0.f;
            return 0.f;
        }
        float root = s->root_hz > 0.f ? s->root_hz : 55.f;
        x = hermite(s->data, s->len, bass.spos);
        bass.spos += hz / root;
    }
    x = svf_tick(&bass.flt, &k->flt, x, NULL);
    if (k->formant > 0.f) { /* the lows go round the mouth, so the weight stays */
        float m = svf_tick(&bass.low, &k->low, x, NULL) + 4.f * svf_band(&bass.f1, &k->f1, x) + k->g2 * svf_band(&bass.f2, &k->f2, x);
        x += (m - x) * k->formant;
    }
    x = softclip(x * k->drive) * k->drive_norm;
    return x * bass.env * 0.5f * (1.f - bass.soft);
}

/* ---------------------------------------------------------------- reverb */

#define NCOMB 4
static const int comb_len[NCOMB] = {1116, 1188, 1277, 1356};
static const int ap_len[2] = {556, 441};
typedef struct {
    float *buf;
    int n, i;
    float z;
} Line;
static Line combs[2][NCOMB], aps[2][2];

static void line_init(Line *l, int n)
{
    l->n = n;
    l->i = 0;
    l->z = 0.f;
    free(l->buf);
    l->buf = calloc(n, sizeof(float));
}

static inline float comb_tick(Line *l, float x, float fb, float damp)
{
    float y = l->buf[l->i];
    l->z = y + (l->z - y) * damp;
    l->buf[l->i] = x + l->z * fb;
    if (++l->i >= l->n)
        l->i = 0;
    return y;
}

static inline float ap_tick(Line *l, float x)
{
    float y = l->buf[l->i];
    l->buf[l->i] = x + y * 0.5f;
    if (++l->i >= l->n)
        l->i = 0;
    return y - x;
}

/* ------------------------------------------------------ punch-in effects */

#define RB_BITS 18
#define RB_N (1 << RB_BITS)
#define RB_MASK (RB_N - 1)
static float rbL[RB_N], rbR[RB_N];
static uint32_t wpos, step_wpos;
static int fx_cur = -1;
static uint32_t fx_anchor;
static double fx_t, fx_speed;
static float fx_mix;
static int fx_kind = -1;
static double fx_stop; /* the tape stop's wind-down, in frames */

static void fx_begin(int fx)
{
    fx_kind = fx;
    fx_t = 0.0;
    fx_speed = 1.0;
    switch (fx) {
    case FX_REPEAT8:
    case FX_REPEAT16:
        /* loop the beat from the last step line; reading starts where the
         * live signal is, so the effect enters without a jump */
        fx_anchor = step_wpos;
        fx_t = (double)((wpos - step_wpos) & RB_MASK);
        break;
    default: fx_anchor = wpos; break;
    }
    fx_stop = sps * 4.0; /* a beat */
    if (fx == FX_TAPESTOP && live.tape > 0 && live.fx < 0)
        fx_stop = sps * live.tape; /* the TAPE fill's: to its bar line */
}

static inline void fx_read(float *L, float *R)
{
    uint32_t p;
    switch (fx_kind) {
    case FX_REPEAT8:
    case FX_REPEAT16: {
        double len = sps * (fx_kind == FX_REPEAT8 ? 2.0 : 1.0);
        double t = fmod(fx_t, len);
        p = (fx_anchor + (uint32_t)t) & RB_MASK;
        fx_t += 1.0;
        /* short fades at the loop seam */
        float e = (float)fminf((float)t, (float)(len - t)) / (0.002f * sr);
        float g = e < 1.f ? e : 1.f;
        *L = rbL[p] * g;
        *R = rbR[p] * g;
        return;
    }
    case FX_REVERSE:
        p = (fx_anchor - (uint32_t)fx_t) & RB_MASK;
        fx_t += 1.0;
        if (fx_t > RB_N - sr)
            fx_t = 0.0;
        *L = rbL[p];
        *R = rbR[p];
        return;
    case FX_TAPESTOP: {
        double stop = fx_stop;
        p = (fx_anchor + (uint32_t)fx_t) & RB_MASK;
        uint32_t p2 = (p + 1) & RB_MASK;
        float f = (float)(fx_t - floor(fx_t));
        *L = (rbL[p] + (rbL[p2] - rbL[p]) * f) * (float)fx_speed;
        *R = (rbR[p] + (rbR[p2] - rbR[p]) * f) * (float)fx_speed;
        fx_t += fx_speed;
        fx_speed -= 1.0 / stop;
        if (fx_speed < 0.0)
            fx_speed = 0.0;
        return;
    }
    }
    *L = *R = 0.f;
}

/* --------------------------------------------------------------- transport */

static double step_phase, sync_rate = 1.0;
static int fired_hi = -1; /* the furthest step fire_step has done the bar line's work for */
static int next_step;
static float meter_acc[NV + 1];
static Comp glue;
static Svf sweep[2];
static float sweep_cut = 1.f; /* 1 = open */
static SvfK sweep_k;

static const int switch_16ths[NSWITCH] = {4, 8, 16, 32, 64};
static const char *const switch_names[NSWITCH] = {"BEAT", "1/2 BAR", "BAR", "2 BARS", "4 BARS"};
int switch_steps(int div) { return switch_16ths[clampi(div, 0, NSWITCH - 1)]; }
const char *switch_name(int div) { return switch_names[clampi(div, 0, NSWITCH - 1)]; }

Pattern *song_slot(Song *s, int i) { return i < NSLOT_V4 ? &s->slot[i] : &s->slot_more[i - NSLOT_V4]; }
uint8_t *song_slot_used(Song *s, int i) { return i < NSLOT_V4 ? &s->slot_used[i] : &s->slot_more_used[i - NSLOT_V4]; }

/* what a slot keeps with its pattern: its kept groove, its feel (swing, breath) and its channels' IN */
static void slot_feel_in(int i)
{
    song.groove_lock = song.slot_groove[i][0], song.groove_ghost = song.slot_groove[i][1];
    song.swing = song.slot_feel[i][0], song.breath = song.slot_feel[i][1];
    memcpy(song.in_mode, song.slot_in[i], sizeof song.in_mode);
}
static void slot_feel_out(int i)
{
    song.slot_groove[i][0] = song.groove_lock, song.slot_groove[i][1] = song.groove_ghost;
    song.slot_feel[i][0] = song.swing, song.slot_feel[i][1] = song.breath;
    memcpy(song.slot_in[i], song.in_mode, sizeof song.in_mode);
}

static void pattern_load_now(int i)
{
    song.pat = *song_slot(&song, i);
    slot_feel_in(i);
    song_clamp();
    live.cur_slot = i;
    live.dd = live.dd_due = 0; /* a slot whole: no double drop */
    live.pat_gen++;
}

static void song_switch_in(const Song *s);

/* The fill's shapes over the bar's 16ths, as a drummer plays a funky fill
 * rather than a roll: beats 1 and 2 a lighter lead-in (a fill started there
 * plays it), beats 3 and 4 the fill itself. K kick, S snare, g a ghost snare,
 * f a flammed snare (a grace note just before), r a 32nd pair on the snare
 * (the one shape with anything like a roll), . nothing: the space counts too. */
static const char *const fill_shapes[] = {
    /* 1 e & a 2 e & a 3 e & a 4 e & a */
    "K.g.S..g" "S.gS.gS.", /* syncopated snares on the and and the a */
    "K..gS.g." "K.S.KS.S", /* kick and snare answering each other */
    "K.g.Sg.g" "gSg.SgS.", /* ghosts around the snares */
    "K...S..g" "..S..S.S", /* space, then the snare pushing into the one */
    "K.g.S.gg" "f.gS.gfK", /* flams, and a kick picking up the one */
    "K..KS.g." "S.gSK.SK", /* the amen's turn, kick pickups */
    "K.g.S.gS" "K.gS.gfS", /* a kick, then ghosts into a flam */
    "Kg.gS..g" "g.SgS.Sr", /* a short 32nd pair at the very end */
};
#define NFILL ((int)(sizeof fill_shapes / sizeof fill_shapes[0]))
_Static_assert(NFILL == NFILL_SHAPE, "the FILL pop-up's SHAPE counts the shapes");
const char *engine_fill_shape(int i) { return fill_shapes[clampi(i, 0, NFILL - 1)]; }
int engine_fill_shapes(void) { return NFILL; }

/* the break channel playing a slice tagged tag (preferring BRK2 for the
 * snare, BRK1 for the kick), not muted and not running the break in GRID;
 * else -1 */
static int fill_channel(int tag, int skip)
{
    int first = -1;
    for (int k = 0; k < NBRK; k++) {
        int v = tag == TAG_SNARE ? (k + 1) % NBRK : k;
        const Bank *b = chan_bank(v);
        const int *P = song.pat.param[v];
        if (v == skip || !b || b->nslices < 1 || song.pat.mute[v] || !song.pat.cell[v][ROW_HIT].on ||
            P[B_MODE] == MODE_GRID)
            continue;
        if (b->tag[clampi(P[B_SLICE], 0, b->nslices - 1)] & tag)
            return v;
        if (first < 0)
            first = v;
    }
    return tag == TAG_SNARE ? first : -1;
}

/* one hit of the fill on channel v: its own slice when that is the kind
 * wanted, else the first slice of its break with the tag. A flam is a quiet
 * grace note with the hit 25 ms after it; a pair, two 32nds. */
static void brk_fill_hit(int v, int tag, float vel, int flam, int pair)
{
    BrkCh *c = &brk[v];
    const int *P = song.pat.param[v];
    const Bank *b = chan_bank(v);
    if (!b || b->nslices < 1)
        return;
    int slice = clampi(P[B_SLICE], 0, b->nslices - 1);
    if (!(b->tag[slice] & tag) && bank_find_tag(b, tag, 0) >= 0)
        slice = bank_find_tag(b, tag, 0);
    float semis = (float)hit_params(v)[B_PITCH];
    brk_play_ex(v, slice, 0, semis, flam ? 0.3f : vel, 0);
    c->rat_left = flam || pair;
    if (c->rat_left) {
        c->rat_int = flam ? (int)(0.025f * sr) : (int)(sps / 2);
        if (c->rat_int < 32)
            c->rat_int = 32;
        c->rat_cd = c->rat_int;
        c->rat_slice = slice;
        c->rat_rev = 0;
        c->rat_semis = semis;
        c->rat_vel = flam ? 1.f : vel; /* the ratchet nudges it toward 1 */
    }
    live.trig_count[v]++;
}

/* step s of a fill: its shape's hit, if any, on the snare or kick channel. A two-bar fill plays the lead-in
 * (beats 1 and 2) through its first bar, the shape whole in its second */
static void fill_step(int s)
{
    int i = s < live.fill_to - 16 ? s & 7 : s & 15;
    char ch = fill_shapes[clampi(live.fill_shape, 0, NFILL - 1)][i];
    int sv = live.fill_snare, kv = live.fill_kick >= 0 ? live.fill_kick : live.fill_snare;
    float h = groove_hash(sv, s & 15, 0x3c6ef372u ^ (unsigned)live.fill_shape); /* a drummer's unevenness */
    switch (ch) {
    case 'K': brk_fill_hit(kv, TAG_KICK, 0.9f + 0.1f * h, 0, 0); break;
    case 'S': brk_fill_hit(sv, TAG_SNARE, 0.84f + 0.16f * h, 0, 0); break;
    case 'g': brk_fill_hit(sv, TAG_SNARE, 0.24f + 0.08f * h, 0, 0); break;
    case 'f': brk_fill_hit(sv, TAG_SNARE, 1.f, 1, 0); break;
    case 'r': brk_fill_hit(sv, TAG_SNARE, 0.75f, 0, 1); break;
    }
}

/* The remix: the pattern as it is, its snare channel played the way a
 * drummer would on a second pass. Kept tasteful: at most two flams (likelier
 * on the backbeat), three ghost notes on the e and the a next to a hit, and
 * sometimes one short roll, on the last hit before the bar line or as a
 * pickup into it. Only plain hits change; rolls and ALT steps play as set. */
static int plain_hit(int v, int s) { return groove_flags(v, s) == TRIG_HIT; }

/* the most flams or ghosts in this bar: as set, and one or two more in a turnaround (none set, none) */
static int remix_most(int set, int max) { return set > 0 && set + live.remix_turn < max ? set + live.remix_turn : set > 0 && live.remix_turn ? max : set; }

/* 1 when the remix played step s on its channel itself (flags: the pattern's) */
static int remix_play(int v, int s, int flags)
{
    BrkCh *c = &brk[v];
    const int *P = song.pat.param[v];
    const Bank *b = chan_bank(v);
    if (!b || b->nslices < 1 || song.pat.mute[v] || P[B_MODE] == MODE_GRID || c->rat_left > 0)
        return 0;
    if (hit_sub || (!flags && lane_trip(v))) /* between the 16ths, and around triplets, as the pattern has it */
        return 0;
    int i = s & 15;
    unsigned seed = (unsigned)live.remix_seed;
    float h = groove_hash(v, i, seed), h2 = groove_hash(v, i, seed ^ 0x7f4a7c15u);
    float semis = (float)hit_params(v)[B_PITCH];
    if (s == live.remix_roll && (flags == TRIG_HIT || !flags)) {
        /* three 48ths swelling into the hit, or softer as a pickup */
        int slice = flags ? ((brk_pick(v, s) % b->nslices) + b->nslices) % b->nslices : live.slice[v];
        float vel = (flags ? 0.55f : 0.32f) * step_gain;
        brk_play(v, slice, 0, semis, vel);
        c->rat_left = 2;
        c->rat_int = (int)(sps / 3);
        if (c->rat_int < 32)
            c->rat_int = 32;
        c->rat_cd = c->rat_int;
        c->rat_slice = slice, c->rat_rev = 0, c->rat_semis = semis;
        c->rat_vel = vel;
        live.trig_count[v]++;
        return 1;
    }
    if (flags == TRIG_HIT) {
        float p = ((i == 4 || i == 12) ? 0.45f : (i & 1) ? 0.1f : 0.22f) * (1.f + 0.4f * live.remix_turn);
        if (live.remix_flams >= remix_most(REMIX_FLAMS_DEF + song.remix_flams, REMIX_FLAMS_MAX) || h >= p)
            return 0;
        /* a flam: a quiet grace note, the hit 25 ms after it */
        int slice = ((brk_pick(v, s) % b->nslices) + b->nslices) % b->nslices;
        float vel = step_gain;
        brk_play(v, slice, 0, semis, 0.28f);
        c->rat_left = 1;
        c->rat_int = (int)(0.025f * sr);
        c->rat_cd = c->rat_int;
        c->rat_slice = slice, c->rat_rev = 0, c->rat_semis = semis;
        c->rat_vel = (vel - 0.35f) / 0.65f; /* the ratchet nudges it toward 1 */
        live.remix_flams++;
        live.trig_count[v]++;
        return 1;
    }
    if (!flags && (i & 1) && live.remix_ghosts < remix_most(REMIX_GHOSTS_DEF + song.remix_ghosts, REMIX_GHOSTS_MAX) && (plain_hit(v, s - 1) || plain_hit(v, s + 1)) &&
        s + 1 != live.remix_roll && h < 0.42f + 0.15f * live.remix_turn) {
        brk_ghost(v, 0.18f + 0.1f * h2);
        live.remix_ghosts++;
        return 1;
    }
    return 0;
}

/* SWING (0..25: 50% to 75%) delays the 16ths between the 8ths, up to half a
 * 16th; BREATH (0..100) leans every hit but the beats a little late, more
 * on some than others (the same every bar), up to 6% of a 16th */
static int defer_s = -1, defer_fill; /* defer_fill: play_step's mode */
static double defer_cd;
enum { STEP_PLAIN, STEP_FILL, STEP_REMIX };
/* what step s plays as: the fill's or the remix's (where they're armed), or the pattern */
static int step_mode(int s)
{
    return live.fill_to > 0 && s >= live.fill_from && s < live.fill_to       ? STEP_FILL
           : live.remix_to > 0 && s >= live.remix_from && s < live.remix_to ? STEP_REMIX
                                                                             : STEP_PLAIN;
}
uint32_t engine_step_rgb(int s)
{
    int m = step_mode(s);
    return m == STEP_FILL ? fill_style_rgb(live.fill_style) : m == STEP_REMIX ? remix_style_rgb(live.remix_style) : 0;
}
static void play_step(int s, int mode);

static double step_delay(int s)
{
    int i = s & 15;
    double d = 0.0;
    if (i & 1)
        d += song.swing / 50.0 * sps;
    if (song.breath && (i & 3))
        d += song.breath / 100.0 * 0.06 * sps * groove_hash(7, i, 0x510e527fu);
    return d;
}

/* BREATH's dynamics: the beats as they are, the 8th offbeats a little softer,
 * the 16ths between softer still, and each four bars swelling into the
 * fourth; 1 everywhere at 0 */
float engine_step_gain(int s)
{
    if (!song.breath)
        return 1.f;
    float b = song.breath / 100.f;
    int i = s & 15, bar = s >> 4 & 3;
    float g = (i & 3) == 0 ? 1.f : (i & 1) == 0 ? 1.f - 0.15f * b : 1.f - 0.32f * b;
    return g * (1.f - 0.12f * b * (3 - bar) / 3.f);
}

/* ------- the chain: slots played in turn, each for its bars, switching in at a bar line */
static int chain_next = -1; /* the entry chain_jump asked for, or -1 */
static void chain_end_bar(int s);

void chain_jump(int k)
{
    song.chain_on = 1;
    chain_next = k >= 0 && k < song.chain_n ? k : -1;
    live.chain_pos = -1; /* from the next bar line */
    live.queued_slot = -1;
}

/* a chain entry's tempo on its way: from glide_from to glide_to over the 16ths of glide_len, glide_at of them gone */
static float glide_from, glide_to;
static int glide_len, glide_at;

float chain_entry_bpm(int k)
{
    int b = k >= 0 && k < NCHAIN ? song.chain_bpm[k] : 0;
    if (b < 40)
        return 0.f; /* KEEP */
    return song.half_time ? fmaxf(40.f, roundf(b * 5.f) / 10.f) : (float)clampi(b, 40, 250);
}

static void chain_tempo(int k)
{
    float to = chain_entry_bpm(k);
    if (to <= 0.f)
        return; /* KEEP */
    if (song.chain_ramp[k] == CHANGE_GLIDE)
        glide_from = song.bpm, glide_to = to, glide_len = 16, glide_at = 0;
    else
        song.bpm = to, glide_len = 0;
}

/* each 16th: the glide one step on (the last puts it there) */
static void glide_step(void)
{
    if (glide_len <= 0)
        return;
    glide_at++;
    song.bpm = glide_from + (glide_to - glide_from) * (float)glide_at / (float)glide_len;
    if (glide_at >= glide_len)
        song.bpm = glide_to, glide_len = 0;
}

/* CHAIN REC (engine_chain_rec): the entries so far, kept aside until it ends (then the chain, one edit to undo) */
enum { CR_OFF, CR_ARMED, CR_REC };
static int cr_state, cr_n, cr_from, cr_scene;
static uint8_t cr_slot[NCHAIN], cr_bars[NCHAIN], cr_sc[NCHAIN];
static void cr_close(int at) /* the entry open ends at step at (whole bars, 16 at most each: longer, it repeats) */
{
    int bars = (at - cr_from + 8) / 16;
    if (bars < 1)
        bars = 1;
    int sl = cr_slot[cr_n], sc = cr_sc[cr_n];
    while (bars > 0 && cr_n < NCHAIN) {
        cr_slot[cr_n] = (uint8_t)sl, cr_sc[cr_n] = (uint8_t)sc;
        cr_bars[cr_n++] = (uint8_t)(bars > 16 ? 16 : bars);
        bars -= 16;
    }
}
static void cr_finish(void);
static void cr_open(int at, int slot, int scene)
{
    if (cr_n >= NCHAIN) { /* full: what it has is the chain */
        cr_finish();
        cr_state = CR_OFF;
        return;
    }
    cr_from = at, cr_slot[cr_n] = (uint8_t)slot, cr_sc[cr_n] = (uint8_t)(scene + 1);
}
/* a chain entry's fields, each an array of NCHAIN: every one an entry has, so an edit moves them all */
static uint8_t *const chain_cols[] = {song.chain_slot, song.chain_bars, song.chain_end,
                                      song.chain_bpm,  song.chain_ramp, song.chain_scene};
#define NCHAIN_COLS ((int)(sizeof chain_cols / sizeof chain_cols[0]))

void chain_clear_entry(int k)
{
    if (k < 0 || k >= NCHAIN)
        return;
    for (int c = 0; c < NCHAIN_COLS; c++)
        chain_cols[c][k] = 0; /* (CHAIN_END_NONE, KEEP, CHANGE_JUMP, no scene) */
    song.chain_bars[k] = 4;
}

void chain_remove(int k)
{
    int n = clampi(song.chain_n, 0, NCHAIN);
    if (k < 0 || k >= n)
        return;
    for (int c = 0; c < NCHAIN_COLS; c++)
        memmove(&chain_cols[c][k], &chain_cols[c][k + 1], (size_t)(n - k - 1));
    chain_clear_entry(n - 1);
    song.chain_n = (uint8_t)--n;
    if (live.chain_pos > k)
        live.chain_pos--; /* the same entry plays on */
    else if (live.chain_pos == k)
        live.chain_pos = k - 1, live.chain_left = 1; /* the one that followed it, at the next bar line */
    if (chain_next > k)
        chain_next--; /* the entry asked for, where it is now */
    else if (chain_next == k && k >= n)
        chain_next = -1; /* it was the last: from the top */
    if (!n)
        song.chain_on = 0, live.chain_pos = -1, chain_next = -1;
}

static void cr_finish(void)
{
    if (!cr_n)
        return;
    for (int k = cr_n; k < NCHAIN; k++) /* (what an earlier CHAIN REC left past the entries) */
        cr_slot[k] = cr_bars[k] = cr_sc[k] = 0;
    memcpy(song.chain_slot, cr_slot, sizeof cr_slot);
    memcpy(song.chain_bars, cr_bars, sizeof cr_bars);
    memcpy(song.chain_scene, cr_sc, sizeof cr_sc);
    memset(song.chain_end, 0, sizeof song.chain_end);
    memset(song.chain_bpm, 0, sizeof song.chain_bpm);
    memset(song.chain_ramp, 0, sizeof song.chain_ramp);
    song.chain_n = (uint8_t)cr_n;
    song.chain_on = 1;
    live.chain_pos = -1;
    chain_next = 0; /* from the first entry at the next bar line */
}
void engine_chain_rec(int on, int scene)
{
    if (on && cr_state == CR_OFF) {
        cr_state = CR_ARMED, cr_n = 0, cr_scene = scene;
        song.chain_on = 0; /* (the slots played make it, not the chain) */
        return;
    }
    if (!on && cr_state != CR_OFF) {
        if (cr_state == CR_REC) {
            int s = live.playing ? live.step + 1 : live.step;
            cr_close(((s - cr_from) + 15) / 16 * 16 + cr_from); /* to the bar line it is in */
            cr_finish();
        }
        cr_state = CR_OFF;
    }
}
void engine_chain_rec_scene(int scene)
{
    cr_scene = scene;
    if (cr_state != CR_REC)
        return;
    int at = cr_from + ((live.step - cr_from + 8) / 16) * 16; /* the nearest bar line */
    if (at <= cr_from) {
        cr_sc[cr_n] = (uint8_t)(scene + 1);
        return;
    }
    int sl = cr_slot[cr_n];
    cr_close(at);
    cr_open(at, sl, scene);
}
int engine_chain_rec_state(int *entries)
{
    if (entries)
        *entries = cr_n;
    return cr_state;
}
/* a slot loaded while CHAIN REC records: one more entry from step s */
static void cr_slot_loaded(int s, int slot)
{
    if (cr_state != CR_REC)
        return;
    if (s <= cr_from) {
        cr_slot[cr_n] = (uint8_t)slot;
        return;
    }
    cr_close(s);
    cr_open(s, slot, cr_scene);
}

/* chain entry k starts (its pattern in already): its tempo, its mute scene on, and it's the one playing (the chain's
 * bar line, or the journey in CHAIN order) */
static void chain_entry_in(int k)
{
    chain_tempo(k);
    int sc = song.chain_scene[k];
    if (sc >= 1 && sc <= NSCENE && song.scene_used[sc - 1]) {
        memcpy(song.pat.mute, song.scene_mute[sc - 1], NV);
        memcpy(song.solo, song.scene_solo[sc - 1], NV);
    }
    live.chain_pos = k;
}

static void chain_bar(void)
{
    int n = clampi(song.chain_n, 0, NCHAIN);
    if (!n)
        return;
    if (chain_next < 0 && live.chain_pos >= 0 && live.chain_pos < n && --live.chain_left > 0)
        return;
    int k = chain_next >= 0 ? chain_next : live.chain_pos < 0 || live.chain_pos >= n ? 0 : (live.chain_pos + 1) % n;
    chain_next = -1;
    live.chain_left = clampi(song.chain_bars[k], 1, 16);
    int sl = song.chain_slot[k];
    if (sl < NSLOT && *song_slot_used(&song, sl))
        pattern_load_now(sl); /* an empty slot: the pattern plays on */
    live.queued_slot = -1;
    chain_entry_in(k);
}


/* ------- the PERFORM page: the anchor, the journey and the mutes on the beat */
const char *jr_bars_name(int i)
{
    static const char *const n[NJR_BARS] = {"4 BARS", "2 BARS", "8 BARS", "16 BARS"};
    return n[clampi(i, 0, NJR_BARS - 1)];
}
int jr_bars_n(int i)
{
    static const int n[NJR_BARS] = {4, 2, 8, 16};
    return n[clampi(i, 0, NJR_BARS - 1)];
}
const char *jr_order_name(int i)
{
    static const char *const n[NJR_ORDER] = {"WALK", "RANDOM", "BOUNCE", "CHAIN"};
    return n[clampi(i, 0, NJR_ORDER - 1)];
}
const char *jr_mix_name(int i)
{
    static const char *const n[NJR_MIX] = {"WHOLE", "BLEND", "SPLICE"};
    return n[clampi(i, 0, NJR_MIX - 1)];
}
const char *jr_fill_name(int i)
{
    static const char *const n[NJR_FILL] = {"AUTO", "SONG'S", "RANDOM", "NONE"};
    return n[clampi(i, 0, NJR_FILL - 1)];
}

/* where the anchor was dropped (and, back at it, where it left): what makes the sound but the mixer's levels */
typedef struct {
    Pattern pat;
    uint8_t solo[NV], in_mode[NBRK];
    int8_t groove_lock, groove_ghost, swing, breath;
    int slot, chain_on, chain_pos;
    float energy;
} Anchor;
static Anchor anc, away;
static void anchor_bar(void);
static void dd_drop(void) { live.dd = live.dd_due = 0; } /* DOUBLE DROP over: what plays is the pattern now */

static void anchor_take(Anchor *a)
{
    a->pat = song.pat;
    memcpy(a->solo, song.solo, NV);
    memcpy(a->in_mode, song.in_mode, NBRK);
    a->groove_lock = song.groove_lock, a->groove_ghost = song.groove_ghost;
    a->swing = song.swing, a->breath = song.breath;
    a->slot = live.cur_slot, a->chain_on = song.chain_on, a->chain_pos = live.chain_pos;
    a->energy = live.energy;
}
static int anchor_same(const Anchor *a)
{
    return !memcmp(&a->pat, &song.pat, sizeof a->pat) && !memcmp(a->solo, song.solo, NV) &&
           a->groove_lock == song.groove_lock && a->groove_ghost == song.groove_ghost && a->swing == song.swing &&
           a->breath == song.breath && a->energy == live.energy;
}
static void anchor_put(const Anchor *a)
{
    song.pat = a->pat;
    memcpy(song.solo, a->solo, NV);
    memcpy(song.in_mode, a->in_mode, NBRK);
    song.groove_lock = a->groove_lock, song.groove_ghost = a->groove_ghost;
    song.swing = a->swing, song.breath = a->breath;
    live.cur_slot = a->slot;
    live.energy = a->energy;
    song.chain_on = (uint8_t)a->chain_on;
    if (a->chain_on)
        chain_next = a->chain_pos >= 0 ? a->chain_pos : 0, live.chain_pos = -1;
    live.journey = 0; /* back home: the journey ends */
    dd_drop();
    live.queued_slot = -1;
    memset(live.mute_due, 0, sizeof live.mute_due);
    song_clamp();
    live.pat_gen++;
}
void engine_anchor_drop(void)
{
    anchor_take(&anc);
    live.anchor = 1, live.away = 0, live.anchor_due = 0;
}
int engine_anchor_back(void)
{
    if (!live.anchor)
        return 0;
    int to_away = live.away && anchor_same(&anc);
    if (!to_away)
        anchor_take(&away);
    live.anchor_due = to_away ? 2 : 1;
    if (!live.playing)
        anchor_bar();
    return 1;
}
static void anchor_bar(void)
{
    if (live.anchor_due == 1) {
        anchor_put(&anc);
        live.away = 1;
    }
    else if (live.anchor_due == 2) {
        anchor_put(&away);
        live.away = 0;
    }
    live.anchor_due = 0;
}

void engine_perf_mute(int v, int on)
{
    if (v < 0 || v >= NV)
        return;
    if (song.perf_beat && live.playing)
        live.mute_due[v] = (int8_t)(on ? 2 : 1);
    else
        song.pat.mute[v] = (uint8_t)(on ? 1 : 0), live.mute_due[v] = 0;
}
static void mutes_due(void)
{
    for (int v = 0; v < NV; v++)
        if (live.mute_due[v])
            song.pat.mute[v] = live.mute_due[v] == 2, live.mute_due[v] = 0;
}

/* JOURNEY: the next pattern, made from the saved slots a bar before it plays (so the fill going into it can be
 * picked by how much it changes), switched in at the bar line */
static Pattern jr_pat;
static int jr_slot, jr_dir = 1, jr_chain = -1, jr_count; /* (live.jr_due: jr_pat made, in at the bar line) */
static unsigned jr_seed = 0x3243f6a8u;
static int jr_rand(int n)
{
    jr_seed = jr_seed * 1664525u + 1013904223u;
    return n > 0 ? (int)((jr_seed >> 8) % (unsigned)n) : 0;
}

/* the next bar line moves the chain to an entry whose slot is saved (as chain_bar does it) */
static int chain_switches(void)
{
    int n = clampi(song.chain_n, 0, NCHAIN);
    if (!n)
        return 0;
    int pos = live.chain_pos;
    if (chain_next < 0 && pos >= 0 && pos < n && live.chain_left > 1)
        return 0;
    int k = chain_next >= 0 ? chain_next : pos < 0 || pos >= n ? 0 : (pos + 1) % n;
    int sl = song.chain_slot[k];
    return sl < NSLOT && *song_slot_used(&song, sl);
}

int engine_change_in(void)
{
    if (!live.playing)
        return -1;
    int s = live.step < 0 ? 0 : live.step, best = -1;
    int to_bar = 16 - (s & 15);
    if (live.anchor_due || live.dd_due || (live.dd && song.dd_bars != DD_NEVER && live.dd_left <= 1) ||
        (live.journey && live.jr_due))
        best = to_bar;
    else if (!live.dd && !live.journey && song.chain_on && chain_switches())
        best = to_bar;
    if (live.queued_song || (live.queued_slot >= 0 && !song.chain_on && !live.journey)) {
        int sw = switch_steps(song.switch_div), t = sw - s % sw;
        best = best < 0 || t < best ? t : best;
    }
    return best;
}

void engine_journey(int on)
{
    live.journey = on ? 1 : 0;
    live.jr_left = 0, live.jr_target = -1, live.jr_fill = -1;
    jr_chain = -1, jr_dir = 1, live.jr_due = 0;
    if (on) {
        live.queued_slot = -1;
        dd_drop();
    }
}

/* channel v of src into dst: its cells, settings, mute, accents, chances, rate, steps and locks (the bass its riff) */
static void chan_copy(Pattern *dst, const Pattern *src, int v)
{
    memcpy(dst->cell[v], src->cell[v], sizeof dst->cell[v]);
    memcpy(dst->param[v], src->param[v], sizeof dst->param[v]);
    dst->mute[v] = src->mute[v];
    dst->acc[v] = src->acc[v];
    memcpy(dst->skip[v], src->skip[v], sizeof dst->skip[v]);
    dst->acc_depth[v] = src->acc_depth[v];
    memcpy(dst->step_mask[v], src->step_mask[v], sizeof dst->step_mask[v]);
    dst->step_seq[v] = src->step_seq[v];
    dst->rate[v] = src->rate[v];
    memcpy(dst->lock[v], src->lock[v], sizeof dst->lock[v]);
    memcpy(dst->mv[v], src->mv[v], sizeof dst->mv[v]);
    if (v == V_BASS) {
        memcpy(dst->riff, src->riff, sizeof dst->riff);
        dst->riff_n = src->riff_n;
    }
}
static int chan_same(const Pattern *a, const Pattern *b, int v)
{
    Pattern x = *a;
    chan_copy(&x, b, v);
    return !memcmp(&x, a, sizeof x);
}

/* DOUBLE DROP: both slots kept whole here, each channel handed back to its own before they trade, so what was changed
 * on it meanwhile comes round again */
static Pattern dd_mine, dd_theirs;
int engine_double_theirs(int v) { return live.dd && (v == V_BASS) == !live.dd_side; }
static void dd_keep(void)
{
    for (int v = 0; v < NV; v++)
        chan_copy(engine_double_theirs(v) ? &dd_theirs : &dd_mine, &song.pat, v);
}
static void dd_mix(void)
{
    for (int v = 0; v < NV; v++)
        chan_copy(&song.pat, engine_double_theirs(v) ? &dd_theirs : &dd_mine, v);
    live.dd_left = jr_bars_n(song.dd_bars == DD_NEVER ? 0 : song.dd_bars) + !live.playing; /* (START's bar line counts one) */
    live.cur_slot = -1; /* neither slot: B + A mustn't save this over one of them */
    memset(live.mute_due, 0, sizeof live.mute_due);
    live.pat_gen++;
}
static void dd_bar(void)
{
    if (live.dd_due == 1) {
        if (live.dd)
            dd_keep();
        else
            dd_mine = song.pat, live.dd_home = live.cur_slot, live.dd_side = 0;
        dd_theirs = *song_slot(&song, live.dd_next);
        live.dd = 1, live.dd_slot = live.dd_next;
        dd_mix();
    }
    else if (live.dd_due == 2) {
        dd_keep();
        dd_drop();
        song.pat = dd_mine;
        live.cur_slot = live.dd_home;
        memset(live.mute_due, 0, sizeof live.mute_due);
        live.pat_gen++;
    }
    else if (song.dd_bars != DD_NEVER && --live.dd_left <= 0) {
        dd_keep();
        live.dd_side = !live.dd_side;
        dd_mix();
    }
    live.dd_due = 0;
}
int engine_double(int slot)
{
    if (slot >= NSLOT || (slot >= 0 && !*song_slot_used(&song, slot)))
        return 0;
    if (slot < 0) {
        if (!live.dd && !live.dd_due)
            return 0;
        live.dd_due = live.dd ? 2 : 0; /* not in yet: called off */
    }
    else {
        if (live.journey)
            engine_journey(0);
        live.queued_slot = -1;
        live.dd_next = slot;
        live.dd_due = live.dd && slot == live.dd_slot ? 0 : 1; /* on with it already: stay */
    }
    if (live.dd_due && !live.playing)
        dd_bar();
    return 1;
}

/* the slots saved, in order, into out; returns how many */
static int slots_used(int *out)
{
    int n = 0;
    for (int i = 0; i < NSLOT; i++)
        if (*song_slot_used(&song, i))
            out[n++] = i;
    return n;
}

static int jr_next_slot(int cur, int *bars, int *entry)
{
    int used[NSLOT], n = 0;
    *entry = -1;
    if (song.jr_order == JR_ORDER_CHAIN && song.chain_n > 0) {
        int k = jr_chain < 0 ? 0 : (jr_chain + 1) % song.chain_n;
        for (int tries = 0; tries < song.chain_n; tries++, k = (k + 1) % song.chain_n)
            if (song.chain_slot[k] < NSLOT && *song_slot_used(&song, song.chain_slot[k])) {
                *bars = clampi(song.chain_bars[k], 1, 16);
                *entry = k;
                return song.chain_slot[k];
            }
        return -1;
    }
    n = slots_used(used);
    if (!n)
        return -1;
    int at = -1;
    for (int i = 0; i < n; i++)
        if (used[i] == cur)
            at = i;
    switch (song.jr_order) {
    case JR_ORDER_RANDOM: {
        int k = jr_rand(n);
        if (n > 1 && used[k] == cur)
            k = (k + 1 + jr_rand(n - 1)) % n;
        return used[k];
    }
    case JR_ORDER_BOUNCE:
        if (n == 1)
            return used[0];
        if (at < 0)
            return used[0];
        if (at + jr_dir < 0 || at + jr_dir >= n)
            jr_dir = -jr_dir;
        return used[at + jr_dir];
    default: return used[at < 0 ? 0 : (at + 1) % n];
    }
}

/* how far the next pattern is from the one playing: the channels that change (0-5) */
static int jr_changes(const Pattern *next)
{
    int n = 0;
    for (int v = 0; v < NV; v++)
        n += !chan_same(&song.pat, next, v);
    return n;
}

/* the fill into the next one: AUTO by how much changes (a little: the drummer or the chops; more: a roll-up;
 * all of it: the breaks dropping out or the tape stopping, by turns), leaning to the roll-up with the energy up
 * and the drop with it down */
static int jr_fill_style(int changes)
{
    switch (song.jr_fill) {
    case JR_FILL_NONE: return -1;
    case JR_FILL_SONG: return clampi(song.fill_style, 0, NFILL_STYLE - 1);
    case JR_FILL_RANDOM: return jr_rand(NFILL_STYLE);
    }
    if (!changes)
        return -1;
    if (live.energy > 0.5f)
        return FST_ROLL;
    if (live.energy < -0.5f)
        return FST_DROP;
    if (changes <= 2)
        return jr_count & 1 ? FST_CHOPS : FST_DRUM;
    if (changes <= 4)
        return FST_ROLL;
    return jr_count & 1 ? FST_TAPE : FST_DROP;
}

/* the journey's next pattern made (jr_pat, jr_slot, jr_chain, its fill); returns its bars */
static int jr_prepare(void)
{
    int bars = jr_bars_n(song.jr_bars), entry = -1;
    int from = live.jr_target >= 0 ? live.jr_target : live.cur_slot;
    int to = jr_next_slot(from, &bars, &entry);
    jr_slot = -1;
    if (to < 0) { /* nothing saved: the pattern playing, mutated */
        Pattern keep = song.pat;
        char what[96];
        pattern_mutate(jr_seed ^ (unsigned)jr_count * 0x9e3779b9u, what, sizeof what);
        jr_pat = song.pat;
        song.pat = keep;
    }
    else if (song.jr_mix == JR_MIX_WHOLE) {
        jr_pat = *song_slot(&song, to);
        jr_slot = to;
    }
    else if (song.jr_mix == JR_MIX_BLEND) {
        /* one or two of the channels that differ move to the slot; when none do, on to the next slot */
        const Pattern *t = live.jr_target >= 0 ? song_slot(&song, live.jr_target) : NULL;
        int diff[NV], nd = 0;
        if (t)
            for (int v = 0; v < NV; v++)
                if (!chan_same(&song.pat, t, v))
                    diff[nd++] = v;
        if (!nd) {
            live.jr_target = to;
            t = song_slot(&song, to);
            for (int v = 0; v < NV; v++)
                if (!chan_same(&song.pat, t, v))
                    diff[nd++] = v;
        }
        else
            to = live.jr_target;
        jr_pat = song.pat;
        int k = nd > 2 ? 1 + jr_rand(2) : nd;
        for (int i = 0; i < k; i++) {
            int j = i + jr_rand(nd - i), v = diff[j];
            diff[j] = diff[i], diff[i] = v;
            chan_copy(&jr_pat, t, v);
        }
        if (k == nd)
            jr_slot = to; /* there: it is that slot now */
    }
    else { /* SPLICE: each channel from a saved slot of its own, one at least from the one picked */
        int used[NSLOT], n = slots_used(used);
        jr_pat = *song_slot(&song, to);
        for (int v = 0; v < NV; v++)
            if (jr_rand(3))
                chan_copy(&jr_pat, song_slot(&song, used[jr_rand(n)]), v);
    }
    if (song.jr_mix != JR_MIX_BLEND)
        live.jr_target = to;
    jr_chain = entry;
    live.jr_fill = jr_fill_style(jr_changes(&jr_pat));
    jr_count++;
    return bars;
}

static void fill_arm(int from, int one_bar);
static void journey_bar(int s)
{
    if (live.jr_due) {
        if (jr_slot >= 0 && !memcmp(&jr_pat, song_slot(&song, jr_slot), sizeof jr_pat))
            pattern_load_now(jr_slot); /* a slot whole: its groove, feel and IN with it */
        else {
            song.pat = jr_pat;
            song_clamp();
            live.pat_gen++;
            live.cur_slot = jr_slot;
        }
        if (jr_chain >= 0) /* a chain entry: its tempo and scene */
            chain_entry_in(jr_chain);
        live.jr_due = 0;
        live.jr_fill = -1;
    }
    if (live.jr_left <= 0) { /* just on: the pattern playing has its bars first */
        int bars = jr_bars_n(song.jr_bars);
        if (song.jr_order == JR_ORDER_CHAIN && live.chain_pos >= 0 && live.chain_pos < song.chain_n)
            bars = clampi(song.chain_bars[live.chain_pos], 1, 16), jr_chain = live.chain_pos;
        live.jr_left = bars;
    }
    if (live.jr_left == 1) { /* the last bar: the next one made, and the fill into it */
        int next_bars = jr_prepare();
        live.jr_due = 1;
        if (live.jr_fill >= 0) {
            fill_arm(s, 1);
            live.fill_style = live.jr_fill;
        }
        live.jr_left = next_bars + 1; /* (counted down below to the next one's bars) */
    }
    live.jr_left--;
}

/* the bounce (engine_bounce): written by the caller only while IDLE or DONE, then by the audio */
static int16_t *bnc_buf, *bnc_stem[NSTEM]; /* bnc_stem[0] NULL: the mix alone */
static volatile int bnc_state, bnc_stop;
static int bnc_max, bnc_n, bnc_bars, bnc_chain, bnc_left;

void engine_bounce(int16_t *buf, int16_t *const *stems, int max, int bars, int chain)
{
    for (int v = 0; v < NSTEM; v++)
        bnc_stem[v] = stems ? stems[v] : NULL;
    bnc_buf = buf, bnc_max = max, bnc_bars = bars < 1 ? 1 : bars, bnc_chain = chain, bnc_n = 0, bnc_left = bnc_bars;
    bnc_stop = 0;
    __sync_synchronize();
    bnc_state = BNC_ARMED;
}
int engine_bounce_state(int *frames, int *bars_left)
{
    int st = bnc_state;
    __sync_synchronize();
    if (frames)
        *frames = bnc_n;
    if (bars_left)
        *bars_left = st == BNC_ARMED ? bnc_bars : bnc_left;
    return st;
}
void engine_bounce_stop(void) { bnc_stop = 1; }
void engine_bounce_reset(void) { bnc_state = BNC_IDLE; }
int engine_sample_rate(void) { return (int)sr; }

/* at a bar line: the bounce ends after its bars, or starts (the chain's at its first entry, just entered) */
static void bounce_bar(void)
{
    if (bnc_state == BNC_REC && --bnc_left <= 0)
        bnc_state = BNC_DONE;
    if (bnc_state == BNC_ARMED &&
        (!bnc_chain || (song.chain_on && live.chain_pos == 0 && live.chain_left == clampi(song.chain_bars[0], 1, 16)))) {
        bnc_n = 0;
        bnc_left = bnc_bars;
        bnc_state = BNC_REC;
    }
}

static int bass_key; /* (below) */
/* a pad held repeating (engine_pad_repeat): on the grid, from the step after its press (played by the press) */
static volatile int rep_ch = -1, rep_note, rep_rate;
static double rep_last;
void engine_pad_repeat(int ch, int note, int rate)
{
    rep_note = note, rep_rate = clampi(rate, REP_OFF, NREP - 1);
    rep_last = engine_position();
    rep_ch = rate && ch >= 0 && ch < NV ? ch : -1;
}
static void rep_step(int s)
{
    int v = rep_ch, stride = rep_rate == REP_8 ? 2 : 1, two = rep_rate == REP_32;
    if (v < 0 || s % stride || s - rep_last < stride * 0.5)
        return;
    rep_last = s;
    int iv = (int)(sps / 2) < 32 ? 32 : (int)(sps / 2);
    if (v == V_BASS) {
        bass.soft = 0.f;
        bass_note(rep_note, 1, 0);
        bass.gate_left = (int)(sps * stride * (two ? 0.5 : 1.0) * 0.75);
        bass_key = -1; /* (the pad's note off has nothing left to let go) */
        bass.rat_left = 0;
        if (two)
            bass.rat_left = 1, bass.rat_int = bass.rat_cd = iv, bass.rat_note = rep_note;
    }
    else {
        BrkCh *c = &brk[v];
        const Bank *b = chan_bank(v);
        if (!b || b->nslices < 1)
            return;
        int sl = ((rep_note - NOTE_SLICE0) % b->nslices + b->nslices) % b->nslices;
        float semis = (float)hit_params(v)[B_PITCH], vel = 110.f / 127.f;
        brk_play(v, sl, 0, semis, vel);
        c->rat_left = 0;
        if (two)
            c->rat_left = 1, c->rat_int = c->rat_cd = iv, c->rat_slice = sl, c->rat_rev = 0, c->rat_semis = semis,
            c->rat_vel = vel * 0.85f;
    }
    live.trig_count[v]++;
}

static void remix_bar(int from);
static void sub_plan(int s, int mode);

static void fire_step(void)
{
    int s = next_step++;
    /* a step played again after the position went back (engine_set_position): its bar line's work (the switches,
     * the chain's and the journey's bar counts, the bounce) was done the first time */
    int again = s <= fired_hi;
    if (!again)
        fired_hi = s;
    live.step = s;
    chop_bar0 = (double)in_w - ((s % 16 + 16) % 16 + 16) * (double)sps; /* the bar before this one, in the ring */
    step_wpos = wpos;
    if (!again && s % switch_steps(song.switch_div) == 0) {
        if (live.queued_song) {
            song_switch_in(live.queued_song);
            live.queued_song = NULL;
        }
        else if (live.queued_slot >= 0 && !song.chain_on && !live.journey) {
            pattern_load_now(live.queued_slot);
            cr_slot_loaded(s, live.queued_slot);
            live.queued_slot = -1;
        }
    }
    if (!again)
        glide_step();
    if ((s & 3) == 0)
        mutes_due(); /* the PERFORM page's mutes on the beat */
    if (!again && (s & 15) == 0) {
        if (live.anchor_due)
            anchor_bar();
        if (cr_state == CR_ARMED) { /* CHAIN REC from this bar line, with the slot playing */
            cr_state = CR_REC;
            cr_open(s, live.cur_slot >= 0 ? live.cur_slot : 0, cr_scene);
        }
        if (live.dd || live.dd_due)
            dd_bar(); /* (the chain and the journey wait) */
        else if (live.journey)
            journey_bar(s); /* (the chain waits while it plays) */
        else if (song.chain_on) {
            chain_bar();
            chain_end_bar(s);
        }
        if (bnc_state == BNC_ARMED || bnc_state == BNC_REC)
            bounce_bar();
    }
    if (s % 32 == 0)
        bass.riff_pos = 0;
    int mode = step_mode(s);
    if (live.fill_to > 0 && s >= live.fill_to)
        live.fill_to = 0; /* over at the bar line */
    if (live.remix_to > 0 && s >= live.remix_to)
        live.remix_to = 0;
    /* swing and BREATH's lean move the hits a little after the step; the
     * step itself (the transport, the clock, the sync) stays on the grid */
    if (defer_s >= 0)
        play_step(defer_s, defer_fill);
    if ((s & 15) == 0 && live.remix_to > 0 && s > live.remix_from)
        remix_bar(s); /* a longer remix: this bar's own */
    sub_plan(s, mode);
    double late = step_delay(s);
    if (late >= 1.0) {
        defer_s = s, defer_fill = mode, defer_cd = late;
        return;
    }
    play_step(s, mode);
    rep_step(s);
}

/* the break channels the CHOPS fill cuts up: those not playing the kick or the snare, with hits to play
 * (or, with none such, every one with hits) */
static unsigned chops_mask(int snare, int kick)
{
    unsigned m = 0, all = 0;
    for (int v = 0; v < NBRK; v++) {
        if (song.pat.mute[v] || !song.pat.cell[v][ROW_HIT].on || !chan_bank(v))
            continue;
        all |= 1u << v;
        if (v != snare && v != kick)
            m |= 1u << v;
    }
    return m ? m : all;
}

/* a CHOPS fill's step s on break channel v (flags: the pattern's): each hit cut up, reversed, an octave up or
 * down, or stuttered in 16ths of a 16th, as fixed by the step and the fill; on the fill's last beat every 16th
 * plays, the slice it last played climbing into the bar line */
/* (the remix's CHOPS the same, its hits only: to 0, no climb, and seed its own) */
static void chops_step(int v, int s, int flags, int to, unsigned seed)
{
    BrkCh *c = &brk[v];
    const int *P = hit_params(v);
    const Bank *b = chan_bank(v);
    if (!b || b->nslices < 1)
        return;
    int i = s & 15, last = to > 0 && s >= to - 4 && !hit_sub;
    if (!flags && !last)
        return;
    float h = groove_hash(v, i, 0x243f6a88u ^ seed);
    float semis = (float)P[B_PITCH], vel = 0.92f * step_gain;
    int slice = flags ? ((brk_pick(v, s) % b->nslices) + b->nslices) % b->nslices : live.slice[v], rev = 0, stut = 0;
    if (last && !flags) {
        static const float climb[4] = {0.f, 2.f, 5.f, 7.f};
        semis += climb[clampi(s - (to - 4), 0, 3)];
        vel *= 0.8f;
    }
    else if (h < 0.35f)
        rev = 1;
    else if (h < 0.6f)
        semis += 12.f;
    else if (h < 0.75f)
        semis -= 12.f;
    else
        stut = 1;
    brk_play(v, slice, rev, semis, vel);
    c->rat_left = 0;
    if (stut) {
        c->rat_left = 3;
        c->rat_int = (int)(sps / 4) < 32 ? 32 : (int)(sps / 4);
        c->rat_cd = c->rat_int;
        c->rat_slice = slice, c->rat_rev = 0, c->rat_semis = semis, c->rat_vel = vel * 0.8f;
    }
    live.trig_count[v]++;
}

/* a step on its way: what plays it (STEP_*), the fill's and the remix's style, and the lanes each of them takes */
typedef struct {
    int mode, style, rstyle;
    unsigned chops, rchops;  /* the lanes the fill's and the remix's CHOPS cut up, a bit each */
    int drummer;             /* the drummer's fill: the kick and snare lanes are its own */
    int rkeep;                /* the % of the hits the remix's CHOPS leaves as they are */
    int pickup;               /* the remix's snare picks up into the bar line */
    int roll_skip, roll_kick; /* ROLL-UP: the snare lane it plays (a remix's pickup too), the kick it leaves out (-1 none) */
} StepPlay;

static void brk_quiet(int v)
{
    head_release(&brk[v].h[0]);
    head_release(&brk[v].h[1]);
    brk[v].rat_left = 0;
}

/* TAPE: the pattern plays on and the tape winds it down to the bar line (live.tape, the frames' steps) */
static void fill_tape_step(int s)
{
    static const int over[3] = {4, 8, 16};
    int n = over[clampi(song.fill_tape, 0, 2)], len = live.fill_to - live.fill_from;
    if (n > len)
        n = len;
    if (s >= live.fill_to - n)
        live.tape = n;
}

/* ROLL-UP: the snare channel rolls into the one, louder as it goes */
static void fill_roll_step(int s)
{
    int sv = live.fill_snare, len = live.fill_to - live.fill_from;
    float pos = len > 1 ? (float)(s - live.fill_from) / (float)(len - 1) : 1.f;
    int pair = song.fill_roll_rate == 1 || (song.fill_roll_rate == 0 && s >= live.fill_to - 4);
    if (sv >= 0 && !song.pat.mute[sv])
        brk_fill_hit(sv, TAG_SNARE, (0.3f + 0.7f * pos * pos) * step_gain, 0, pair);
}

/* DROP: the breaks drop out to the bar line, the bass plays on */
static void fill_drop_step(int s)
{
    if (s != live.fill_from)
        return;
    for (int v = 0; v < NBRK; v++) {
        brk_quiet(v);
        note_release(v, engine_position());
    }
    if (song.fill_drop_bass)
        bass_rest();
}

/* the drummer leaves the groove: the kick and snare channels play the fill, and a break running in GRID stops to make
 * room for it */
static int drummer_takes(int v)
{
    return v < NBRK && (v == live.fill_snare || v == live.fill_kick || song.pat.param[v][B_MODE] == MODE_GRID);
}
static void fill_drummer_step(int s)
{
    for (int v = 0; v < NBRK; v++)
        if (s == live.fill_from && drummer_takes(v) && v != live.fill_snare && v != live.fill_kick)
            brk_quiet(v);
    fill_step(s);
}

/* the remix's turnarounds: the snare picks up into the bar line, on the last two 16ths, or on the whole last beat of
 * the remix, ending in 32nds. (Inside a phrase FUNK has its roll, and CHOPS its cuts, for it.) */
static int remix_picks_up(int rstyle, int s)
{
    const int v = live.remix_snare, last = live.remix_turn == 2, at = (s & 15) - 12;
    return !(!live.remix_turn || v < 0 || rstyle == RST_CHOPS ||
             (rstyle == RST_FUNK && (!last || song.remix_roll == ROLL_NEVER)) || at < (last ? 0 : 2));
}
static void remix_pickup(int s)
{
    const int v = live.remix_snare, last = live.remix_turn == 2, at = (s & 15) - 12;
    if (!song.pat.mute[v])
        brk_fill_hit(v, TAG_SNARE, (0.4f + 0.15f * (float)at) * step_gain, 0, last && at >= 2);
}

/* DUB: the snare's echoes due now; and a hit's to come, a dotted 8th apart, each softer */
static void dub_step(int s)
{
    if (dub_vel[s & 63] <= 0.f)
        return;
    int dv = live.remix_snare;
    if (dv >= 0 && dv < NBRK && !song.pat.mute[dv])
        brk_play(dv, live.slice[dv], 0, (float)song.pat.param[dv][B_PITCH], dub_vel[s & 63]);
    dub_vel[s & 63] = 0.f;
}
static void dub_echoes(int s)
{
    int n = clampi(2 + song.remix_echoes, 1, 4);
    float g = 0.55f * step_gain;
    for (int k = 1; k <= n; k++, g *= 0.55f)
        dub_vel[(s + 3 * k) & 63] = g;
}

/* the lane whose rhythm lane v plays: its own, or (SWAP) another's, with its own slices */
static int rhythm_of(int v, int rstyle)
{
    if (rstyle != RST_SWAP || v >= NBRK)
        return v;
    if (song.remix_swap)
        return (v + 1) % NBRK;
    if (live.remix_kick >= 0 && v == live.remix_snare)
        return live.remix_kick;
    if (live.remix_kick >= 0 && v == live.remix_kick)
        return live.remix_snare;
    return v;
}

/* a step with no hit: the groove's ghost note, or ENERGY's */
static void lane_ghost(int v, int s)
{
    float g = groove_ghost_now();
    float gv = g != 0.f ? groove_ghost_at(v, s) : 0.f;
    if (live.energy != 0.f)
        gv = energy_ghost(v, s, g, gv);
    if (gv > 0.f)
        brk_ghost(v, gv);
}

/* a step's own settings: its slice and pitch, its roll and ALT */
static void step_lock(const StepLock *L, int *flags)
{
    lk_slice = L->slice ? L->slice - 1 : -1, lk_pitch = L->pitch;
    if (L->roll == LOCK_OFF)
        *flags &= ~TRIG_ROLL;
    else if (L->roll)
        *flags |= TRIG_ROLL, lk_roll = roll_counts[clampi(L->roll - LOCK_OFF - 1, 0, NROLL_LOCK - 1)];
    if (L->alt == LOCK_OFF)
        *flags &= ~TRIG_ALT;
    else if (L->alt)
        *flags |= TRIG_ALT, lk_alt = L->alt - LOCK_OFF - 1;
}

/* lane v's part of step s; or (hit_sub, in twelfths) of between it and the next, where a lane that isn't at 1/16 has
 * steps of its own */
static void lane_step(const StepPlay *sp, int v, int s)
{
    /* HALF: a break's step s plays the pattern's step half as far into the bar, the odd ones nothing */
    int half = sp->rstyle == RST_HALF && (v < NBRK || song.remix_half_bass);
    int bar = 12 * (s & ~15), t = 12 * s + hit_sub, pt = half ? bar + (t - bar) / 2 : t, ps = pt / 12;
    hit_t = pt;
    int own = lane_floor(&song.pat, v, pt); /* the lane's own step */
    int flags = half && t & 1 ? 0 : lane_flags(rhythm_of(v, sp->rstyle), pt);
    if (flags)
        flags = chance(v, flags);
    int li = flags && lane_begins(&song.pat, v, pt) ? lock_at(v, own) : -1;
    if (li >= 0 && song.pat.lock[v][li].cond && !cond_ok(v, lane_floor(&song.pat, v, t), sp->mode == STEP_FILL, song.pat.lock[v][li].cond))
        flags = 0, li = -1;
    if (li >= 0 && song.pat.lock[v][li].skip) { /* the step's own chance: the hit and its roll and ALT */
        prng ^= prng << 13, prng ^= prng >> 17, prng ^= prng << 5;
        if ((int)(prng % 100u) < song.pat.lock[v][li].skip)
            flags = 0;
    }
    if (flags && live.energy != 0.f)
        flags = energy_flags(v, s, flags);
    if (sp->chops >> v & 1) {
        chops_step(v, s, flags, song.fill_no_climb ? 0 : live.fill_to, (unsigned)live.fill_shape * 0x85ebca6bu);
        return;
    }
    if ((sp->rchops >> v & 1) && !(flags && sp->rkeep &&
                                   groove_hash(v, s & 15, (unsigned)live.remix_seed ^ 0x5bd1e995u) * 100.f < sp->rkeep)) {
        chops_step(v, s, flags, live.remix_turn == 2 ? live.remix_to : 0, (unsigned)live.remix_seed);
        return;
    }
    if (sp->mode == STEP_REMIX && sp->rstyle == RST_FUNK && v == live.remix_snare && remix_play(v, s, flags))
        return;
    if (!flags) {
        if (!hit_sub)
            lane_ghost(v, s);
        return;
    }
    if (li >= 0)
        step_lock(&song.pat.lock[v][li], &flags);
    if (v == V_BASS)
        bass_trigger(flags);
    else {
        force_rev = sp->rstyle == RST_REV && (song.remix_rev == 0 || (song.remix_rev == 1 && (s & 3 || hit_sub)) ||
                                              (song.remix_rev == 2 && v == live.remix_snare));
        brk_trigger(v, flags, ps);
        force_rev = 0;
        if (sp->rstyle == RST_DUB && v == live.remix_snare && (flags & TRIG_HIT) && !hit_sub)
            dub_echoes(s);
    }
    lk_slice = -1, lk_pitch = 0, lk_roll = 0, lk_alt = -1;
}

/* what plays step s, and with it the lanes' own steps up to the next one */
static StepPlay step_plan(int s, int mode)
{
    int filling = mode == STEP_FILL;
    StepPlay sp = {.mode = mode, .style = filling ? live.fill_style : FST_DRUM,
                   .rstyle = mode == STEP_REMIX ? live.remix_style : RST_FUNK, .roll_skip = -1, .roll_kick = -1};
    if (filling && sp.style == FST_CHOPS) /* the kick and snare play on as the pattern has them */
        sp.chops = chops_mask(live.fill_snare, live.fill_kick);
    /* the remix's CHOPS and HALF (FUNK plays on its snare channel, in remix_play) */
    if (sp.rstyle == RST_CHOPS)
        sp.rchops = chops_mask(live.remix_snare, fill_channel(TAG_KICK, live.remix_snare));
    /* in a longer remix the bars inside a phrase keep more of the hits, so its turnarounds stand out */
    sp.rkeep = song.remix_keep;
    if (live.remix_to - (live.remix_from & ~15) > 16 && !live.remix_turn)
        sp.rkeep += (REMIX_KEEP_MAX - sp.rkeep) * 2 / 5;
    sp.drummer = filling && sp.style != FST_TAPE && sp.style != FST_ROLL && sp.style != FST_DROP && sp.style != FST_CHOPS;
    if (filling && sp.style == FST_ROLL) {
        sp.roll_skip = live.fill_snare;
        if (song.fill_roll_kick)
            sp.roll_kick = live.fill_kick;
    }
    if (mode == STEP_REMIX && remix_picks_up(sp.rstyle, s))
        sp.roll_skip = live.remix_snare, sp.pickup = 1;
    return sp;
}

static void lanes_play(const StepPlay *sp, int s)
{
    int drop = sp->mode == STEP_FILL && sp->style == FST_DROP;
    for (int v = 0; v < NV; v++)
        if (!(sp->drummer && drummer_takes(v)) && !(drop && (v < NBRK || song.fill_drop_bass)) && v != sp->roll_skip &&
            v != sp->roll_kick)
            lane_step(sp, v, s);
}

static void play_step(int s, int mode)
{
    defer_s = -1;
    out_ok = 1;
    step_gain = engine_step_gain(s);
    StepPlay sp = step_plan(s, mode);
    int style = mode == STEP_FILL ? sp.style : -1;
    live.tape = 0;
    if (style == FST_TAPE)
        fill_tape_step(s);
    if (style == FST_ROLL)
        fill_roll_step(s);
    if (sp.pickup)
        remix_pickup(s);
    dub_step(s);
    if (style == FST_DROP)
        fill_drop_step(s);
    if (sp.drummer)
        fill_drummer_step(s);
    lanes_play(&sp, s);
    step_gain = 1.f;
    out_ok = 0;
}

/* ------- between the 16ths: the steps of the lanes at 1/16T, 1/8T, 1/4T, 1/32 and 1/64, due at places in the song (in
 * 16ths, as engine_position). SWING and BREATH bend the time between two 16ths as they move those; the triplets stay
 * straight. None with no such lane */
static struct {
    double due;
    int s, sub;
} subs[10];
static int sub_n;
static double sub_next, sub_last = -1.0; /* the first due; the last played */
static StepPlay sub_sp[2];               /* what plays the steps they follow (step s in s & 1) */

static void sub_first(void)
{
    sub_next = 1e18;
    for (int i = 0; i < sub_n; i++)
        sub_next = fmin(sub_next, subs[i].due);
}
static void sub_plan(int s, int mode)
{
    static const int at[] = {3, 4, 6, 8, 9}; /* in twelfths of a 16th: 4 and 8 the triplets' */
    int trip = 0, fast = 0;
    for (int v = 0; v < NV; v++) {
        trip |= lane_trip(v);
        fast |= !lane_trip(v) && rate_num(&song.pat, v) > 8;
    }
    if (!trip && !fast)
        return;
    sub_sp[s & 1] = step_plan(s, mode);
    double d0 = step_delay(s) / sps, d1 = step_delay(s + 1) / sps;
    for (int k = 0; k < 5; k++) {
        int three = at[k] % 3 != 0;
        double f = at[k] / 12.0;
        if ((three ? trip : fast) && sub_n < (int)(sizeof subs / sizeof subs[0]))
            subs[sub_n].due = s + f + (three ? 0.0 : d0 * (1.0 - f) + d1 * f), subs[sub_n].s = s, subs[sub_n++].sub = at[k];
    }
    sub_first();
}
static void sub_play(void)
{
    int k = 0;
    for (int i = 1; i < sub_n; i++)
        if (subs[i].due < subs[k].due)
            k = i;
    int s = subs[k].s;
    hit_sub = subs[k].sub, sub_last = subs[k].due;
    subs[k] = subs[--sub_n];
    sub_first();
    out_ok = 1;
    step_gain = engine_step_gain(s | 1); /* as soft as the 16ths between the 8ths */
    lanes_play(&sub_sp[s & 1], s);
    step_gain = 1.f;
    out_ok = 0;
    hit_sub = 0;
}
/* the position moved to another step: that one's from here (not those just played, after a nudge back) */
static void sub_moved(double pos)
{
    sub_n = 0;
    sub_plan(live.step, step_mode(live.step));
    for (int i = sub_n - 1; i >= 0; i--)
        if (subs[i].due < pos || (subs[i].due <= sub_last && sub_last - pos < 1.0))
            subs[i] = subs[--sub_n];
    sub_first();
}

void engine_set_playing(int on)
{
    sub_n = 0, sub_last = -1.0;
    if (on && !live.playing) {
        step_phase = 0.0;
        next_step = 0;
        fired_hi = -1;
        bass.riff_pos = 0;
        live.chain_pos = -1; /* the chain from the top (or the entry asked for) */
        glide_len = 0;       /* (a glide cut off by the stop doesn't drag the tempo set since) */
        for (int v = 0; v < NBRK; v++)
            brk[v].walk = 0;
    }
    if (!on && live.playing) {
        notes_release_due(engine_position(), 1); /* the notes out let go */
        engine_chain_rec(0, -1);                  /* CHAIN REC ends with it */
    }
    if (!on) {
        live.fill_to = 0;
        live.remix_to = 0;
        live.tape = 0;
        memset(dub_vel, 0, sizeof dub_vel);
        if (bnc_state == BNC_ARMED || bnc_state == BNC_REC)
            bnc_state = BNC_DONE; /* stopped: what was caught */
        defer_s = -1;
        bass.gate = 0;
        for (int v = 0; v < NBRK; v++) {
            brk[v].rat_left = 0;
            /* let the hits ring out briefly rather than cut */
        }
    }
    live.playing = on;
}

static void fill_arm(int from, int one_bar);
static void remix_arm(int from, int bars);

/* a chain entry ending in the fill or the remix: armed on the bar line its last bar starts (2BARS: the one before; a
 * longer remix: as many bars before its end, or all of the entry's when it has fewer) */
static void chain_end_bar(int s)
{
    int k = live.chain_pos;
    if (chain_next >= 0 || k < 0 || k >= song.chain_n)
        return;
    int end = song.chain_end[k];
    /* 2BARS from the entry's last two bars; an entry of one bar has a bar's fill, into the next on time */
    int two = song.fill_len == FILL_2BARS && song.chain_bars[k] >= 2;
    if (end == CHAIN_END_FILL && live.chain_left == (two ? 2 : 1))
        fill_arm(s, !two);
    else if (end == CHAIN_END_REMIX) {
        int bars = remix_len_bars(song.remix_len);
        if (bars > song.chain_bars[k])
            bars = song.chain_bars[k];
        if (live.chain_left == bars)
            remix_arm(s, bars);
    }
}

int engine_fill(void)
{
    if (!live.playing)
        return 0;
    if (live.fill_to > 0) {
        live.fill_to = 0;
        return -1;
    }
    fill_arm(next_step, 0);
    return 1;
}

static void fill_arm(int from, int one_bar)
{
    /* from the next 16th to the bar line: on the bar's last 16th, the next bar whole. 1/2 BAR: the bar's second
     * half (waiting for it, pressed early); 2 BARS: on through the next bar */
    live.remix_to = 0;
    memset(dub_vel, 0, sizeof dub_vel); /* the DUB remix's echoes stop with it */
    live.fill_from = from, live.fill_to = (from & ~15) + 16;
    if (song.fill_len == FILL_HALF && live.fill_from < live.fill_to - 8)
        live.fill_from = live.fill_to - 8;
    else if (song.fill_len == FILL_2BARS && !one_bar)
        live.fill_to += 16;
    live.fill_style = clampi(song.fill_style, 0, NFILL_STYLE - 1);
    static unsigned fills;
    int shape = (int)(groove_hash(0, 0, 0x9b05688cu + ++fills * 0x632be5abu) * NFILL);
    if (song.fill_shape) /* the one picked in the FILL pop-up, every time */
        live.fill_shape = -1, shape = clampi(song.fill_shape - 1, 0, NFILL - 1);
    if (shape == live.fill_shape) /* never the same one twice running */
        shape = (shape + 1 + (int)(fills % (NFILL - 1))) % NFILL;
    if (shape == live.fill_shape)
        shape = (shape + 1) % NFILL;
    live.fill_shape = shape;
    live.fill_snare = fill_channel(TAG_SNARE, -1);
    if (live.fill_snare < 0)
        live.fill_snare = 1;
    live.fill_kick = fill_channel(TAG_KICK, live.fill_snare);
}

int engine_remix(void)
{
    if (!live.playing)
        return 0;
    if (live.remix_to > 0) {
        live.remix_to = 0;
        memset(dub_vel, 0, sizeof dub_vel);
        return -1;
    }
    remix_arm(next_step, remix_len_bars(song.remix_len));
    return 1;
}

static void remix_arm(int from, int bars)
{
    live.fill_to = 0;
    memset(dub_vel, 0, sizeof dub_vel); /* a remix before's echoes stop */
    live.remix_from = from, live.remix_to = (from & ~15) + 16 * bars;
    if (song.remix_len == RLEN_HALF && live.remix_from < live.remix_to - 8)
        live.remix_from = live.remix_to - 8; /* (waiting for it, pressed early) */
    live.remix_style = clampi(song.remix_style, 0, NREMIX_STYLE - 1);
    remix_bar(live.remix_from);
}

/* what the remix plays in the bar step from is in, from there on: picked anew for each bar of a longer one, so no two
 * are the same and a slot switched in is played by its own kick and snare */
static void remix_bar(int from)
{
    static unsigned remixes;
    live.remix_seed = (int)(0x2545f491u + ++remixes * 0x9e3779b9u);
    live.remix_flams = live.remix_ghosts = 0;
    int bar = from & ~15, first = live.remix_from & ~15, phrases = live.remix_to - first > 16;
    live.remix_turn = !phrases ? 0 : bar + 16 >= live.remix_to ? 2 : (bar - first) / 16 % 4 == 3;
    int v = live.remix_snare = fill_channel(TAG_SNARE, -1);
    live.remix_kick = fill_channel(TAG_KICK, v);
    /* one roll in a little over half of them (inside a phrase a quarter, in a turnaround each): on the last plain hit from
     * the bar's 13th 16th, else as a pickup on an empty last 16th */
    live.remix_roll = -1;
    if (v >= 0 && song.remix_roll != ROLL_NEVER &&
        (song.remix_roll == ROLL_ALWAYS || groove_hash(v, 0, (unsigned)live.remix_seed ^ 0x1f83d9abu) <
                                                (!phrases ? 0.55f : live.remix_turn ? 1.f : 0.25f))) {
        int lo = from > bar + 12 ? from : bar + 12;
        for (int s = bar + 15; s >= lo && live.remix_roll < 0; s--)
            if (plain_hit(v, s))
                live.remix_roll = s;
        if (live.remix_roll < 0 && !groove_flags(v, bar + 15))
            live.remix_roll = bar + 15;
    }
}

void engine_audition_note(int note)
{
    sps = sr * 15.f / song.bpm;
    bass.soft = 0.f;
    bass_note(clampi(note, 12, 127), 0, 0);
    if (hit_params(V_BASS)[S_LEN] >= 17)
        bass.gate_left = (long)(4 * sps);
    live.trig_count[V_BASS]++;
}

void engine_audition(int v)
{
    sps = sr * 15.f / song.bpm;
    if (v == V_BASS) {
        const int *P = hit_params(V_BASS);
        engine_audition_note(12 * (P[S_OCT] + 1) + P[S_ROOT]);
        return;
    }
    const int *P = hit_params(v);
    brk_play(v, P[B_SLICE], 0, (float)P[B_PITCH], 1.f);
    live.trig_count[v]++;
}

/* MIDI notes: queued by the MIDI thread with the time they came in, played by
 * the audio thread on the frame that time falls on in the block's stretch of
 * time (engine_note_time), so each sounds the same time after it was played,
 * whatever the block. One with no time (the PADS pop-up), and every one when
 * the block's time isn't known, plays at the block's start. Channels 1-4 play their break's slices, note 36 (C1)
 * the first and each note up the next, round again past the last; channel 5
 * plays the bass at the key's pitch, held while the key is. */
#define NOTEQ 256
static volatile uint32_t noteq[NOTEQ];
static uint64_t noteq_t[NOTEQ]; /* CLOCK_MONOTONIC ns, 0: at once */
static volatile unsigned noteq_w, noteq_r;
static int bass_key = -1; /* the key the bass is holding, or -1 */

/* the writers (the MIDI reader, the PADS pop-up on the main thread) take turns; the audio thread reads */
static volatile char noteq_busy;
void engine_note(int ch, int note, int vel) { engine_note_at(ch, note, vel, 0); }
void engine_note_at(int ch, int note, int vel, uint64_t t_ns)
{
    if (ch < 0 || ch >= NV)
        return;
    while (__atomic_test_and_set(&noteq_busy, __ATOMIC_ACQUIRE))
        ;
    if (noteq_w - noteq_r < NOTEQ) {
        noteq[noteq_w % NOTEQ] = (uint32_t)ch << 16 | (uint32_t)(note & 127) << 8 | (uint32_t)(vel & 127);
        noteq_t[noteq_w % NOTEQ] = t_ns;
        __sync_synchronize();
        noteq_w++;
    }
    __atomic_clear(&noteq_busy, __ATOMIC_RELEASE);
}

/* the next block's stretch of time (0 ns a frame: not known), for that block only */
static uint64_t note_t0;
static double note_npf;
void engine_note_time(uint64_t t0_ns, double ns_per_frame) { note_t0 = t0_ns, note_npf = ns_per_frame; }

/* the frame of this block the next note waiting falls on; frames: none in this block */
static int note_due(int frames)
{
    if (noteq_r == noteq_w)
        return frames;
    __sync_synchronize();
    uint64_t t = noteq_t[noteq_r % NOTEQ];
    if (note_npf <= 0.0 || t <= note_t0)
        return 0;
    double f = (double)(t - note_t0) / note_npf;
    return f < frames ? (int)f : f > frames + 2.0 * sr ? 0 : frames; /* (a time that can't be right: at once) */
}

/* the notes due by frame n; returns the next one's frame */
static int notes_play(int n, int frames)
{
    int due;
    while ((due = note_due(frames)) <= n && due < frames) {
        uint32_t m = noteq[noteq_r % NOTEQ];
        uint64_t t = noteq_t[noteq_r % NOTEQ];
        __sync_synchronize();
        noteq_r++;
        int v = (int)(m >> 16), note = (int)(m >> 8 & 127), vel = (int)(m & 127);
        int stale = note_npf > 0.0 && t && t + 1000000000ull < note_t0; /* it waited out a silence (no output open) */
        if (v == V_BASS) {
            if (vel > 0 && !stale) {
                bass.soft = 0.f;
                bass_note(note, 1, 0);
                bass.gate_left = -1; /* held until the key is let go */
                bass_key = note;
                live.trig_count[V_BASS]++;
            }
            else if (vel == 0 && note == bass_key) {
                bass.gate_left = 0; /* lets go at the next sample */
                bass_key = -1;
            }
            continue;
        }
        if (vel > 0 && !stale) {
            brk_play(v, note - NOTE_SLICE0, 0, (float)hit_params(v)[B_PITCH], vel / 127.f);
            live.trig_count[v]++;
        }
    }
    return due;
}

static const int ppqn_values[NPPQN] = {1, 2, 4, 8, 16, 24, 32};
int clk_ppqn_value(int i) { return ppqn_values[i < 0 ? 0 : i >= NPPQN ? NPPQN - 1 : i]; }

double engine_position(void)
{
    if (!live.playing)
        return (double)next_step;
    double frac = 1.0 - step_phase / sps;
    return (double)live.step + (frac < 0.0 ? 0.0 : frac > 1.0 ? 1.0 : frac);
}

void engine_set_position(double steps)
{
    double was = engine_position();
    int was_step = live.step;
    if (steps < 0.0)
        steps = 0.0;
    int s = (int)steps, due = next_step;
    if (live.playing && s >= due && s - due < 16) {
        /* forward onto a step not played yet (a sync start's first, a follower catching up over a bar line): play
         * it now, so its bar line's switches, chain, journey and bounce aren't lost (the ones jumped over are) */
        next_step = s;
        fire_step();
    }
    if (s + 2 < due) { /* a relocation (song position), not a follower's nudge: from there afresh */
        fired_hi = s - 1;
        if (s < live.remix_from)
            live.remix_to = 0; /* to before the remix: it doesn't wait there to play again */
    }
    live.step = s; /* (a nudge back over a step played: fire_step plays it again, but not its bar line's work) */
    next_step = s + 1;
    step_phase = sps * (1.0 - (steps - s));
    if (step_phase < 1.0)
        step_phase = 1.0;
    if (live.playing && s != was_step)
        sub_moved(steps);
    aclock_shift(engine_position() - was);
}

double engine_steps_per_frame(void) { return live.playing && sps > 0.f ? sync_rate / sps : 0.0; }

void engine_set_rate(double r) { sync_rate = r < 0.9 ? 0.9 : r > 1.1 ? 1.1 : r; }

/* ---------------------------------------------------------------- render */

typedef struct {
    SvfK flt;
    int flt_on, hp;
    float hold;   /* sample-and-hold period, 1 = off */
    float q, iq;  /* bit quantiser, q = 0 for 24 bit */
    int one_bit;
    CompK comp;
    int comp_on;
    float gL, gR, send;
    /* the envelope and the LFO; to is what the LFO moves, or -1 */
    int mod, to, pans; /* pans: something moves the pan */
    float level;       /* MOTION's on the fader */
    float hz, res, hold0, gain, pan, env_k;
} BrkK;

/* every MOD_N samples: channel v's filter, pitch, level, pan and rate where its envelope and LFO have them */
static void brk_mod(BrkCh *c, BrkK *k, const float *P)
{
    float d = P[B_DEPTH] / 100.f, x = k->to >= 0 ? lfo_at((int)P[B_SHAPE], (int)P[B_LFO]) : 0.f;
    if (k->flt_on) {
        float oct = c->env * P[B_ENV] / 100.f * ENV_OCT + (k->to == TO_FILTER ? x * d * LFO_OCT : 0.f);
        float hz = k->hz * exp2f(oct);
        k->flt = svf_coef(hz < 20.f ? 20.f : hz > 18000.f ? 18000.f : hz, k->res);
    }
    c->pm = k->to == TO_PITCH ? exp2f(x * d * d) : 1.0; /* an octave at the most; a vibrato low down */
    c->lev_to = k->to == TO_LEVEL ? 1.f - d * (0.5f - 0.5f * x) : 1.f;
    c->lev_to *= k->level;
    c->pan_to = k->to == TO_PAN ? clampf(k->pan + x * d, -1.f, 1.f) : k->pan;
    if (k->to == TO_CRUSH)
        k->hold = k->hold0 * exp2f(d * (2.f + 2.f * x));
}

/* tiny numbers in the reverb's decaying tails are flushed to zero on 64-bit
 * ARM (the TrimUI), so they never slow the sound down; the audio thread's
 * own setting, made each call */
static void flush_denormals(void)
{
#if defined(__aarch64__)
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    if (!(fpcr & (1u << 24))) {
        fpcr |= 1u << 24; /* FZ */
        __asm__ volatile("msr fpcr, %0" : : "r"(fpcr));
    }
#endif
}

/* the stems at the mix's headroom (L *= 0.7 below); a pair's sides by the pan law's sqrt(1/2) back up to 1 */
#define STEM_HEAD 0.7f
#define STEM_PAIR (0.7f * 1.41421356f)

void engine_render(int16_t *out, int frames) { engine_render_mc(out, NULL, 0, frames); }

static const float *eng_in[NBRK]; /* this block's live input for each break channel, or NULL */
void engine_input(const float *in)
{
    for (int v = 0; v < NBRK; v++)
        eng_in[v] = in;
}
void engine_input_mc(const float *const *in)
{
    for (int v = 0; v < NBRK; v++)
        eng_in[v] = in ? in[v] : NULL;
}
#define CHAN_MAX 4096
static float chan_out[NBRK][CHAN_MAX];
static int chan_n;
const float *engine_chan_out(int v) { return v >= 0 && v < NBRK && chan_n > 0 ? chan_out[v] : NULL; }

/* what one engine_render_mc works with: the settings as they are for these frames, and the inputs */
typedef struct {
    unsigned leave;            /* the lanes on outputs of their own, a bit each: not in the mix */
    /* mono + clock: the sound in mono on one side, clock pulses on the other */
    int clk_out, clk_left, clk_ppqn;
    double clk_spp, clk_w;     /* samples per pulse, and how many of them it is up */
    float gain[NV], gL[NV], gR[NV];
    BrkK bk[NBRK];
    BassK bq;
    float bass_send;
    int verb_out;              /* the reverb on its own output: the sources out of the mix still feed it */
    float fb, damp;            /* the reverb's */
    CompK gk;
    float mdrive, mnorm, master;
    float close_k, open_k, hand, hand_k; /* the sweep: how fast L2 closes and reopens it, the stick, and how fast it follows */
    float fx_ramp;
    const float *in[NBRK];     /* this block's only */
    float trim[NBRK], in_pk[NBRK];
} Render;

/* a frame on its way to the outputs: the mix, what goes to the reverb, and the lanes left out of the mix (on outputs of
 * their own), for the bounce */
typedef struct { float L, R, verb_in, xL, xR; } Frame;

/* the levels and pans, and the clock pulses */
static void render_levels(Render *rn)
{
    int any_solo = 0;
    for (int v = 0; v < NV; v++)
        any_solo |= song.solo[v];
    rn->clk_out = song.out_mode == OUT_MONO_CLOCK, rn->clk_left = song.clk_side;
    rn->clk_ppqn = clk_ppqn_value(song.clk_ppqn);
    rn->clk_spp = sps * 4.0 / rn->clk_ppqn;
    rn->clk_w = fmin(song.clk_width * 0.001 * sr, rn->clk_spp * 0.5);
    for (int v = 0; v < NV; v++) {
        float g = song.vol[v] / 100.f;
        g *= g;
        if (song.pat.mute[v] || (any_solo && !song.solo[v]))
            g = 0.f;
        rn->gain[v] = g;
        float pan = rn->clk_out ? 0.f : song.pan[v] / 100.f; /* mono + clock: from the centre */
        rn->gL[v] = g * sqrtf(0.5f * (1.f - pan));
        rn->gR[v] = g * sqrtf(0.5f * (1.f + pan));
    }
}

/* a break channel's settings: P as MOTION may have them (whole and between), mv its modulators on */
static void brk_setup(Render *rn, int v, const float *P, int mv)
{
    BrkK *k = &rn->bk[v];
    float t = P[B_TONE];
    k->to = P[B_DEPTH] ? clampi((int)P[B_TO], 0, NTO - 1) : -1;
    k->mod = P[B_ENV] || k->to >= 0 || mv;
    k->pans = k->to == TO_PAN || (mv && moves(v, TG_PAN));
    k->flt_on = t != 0 || P[B_ENV] || P[B_RESO] || k->to == TO_FILTER ||
                (mv && moves(v, TG_PARAM + B_TONE)); /* (going through 0: the filter stays in) */
    k->hp = t > 0;
    k->res = 0.9f + 9.f * (P[B_RESO] / 100.f) * (P[B_RESO] / 100.f);
    k->hz = t > 0 ? 20.f * powf(4000.f / 20.f, t / 50.f) : 18000.f * powf(150.f / 18000.f, -t / 50.f);
    if (k->flt_on)
        k->flt = svf_coef(k->hz, k->res);
    k->env_k = expf(-3.f / (decay_ms((int)P[B_DECAY]) * 0.001f * sr)); /* 5% left after DECAY */
    k->gain = rn->gain[v];
    k->pan = rn->clk_out ? 0.f : song.pan[v] / 100.f;
    k->level = 1.f;
    if (!k->mod)
        brk[v].pm = 1.0, brk[v].lev = 1.f, brk[v].pan = k->pan;
    k->hold = k->hold0 = P[B_RATE] ? powf(2.f, P[B_RATE] / 8.f) : 1.f;
    k->one_bit = P[B_BITS] <= 1;
    k->q = P[B_BITS] >= 24 ? 0.f : (float)(1 << ((int)P[B_BITS] - 1));
    k->iq = k->q > 0.f ? 1.f / k->q : 0.f;
    k->comp_on = P[B_COMP] > 0;
    k->comp = comp_coef((int)P[B_COMP], 36.f, 8.f, 2.f, 80.f);
    k->gL = rn->gL[v];
    k->gR = rn->gR[v];
    k->send = song.send[v] / 100.f;
    /* DUB: the remix throws its snare into the reverb */
    if (live.remix_to > 0 && live.remix_style == RST_DUB && v == live.remix_snare && next_step > live.remix_from)
        k->send = fmaxf(k->send, clampi(60 + 20 * song.remix_space, 20, 100) / 100.f);
    if (!mv)
        return;
    if (P[B_BITS] > 1.f && P[B_BITS] < 24.f) /* gliding between the bits */
        k->q = exp2f(P[B_BITS] - 1.f), k->iq = 1.f / k->q, k->one_bit = 0;
    k->level = move_level(v);
    k->pan = rn->clk_out ? 0.f : clampf(k->pan + move_add(v, TG_PAN, mv_out[v]) / 100.f, -1.f, 1.f);
    k->send = clampf(k->send + move_add(v, TG_SEND, mv_out[v]) / 100.f, 0.f, 1.f);
}

/* the settings as numbers */
static const float *params_f(const int *P, float *f)
{
    for (int i = 0; i < NP; i++)
        f[i] = (float)P[i];
    return f;
}

/* the break channels' settings */
static void render_breaks(Render *rn)
{
    float f[NP];
    for (int v = 0; v < NBRK; v++)
        brk_setup(rn, v, params_f(song.pat.param[v], f), 0);
}

static float bass_lev = 1.f, bass_lev_to = 1.f; /* MOTION on the bass's LEVEL, followed within 2 ms */

/* the bass's */
static void bass_setup(Render *rn, const float *P, int mv)
{
    BassK *bq = &rn->bq;
    bq->wave = (int)P[S_WAVE];
    bq->width = P[S_WIDTH] / 100.f;
    bq->drive = 1.f + P[S_DRIVE] * 0.03f;
    bq->drive_norm = 1.f / softclip(bq->drive);
    bq->flt = svf_coef(40.f * powf(2.f, P[S_CUT] / 100.f * 7.5f), 0.6f + P[S_RES] * 0.08f);
    int o2 = clampi((int)P[S_OSC2], 0, NOSC2 - 1);
    bq->osc2 = osc2_mult(o2, P[S_DETUNE]);
    bq->osc2_same = o2 == OSC2_SAME && fabsf(P[S_DETUNE] + osc2_cents[o2]) < 0.5f;
    bq->formant = P[S_FORMANT] / 100.f;
    bq->steps = clampi((int)P[S_STEPS], 0, NBSTEPS - 1);
    bq->low = svf_coef(140.f, 0.7f);
    bq->wob_k = 1.f - expf(-MOD_N / (0.003f * sr));
    bq->mod = P[S_ENV] || P[S_DEPTH] || P[S_FORMANT] || P[S_STEPS] || mv;
    bq->env_k = expf(-3.f / (decay_ms((int)P[S_DECAY]) * 0.001f * sr));
    bq->att_k = 1.f - expf(-1.f / (0.002f * sr));
    int rings = bq->wave == WAVE_808 || bq->wave >= NWAVE_SYNTH;
    bq->rel_k = 1.f - expf(-1.f / ((rings ? 0.12f : 0.04f) * sr));
    bq->lfo_inc = song.bpm / 60.f * 2.f / sr; /* 1/8 note wobble */
    rn->bass_send = song.send[V_BASS] / 100.f;
    if (!mv)
        return;
    float pan = rn->clk_out ? 0.f : clampf((song.pan[V_BASS] + move_add(V_BASS, TG_PAN, mv_out[V_BASS])) / 100.f, -1.f, 1.f);
    rn->gL[V_BASS] = rn->gain[V_BASS] * sqrtf(0.5f * (1.f - pan));
    rn->gR[V_BASS] = rn->gain[V_BASS] * sqrtf(0.5f * (1.f + pan));
    rn->bass_send = clampf(rn->bass_send + move_add(V_BASS, TG_SEND, mv_out[V_BASS]) / 100.f, 0.f, 1.f);
    bass_lev_to = move_level(V_BASS);
}

static void render_bass(Render *rn)
{
    float f[NP];
    bass_lev_to = 1.f;
    bass_setup(rn, params_f(song.pat.param[V_BASS], f), 0);
}

/* MOTION's channels as they stand, from the settings and mv_out: the first sample of a block, and every MOD_N */
static void move_setup(Render *rn)
{
    for (int v = 0; v < NV; v++) {
        if (!move_on(v))
            continue;
        move_params(v, mv_out[v]);
        if (v < NBRK)
            brk_setup(rn, v, mv_f[v], 1);
        else
            bass_setup(rn, mv_f[v], 1);
    }
}

/* the reverb's, the bus's, and what the L2 sweep, the stick and the punch-in effects do to it */
static void render_bus(Render *rn)
{
    rn->verb_out = (rn->leave >> V_VERB) & 1;

    rn->gk = comp_coef(song.glue, 20.f, 4.f, 10.f, 120.f);
    rn->mdrive = 1.f + song.master_drive * 0.06f;
    if (live.energy > 0.f) /* ENERGY drives the bus harder */
        rn->mdrive += live.energy * 2.4f;
    rn->mnorm = 1.f / softclip(rn->mdrive);
    rn->master = song.master / 100.f;
    rn->master *= rn->master * 1.3f;
    rn->fb = 0.7f + song.verb_time * 0.0028f, rn->damp = 0.6f - song.verb_tone * 0.005f;

    /* the L2 sweep closes over the chosen time and reopens in a 16th */
    rn->close_k = 1.f / (sweep_steps[clampi(song.sweep_rate, 0, 3)] * sps);
    rn->open_k = 1.f / sps;
    /* the stick: followed within about 30 ms; let go, it reopens as L2 does */
    rn->hand = live.sweep_hand < 0.f ? 0.f : live.sweep_hand > 1.f ? 1.f : live.sweep_hand;
    rn->hand_k = 1.f / (0.03f * sr);

    /* the punch-in effect held, or the TAPE fill's tape stop */
    int fx_want = live.fx >= 0 ? live.fx : live.tape > 0 ? FX_TAPESTOP : -1;
    if (fx_want != fx_cur) {
        fx_cur = fx_want;
        if (fx_cur >= 0)
            fx_begin(fx_cur);
    }
    rn->fx_ramp = 1.f / (0.004f * sr);
}

/* the inputs, taken for these frames */
static void render_inputs(Render *rn, int frames)
{
    for (int v = 0; v < NBRK; v++) {
        rn->in[v] = eng_in[v];
        eng_in[v] = NULL;
        rn->in_pk[v] = 0.f;
        rn->trim[v] = db_to_lin((float)song.in_trim[v]);
    }
    chan_n = frames <= CHAN_MAX ? frames : 0;
}

/* each break channel's input this frame, trimmed (into the ring untrimmed, before the step: CHOP's bar starts at the frame
 * the step does) */
static inline void input_tick(Render *rn, int n, float lx[NBRK])
{
    for (int v = 0; v < NBRK; v++) {
        float m = rn->in[v] ? 0.5f * (rn->in[v][2 * n] + rn->in[v][2 * n + 1]) : 0.f;
        ring[v][in_w & RING_M] = m;
        lx[v] = m * rn->trim[v];
        if (fabsf(lx[v]) > rn->in_pk[v])
            rn->in_pk[v] = fabsf(lx[v]);
    }
}

/* the sequencer: a step when its time has come */
static inline void step_tick(void)
{
    if (live.playing) {
        step_phase -= sync_rate;
        if (step_phase <= 0.0) {
            step_phase += sps;
            fire_step();
        }
        else if (defer_s >= 0 && (defer_cd -= sync_rate) <= 0.0)
            play_step(defer_s, defer_fill);
        while (sub_n && step_phase <= (live.step + 1 - sub_next) * sps)
            sub_play();
    }
}

/* a break channel's own sound this frame: its two heads and what comes through, filter, rate, bits, compressor */
static inline float brk_sound(Render *rn, int v, float lx, int im, int thru)
{
    BrkCh *c = &brk[v];
    BrkK *k = &rn->bk[v];
    float g0 = 0.f, g1 = 0.f;
    float x = head_tick(&c->h[0], lx, ring[v], rn->trim[v], c->pm, &g0) +
              head_tick(&c->h[1], lx, ring[v], rn->trim[v], c->pm, &g1);
    float hg = g0 + g1;
    if (thru) /* DUCK: the input dips under the slices, as deep as they are loud */
        x += lx * (im == IN_THRU ? 1.f : hg < 1.f ? 1.f - hg : 0.f);
    else if (im == IN_RING)
        x *= lx * IN_RING_GAIN;
    else if (im == IN_GMIX) /* (the louder head's, not both: no bump where a hit takes over from the last) */
        x += lx * fmaxf(g0, g1);
    if (k->flt_on) {
        float hp, lp = svf_tick(&c->flt, &k->flt, x, &hp);
        x = k->hp ? hp : lp;
    }
    if (k->hold > 1.f) {
        c->hold_ph += 1.f;
        if (c->hold_ph >= k->hold) {
            c->hold_ph -= k->hold;
            c->hold = x;
        }
        x = c->hold;
    }
    if (k->one_bit)
        x = x > 0.002f ? 0.5f : x < -0.002f ? -0.5f : 0.f;
    else if (k->q > 0.f)
        x = floorf(x * k->q + 0.5f) * k->iq;
    if (k->comp_on)
        x *= comp_gain(&c->comp, &k->comp, fabsf(x));
    return x;
}

/* a break channel for a frame: its rolls and moves, its sound, and where that goes */
static inline void brk_tick(Render *rn, int v, int n, float lx, int mod_tick, float *stem, Frame *f)
{
    BrkCh *c = &brk[v];
    BrkK *k = &rn->bk[v];
    float pf[NP];
    if (c->rat_left > 0 && --c->rat_cd <= 0) {
        c->rat_left--;
        c->rat_cd = c->rat_int;
        c->rat_vel += (1.f - c->rat_vel) * 0.35f;
        out_ok = live.playing;
        brk_play(v, c->rat_slice, c->rat_rev, c->rat_semis, c->rat_vel);
        out_ok = 0;
    }
    int im = song.in_mode[v], thru = rn->in[v] && (im == IN_THRU || im == IN_DUCK);
    if (k->mod) {
        if (mod_tick)
            brk_mod(c, k, move_on(v) ? mv_f[v] : params_f(song.pat.param[v], pf));
        c->env *= k->env_k;
    }
    int rings = k->res > 0.9f && fabsf(c->flt.ic1) + fabsf(c->flt.ic2) > 1e-4f; /* (RESO, after the hit) */
    if (!c->h[0].on && !c->h[1].on && c->comp.env < 1e-5f && !thru && !rings) {
        if (chan_n)
            chan_out[v][n] = 0.f;
        return;
    }
    float x = brk_sound(rn, v, lx, im, thru);
    mv_pk[v] = fmaxf(mv_pk[v], fabsf(x));
    float pL = k->gL, pR = k->gR;
    if (k->mod) {
        c->lev += (c->lev_to - c->lev) * 0.01f;
        c->pan += (c->pan_to - c->pan) * 0.01f;
        x *= c->lev;
        if (k->pans && !rn->clk_out) {
            pL = k->gain * sqrtf(0.5f * fmaxf(0.f, 1.f - c->pan));
            pR = k->gain * sqrtf(0.5f * fmaxf(0.f, 1.f + c->pan));
        }
    }
    if (chan_n)
        chan_out[v][n] = x;
    if (stem) {
        stem[3 * v] = x * rn->gain[v] * STEM_HEAD;
        stem[3 * v + 1] = x * pL * STEM_PAIR;
        stem[3 * v + 2] = x * pR * STEM_PAIR;
    }
    if (!(rn->leave & (1u << v))) {
        f->L += x * pL;
        f->R += x * pR;
        f->verb_in += x * rn->gain[v] * k->send;
    }
    else {
        f->xL += x * pL, f->xR += x * pR;
        if (rn->verb_out)
            f->verb_in += x * rn->gain[v] * k->send;
    }
    float a = fabsf(x * rn->gain[v]);
    if (a > meter_acc[v])
        meter_acc[v] = a;
}

/* the bass, the same */
static inline void bass_lane_tick(Render *rn, int mod_tick, float *stem, Frame *f)
{
    BassK *bq = &rn->bq;
    float pf[NP];
    if (bass.rat_left > 0 && --bass.rat_cd <= 0) {
        bass.rat_left--;
        bass.rat_cd = bass.rat_int;
        out_ok = live.playing;
        bass_note(bass.rat_note, 0, 0);
        out_ok = 0;
        if (hit_params(V_BASS)[S_LEN] < 17)
            bass.gate_left = bass.rat_int * 3 / 4;
    }
    if (bq->mod) {
        if (mod_tick)
            bass_mod(bq, move_on(V_BASS) ? mv_f[V_BASS] : params_f(song.pat.param[V_BASS], pf));
        bass.fenv *= bq->env_k;
    }
    float b = bass_tick(bq);
    mv_pk[V_BASS] = fmaxf(mv_pk[V_BASS], 2.f * fabsf(b)); /* (it plays at half) */
    if (bass_lev != 1.f || bass_lev_to != 1.f) {
        bass_lev += (bass_lev_to - bass_lev) * 0.01f;
        if (bass_lev_to == 1.f && fabsf(bass_lev - 1.f) < 1e-4f)
            bass_lev = 1.f;
        b *= bass_lev;
    }
    if (stem) {
        stem[3 * V_BASS] = b * rn->gain[V_BASS] * STEM_HEAD;
        stem[3 * V_BASS + 1] = b * rn->gL[V_BASS] * STEM_PAIR;
        stem[3 * V_BASS + 2] = b * rn->gR[V_BASS] * STEM_PAIR;
    }
    if (!(rn->leave & (1u << V_BASS))) {
        f->L += b * rn->gL[V_BASS];
        f->R += b * rn->gR[V_BASS];
        f->verb_in += b * rn->gain[V_BASS] * rn->bass_send;
    }
    else {
        f->xL += b * rn->gL[V_BASS], f->xR += b * rn->gR[V_BASS];
        if (rn->verb_out)
            f->verb_in += b * rn->gain[V_BASS] * rn->bass_send;
    }
    if (fabsf(b * rn->gain[V_BASS]) > meter_acc[V_BASS])
        meter_acc[V_BASS] = fabsf(b * rn->gain[V_BASS]);
}

/* the reverb */
static inline void verb_tick(Render *rn, float *stem, Frame *f)
{
    float vin = f->verb_in * 0.12f, wl = 0.f, wr = 0.f;
    for (int i = 0; i < NCOMB; i++) {
        wl += comb_tick(&combs[0][i], vin, rn->fb, rn->damp);
        wr += comb_tick(&combs[1][i], vin, rn->fb, rn->damp);
    }
    for (int i = 0; i < 2; i++) {
        wl = ap_tick(&aps[0][i], wl);
        wr = ap_tick(&aps[1][i], wr);
    }
    if (stem) {
        stem[3 * V_VERB] = 0.5f * (wl + wr) * STEM_HEAD;
        stem[3 * V_VERB + 1] = wl * STEM_HEAD;
        stem[3 * V_VERB + 2] = wr * STEM_HEAD;
    }
    if (!rn->verb_out) {
        f->L += wl;
        f->R += wr;
    }
    else
        f->xL += wl, f->xR += wr;
}

/* the glue compressor, stereo-linked */
static inline void glue_tick(Render *rn, Frame *f)
{
    f->L *= 0.7f; /* headroom for four breaks and a sub */
    f->R *= 0.7f;
    if (song.glue > 0) {
        float g = comp_gain(&glue, &rn->gk, fmaxf(fabsf(f->L), fabsf(f->R)));
        f->L *= g;
        f->R *= g;
    }
    else
        glue.gr_db = 0.f;
}

/* the L2 sweep (or the stick, which moves it by hand); n: the frame of the block */
static inline void sweep_tick(Render *rn, int n, Frame *f)
{
    float tgt = live.filter_held ? 0.f : 1.f - rn->hand;
    if (live.energy < 0.f) /* ENERGY below 0 closes it some way */
        tgt = fminf(tgt, 1.f + live.energy * 0.45f);
    if (sweep_cut != tgt) {
        if (tgt < sweep_cut)
            sweep_cut = fmaxf(tgt, sweep_cut - (live.filter_held || rn->hand <= 0.f ? rn->close_k : rn->hand_k));
        else
            sweep_cut = fminf(tgt, sweep_cut + (live.filter_held || rn->hand <= 0.f ? rn->open_k : rn->hand_k));
    }
    if (sweep_cut < 0.999f) {
        if ((n & 15) == 0) /* coefficients every 16 samples */
            sweep_k = svf_coef(200.f * powf(90.f, sweep_cut), 2.2f);
        f->L = svf_tick(&sweep[0], &sweep_k, f->L, NULL);
        f->R = svf_tick(&sweep[1], &sweep_k, f->R, NULL);
    }
    else
        sweep[0].ic1 = sweep[0].ic2 = sweep[1].ic1 = sweep[1].ic2 = 0.f;
}

/* the punch-in effects read back what was just played */
static inline void punch_tick(Render *rn, Frame *f)
{
    rbL[wpos] = f->L;
    rbR[wpos] = f->R;
    float tm = fx_cur >= 0 ? 1.f : 0.f;
    if (fx_mix != tm)
        fx_mix = tm > fx_mix ? fminf(tm, fx_mix + rn->fx_ramp) : fmaxf(tm, fx_mix - rn->fx_ramp);
    if (fx_mix > 0.f && fx_kind >= 0) {
        float fl, fr;
        fx_read(&fl, &fr);
        f->L += (fl - f->L) * fx_mix;
        f->R += (fr - f->R) * fx_mix;
    }
    wpos = (wpos + 1) & RB_MASK;
}

/* the drive and the master, and the level shown */
static inline void master_tick(Render *rn, Frame *f)
{
    f->L = softclip(f->L * rn->mdrive) * rn->mnorm * rn->master;
    f->R = softclip(f->R * rn->mdrive) * rn->mnorm * rn->master;
    f->L = softclip(f->L);
    f->R = softclip(f->R);
    float m = fmaxf(fabsf(f->L), fabsf(f->R));
    if (m > meter_acc[NV])
        meter_acc[NV] = m;
}

/* mono + clock: the sound on one side, the pulses on the other */
static inline void clock_side_tick(Render *rn, Frame *f)
{
    float mono = 0.5f * (f->L + f->R), c = 0.f;
    if (live.playing) {
        /* the position in 16ths at the start of this sample */
        double pos = live.step + 1.0 - (step_phase + sync_rate) / sps, ph = fmod(pos * rn->clk_ppqn / 4.0, 1.0);
        if ((ph < 0.0 ? ph + 1.0 : ph) * rn->clk_spp < rn->clk_w)
            c = 0.95f;
    }
    f->L = rn->clk_left ? c : mono;
    f->R = rn->clk_left ? mono : c;
}

/* the bounce: the mix before the clock takes a side, the lanes on outputs of their own put back in */
static inline void bounce_tick(Render *rn, const float *stem, const Frame *f)
{
    float bL = f->L, bR = f->R;
    if (rn->leave) {
        bL = softclip(f->L + softclip(f->xL * 0.7f * rn->mdrive) * rn->mnorm * rn->master);
        bR = softclip(f->R + softclip(f->xR * 0.7f * rn->mdrive) * rn->mnorm * rn->master);
    }
    if (bnc_n < bnc_max) {
        int bl = (int)(bL * 32767.f), br = (int)(bR * 32767.f);
        bnc_buf[2 * bnc_n] = (int16_t)(bl > 32767 ? 32767 : bl < -32768 ? -32768 : bl);
        bnc_buf[2 * bnc_n + 1] = (int16_t)(br > 32767 ? 32767 : br < -32768 ? -32768 : br);
        for (int v = 0; bnc_stem[0] && stem && v < 2 * NSTEM; v++) {
            float s = stem[3 * (v >> 1) + 1 + (v & 1)] * (v < 2 * NV ? STEM_HEAD / STEM_PAIR : 1.f); /* as in the mix */
            int i = (int)(s * 32767.f);
            bnc_stem[v >> 1][2 * bnc_n + (v & 1)] = (int16_t)(i > 32767 ? 32767 : i < -32768 ? -32768 : i);
        }
        bnc_n++;
    }
    else
        bnc_state = BNC_DONE; /* full */
}

/* what the screen shows: meters, gain reduction, places in the slices */
static void render_shown(const Render *rn)
{
    for (int v = 0; v <= NV; v++) {
        live.meter[v] = meter_acc[v];
        meter_acc[v] = 0.f;
    }
    for (int v = 0; v < NBRK; v++) {
        live.gr[v] = brk[v].comp.gr_db;
        const Head *h = &brk[v].h[0];
        live.play_pos[v] = h->on && h->b && !h->in ? (float)(h->pos / h->b->len) : -1.f;
    }
    live.gr[NV] = glue.gr_db;
    live.cutoff_norm = sweep_cut;
    for (int v = 0; v < NBRK; v++)
        live.in_meter[v] = rn->in_pk[v];
}

void engine_render_mc(int16_t *out, float *stems, unsigned leave, int frames)
{
    flush_denormals();
    if (bnc_stop && (bnc_state == BNC_ARMED || bnc_state == BNC_REC))
        bnc_state = BNC_DONE;
    bnc_stop = 0;
    sps = sr * 15.f / song.bpm;
    if (step_phase > sps)
        step_phase = sps;
    Render rnd, *rn = &rnd;
    rn->leave = leave;
    int note_n = notes_play(0, frames); /* the next note's frame */
    render_levels(rn);
    render_breaks(rn);
    render_bass(rn);
    render_bus(rn);
    render_inputs(rn, frames);

    for (int n = 0; n < frames; n++) {
        float lx[NBRK];
        input_tick(rn, n, lx);
        if (n >= note_n)
            note_n = notes_play(n, frames);
        step_tick();
        int mod_tick = !(mod_n++ % MOD_N);
        if (mod_tick) {
            mod_pos = live.playing ? live.step + 1.0 - step_phase / sps : mod_pos + MOD_N / (double)sps;
            move_tick();
        }
        mod_tick |= !n; /* (a block starts from the settings) */
        if (mod_tick)
            move_setup(rn);
        Frame f = {0};
        float bnc_st[STEM_W], *stem = stems ? stems + (size_t)n * STEM_W : bnc_state == BNC_REC && bnc_stem[0] ? bnc_st : NULL;
        if (stem)
            memset(stem, 0, sizeof(float) * STEM_W);
        for (int v = 0; v < NBRK; v++)
            brk_tick(rn, v, n, lx[v], mod_tick, stem, &f);
        bass_lane_tick(rn, mod_tick, stem, &f);
        verb_tick(rn, stem, &f);
        glue_tick(rn, &f);
        sweep_tick(rn, n, &f);
        punch_tick(rn, &f);
        master_tick(rn, &f);
        if (bnc_state == BNC_REC)
            bounce_tick(rn, stem, &f);
        if (rn->clk_out)
            clock_side_tick(rn, &f);
        int li = (int)(f.L * 32767.f), ri = (int)(f.R * 32767.f);
        out[2 * n] = (int16_t)(li > 32767 ? 32767 : li < -32768 ? -32768 : li);
        out[2 * n + 1] = (int16_t)(ri > 32767 ? 32767 : ri < -32768 ? -32768 : ri);
        in_w++;
    }

    render_shown(rn);
    if (live.playing)
        notes_release_due(engine_position(), 0); /* the notes out whose time is up */
    note_npf = 0.0; /* the next block says its own */
}

/* ------------------------------------------------------------ song state */

static int find_bank(const char *name)
{
    for (int i = 0; i < nbanks; i++)
        if (!strcmp(banks[i].name, name))
            return i;
    return -1;
}

static int pick_tag(const Bank *b, int tag, int fallback)
{
    int n = bank_count_tag(b, tag);
    if (!n)
        return fallback < b->nslices ? fallback : 0;
    return bank_find_tag(b, tag, rnd(n));
}

static void cell(Cell *c, int on, int hits, int steps, int rot)
{
    c->on = (uint8_t)on;
    c->hits = (uint8_t)hits;
    c->steps = (uint8_t)steps;
    c->rot = (uint8_t)(rot % steps);
}

static void defaults_for(Pattern *p)
{
    memset(p, 0, sizeof *p);
    for (int v = 0; v < NV; v++) {
        for (int q = 0; q < NP; q++)
            p->param[v][q] = param_def(v, q)->def;
        for (int r = 0; r < NROW; r++)
            cell(&p->cell[v][r], 0, r == ROW_HIT ? 4 : 1, 16, 0);
        cell(&p->acc[v], 0, 4, 16, 0); /* off: the beats, once switched on */
    }
}

int pattern_mutate(unsigned seed, char *out, int n)
{
    static const char *const rown[NROW] = {"HIT", "ROLL", "ALT"};
    unsigned r = seed ? seed : 1;
#define MRAND(m) ((int)((r = r * 1664525u + 1013904223u) >> 8) % (m))
    Pattern *p = &song.pat;
    int want = 2 + MRAND(2), done = 0, len = 0;
    out[0] = 0;
    for (int tries = 0; tries < 64 && done < want; tries++) {
        int v = MRAND(NV);
        if (p->mute[v] || !p->cell[v][ROW_HIT].on)
            continue;
        int kind = MRAND(v < NBRK ? 5 : 4), row = MRAND(NROW);
        Cell *c = &p->cell[v][row];
        char what[40];
        switch (kind) {
        case 0: /* a hit more or fewer */
        case 1: {
            if (!c->on)
                continue;
            if (p->step_seq[v]) { /* a step on or off (the HIT cell never left empty) */
                int k = MRAND(c->steps);
                if (cell_step_flip(p, v, row, k) == 0 && row == ROW_HIT && !c->hits) {
                    cell_step_flip(p, v, row, k);
                    continue;
                }
                snprintf(what, sizeof what, "%s %s %d/%d", voice_names[v], rown[row], c->hits, c->steps);
                break;
            }
            int h = clampi(c->hits + (MRAND(2) ? 1 : -1), row == ROW_HIT ? 1 : 0, c->steps);
            if (h == c->hits)
                continue;
            c->hits = (uint8_t)h;
            snprintf(what, sizeof what, "%s %s %d/%d", voice_names[v], rown[row], h, c->steps);
            break;
        }
        case 2: /* turned */
            if (!c->on || c->steps < 2)
                continue;
            if (p->step_seq[v])
                cell_step_turn(p, v, row, 1 + MRAND(3));
            else
                c->rot = (uint8_t)((c->rot + 1 + MRAND(3)) % c->steps);
            snprintf(what, sizeof what, "%s %s TURNED", voice_names[v], rown[row]);
            break;
        case 3: /* the ALT cell on or off (with steps: its steps are what it plays) */
            if (p->step_seq[v])
                continue;
            c = &p->cell[v][ROW_ALT];
            c->on = !c->on;
            snprintf(what, sizeof what, "%s ALT %s", voice_names[v], c->on ? "ON" : "OFF");
            break;
        default: { /* another slice */
            int hi = param_max(v, B_SLICE), lo = param_min(v, B_SLICE);
            if (hi <= lo)
                continue;
            int x = p->param[v][B_SLICE] + (MRAND(2) ? 1 : -1);
            x = x > hi ? lo : x < lo ? hi : x;
            p->param[v][B_SLICE] = x;
            snprintf(what, sizeof what, "%s SLICE %d", voice_names[v], x + 1);
            break;
        }
        }
        len += snprintf(out + len, (size_t)(n - len > 0 ? n - len : 0), "%s%s", done ? ", " : "", what);
        if (len >= n)
            len = n - 1;
        done++;
    }
#undef MRAND
    song_clamp();
    return done;
}

/* the parts of a pattern that stay (GEN_*), copied from what it was: a lane's rhythm with its accents, chances,
 * steps, locks and rate, a channel's sound with its MOTION. A step's lock on a slice goes with the breaks */
static void keep_parts(Pattern *p, const Pattern *was, const uint8_t *keep)
{
    static const uint8_t bass_part[NBASS_P] = {
        [S_WAVE] = GEN_BASSSND, [S_ROOT] = GEN_KEY, [S_OCT] = GEN_BASSLINE, [S_RIFF] = GEN_BASSLINE,
        [S_LEN] = GEN_BASSLINE, [S_GLIDE] = GEN_BASSLINE, [S_CUT] = GEN_BASSSND, [S_RES] = GEN_BASSSND,
        [S_WIDTH] = GEN_BASSSND, [S_DRIVE] = GEN_BASSSND, [S_ROLL] = GEN_BASSLINE, [S_ALT] = GEN_BASSLINE,
        [S_ENV] = GEN_BASSSND, [S_DECAY] = GEN_BASSSND, [S_WOBBLE] = GEN_BASSSND, [S_DEPTH] = GEN_BASSSND,
        [S_OSC2] = GEN_BASSSND, [S_FORMANT] = GEN_BASSSND, [S_VOWEL] = GEN_BASSSND, [S_TALK] = GEN_BASSSND,
        [S_SHAPE] = GEN_BASSSND, [S_STEPS] = GEN_BASSSND, [S_DETUNE] = GEN_BASSSND,
    };
    for (int v = 0; v < NV; v++) {
        for (int q = 0; q < nparam(v); q++) {
            int part = v == V_BASS                                                                ? bass_part[q]
                       : q == B_BANK || q == B_SLICE || q == B_MODE || q == B_RANGE ? GEN_BREAKS
                       : q == B_ROLL || q == B_ALT                                                ? GEN_RHYTHM
                                                                                                  : GEN_SOUND;
            if (keep[part])
                p->param[v][q] = was->param[v][q];
        }
        if (keep[v == V_BASS ? GEN_BASSSND : GEN_SOUND])
            memcpy(p->mv[v], was->mv[v], sizeof p->mv[v]);
        if (!keep[v == V_BASS ? GEN_BASSLINE : GEN_RHYTHM])
            continue;
        memcpy(p->cell[v], was->cell[v], sizeof p->cell[v]);
        memcpy(p->skip[v], was->skip[v], sizeof p->skip[v]);
        memcpy(p->step_mask[v], was->step_mask[v], sizeof p->step_mask[v]);
        memcpy(p->lock[v], was->lock[v], sizeof p->lock[v]);
        p->acc[v] = was->acc[v];
        p->acc_depth[v] = was->acc_depth[v];
        p->step_seq[v] = was->step_seq[v];
        p->rate[v] = was->rate[v];
        for (int i = 0; i < MAX_STEPS && v < NBRK && !keep[GEN_BREAKS]; i++)
            p->lock[v][i].slice = 0;
    }
    if (keep[GEN_BASSLINE]) {
        memcpy(p->riff, was->riff, sizeof p->riff);
        p->riff_n = was->riff_n;
    }
}

/* WILD: a jungle skeleton (kicks, a backbeat, ghosts, the break running, a
 * sub line) with everything around it drawn freely */
static void generate_wild(Pattern *p, int talk)
{
    /* the main break: a loop with plenty of slices, often the Amen */
    int loops[MAX_BANKS], nl = 0;
    for (int i = 0; i < nbanks; i++)
        if (banks[i].nslices >= 8 && strcmp(banks[i].name, "JUNGLE"))
            loops[nl++] = i;
    int amen = find_bank("AMEN");
    int main_b = amen >= 0 && rnd(100) < 45 ? amen : nl ? loops[rnd(nl)] : 0;
    int second = nl ? loops[rnd(nl)] : main_b;
    const Bank *mb = &banks[main_b];
    int *P;

    /* BRK1: kicks */
    P = p->param[0];
    P[B_BANK] = main_b;
    P[B_SLICE] = pick_tag(mb, TAG_KICK, 0);
    P[B_MODE] = MODE_FIX;
    static const int kick_pats[][3] = {{2, 16, 0}, {3, 16, 0}, {3, 8, 0}, {5, 16, 0}, {2, 16, 0}, {3, 16, 0}};
    const int *kp = kick_pats[rnd(6)];
    cell(&p->cell[0][ROW_HIT], 1, kp[0], kp[1], kp[2]);
    cell(&p->cell[0][ROW_ROLL], 0, 1, 16, 14);
    cell(&p->cell[0][ROW_ALT], rnd(100) < 30, 1, 16, 6 + rnd(4));
    P[B_ALT] = ALT_OCTDN;
    P[B_COMP] = 30 + rnd(40);

    /* BRK2: the backbeat snare */
    P = p->param[1];
    P[B_BANK] = main_b;
    P[B_SLICE] = pick_tag(mb, TAG_SNARE, mb->nslices > 2 ? 2 : 0);
    P[B_MODE] = MODE_FIX;
    cell(&p->cell[1][ROW_HIT], 1, 2, 16, 4);
    cell(&p->cell[1][ROW_ROLL], rnd(100) < 65, 1, rnd(2) ? 16 : 32, rnd(2) ? 15 : 14);
    P[B_ROLL] = 1 + rnd(3);
    cell(&p->cell[1][ROW_ALT], rnd(100) < 50, 1, 32, 28 + rnd(3));
    P[B_ALT] = rnd(3) ? ALT_REV : ALT_OCTUP;
    P[B_COMP] = 20 + rnd(50);

    /* BRK3: ghosts and hats walking through a run of slices */
    P = p->param[2];
    P[B_BANK] = rnd(2) ? main_b : second;
    const Bank *b3 = &banks[P[B_BANK]];
    P[B_RANGE] = 3 + rnd(6);
    P[B_SLICE] = rnd(b3->nslices > P[B_RANGE] ? b3->nslices - P[B_RANGE] : 1);
    P[B_MODE] = rnd(2) ? MODE_WALK : MODE_RAND;
    cell(&p->cell[2][ROW_HIT], 1, 5 + rnd(6), 16, rnd(16));
    cell(&p->cell[2][ROW_ROLL], rnd(100) < 25, 1, 13, rnd(13));
    cell(&p->cell[2][ROW_ALT], rnd(100) < 60, 2 + rnd(2), 7 + rnd(7), rnd(7));
    P[B_ALT] = rnd(2) ? ALT_REV : ALT_NEXT;
    P[B_TONE] = rnd(2) ? 10 + rnd(20) : 0;
    P[B_BITS] = rnd(3) ? 24 : 8 + rnd(5);

    /* BRK4: the break running straight, with hits dropped out */
    P = p->param[3];
    P[B_BANK] = second;
    P[B_MODE] = MODE_GRID;
    static const int grid_hits[] = {16, 16, 14, 12, 11};
    cell(&p->cell[3][ROW_HIT], rnd(100) < 75, grid_hits[rnd(5)], 16, rnd(4));
    cell(&p->cell[3][ROW_ROLL], 0, 1, 16, 0);
    cell(&p->cell[3][ROW_ALT], rnd(100) < 40, 1 + rnd(2), 13 + rnd(4), rnd(13));
    P[B_ALT] = rnd(2) ? ALT_REV : ALT_OCTUP;
    P[B_TONE] = rnd(2) ? 0 : 5 + rnd(15);
    P[B_RATE] = rnd(3) ? 0 : 6 + rnd(8);

    /* BASS */
    P = p->param[V_BASS];
    int r = rnd(100);
    if (nbass && r < 35)
        P[S_WAVE] = NWAVE_SYNTH + rnd(nbass);
    else
        P[S_WAVE] = r < 70 ? WAVE_SUB : r < 85 ? WAVE_REESE : r < 93 ? WAVE_808 : WAVE_GROWL;
    static const int roots[] = {2, 4, 5, 7, 9};
    P[S_ROOT] = roots[rnd(5)];
    P[S_OCT] = 1;
    P[S_RIFF] = rnd(NRIFF);
    static const int bass_pats[][3] = {{1, 16, 0}, {2, 16, 0}, {3, 16, 0}, {2, 16, 6}, {3, 16, 2}, {2, 32, 0}};
    const int *bp = bass_pats[rnd(6)];
    cell(&p->cell[V_BASS][ROW_HIT], 1, bp[0], bp[1], bp[2]);
    cell(&p->cell[V_BASS][ROW_ROLL], 0, 1, 16, 0);
    cell(&p->cell[V_BASS][ROW_ALT], rnd(100) < 35, 1, 32, 8 + rnd(20));
    P[S_ALT] = rnd(2) ? BALT_SLIDE : BALT_OCTUP;
    P[S_LEN] = 6 + rnd(12);
    P[S_GLIDE] = rnd(40);
    P[S_CUT] = 35 + rnd(40);
    P[S_WIDTH] = 20 + rnd(60);
    if (talk && (P[S_WAVE] == WAVE_REESE || P[S_WAVE] == WAVE_GROWL) && rnd(100) < 40) { /* some of those talk */
        P[S_OSC2] = rnd(3);
        P[S_FORMANT] = 50 + rnd(40);
        P[S_VOWEL] = 20 + rnd(60);
        P[S_TALK] = 40 + rnd(60);
        P[S_STEPS] = rnd(NBSTEPS);
        P[S_CUT] = 65 + rnd(25); /* room for the vowels */
    }
}

static int is_loop(const Bank *b) { return b->nslices >= 8 && strcmp(b->name, "JUNGLE"); }
static int whole_bars(const Bank *b) { return b->steps > 0 && b->steps % 16 == 0; }

/* its drummer plays the backbeat: a snare louder than the kick on steps 4 and 12, so it runs along with another's */
int bank_backbeat(const Bank *b)
{
    Groove g;
    bank_groove(b, 0, &g);
    return g.snare[4] >= 0.55f && g.snare[12] >= 0.55f && g.kick[4] < g.snare[4] && g.kick[12] < g.snare[12];
}

/* a loop of the set, any as likely but the one there was before, which is less so; whole: only one that spans whole
 * bars, so GRID stays on the bar; backbeat: only one with the backbeat. -1: none */
static int pick_loop(int whole, int backbeat, int before)
{
    int n = 0, at = -1;
    for (int i = 0; i < nbanks; i++) {
        const Bank *b = &banks[i];
        if (!is_loop(b) || (whole && !whole_bars(b)) || (backbeat && !bank_backbeat(b)))
            continue;
        int w = i == before ? 1 : 4;
        n += w;
        if (rnd(n) < w)
            at = i;
    }
    return at;
}

/* one of the break's strong kicks (or snares), as its analysis has them: near the most there is, and more that than the other */
static int pick_drum(const Bank *b, int snare)
{
    const uint8_t *a = snare ? b->snare : b->kick, *o = snare ? b->kick : b->snare;
    int c[MAX_SLICES], n = 0, best = 0;
    for (int i = 0; i < b->nslices; i++) {
        if (a[i] - o[i] / 2 > a[best] - o[best] / 2)
            best = i;
        if (a[i] >= 65 && a[i] > o[i])
            c[n++] = i;
    }
    return n ? c[rnd(n)] : best;
}

/* where a run of n slices starts, with little of a kick or a loud snare in it: one of the quieter third of the
 * break's runs, for ghosts and hats that sit between BRK1 and BRK2 */
static int pick_ghosts(const Bank *b, int n)
{
    int at[MAX_SLICES], loud[MAX_SLICES], nc = 0;
    for (int i = 0; i == 0 || i + n <= b->nslices; i++) {
        int l = 0;
        for (int k = i; k < i + n && k < b->nslices; k++)
            l += b->kick[k] + (b->snare[k] > 60 ? b->snare[k] : 0);
        int j = nc++;
        for (; j > 0 && loud[j - 1] > l; j--)
            loud[j] = loud[j - 1], at[j] = at[j - 1];
        loud[j] = l, at[j] = i;
    }
    return at[rnd((nc + 2) / 3)];
}

/* the hits of a whole cell over two bars */
static uint32_t cell_mask(const Cell *c)
{
    uint32_t m = 0;
    for (int i = 0; i < 32 && c->on; i++)
        m |= (uint32_t)euclid_hit(c, i) << i;
    return m;
}

/* the length of a run (3 to 8 slices) that comes round with n hits, 0 if none does */
static int run_len(int n)
{
    int r[6], k = 0;
    for (int i = 3; i <= 8; i++)
        if (n && n % i == 0)
            r[k++] = i;
    return k ? r[rnd(k)] : 0;
}

/* the cell on a Euclidean rhythm near want (how much each 16th of two bars asks for a hit): lo to hi hits a bar, of
 * those that hit every step in must and none in never, one of the best few. runs: only as many hits as a run of
 * slices comes round with. Returns 0, the cell as it was, if none will do */
static int fit_cell(Cell *c, const float *want, int lo, int hi, uint32_t must, uint32_t never, int runs)
{
    enum { TOP = 6 };
    Cell top[TOP];
    float score[TOP];
    int n = 0;
    for (int steps = 8; steps <= 32; steps *= 2)
        for (int hits = 1; hits <= steps; hits++) {
            int all = hits * 32 / steps, r = 0;
            if (all < 2 * lo || all > 2 * hi)
                continue;
            for (int i = 3; i <= 8; i++)
                r |= all % i == 0;
            if (runs && !r)
                continue;
            Cell e = {1, (uint8_t)steps, (uint8_t)hits, 0};
            uint32_t base = cell_mask(&e);
            for (int rot = 0; rot < steps; rot++) {
                uint32_t m = rot ? base << rot | base >> (32 - rot) : base;
                if ((m & must) != must || (m & never) || (rot && m == base))
                    continue;
                if (steps > 8 && m == (m << steps / 2 | m >> (32 - steps / 2)))
                    continue; /* the same as a shorter cell */
                float s = 0.f;
                for (int i = 0; i < 32; i++)
                    s += m >> i & 1 ? want[i] - 0.4f : 0.4f - want[i];
                int j = n < TOP ? n++ : s > score[TOP - 1] ? TOP - 1 : -1;
                if (j < 0)
                    continue;
                for (; j > 0 && score[j - 1] < s; j--)
                    score[j] = score[j - 1], top[j] = top[j - 1];
                score[j] = s, e.rot = (uint8_t)rot, top[j] = e;
            }
        }
    if (!n)
        return 0;
    *c = top[rnd(n)];
    return 1;
}

/* want: a break's groove, pulled about at random by up to blur */
static void blurred(float *want, const float *g, float blur)
{
    for (int i = 0; i < 32; i++)
        want[i] = g[i] + blur * (float)(rnd(201) - 100) / 100.f;
}

/* point an ALT or ROLL cell at one of the channel's own hits in the second bar,
 * off the downbeat and the backbeat: it varies a hit rather than adding one */
static void vary_hit(Cell *c, uint32_t hits, uint32_t back, int on)
{
    int s[16], n = 0;
    for (int i = 17; i < 32; i++)
        if (hits & ~back & 1u << i)
            s[n++] = i;
    cell(c, on && n, 1, 32, n ? s[rnd(n)] : 0);
}

/* the bass's own riff, for RIFF USER: a phrase in the minor pentatonic from the root, no lower than a small speaker plays */
static void write_riff(Pattern *p, int root)
{
    static const int8_t notes[] = {0, 0, 0, 3, 3, 5, 7, 7, 10, 12, -2, -5};
    static const uint8_t lens[] = {2, 3, 4, 4, 4, 6, 8, 8};
    p->riff_n = lens[rnd(8)];
    for (int k = 1; k < p->riff_n; k++) {
        int x = notes[rnd(12)];
        p->riff[k] = (int8_t)(x < 0 && root + x < 0 ? x + 12 : x);
    }
}

/* TIGHT and LOOSE: every channel is chosen to fit the others, from what the set's breaks play (bank_groove). One
 * break gives the rhythm, by the Euclidean cells nearest its kicks and ghosts, and one, often another, the sound:
 * the kick, the snare and mostly the ghosts. The kicks and ghosts leave the backbeat to the snare; the break running
 * underneath has the same backbeat and keeps its low end out of the way; the bass starts on the one, often with the
 * kick. TIGHT repeats every two bars (GRID runs its break's length). LOOSE strays further from the break's rhythm,
 * mixes the drums of several and adds odd-length ALTs and random slices. was and keep: the parts that stay, which the
 * rest is fitted to. */
static void generate_fitted(Pattern *p, int loose, int talk, const Pattern *was, const uint8_t *keep)
{
    int *P;
    float want[32], blur = loose ? 0.6f : 0.3f;
    Groove g;

    /* ---- the breaks: the main one, and the one whose rhythm this is */
    int before = was->param[0][B_BANK], main_b = keep[GEN_BREAKS] ? before : pick_loop(0, 0, before);
    if (main_b < 0 || main_b >= nbanks)
        main_b = 0;
    int groove = rnd(2) ? main_b : pick_loop(0, 0, -1);
    const Bank *mb = &banks[main_b], *gb = &banks[groove < 0 ? main_b : groove];
    bank_groove(gb, rnd(8), &g);

    /* ---- the rhythm. BRK2: the backbeat, now and then in half time, with a roll or a turned snare leading out of the
     * phrase or where the break has a ghost snare */
    int half = rnd(100) < 12;
    uint32_t back = half ? 0x01000100u : 0x10101010u, one = 0x00000001u;
    cell(&p->cell[1][ROW_HIT], 1, half ? 1 : 2, 16, half ? 8 : 4);
    cell(&p->cell[1][ROW_ROLL], rnd(100) < 50, 1, 32, 28 + rnd(4));
    p->param[1][B_ROLL] = rnd(3) ? 2 : rnd(4);
    int turn = 13 + rnd(19);
    for (int k = 0; k < 8 && g.snare[turn] < 0.3f; k++)
        turn = 13 + rnd(19);
    cell(&p->cell[1][ROW_ALT], rnd(100) < 60, 1, 32, turn);
    static const int turns[] = {ALT_REV, ALT_REV, ALT_NEXT, ALT_OCTUP, ALT_OCTDN};
    p->param[1][B_ALT] = turns[rnd(5)];

    /* BRK1: the break's kicks, on the one and off the backbeat */
    Cell *kick = &p->cell[0][ROW_HIT];
    blurred(want, g.kick, blur);
    if (!fit_cell(kick, want, half ? 1 : 2, 3 + rnd(3), one, back, 0))
        cell(kick, 1, 3, 16, 0);
    uint32_t kicks = cell_mask(kick);
    int miss = -1;
    for (int i = 1; i < 32; i++) /* a kick of the break's that no even spacing has: the ALT cell plays the strongest */
        if (!((kicks | back) >> i & 1) && want[i] > 0.45f && (miss < 0 || want[i] > want[miss]))
            miss = i;
    if (miss > 0 && rnd(100) < 60)
        cell(&p->cell[0][ROW_ALT], 1, 1, rnd(2) ? 16 : 32, miss);
    else
        vary_hit(&p->cell[0][ROW_ALT], kicks, back, rnd(100) < 35);
    p->param[0][B_ALT] = rnd(2) ? ALT_OCTDN : rnd(2) ? ALT_NEXT : ALT_REV;
    vary_hit(&p->cell[0][ROW_ROLL], kicks, back, rnd(100) < 15);
    p->param[0][B_ROLL] = 0;

    /* BRK3: its other hits, ghosts between the snares; now and then over the kicks too */
    Cell *ghost = &p->cell[2][ROW_HIT];
    float shy = 0.1f * (float)rnd(8);
    for (int i = 0; i < 32; i++)
        g.kick[i] = g.hit[i] + 0.3f - (kicks >> i & 1 ? shy : 0.f);
    blurred(want, g.kick, blur + 0.2f);
    int busy = 3 + rnd(6);
    if (!fit_cell(ghost, want, busy, busy + 2, 0, loose && rnd(2) ? 0 : back, 1))
        cell(ghost, 1, 6, 16, 1);
    uint32_t ghosts = cell_mask(ghost);
    vary_hit(&p->cell[2][ROW_ROLL], ghosts, back, rnd(100) < 30);
    p->param[2][B_ROLL] = rnd(2);
    if (loose && rnd(2))
        cell(&p->cell[2][ROW_ALT], 1, 2, 7 + rnd(7), rnd(7));
    else
        vary_hit(&p->cell[2][ROW_ALT], ghosts, back, rnd(100) < 65);
    static const int flips[] = {ALT_REV, ALT_NEXT, ALT_OCTUP, ALT_OCTDN};
    p->param[2][B_ALT] = flips[rnd(4)];

    /* BRK4: a break running, never without its downbeat and the backbeat */
    Cell *grid = &p->cell[3][ROW_HIT];
    blurred(want, g.hit, blur + 0.3f);
    int thin = rnd(3) ? 9 + rnd(5) : 16;
    if (!fit_cell(grid, want, thin, thin + 2, one | one << 16 | back, 0, 0))
        cell(grid, 1, 16, 16, 0);
    grid->on = rnd(100) < (half ? 40 : 80);
    vary_hit(&p->cell[3][ROW_ALT], cell_mask(grid), back, rnd(100) < 45);
    p->param[3][B_ALT] = loose && rnd(2) ? ALT_OCTUP : ALT_REV;

    /* the accents: where the break is loud. A variation may skip a pass */
    for (int v = 2; v < 4; v++) {
        blurred(want, g.hit, blur);
        if (rnd(100) < 55 && fit_cell(&p->acc[v], want, 2, 8, 0, 0, 0))
            p->acc_depth[v] = (uint8_t)(15 + rnd(loose ? 46 : 31));
    }
    for (int v = 0; v < NBRK; v++)
        for (int r = ROW_ROLL; r <= ROW_ALT; r++)
            if (rnd(2))
                p->skip[v][r] = (uint8_t)(20 + 10 * rnd(5));
    keep_parts(p, was, keep);
    kicks = cell_mask(kick), ghosts = cell_mask(ghost);

    /* ---- the slices */
    int other = loose && rnd(2) ? pick_loop(0, 0, main_b) : main_b;
    if (other < 0)
        other = main_b;
    p->param[0][B_BANK] = main_b, p->param[1][B_BANK] = other;
    p->param[0][B_SLICE] = pick_drum(mb, 0);
    p->param[1][B_SLICE] = pick_drum(&banks[other], 1);

    /* the ghosts go through a run that comes round with the two bars */
    P = p->param[2];
    int third = rnd(100) < (loose ? 60 : 35) ? pick_loop(0, !loose, main_b) : main_b;
    P[B_BANK] = third < 0 ? main_b : third;
    int nh = popcount32(ghosts), run = run_len(nh);
    static const int ways[] = {MODE_WALK, MODE_WALK, MODE_BACK, MODE_SHUF, MODE_BOUNCE};
    P[B_MODE] = loose && rnd(100) < 35 ? MODE_RAND : ways[rnd(5)];
    if (P[B_MODE] == MODE_BOUNCE) { /* there and back in 2 or 3 fewer hits than twice the run */
        run = 0;
        for (int r = 3 + rnd(4), k = 0; k < 6 && !run; k++, r = r == 8 ? 3 : r + 1)
            run = nh && nh % (2 * r - 2) == 0 ? r : 0;
        if (!run)
            P[B_MODE] = MODE_WALK, run = run_len(nh);
    }
    P[B_RANGE] = run ? run : 4;
    P[B_SLICE] = pick_ghosts(&banks[P[B_BANK]], P[B_RANGE]);

    /* the running break has to span whole bars, or it drifts off the beat, and have the snares' backbeat */
    P = p->param[3];
    int runs = whole_bars(mb) && bank_backbeat(mb) && rnd(2) ? main_b : pick_loop(1, 1, -1);
    if (runs < 0)
        runs = whole_bars(mb) ? main_b : pick_loop(1, 0, -1);
    P[B_BANK] = runs < 0 ? main_b : runs;
    P[B_MODE] = MODE_GRID;
    keep_parts(p, was, keep);

    /* ---- the sound: the drums tuned together, at most one channel lo-fi, slow movement on the layers only */
    int tune = rnd(3) ? rnd(9) - 4 : 0;
    for (int v = 0; v < NBRK; v++) {
        P = p->param[v];
        P[B_PITCH] = tune + (loose ? rnd(5) - 2 : 0);
        P[B_COMP] = v < 2 ? 25 + rnd(36) : rnd(2) ? 0 : rnd(31);
    }
    p->param[0][B_LEN] = rnd(3) ? 100 : 70 + rnd(31);
    p->param[1][B_LEN] = rnd(3) ? 100 : 75 + rnd(26);
    P = p->param[2];
    P[B_LEN] = rnd(3) ? 100 : 40 + rnd(41);
    P[B_TONE] = 11 + rnd(16);
    P[B_RESO] = rnd(3) ? 0 : 10 + rnd(26);
    if (rnd(100) < 25)
        P[B_DEPTH] = 20 + rnd(31), P[B_TO] = TO_PAN, P[B_LFO] = rnd(6), P[B_SHAPE] = rnd(2) ? SHAPE_SINE : SHAPE_RANDOM;
    P = p->param[3];
    P[B_TONE] = P[B_BANK] == p->param[0][B_BANK] ? 10 + rnd(11) : 17 + rnd(11);
    P[B_GATE] = rnd(5) ? GATE_OFF : GATE_16;
    if (rnd(100) < 30)
        P[B_DEPTH] = 8 + rnd(18), P[B_LFO] = rnd(4), P[B_SHAPE] = rnd(2) ? SHAPE_SINE : SHAPE_TRI;
    int lofi = rnd(6);
    if (lofi == 0 || lofi == 1)
        p->param[2 + lofi][B_BITS] = loose ? 7 + rnd(6) : 9 + rnd(4);
    else if (lofi == 2 || lofi == 3)
        p->param[lofi][B_RATE] = loose ? 5 + rnd(10) : 4 + rnd(6);

    /* ---- the key and the bass line: from the one, with the kicks or near them */
    P = p->param[V_BASS];
    P[S_ROOT] = 2 + rnd(8);
    keep_parts(p, was, keep);
    Cell *line = &p->cell[V_BASS][ROW_HIT];
    if (rnd(100) < 35 && !p->step_seq[0] && !p->rate[0] && kicks & 1 && 32 % kick->steps == 0 && popcount32(kicks) <= 8)
        *line = *kick;
    else {
        for (int i = 0; i < 32; i++)
            g.kick[i] = 0.6f * (float)(kicks >> i & 1) + 0.2f * (float)(ghosts >> i & 1);
        blurred(want, g.kick, blur + 0.2f);
        int sparse = 1 + rnd(3);
        if (!fit_cell(line, want, sparse, sparse + 2, one, 0, 0))
            cell(line, 1, 2, 16, 0);
    }
    uint32_t notes = cell_mask(line);
    vary_hit(&p->cell[V_BASS][ROW_ALT], notes, 0, rnd(100) < 40);
    static const int bends[] = {BALT_SLIDE, BALT_SLIDE, BALT_OCTUP, BALT_FIFTH, BALT_REST};
    P[S_ALT] = bends[rnd(5)];
    static const int riff_pick[] = {0, 1, 2, 3, 4, 5, 8, 9}; /* ROOT OCTAVE DUB MINOR DROP RISE FIFTHS ROLLER */
    P[S_RIFF] = rnd(100) < 60 ? RIFF_USER : loose ? rnd(NRIFF) : riff_pick[rnd(8)];
    if (P[S_RIFF] == RIFF_USER)
        write_riff(p, P[S_ROOT]);
    P[S_LEN] = clampi(32 * (50 + rnd(51)) / (100 * popcount32(notes)), 3, 16);
    P[S_GLIDE] = rnd(3) ? 5 + rnd(31) : 0;

    /* ---- its sound. A sample whose pitch is far from a sub's is a glide or an effect */
    int smp[MAX_BASS], ns = 0;
    for (int i = 0; i < nbass; i++)
        if (bass_smp[i].root_hz > 30.f && bass_smp[i].root_hz < (loose ? 150.f : 80.f))
            smp[ns++] = i;
    int r = rnd(100);
    if (ns && r < 35)
        P[S_WAVE] = NWAVE_SYNTH + smp[rnd(ns)];
    else
        P[S_WAVE] = r < 60 ? WAVE_SUB : r < 82 ? WAVE_REESE : r < 95 ? WAVE_808 : WAVE_GROWL;
    P[S_CUT] = 40 + rnd(41);
    P[S_WIDTH] = 15 + rnd(56);
    P[S_DRIVE] = 5 + rnd(41);
    P[S_RES] = 5 + rnd(31);
    if (rnd(100) < 30) { /* a pluck */
        P[S_ENV] = 10 + rnd(36), P[S_DECAY] = 25 + rnd(51);
        P[S_CUT] = 35 + rnd(26);
    }
    if (talk && rnd(100) < 40) { /* a mouth on a wave with the harmonics for it, at one steady rate in TIGHT */
        P[S_WAVE] = loose && rnd(2) ? WAVE_GROWL : WAVE_REESE;
        P[S_FORMANT] = 40 + rnd(31);
        P[S_VOWEL] = 30 + rnd(41);
        P[S_TALK] = 30 + rnd(41);
        P[S_STEPS] = loose ? rnd(NBSTEPS - 1) : 0;
        P[S_CUT] = 65 + rnd(16); /* room for the vowels */
        P[S_ENV] = 0;
    }
    else if (rnd(100) < 18) { /* the filter alone moving, on the beat or slower */
        P[S_DEPTH] = 12 + rnd(24);
        P[S_WOBBLE] = 1 + rnd(4);
    }
    /* the second oscillator: with the first only where there are harmonics to beat (two sines would come and go) */
    if (P[S_WAVE] < NWAVE_SYNTH && rnd(100) < 40) {
        int rich = P[S_WAVE] == WAVE_REESE || P[S_WAVE] == WAVE_GROWL;
        P[S_OSC2] = loose && rich && rnd(3) == 0 ? OSC2_FIFTH : rich && rnd(2) ? OSC2_SAME : OSC2_UP;
        P[S_DETUNE] = P[S_OSC2] == OSC2_SAME ? rnd(loose ? 31 : 16) : 0;
    }
}

/* A jungle pattern: kick chops, a backbeat snare with a roll and a
 * reversed hit, a walking ghost/hat channel, the break running straight
 * underneath, and a sub line. Every choice is drawn from seed. */
void pattern_generate(Pattern *p, unsigned seed, const BeatSet *set)
{
    static const BeatSet defaults;
    static Pattern was; /* (big; made with the sound locked, one at a time) */
    if (!set)
        set = &defaults;
    was = *p;
    grng = seed ? seed * 2654435761u : 0x2545f491u;
    if (!grng)
        grng = 1;
    for (int i = 0; i < 4; i++)
        gen_rand();
    defaults_for(p);
    if (nbanks && set->feel == FEEL_WILD)
        generate_wild(p, set->talk);
    else if (nbanks)
        generate_fitted(p, set->feel == FEEL_LOOSE, set->talk, &was, set->keep);
    keep_parts(p, &was, set->keep);
}

void song_clamp(void)
{
    Pattern *p = &song.pat;
    for (int v = 0; v < NV; v++) {
        p->step_seq[v] = p->step_seq[v] != 0;
        p->rate[v] = (int8_t)clampi(p->rate[v], RATE_SLOW, RATE_FAST);
        for (int q = 0; q < nparam(v); q++) {
            int x = p->param[v][q];
            /* the bank first, so the slice range follows it */
            p->param[v][q] = clampi(x, param_min(v, q), param_max(v, q));
        }
        for (int r = 0; r <= NROW; r++) {
            Cell *c = r < NROW ? &p->cell[v][r] : &p->acc[v];
            c->steps = (uint8_t)clampi(c->steps, 1, MAX_STEPS);
            c->hits = (uint8_t)clampi(c->hits, 0, c->steps);
            c->rot = (uint8_t)(c->rot % c->steps);
            if (p->step_seq[v])
                cell_step_sync(p, v, r);
            if (r < NROW)
                p->skip[v][r] = (uint8_t)clampi(p->skip[v][r], 0, 99);
        }
        p->acc_depth[v] = (uint8_t)clampi(p->acc_depth[v], 0, 100);
        for (int k = 0; k < NMOVE; k++) {
            Mover *m = &p->mv[v][k];
            m->shape = (uint8_t)clampi(m->shape, 0, NMSHAPE - 1);
            m->rate = (uint8_t)clampi(m->rate, 0, NRATE - 1);
            if (!move_target_ok(v, m->target))
                m->target = TG_NONE;
            m->depth = (int8_t)clampi(m->depth, -100, 100);
        }
        for (int i = 0; i < MAX_STEPS; i++) {
            p->lock[v][i].skip = (uint8_t)clampi(p->lock[v][i].skip, 0, 95);
            if (p->lock[v][i].pitch)
                p->lock[v][i].pitch = (uint8_t)clampi(p->lock[v][i].pitch, LOCK_PITCH0 + RIFF_LO, LOCK_PITCH0 + RIFF_HI);
            p->lock[v][i].cond = (uint8_t)clampi(p->lock[v][i].cond, 0, NCOND - 1);
            p->lock[v][i].roll = (uint8_t)clampi(p->lock[v][i].roll, 0, LOCK_OFF + NROLL_LOCK);
            p->lock[v][i].alt = (uint8_t)clampi(p->lock[v][i].alt, 0, LOCK_OFF + (v == V_BASS ? NBALT : NALT));
        }
    }
    p->riff_n = (uint8_t)clampi(p->riff_n, 0, RIFF_MAX);
    for (int k = 0; k < RIFF_MAX; k++)
        if (p->riff[k] != RIFF_REST)
            p->riff[k] = (int8_t)clampi(p->riff[k], RIFF_LO, RIFF_HI);
}

void engine_banks_changed(void)
{
    for (int v = 0; v < NBRK; v++) {
        brk[v].h[0].on = brk[v].h[1].on = 0;
        brk[v].h[0].b = brk[v].h[1].b = NULL;
        brk[v].rat_left = 0;
        live.slice[v] = 0;
        live.play_pos[v] = -1.f;
    }
    song_clamp();
}

void engine_bank_replaced(int i)
{
    const Bank *b = &banks[i];
    for (int v = 0; v < NBRK; v++) {
        for (int k = 0; k < 2; k++)
            if (brk[v].h[k].b == b)
                brk[v].h[k].on = 0, brk[v].h[k].b = NULL;
        if (song.pat.param[v][B_BANK] == i) {
            brk[v].rat_left = 0;
            live.slice[v] = 0;
            live.play_pos[v] = -1.f;
        }
    }
    song_clamp();
}

/* The default: the Amen chopped across the four channels over a sub */
/* the mute scenes until one is saved over: M1 (F1) the bass alone, every
 * break channel muted; M2 (F2) the breaks alone, the bass muted */
static void scene_default(int k)
{
    for (int v = 0; v < NV; v++) {
        song.scene_mute[k][v] = k == 0 ? v != V_BASS : v == V_BASS;
        song.scene_solo[k][v] = 0;
    }
    song.scene_used[k] = 1;
}

void song_default(void)
{
    memset(&song, 0, sizeof song);
    song.magic = SONG_MAGIC;
    song.size = sizeof song;
    song.bpm = 170.f;
    for (int v = 0; v < NV; v++) {
        song.vol[v] = 80;
        song.pan[v] = 0;
        song.send[v] = 0;
    }
    song.vol[2] = 62;
    song.vol[3] = 58;
    for (int k = 0; k < NSCENE; k++)
        scene_default(k);
    song.pan[2] = -20;
    song.pan[3] = 20;
    song.send[1] = 18;
    song.send[2] = 10;
    song.vol[V_BASS] = 78;
    song.master = 80;
    song.glue = 35;
    song.master_drive = 10;
    song.verb_time = 45;
    song.verb_tone = 40;
    song.sweep_rate = 2;
    song.sync_mode = SYNC_AUTO;
    song.switch_div = SW_BAR;
    song.out_mode = OUT_STEREO;
    song.clk_side = 0;
    song.clk_ppqn = 1; /* 2 PPQN: Pocket Operators, Volcas */
    song.clk_width = 5;

    Pattern *p = &song.pat;
    defaults_for(p);
    if (!nbanks)
        return;
    int amen = find_bank("AMEN");
    int b = amen >= 0 ? amen : 0;
    const Bank *bk = &banks[b];
    int *P;

    P = p->param[0]; /* kicks */
    P[B_BANK] = b;
    P[B_SLICE] = bank_find_tag(bk, TAG_KICK, 0) >= 0 ? bank_find_tag(bk, TAG_KICK, 0) : 0;
    P[B_COMP] = 40;
    cell(&p->cell[0][ROW_HIT], 1, 3, 16, 0);
    cell(&p->cell[0][ROW_ROLL], 0, 1, 16, 14);
    cell(&p->cell[0][ROW_ALT], 0, 1, 16, 10);
    P[B_ALT] = ALT_OCTDN;

    P = p->param[1]; /* snare */
    P[B_BANK] = b;
    P[B_SLICE] = bank_find_tag(bk, TAG_SNARE, 0) >= 0 ? bank_find_tag(bk, TAG_SNARE, 0) : 0;
    P[B_COMP] = 45;
    P[B_ROLL] = 2;
    cell(&p->cell[1][ROW_HIT], 1, 2, 16, 4);
    cell(&p->cell[1][ROW_ROLL], 1, 1, 32, 30);
    cell(&p->cell[1][ROW_ALT], 1, 1, 32, 15);
    P[B_ALT] = ALT_REV;

    P = p->param[2]; /* ghost chops */
    P[B_BANK] = b;
    P[B_SLICE] = bk->nslices > 12 ? 8 : 0;
    P[B_MODE] = MODE_WALK;
    P[B_RANGE] = 5;
    P[B_TONE] = 18;
    P[B_BITS] = 12;
    cell(&p->cell[2][ROW_HIT], 1, 7, 16, 1);
    cell(&p->cell[2][ROW_ROLL], 0, 1, 13, 5);
    cell(&p->cell[2][ROW_ALT], 1, 2, 11, 3);
    P[B_ALT] = ALT_REV;

    P = p->param[3]; /* the break straight */
    P[B_BANK] = b;
    P[B_MODE] = MODE_GRID;
    P[B_RATE] = 8;
    cell(&p->cell[3][ROW_HIT], 1, 13, 16, 0);
    cell(&p->cell[3][ROW_ROLL], 0, 1, 16, 0);
    cell(&p->cell[3][ROW_ALT], 1, 1, 15, 7);
    P[B_ALT] = ALT_OCTUP;

    P = p->param[V_BASS];
    P[S_WAVE] = WAVE_SUB;
    P[S_ROOT] = 5; /* F */
    P[S_OCT] = 1;
    P[S_RIFF] = 2; /* DUB */
    P[S_LEN] = 6;
    P[S_GLIDE] = 25;
    cell(&p->cell[V_BASS][ROW_HIT], 1, 3, 16, 0);
    cell(&p->cell[V_BASS][ROW_ROLL], 0, 1, 16, 0);
    cell(&p->cell[V_BASS][ROW_ALT], 1, 1, 32, 22);
    P[S_ALT] = BALT_SLIDE;
    song_clamp();
}

/* ------------------------------------------------- pattern slots / disk */

void slot_save(int i)
{
    *song_slot(&song, i) = song.pat;
    *song_slot_used(&song, i) = 1;
    slot_feel_out(i);
    live.cur_slot = i;
}

void slot_load(int i)
{
    if (!*song_slot_used(&song, i))
        return;
    if (live.playing)
        live.queued_slot = i;
    else
        pattern_load_now(i);
}

void slot_clear(int i)
{
    *song_slot_used(&song, i) = 0;
    song.slot_groove[i][0] = song.slot_groove[i][1] = 0;
    song.slot_feel[i][0] = song.slot_feel[i][1] = 0;
    memset(song.slot_in[i], 0, sizeof song.slot_in[i]);
    if (live.cur_slot == i)
        live.cur_slot = -1;
    if (live.queued_slot == i)
        live.queued_slot = -1;
    if (live.jr_target == i) /* (BLEND would go on toward what it held) */
        live.jr_target = -1;
}

/* Banks and bass samples are saved by name, so adding files to breaks/
 * or bass/ doesn't move a pattern onto other sounds. */
typedef struct {
    char bank[NV][8];
} Names;

static void names_of(const Pattern *p, Names *nm)
{
    memset(nm, 0, sizeof *nm);
    for (int v = 0; v < NBRK; v++)
        if (nbanks)
            memcpy(nm->bank[v], banks[clampi(p->param[v][B_BANK], 0, nbanks - 1)].name, 8);
    int w = p->param[V_BASS][S_WAVE];
    if (w >= NWAVE_SYNTH && w - NWAVE_SYNTH < nbass)
        memcpy(nm->bank[V_BASS], bass_smp[w - NWAVE_SYNTH].name, 8);
}

static void resolve(Pattern *p, const Names *nm)
{
    for (int v = 0; v < NBRK; v++) {
        int i = find_bank(nm->bank[v]);
        if (i >= 0)
            p->param[v][B_BANK] = i;
    }
    if (nm->bank[V_BASS][0]) {
        for (int i = 0; i < nbass; i++)
            if (!strcmp(bass_smp[i].name, nm->bank[V_BASS]))
                p->param[V_BASS][S_WAVE] = NWAVE_SYNTH + i;
    }
}

/* why the last save or load failed, for the screen and the log */
static char song_err[48];
const char *song_error(void) { return song_err; }

static void song_fail(const char *what, const char *path, int err)
{
    snprintf(song_err, sizeof song_err, "%s",
             err == ENOSPC   ? "THE SD CARD IS FULL"
             : err == EROFS  ? "THE SD CARD IS READ-ONLY"
             : err == EACCES || err == EPERM ? "NO PERMISSION"
             : err == ENOENT ? "NO SUCH FILE"
             : err == EINVAL ? "NOT A SONG FILE"
             : err == EIO    ? "THE SD CARD HAD AN ERROR"
             : err == ENOTDIR || err == EEXIST ? "A FILE IS IN THE WAY"
                             : "FILE ERROR");
    fprintf(stderr, "song: couldn't %s %s: %s\n", what, path, err == EINVAL ? "not a song file, or a damaged one" : strerror(err));
}

static int song_read(const char *path, Song *s);

static int song_read_file(const char *path, Song *s, Names *nm);
int song_file_set(const char *path, char *out, int n)
{
    static Song s;
    static Names nm[1 + NSLOT];
    if (!song_read_file(path, &s, nm))
        return 0;
    snprintf(out, n, "%s", s.break_set);
    return 1;
}

int song_folder_ready(const char *dir)
{
    struct stat st;
    if (stat(dir, &st) == 0) {
        if (S_ISDIR(st.st_mode))
            return 1;
        song_fail("make the folder", dir, ENOTDIR);
        return 0;
    }
    if (mkdir(dir, 0755) == 0)
        return 1;
    song_fail("make the folder", dir, errno);
    return 0;
}

/* a song as it goes into its file: the song, then the names of A..H's banks straight after it, where older versions
 * look for them, then those of I and J. Made with the sound locked (the banks' names, the set), written without */
static Song pack;
static Names pack_nm[1 + NSLOT];

static void song_pack(const Song *src)
{
    pack = *src;
    names_of(&pack.pat, &pack_nm[0]);
    for (int i = 0; i < NSLOT; i++)
        names_of(song_slot(&pack, i), &pack_nm[1 + i]);
    pack.magic = SONG_MAGIC;
    pack.size = sizeof pack;
    /* the set of breaks in now, which the song's bank names belong to */
    snprintf(pack.break_set, sizeof pack.break_set, "%s",
             breaks_set_current() >= 0 ? breaks_set_name(breaks_set_current()) : "");
}

struct SongFile { /* the file, byte for byte */
    Song song;
    Names nm[1 + NSLOT];
};
_Static_assert(sizeof(SongFile) == sizeof(Song) + sizeof(Names) * (1 + NSLOT), "no gap between the song and the names");

SongFile *song_save_copy(void)
{
    SongFile *f = malloc(sizeof *f);
    if (f)
        f->song = pack, memcpy(f->nm, pack_nm, sizeof f->nm);
    return f;
}

/* whether path looks whole: a song's header, and all the song it says it has */
static int song_whole(const char *path)
{
    uint32_t hdr[2];
    struct stat st;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    int ok = fread(hdr, sizeof hdr, 1, f) == 1 && stat(path, &st) == 0;
    fclose(f);
    return ok && (hdr[0] == SONG_MAGIC || hdr[0] == SONG_MAGIC_V1 || hdr[0] == SONG_MAGIC_V2 || hdr[0] == SONG_MAGIC_V3 ||
                  hdr[0] == SONG_MAGIC_V4 || hdr[0] == SONG_MAGIC_V5 || hdr[0] == SONG_MAGIC_V6 || hdr[0] == SONG_MAGIC_V7) &&
           (uint64_t)st.st_size >= (uint64_t)hdr[1] + sizeof(Names) * (1 + NSLOT_V4);
}

int song_file_put(const SongFile *s, const char *path) { return file_keep(path, s, sizeof *s, song_whole); }

void song_save_failed(const char *path, int err) { song_fail("save", path, err); }

static int song_pack_write(const char *path)
{
    SongFile *f = song_save_copy();
    int err = f ? song_file_put(f, path) : ENOMEM;
    free(f);
    if (err)
        song_fail("save", path, err);
    return !err;
}

static int song_write(const char *path, const Song *src)
{
    song_pack(src);
    return song_pack_write(path);
}

void song_save_prepare(float bpm)
{
    song_pack(&song);
    pack.bpm = bpm;
}

int song_save_write(const char *path) { return song_pack_write(path); }

int song_save(const char *path)
{
    song.magic = SONG_MAGIC;
    song.size = sizeof song;
    return song_write(path, &song);
}

/* a song in an older layout ("CST1", from 1, to "CST7", from 7: engine.h) into s in this one, n bytes of it, what is
 * new off (0, or a param's default). Returns the size the song has in this layout, so the checks for older versions still work */
size_t song_upgrade(const unsigned char *in, size_t n, Song *s, int from)
{
    const size_t old_pat = from == 1   ? sizeof(PatternV11)
                           : from == 2 ? sizeof(PatternV12)
                           : from == 3 ? PATTERN_V13_SIZE
                           : from == 4 ? PATTERN_V16_SIZE
                           : from == 5 ? PATTERN_V18_SIZE
                           : from == 6 ? PATTERN_V21_SIZE
                                       : PATTERN_V22_SIZE;
    /* an old pattern: its cells, np_old params a channel, then from its mutes on as now, so far */
    const int np_old = from == 1 ? NP_V11 : from <= 5 ? NP_V18 : NP, np_bass = from <= 5 ? NBASS_P_V18 : NP;
    const size_t rest = from <= 2 ? sizeof s->pat.mute : (from == 3 ? offsetof(Pattern, step_mask)
                                                          : from == 4 ? offsetof(Pattern, lock)
                                                          : from <= 6 ? offsetof(Pattern, rate) : offsetof(Pattern, mv)) -
                                                             offsetof(Pattern, mute);
    unsigned char *out = (unsigned char *)s;
    size_t o = 0, w = 0;     /* where in the old song, and in s */
    size_t ends[1 + NSLOT];  /* where each old pattern ended */
    int np = 0;
    memset(s, 0, sizeof *s);
#define UP_COPY(to)                                                    \
    do {                                                               \
        size_t len_ = (to) - w;                                        \
        if (o < n)                                                     \
            memcpy(out + w, in + o, o + len_ <= n ? len_ : n - o);     \
        o += len_, w += len_;                                          \
    } while (0)
#define UP_PAT(dst)                                                    \
    do {                                                               \
        const unsigned char *p_ = in + o;                              \
        for (int v_ = 0; v_ < NV; v_++)                                \
            for (int q_ = v_ == V_BASS ? np_bass : np_old; q_ < NP; q_++) \
                (dst)->param[v_][q_] = param_def(v_, q_)->def;         \
        if (o + old_pat <= n) {                                        \
            memcpy((dst)->cell, p_, sizeof (dst)->cell);               \
            p_ += sizeof (dst)->cell;                                  \
            for (int v_ = 0; v_ < NV; v_++, p_ += np_old * sizeof(int)) \
                memcpy((dst)->param[v_], p_, (v_ == V_BASS ? np_bass : np_old) * sizeof(int)); \
            memcpy((dst)->mute, p_, rest);                             \
        }                                                              \
        o += old_pat, w += sizeof(Pattern);                            \
        ends[np++] = o;                                                \
    } while (0)
    UP_COPY(offsetof(Song, pat));
    UP_PAT(&s->pat);
    UP_COPY(offsetof(Song, slot));
    for (int i = 0; i < NSLOT_V4; i++)
        UP_PAT(&s->slot[i]);
    UP_COPY(offsetof(Song, slot_more));
    for (int i = 0; i < NSLOT - NSLOT_V4; i++)
        UP_PAT(&s->slot_more[i]);
    UP_COPY(sizeof *s);
#undef UP_COPY
#undef UP_PAT
    size_t grown = n;
    for (int i = 0; i < np; i++)
        if (ends[i] <= n)
            grown += sizeof(Pattern) - old_pat;
    s->magic = SONG_MAGIC;
    return grown;
}

/* a song file into s, checked and in range; 0 if it isn't one */
/* the song at path into s, its banks' names into nm[1 + NSLOT] (to find in the banks loaded: song_resolve); the
 * file alone, so nothing here needs the sound locked */
static int song_read_one(const char *path, Song *s, Names *nm)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        song_fail("load", path, errno);
        return 0;
    }
    uint32_t hdr[2] = {0, 0};
    memset(s, 0, sizeof *s);
    memset(nm, 0, sizeof(Names) * (1 + NSLOT));
    int ok = fread(hdr, sizeof hdr, 1, f) == 1;
    if (ok && (hdr[0] == SONG_MAGIC_V1 || hdr[0] == SONG_MAGIC_V2 || hdr[0] == SONG_MAGIC_V3 || hdr[0] == SONG_MAGIC_V4 ||
               hdr[0] == SONG_MAGIC_V5 || hdr[0] == SONG_MAGIC_V6 || hdr[0] == SONG_MAGIC_V7)) {
        /* up to v0.22: read as it was saved, then each pattern widened */
        static unsigned char raw[sizeof *s];
        ok = hdr[1] >= sizeof hdr && hdr[1] <= sizeof raw && fseek(f, 0, SEEK_SET) == 0 &&
             fread(raw, hdr[1], 1, f) == 1;
        uint32_t at = hdr[1];
        if (ok)
            hdr[1] = (uint32_t)song_upgrade(raw, hdr[1], s,
                                            hdr[0] == SONG_MAGIC_V1   ? 1
                                            : hdr[0] == SONG_MAGIC_V2 ? 2
                                            : hdr[0] == SONG_MAGIC_V3 ? 3
                                            : hdr[0] == SONG_MAGIC_V4 ? 4
                                            : hdr[0] == SONG_MAGIC_V5 ? 5
                                            : hdr[0] == SONG_MAGIC_V6 ? 6
                                                                      : 7);
        ok = ok && fseek(f, (long)at, SEEK_SET) == 0;
    }
    else {
        /* this version's size, or an older one's (the fields it lacks start at
         * their defaults), or a newer one's (its extra fields are skipped) */
        ok = ok && hdr[0] == SONG_MAGIC && hdr[1] >= SONG_SIZE_V2 && hdr[1] <= 4 * sizeof *s;
        size_t take = ok && hdr[1] < sizeof *s ? hdr[1] : sizeof *s;
        ok = ok && fseek(f, 0, SEEK_SET) == 0 && fread(s, take, 1, f) == 1 && fseek(f, (long)hdr[1], SEEK_SET) == 0;
    }
    /* a v0.1 save is the only one shorter than the mute scenes' v0.4 */
    ok = ok && (hdr[1] == SONG_SIZE_V1 || hdr[1] >= SONG_SIZE_V2) &&
         fread(nm, sizeof nm[0], 1 + NSLOT_V4, f) == 1 + NSLOT_V4;
    if (ok && fread(&nm[1 + NSLOT_V4], sizeof nm[0], NSLOT - NSLOT_V4, f) != NSLOT - NSLOT_V4) /* before v0.5: no I, J */
        memset(&nm[1 + NSLOT_V4], 0, sizeof nm[0] * (NSLOT - NSLOT_V4));
    fclose(f);
    if (!ok) {
        song_fail("load", path, EINVAL);
        return 0;
    }
    if (hdr[1] == SONG_SIZE_V1) { /* from v0.1: stereo out, the clock as its defaults */
        s->out_mode = OUT_STEREO, s->clk_side = 0, s->clk_ppqn = 1, s->clk_width = 5;
    }
    if (hdr[1] <= offsetof(Song, switch_div)) /* before v0.5: slots switched at the bar */
        s->switch_div = SW_BAR;
    s->size = sizeof *s;
    s->break_set[sizeof s->break_set - 1] = 0;
    if (!(s->bpm >= 40.f && s->bpm <= 250.f))
        s->bpm = 170.f;
    for (int v = 0; v < NV; v++) {
        s->vol[v] = clampi(s->vol[v], 0, 100);
        s->pan[v] = clampi(s->pan[v], -100, 100);
        s->send[v] = clampi(s->send[v], 0, 100);
    }
    s->master = clampi(s->master, 0, 100);
    s->glue = clampi(s->glue, 0, 100);
    s->master_drive = clampi(s->master_drive, 0, 100);
    s->verb_time = clampi(s->verb_time, 0, 100);
    s->verb_tone = clampi(s->verb_tone, 0, 100);
    s->sweep_rate = clampi(s->sweep_rate, 0, 3);
    s->sync_mode = clampi(s->sync_mode, 0, NSYNCMODE - 1);
    s->out_mode = clampi(s->out_mode, 0, 1);
    s->clk_side = clampi(s->clk_side, 0, 1);
    s->clk_ppqn = clampi(s->clk_ppqn, 0, NPPQN - 1);
    s->clk_width = clampi(s->clk_width, 1, 20);
    for (int i = 0; i < NSLOT; i++) {
        *song_slot_used(s, i) = *song_slot_used(s, i) != 0;
        for (int k = 0; k < 2; k++)
            s->slot_groove[i][k] = (int8_t)clampi(s->slot_groove[i][k], -100, 100);
        s->slot_feel[i][0] = (int8_t)clampi(s->slot_feel[i][0], 0, 25);
        s->slot_feel[i][1] = (int8_t)clampi(s->slot_feel[i][1], 0, 100);
    }
    s->groove_lock = (int8_t)clampi(s->groove_lock, -100, 100);
    s->groove_ghost = (int8_t)clampi(s->groove_ghost, -100, 100);
    s->switch_div = (uint8_t)clampi(s->switch_div, 0, NSWITCH - 1);
    s->swing = (int8_t)clampi(s->swing, 0, 25);
    s->midi_mode = (uint8_t)clampi(s->midi_mode, 0, NMIDIMODE - 1);
    s->midi_clock_only = s->midi_clock_only != 0;
    s->half_time = s->half_time != 0;
    s->breath = (int8_t)clampi(s->breath, 0, 100);
    for (int v = 0; v < NBRK; v++) {
        s->in_mode[v] = (uint8_t)clampi(s->in_mode[v], 0, NINMODE - 1);
        s->in_trim[v] = (int8_t)clampi(s->in_trim[v], IN_TRIM_MIN, IN_TRIM_MAX);
        for (int i = 0; i < NSLOT; i++)
            s->slot_in[i][v] = (uint8_t)clampi(s->slot_in[i][v], 0, NINMODE - 1);
    }
    s->chain_on = s->chain_on != 0;
    s->chain_n = (uint8_t)clampi(s->chain_n, 0, NCHAIN);
    for (int k = 0; k < NCHAIN; k++) {
        s->chain_slot[k] = (uint8_t)clampi(s->chain_slot[k], 0, NSLOT - 1);
        s->chain_bars[k] = (uint8_t)clampi(s->chain_bars[k], 1, 16);
    }
    s->fill_len = (uint8_t)clampi(s->fill_len, 0, NFILL_LEN - 1);
    s->fill_style = (uint8_t)clampi(s->fill_style, 0, NFILL_STYLE - 1);
    s->notes_out = (uint8_t)clampi(s->notes_out, 0, NNOTES - 1);
    s->remix_style = (uint8_t)clampi(s->remix_style, 0, NREMIX_STYLE - 1);
    s->fill_shape = (uint8_t)clampi(s->fill_shape, 0, NFILL_SHAPE);
    s->fill_no_climb = s->fill_no_climb != 0;
    s->fill_drop_bass = s->fill_drop_bass != 0;
    s->remix_flams = (int8_t)clampi(s->remix_flams, -REMIX_FLAMS_DEF, REMIX_FLAMS_MAX - REMIX_FLAMS_DEF);
    s->remix_ghosts = (int8_t)clampi(s->remix_ghosts, -REMIX_GHOSTS_DEF, REMIX_GHOSTS_MAX - REMIX_GHOSTS_DEF);
    s->remix_roll = (uint8_t)clampi(s->remix_roll, 0, NROLL - 1);
    s->remix_keep = (uint8_t)clampi(s->remix_keep, 0, REMIX_KEEP_MAX);
    s->remix_half_bass = s->remix_half_bass != 0;
    s->fill_roll_rate = (uint8_t)clampi(s->fill_roll_rate, 0, 2);
    s->fill_roll_kick = s->fill_roll_kick != 0;
    s->fill_tape = (uint8_t)clampi(s->fill_tape, 0, 2);
    s->remix_echoes = (int8_t)clampi(s->remix_echoes, -1, 2);
    s->remix_space = (int8_t)clampi(s->remix_space, -2, 2);
    s->remix_swap = s->remix_swap != 0;
    s->remix_rev = (uint8_t)clampi(s->remix_rev, 0, 2);
    s->remix_len = (uint8_t)clampi(s->remix_len, 0, NREMIX_LEN - 1);
    s->beat.feel = (uint8_t)clampi(s->beat.feel, 0, NFEEL - 1);
    s->beat.talk = s->beat.talk != 0;
    for (int i = 0; i < NGEN; i++)
        s->beat.keep[i] = s->beat.keep[i] != 0;
    for (int k = 0; k < NCHAIN; k++) {
        s->chain_end[k] = (uint8_t)clampi(s->chain_end[k], 0, NCHAIN_END - 1);
        s->chain_scene[k] = (uint8_t)clampi(s->chain_scene[k], 0, NSCENE);
        if (s->chain_bpm[k] && s->chain_bpm[k] < 40)
            s->chain_bpm[k] = 0;
        s->chain_bpm[k] = (uint8_t)clampi(s->chain_bpm[k], 0, 250);
        s->chain_ramp[k] = (uint8_t)clampi(s->chain_ramp[k], 0, NCHANGE - 1);
    }
    for (int v = 0; v < NBRK; v++)
        s->choke[v] = (uint8_t)clampi(s->choke[v], 0, NCHOKE - 1);
    s->jr_bars = (uint8_t)clampi(s->jr_bars, 0, NJR_BARS - 1);
    s->jr_order = (uint8_t)clampi(s->jr_order, 0, NJR_ORDER - 1);
    s->jr_mix = (uint8_t)clampi(s->jr_mix, 0, NJR_MIX - 1);
    s->jr_fill = (uint8_t)clampi(s->jr_fill, 0, NJR_FILL - 1);
    s->dd_bars = (uint8_t)clampi(s->dd_bars, 0, DD_NEVER);
    s->perf_beat = s->perf_beat ? 1 : 0;
    for (int k = 0; k < NSCENE; k++) {
        s->scene_used[k] = s->scene_used[k] != 0;
        for (int v = 0; v < NV; v++)
            s->scene_mute[k][v] = s->scene_mute[k][v] != 0, s->scene_solo[k][v] = s->scene_solo[k][v] != 0;
    }
    return 1;
}

/* the song at path; damaged or gone, the one saved before it (path.bak), if that is whole */
static int from_backup;
int song_from_backup(void) { return from_backup; }

static int song_read_file(const char *path, Song *s, Names *nm)
{
    char bak[520], why[sizeof song_err];
    from_backup = 0;
    if (song_read_one(path, s, nm))
        return 1;
    snprintf(bak, sizeof bak, "%s.bak", path);
    struct stat st;
    if (stat(bak, &st) != 0)
        return 0;
    memcpy(why, song_err, sizeof why);
    if (!song_read_one(bak, s, nm)) {
        memcpy(song_err, why, sizeof why);
        return 0;
    }
    fprintf(stderr, "song: %s from the save before it, %s\n", path, bak);
    from_backup = 1;
    return 1;
}

/* its banks found by name in the ones loaded (needs the sound locked while a set or a recording can swap in) */
static void song_resolve(Song *s, const Names *nm)
{
    resolve(&s->pat, &nm[0]);
    for (int i = 0; i < NSLOT; i++)
        resolve(song_slot(s, i), &nm[1 + i]);
}

static int song_read(const char *path, Song *s)
{
    Names nm[1 + NSLOT];
    if (!song_read_file(path, s, nm))
        return 0;
    song_resolve(s, nm);
    return 1;
}

int song_load(const char *path)
{
    static Song s;
    if (!song_read(path, &s))
        return 0;
    song = s;
    song_clamp();
    for (int k = 0; k < NSCENE; k++)
        if (!song.scene_used[k]) /* never saved (or a save from before the scenes): the default */
            scene_default(k);
    return 1;
}

/* a song file switching in: everything but the device's own settings (the
 * output, the clock out, the Wi-Fi sync and MIDI modes), which stay as they are */
static void song_switch_in(const Song *in)
{
    int sync_mode = song.sync_mode, out_mode = song.out_mode, clk_side = song.clk_side;
    int clk_ppqn = song.clk_ppqn, clk_width = song.clk_width, midi_mode = song.midi_mode;
    int clock_only = song.midi_clock_only, notes_out = song.notes_out;
    song = *in;
    song.sync_mode = sync_mode, song.out_mode = out_mode, song.clk_side = clk_side;
    song.clk_ppqn = clk_ppqn, song.clk_width = clk_width, song.midi_mode = (uint8_t)midi_mode;
    song.midi_clock_only = (uint8_t)clock_only;
    song.notes_out = (uint8_t)notes_out;
    song_clamp();
    live.chain_pos = -1, chain_next = -1;
    for (int k = 0; k < NSCENE; k++)
        if (!song.scene_used[k])
            scene_default(k);
    live.cur_slot = live.queued_slot = -1;
    /* what was the old song's: a glide toward its tempo, the journey's next (made from its slots), the anchor
     * (its pattern), CHAIN REC (its slot numbers); the journey goes on from the new song's slots */
    glide_len = 0;
    cr_state = CR_OFF;
    live.anchor = live.away = live.anchor_due = 0;
    dd_drop();
    live.dd_slot = -1;
    jr_chain = -1;
    live.jr_due = live.jr_left = 0, live.jr_target = live.jr_fill = -1;
    live.songs_loaded++;
    live.pat_gen++;
}

int song_file_save(const char *path, float bpm)
{
    static Song s;
    s = song;
    s.bpm = bpm;
    return song_write(path, &s);
}

/* a song read (song_file_read), waiting to be taken in (song_file_take): the one queued stays put while the next is
 * read */
static Song incoming[2];
static Names incoming_nm[1 + NSLOT];
static int incoming_k, incoming_ok;

int song_file_read(const char *path)
{
    incoming_ok = song_read_file(path, &incoming[incoming_k], incoming_nm);
    return incoming_ok;
}

const char *song_file_read_set(void) { return incoming_ok ? incoming[incoming_k].break_set : ""; }

void song_file_take(void)
{
    if (!incoming_ok)
        return;
    incoming_ok = 0;
    Song *s = &incoming[incoming_k];
    song_resolve(s, incoming_nm);
    incoming_k ^= 1;
    if (live.playing)
        live.queued_song = s;
    else
        song_switch_in(s);
}

int song_file_load(const char *path)
{
    if (!song_file_read(path))
        return 0;
    song_file_take();
    return 1;
}

void engine_init(int sample_rate)
{
    sr = (float)sample_rate;
    breaks_set_rate(sample_rate);
    sps = sr * 15.f / 170.f;
    float scale = sr / 44100.f;
    for (int c = 0; c < 2; c++) {
        for (int i = 0; i < NCOMB; i++)
            line_init(&combs[c][i], (int)((comb_len[i] + c * 23) * scale));
        for (int i = 0; i < 2; i++)
            line_init(&aps[c][i], (int)((ap_len[i] + c * 23) * scale));
    }
    memset(brk, 0, sizeof brk);
    memset(&bass, 0, sizeof bass);
    memset(mv_env, 0, sizeof mv_env), memset(mv_out, 0, sizeof mv_out), memset(mv_pk, 0, sizeof mv_pk);
    mv_sec = 0.0, bass_lev = 1.f;
    for (int v = 0; v < NBRK; v++)
        live.play_pos[v] = -1.f;
    live.fx = -1;
    live.queued_slot = -1;
    live.queued_song = NULL;
    live.cur_slot = -1;
    live.chain_pos = -1;
    live.jr_target = live.jr_fill = -1;
    live.dd_slot = -1;
}
