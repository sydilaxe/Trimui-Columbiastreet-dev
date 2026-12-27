/* The MIDI CCs: the important settings by CC number, and their chart (docs/MIDI.md) */
#include <stdio.h>

#include "engine.h"
#include "midi.h"
#include "ui_int.h"

/* The important channel, mixer, pattern and play settings have a MIDI CC,
 * all on one channel (any channel is heard). The channel's settings act on
 * the one CC 2 chooses (1-4 the breaks, 5 the bass). The numbers are ones
 * MIDI leaves free, in blocks: 14-26 the channel's params (in the order of
 * its page), 27-31 its mixer strip, 85-90 the tempo and the bus, 102-113
 * its HIT, ROLL and ALT cells, 114-116 the scenes and the pattern slot, 117-118
 * its live input (IN, TRIM), 70-74 its filter's resonance, envelope and LFO. Then the ones that came after: 3 the fill, 9 its length, 119 its style, 75-79 the
 * channel's accents and chances, 80 the chain, 81 the remix, 82 its style, 83 mutate. MIDI leaves none free after
 * those, so the PERFORM page's take 91-95, effects depths otherwise (seldom sent): 92 ENERGY, 93 the JOURNEY,
 * 94 the anchor dropped, 95 back to it, 91 the double drop.
 * A CC's 0-127 spans the setting's range; an on / off is on from 64. */
enum { CCK_CHANNEL, CCK_PARAM, CCK_LEVEL, CCK_PAN, CCK_SEND, CCK_MUTE, CCK_SOLO, CCK_BPM, CCK_MASTER, CCK_GLUE,
       CCK_DRIVE, CCK_VERB, CCK_VTONE, CCK_CELL, CCK_SCENE, CCK_SLOT, CCK_INMODE, CCK_INTRIM, CCK_FILL, CCK_FILL_LEN,
       CCK_FILL_STYLE, CCK_ACC, CCK_ACC_DEPTH, CCK_CHANCE, CCK_CHAIN, CCK_REMIX, CCK_REMIX_STYLE, CCK_MUTATE,
       CCK_ENERGY, CCK_JOURNEY, CCK_ANCHOR, CCK_BACK, CCK_DOUBLE, CCK_BASS };
typedef struct {
    unsigned char cc, kind, a, b; /* a, b: the param (b: the bass's, where it isn't a too), or the row and field (0 on, 1 steps, 2 hits, 3 rotate) */
} CcMap;
static const CcMap cc_map[] = {
    {2, CCK_CHANNEL, 0, 0}, {3, CCK_FILL, 0, 0}, {9, CCK_FILL_LEN, 0, 0},
    {12, CCK_BASS, S_VOWEL, 0}, {13, CCK_BASS, S_TALK, 0}, /* the bass's, whichever channel the others act on */
    {14, CCK_PARAM, 0, 0},  {15, CCK_PARAM, 1, 0},  {16, CCK_PARAM, 2, 0},  {17, CCK_PARAM, 3, 0},
    {18, CCK_PARAM, 4, 0},  {19, CCK_PARAM, 5, 0},  {20, CCK_PARAM, 6, 0},  {21, CCK_PARAM, 7, 0},
    {22, CCK_PARAM, 8, 0},  {23, CCK_PARAM, 9, 0},  {24, CCK_PARAM, 10, 0}, {25, CCK_PARAM, 11, 0},
    {26, CCK_PARAM, 12, 0},
    {27, CCK_LEVEL, 0, 0},  {28, CCK_PAN, 0, 0},    {29, CCK_SEND, 0, 0},   {30, CCK_MUTE, 0, 0},
    {31, CCK_SOLO, 0, 0},
    {70, CCK_PARAM, B_LFO, S_WOBBLE}, {71, CCK_PARAM, B_RESO, S_RES}, {72, CCK_PARAM, B_ENV, S_ENV},
    {73, CCK_PARAM, B_DECAY, S_DECAY}, {74, CCK_PARAM, B_DEPTH, S_DEPTH},
    {75, CCK_ACC, 0, 0},    {76, CCK_ACC_DEPTH, 0, 0}, {77, CCK_CHANCE, ROW_HIT, 0}, {78, CCK_CHANCE, ROW_ROLL, 0},
    {79, CCK_CHANCE, ROW_ALT, 0}, {80, CCK_CHAIN, 0, 0}, {81, CCK_REMIX, 0, 0}, {82, CCK_REMIX_STYLE, 0, 0}, {83, CCK_MUTATE, 0, 0},
    {85, CCK_BPM, 0, 0},    {86, CCK_MASTER, 0, 0}, {87, CCK_GLUE, 0, 0},   {88, CCK_DRIVE, 0, 0},
    {89, CCK_VERB, 0, 0},   {90, CCK_VTONE, 0, 0},
    {91, CCK_DOUBLE, 0, 0},
    {92, CCK_ENERGY, 0, 0}, {93, CCK_JOURNEY, 0, 0}, {94, CCK_ANCHOR, 0, 0}, {95, CCK_BACK, 0, 0},
    {102, CCK_CELL, ROW_HIT, 0},  {103, CCK_CELL, ROW_HIT, 1},  {104, CCK_CELL, ROW_HIT, 2},
    {105, CCK_CELL, ROW_HIT, 3},  {106, CCK_CELL, ROW_ROLL, 0}, {107, CCK_CELL, ROW_ROLL, 1},
    {108, CCK_CELL, ROW_ROLL, 2}, {109, CCK_CELL, ROW_ROLL, 3}, {110, CCK_CELL, ROW_ALT, 0},
    {111, CCK_CELL, ROW_ALT, 1},  {112, CCK_CELL, ROW_ALT, 2},  {113, CCK_CELL, ROW_ALT, 3},
    {114, CCK_SCENE, 0, 0}, {115, CCK_SCENE, 1, 0}, {116, CCK_SLOT, 0, 0},
    {117, CCK_INMODE, 0, 0}, {118, CCK_INTRIM, 0, 0}, {119, CCK_FILL_STYLE, 0, 0},
};
#define NCC_MAP ((int)(sizeof cc_map / sizeof cc_map[0]))
static int cc_v; /* the channel the channel CCs act on */
static int fill_cc_on, remix_cc_on, mutate_cc_on, anchor_cc_on, back_cc_on; /* the fill and remix CCs held at 64 or over: a press, so letting go plays nothing */

static int cc_scale(int v, int lo, int hi) { return lo + ((hi - lo) * v + 63) / 127; }

/* a program change is A on a pattern slot of the SONG page: 1-10, at the next SWITCH ON while playing. The rest are
 * for something else on the cable. */
static int midi_program(int i)
{
    if (i >= NSLOT)
        return 0;
    ui_lock();
    undo_begin();
    if (*song_slot_used(&song, i)) {
        slot_load_say(i);
        changed = 1;
    }
    else
        say("SLOT %c IS EMPTY", 'A' + i);
    undo_end_cc(0);
    ui_unlock();
    return 1;
}

int ui_midi_cc(int ch, int cc, int v)
{
    (void)ch;
    if (cc == CC_PROGRAM)
        return midi_program(v);
    const CcMap *m = NULL;
    for (int i = 0; i < NCC_MAP; i++)
        if (cc_map[i].cc == cc)
            m = &cc_map[i];
    if (!m)
        return 0;
    v = clampi(v, 0, 127);
    int on = v >= 64;
    ui_lock();
    undo_begin();
    switch (m->kind) {
    case CCK_CHANNEL: {
        int nv = v * NV / 128;
        if (nv != cc_v) {
            cc_v = nv;
            say("MIDI: %s", voice_names[cc_v]);
        }
        break;
    }
    case CCK_PARAM:
    {
        int p = cc_v == V_BASS && m->b ? m->b : m->a;
        if (p < nparam(cc_v) && param_max(cc_v, p) > param_min(cc_v, p)) {
            int lo = param_min(cc_v, p), hi = param_max(cc_v, p), x = v == 64 && lo == -hi ? 0 : cc_scale(v, lo, hi);
            if (cc_v < NBRK && p == B_RANGE) /* over the break's own slices, ALL at the top */
                x = range_at_stop(cc_v, cc_scale(v, 0, range_stops(cc_v) - 1));
            if (x != song.pat.param[cc_v][p])
                param_set(cc_v, p, x);
        }
        break;
    }
    case CCK_BASS: param_set(V_BASS, m->a, cc_scale(v, param_min(V_BASS, m->a), param_max(V_BASS, m->a))); break;
    case CCK_LEVEL: song.vol[cc_v] = cc_scale(v, 0, 100); break;
    case CCK_PAN: song.pan[cc_v] = cc_scale(v, -100, 100); break;
    case CCK_SEND: song.send[cc_v] = cc_scale(v, 0, 100); break;
    case CCK_INMODE:
        if (cc_v < NBRK && v * NINMODE / 128 != song.in_mode[cc_v]) {
            song.in_mode[cc_v] = (uint8_t)(v * NINMODE / 128);
            say("MIDI: %s INPUT %s", voice_names[cc_v], in_mode_name(song.in_mode[cc_v]));
        }
        break;
    case CCK_INTRIM:
        if (cc_v < NBRK)
            song.in_trim[cc_v] = (int8_t)cc_scale(v, IN_TRIM_MIN, IN_TRIM_MAX);
        break;
    case CCK_MUTE: song.pat.mute[cc_v] = (uint8_t)on; break;
    case CCK_SOLO: song.solo[cc_v] = (uint8_t)on; break;
    case CCK_BPM: song.bpm = (float)cc_scale(v, 40, 250); break;
    case CCK_MASTER: song.master = cc_scale(v, 0, 100); break;
    case CCK_GLUE: song.glue = cc_scale(v, 0, 100); break;
    case CCK_DRIVE: song.master_drive = cc_scale(v, 0, 100); break;
    case CCK_VERB: song.verb_time = cc_scale(v, 0, 100); break;
    case CCK_VTONE: song.verb_tone = cc_scale(v, 0, 100); break;
    case CCK_CELL: {
        Cell *c = &song.pat.cell[cc_v][m->a];
        int steps = song.pat.step_seq[cc_v]; /* the step sequencer: the steps set are what plays, so ON does nothing */
        switch (m->b) {
        case 0:
            if (!steps)
                c->on = (uint8_t)on;
            break;
        case 1: c->steps = (uint8_t)cc_scale(v, 1, MAX_STEPS); break;
        case 2:
            if (steps) /* spread evenly over the steps */
                cell_spread(&song.pat, cc_v, m->a, cc_scale(v, 0, c->steps));
            else
                c->hits = (uint8_t)cc_scale(v, 0, c->steps);
            break;
        case 3: c->rot = (uint8_t)cc_scale(v, 0, c->steps - 1); break;
        }
        if (c->hits > c->steps)
            c->hits = c->steps;
        c->rot %= c->steps;
        if (steps)
            cell_step_sync(&song.pat, cc_v, m->a);
        break;
    }
    case CCK_FILL: /* a press (64 or over after under) plays it, or calls it off */
        if (on && !fill_cc_on)
            fill_toggle();
        fill_cc_on = on;
        break;
    case CCK_REMIX:
        if (on && !remix_cc_on)
            remix_toggle();
        remix_cc_on = on;
        break;
    case CCK_MUTATE:
        if (on && !mutate_cc_on)
            mutate();
        mutate_cc_on = on;
        break;
    case CCK_ENERGY: /* 64 the pattern as it is */
        live.energy = v == 64 ? 0.f : v < 64 ? (v - 64) / 64.f : (v - 64) / 63.f;
        break;
    case CCK_JOURNEY:
        if (on != live.journey) {
            engine_journey(on);
            say("MIDI: JOURNEY %s", on ? "ON" : "OFF");
        }
        break;
    case CCK_DOUBLE:
        if (on != ((live.dd && live.dd_due != 2) || live.dd_due == 1))
            double_toggle();
        break;
    case CCK_ANCHOR:
        if (on && !anchor_cc_on) {
            engine_anchor_drop();
            say("MIDI: ANCHOR DROPPED");
        }
        anchor_cc_on = on;
        break;
    case CCK_BACK:
        if (on && !back_cc_on && engine_anchor_back())
            say("MIDI: %s", live.anchor_due == 2 ? "OUT TO WHERE YOU WERE" : "BACK TO THE ANCHOR");
        back_cc_on = on;
        break;
    case CCK_REMIX_STYLE:
        if (v * NREMIX_STYLE / 128 != song.remix_style) {
            song.remix_style = (uint8_t)(v * NREMIX_STYLE / 128);
            say("MIDI: REMIX STYLE %s", remix_style_name(song.remix_style));
        }
        break;
    case CCK_FILL_LEN: {
        static const uint8_t order[NFILL_LEN] = {FILL_HALF, FILL_BAR, FILL_2BARS}; /* shortest first */
        int x = order[v * NFILL_LEN / 128];
        if (x != song.fill_len) {
            song.fill_len = (uint8_t)x;
            say("MIDI: FILL %s", fill_len_name(song.fill_len));
        }
        break;
    }
    case CCK_FILL_STYLE:
        if (v * NFILL_STYLE / 128 != song.fill_style) {
            song.fill_style = (uint8_t)(v * NFILL_STYLE / 128);
            say("MIDI: FILL STYLE %s", fill_style_name(song.fill_style));
        }
        break;
    case CCK_ACC:
        if (song.pat.step_seq[cc_v]) /* a step lane: its ACC steps are what plays */
            break;
        if (on != song.pat.acc[cc_v].on) {
            song.pat.acc[cc_v].on = (uint8_t)on;
            if (on && !song.pat.acc_depth[cc_v])
                song.pat.acc_depth[cc_v] = ACC_DEPTH_DEF;
            say("MIDI: %s ACCENTS %s", voice_names[cc_v], on ? "ON" : "OFF");
        }
        break;
    case CCK_ACC_DEPTH: song.pat.acc_depth[cc_v] = (uint8_t)cc_scale(v, 0, 100); break;
    case CCK_CHANCE: /* 5% to 100% in steps of 5, as B + X / Y sets it */
        song.pat.skip[cc_v][m->a] = (uint8_t)(100 - 5 * cc_scale(v, 1, 20));
        break;
    case CCK_CHAIN:
        if (on != song.chain_on)
            chain_toggle();
        break;
    case CCK_SCENE:
        if (on != (scene_on == m->a))
            scene_toggle(m->a);
        break;
    case CCK_SLOT: {
        int i = v * NSLOT / 128;
        if (*song_slot_used(&song, i) && i != live.cur_slot && i != live.queued_slot) {
            slot_load_say(i);
        }
        break;
    }
    }
    changed = 1;
    /* a knob turned is one edit; mutate, the fill and the remix are presses */
    undo_end_cc(m->kind == CCK_MUTATE || m->kind == CCK_FILL || m->kind == CCK_REMIX || m->kind >= CCK_JOURNEY ? 0 : cc);
    ui_unlock();
    return 1;
}

/* a CC's 0-127 over n choices (v * n / 128), each its range and name: "0-42 DRUMMER, 43-85 CHOPS ..." */
static void chart_choices(FILE *f, int n, const char *(*name)(int))
{
    for (int i = 0; i < n; i++) {
        int lo = (i * 128 + n - 1) / n, hi = ((i + 1) * 128 + n - 1) / n - 1;
        fprintf(f, "%s%d-%d %s", i ? ", " : "", lo, hi, name(i));
    }
}

/* the implementation chart's CC table, as Markdown */
void ui_midi_chart(FILE *f)
{
    static const char *const names[] = {"CHANNEL: the one the channel CCs act on", "", "Channel LEVEL",
                                        "Channel PAN", "Channel SEND (reverb)", "Channel MUTE", "Channel SOLO",
                                        "BPM", "MASTER", "GLUE", "DRIVE", "VERB (reverb time)", "VERB TONE", "",
                                        "Scene", "Pattern SLOT", "Channel IN (live input; breaks only)",
                                        "Channel IN TRIM (breaks only)", "FILL: plays it, or calls it off",
                                        "FILL length", "FILL STYLE", "Channel ACC (the accent cell)",
                                        "Channel ACC DEPTH (how much softer off the accents)", "", "CHAIN (on the SONG page)",
                                        "REMIX: plays it, or calls it off", "REMIX STYLE",
                                        "MUTATE: a few small changes to the pattern",
                                        "ENERGY (the PERFORM page's)", "JOURNEY (the PERFORM page's)",
                                        "ANCHOR: dropped here", "Back to the ANCHOR (and out again)", "DOUBLE DROP (the PERFORM page's)", ""};
    static const char *const rows[NROW] = {"HIT", "ROLL", "ALT"}, *const fields[4] = {"ON", "STEPS", "HITS", "ROTATE"};
    fprintf(f, "| CC | Setting | Range |\n|---|---|---|\n");
    for (int i = 0; i < NCC_MAP; i++) {
        const CcMap *m = &cc_map[i];
        switch (m->kind) {
        case CCK_CHANNEL:
            fprintf(f, "| %d | %s | 0-25 BREAK 1, 26-50 BREAK 2, 51-76 BREAK 3, 77-101 BREAK 4, 102-127 BASS |\n",
                    m->cc, names[m->kind]);
            break;
        case CCK_PARAM: {
            /* a range of 0 to 0 is one that depends on what is loaded */
            char rb[48], rs[48];
            int sp = m->b ? m->b : m->a;
            const ParamDef *b = param_def(0, m->a), *s = param_def(V_BASS, sp);
            if (m->a == B_RANGE)
                snprintf(rb, sizeof rb, "%s 1 to the break's slices, then ALL", b->name);
            else if (b->max > b->min)
                snprintf(rb, sizeof rb, "%s %d to %d", b->name, b->min, b->max);
            else
                snprintf(rb, sizeof rb, "%s (what is loaded)", b->name);
            if (sp >= nparam(V_BASS))
                snprintf(rs, sizeof rs, "nothing");
            else if (s->max > s->min)
                snprintf(rs, sizeof rs, "%s %d to %d", s->name, s->min, s->max);
            else
                snprintf(rs, sizeof rs, "%s (what is loaded)", s->name);
            if (m->b)
                fprintf(f, "| %d | Channel filter: its %s | breaks: %s; bass: %s |\n", m->cc,
                        m->a == B_LFO ? "LFO" : m->a == B_DEPTH ? "LFO's depth" : m->a == B_RESO ? "resonance" : "envelope", rb, rs);
            else
                fprintf(f, "| %d | Channel param %d | breaks: %s; bass: %s |\n", m->cc, m->a + 1, rb, rs);
            break;
        }
        case CCK_BASS: {
            const ParamDef *s = param_def(V_BASS, m->a);
            fprintf(f, "| %d | BASS %s, whichever the channel | %d to %d |\n", m->cc, s->name, s->min, s->max);
            break;
        }
        case CCK_MUTE:
        case CCK_SOLO: fprintf(f, "| %d | %s | 0-63 off, 64-127 on |\n", m->cc, names[m->kind]); break;
        case CCK_PAN: fprintf(f, "| %d | %s | -100 to 100 |\n", m->cc, names[m->kind]); break;
        case CCK_BPM: fprintf(f, "| %d | %s | 40 to 250 |\n", m->cc, names[m->kind]); break;
        case CCK_CELL:
            fprintf(f, "| %d | Channel %s cell %s | %s |\n", m->cc, rows[m->a], fields[m->b],
                    m->b == 0 ? "0-63 off, 64-127 on" : m->b == 1 ? "1 to 32" : m->b == 2 ? "0 to its steps"
                                                                                       : "0 to its steps - 1");
            break;
        case CCK_SCENE: fprintf(f, "| %d | %s M%d | 0-63 off, 64-127 on (if saved) |\n", m->cc, names[m->kind], m->a + 1); break;
        case CCK_INMODE:
            fprintf(f, "| %d | %s | ", m->cc, names[m->kind]);
            chart_choices(f, NINMODE, in_mode_name);
            fprintf(f, " |\n");
            break;
        case CCK_INTRIM: fprintf(f, "| %d | %s | %d to %d dB |\n", m->cc, names[m->kind], IN_TRIM_MIN, IN_TRIM_MAX); break;
        case CCK_SLOT: fprintf(f, "| %d | %s | 0-12 A, 13-25 B ... 116-127 J (saved slots; at the next SWITCH ON while playing) |\n", m->cc, names[m->kind]); break;
        case CCK_FILL: fprintf(f, "| %d | %s | 64-127 after 0-63: a press (a button sending 127, then 0) |\n", m->cc, names[m->kind]); break;
        case CCK_FILL_LEN: fprintf(f, "| %d | %s | 0-42 HALF, 43-85 BAR, 86-127 2BARS |\n", m->cc, names[m->kind]); break;
        case CCK_FILL_STYLE:
            fprintf(f, "| %d | %s | ", m->cc, names[m->kind]);
            chart_choices(f, NFILL_STYLE, fill_style_name);
            fprintf(f, " |\n");
            break;
        case CCK_MUTATE:
        case CCK_ANCHOR:
        case CCK_BACK: fprintf(f, "| %d | %s | 64-127 after 0-63: a press |\n", m->cc, names[m->kind]); break;
        case CCK_ENERGY: fprintf(f, "| %d | %s | 0 -100, 64 0 (as it is), 127 +100 |\n", m->cc, names[m->kind]); break;
        case CCK_DOUBLE:
        case CCK_JOURNEY: fprintf(f, "| %d | %s | 0-63 off, 64-127 on |\n", m->cc, names[m->kind]); break;
        case CCK_REMIX: fprintf(f, "| %d | %s | 64-127 after 0-63: a press |\n", m->cc, names[m->kind]); break;
        case CCK_REMIX_STYLE:
            fprintf(f, "| %d | %s | ", m->cc, names[m->kind]);
            chart_choices(f, NREMIX_STYLE, remix_style_name);
            fprintf(f, " |\n");
            break;
        case CCK_ACC:
        case CCK_CHAIN: fprintf(f, "| %d | %s | 0-63 off, 64-127 on |\n", m->cc, names[m->kind]); break;
        case CCK_CHANCE: fprintf(f, "| %d | Channel %s cell PROB (the chance its hits play) | 5%% to 100%% |\n", m->cc, rows[m->a]); break;
        default: fprintf(f, "| %d | %s | 0 to 100 |\n", m->cc, names[m->kind]); break;
        }
    }
}

