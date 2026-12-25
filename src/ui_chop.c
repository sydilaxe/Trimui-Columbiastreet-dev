/* CHOP: one break channel at a time. Above its params, the SAMPLE stop (the channel's sampler), the CHOP stop (how
 * its break is cut; A names it and moves it: brickio's name pop-up) and the SET stop (the set of breaks) */
#include <stdio.h>
#include <string.h>

#include "breaks.h"
#include "engine.h"
#include "gfx.h"
#include "midi.h"
#include "namepop.h"
#include "samplefs.h"
#include "sampler.h"
#include "ui_int.h"

static int chop_v, chop_p;
/* the CHOP page's SET stop (chop_p -1, above the params): the set of breaks
 * X / Y has picked, which A loads; -1 until the stop is first reached */
int set_pick = -1;
/* the CHOP page's SAMPLE stop (chop_p -3) and CHOP stop (-2), above SET: the
 * length and source of the next recording */
#define CHOP_TOP -3
static const int rec_lens[] = {0, 1, 2, 4, 8}; /* bars; 0 FREE */
#define NREC_LEN 5
static int rec_len = 2;
static int rec_src[NBRK] = {SRC_IN, SRC_IN, SRC_IN, SRC_IN}; /* each channel's sampler its own source */
int (*ui_audio_input)(void); /* an input to record from (the main program's) */
int (*ui_input_info)(int v, char *name, int n, int *pair, int *npairs);
void (*ui_input_next_pair)(int v);

int chop_channel(void) { return chop_v; }
void ui_set_chop_channel(int v) { chop_v = v < 0 ? 0 : v >= NBRK ? NBRK - 1 : v; }
void ui_set_chop_row(int p) { chop_p = p < CHOP_TOP ? CHOP_TOP : p >= NP ? NP - 1 : p; }

/* the SET stop: X / Y pick a set of breaks (a folder in breaks/), or + NEW SET after the last (an empty one to
 * sample into); A loads it, or makes the new one and loads it, while the music plays on: ui_tick swaps it in once
 * it is ready */
static void set_action(int b, int repeats)
{
    int n = breaks_nsets();
    if (set_pick < 0 || set_pick > n)
        set_pick = breaks_set_current() >= 0 ? breaks_set_current() : 0;
    if (b == BTN_X || b == BTN_Y) {
        set_pick = wrap(set_pick + (b == BTN_X ? 1 : -1), n + 1);
        return;
    }
    if (b != BTN_A || repeats)
        return;
    if (breaks_switch_state() != SWITCH_IDLE) {
        say("STILL LOADING SET %.24s", breaks_set_name(breaks_switch_target()));
        return;
    }
    if (set_pick == n) {
        char nm[SET_NAME];
        int i = breaks_new_set(nm, sizeof nm);
        if (i < 0) {
            say("COULDN'T MAKE A SET IN BREAKS/");
            return;
        }
        set_pick = i;
        if (breaks_switch_start(i)) {
            song_pending = -1;
            say("NEW SET %.20s: SAMPLE INTO IT", nm);
        }
        return;
    }
    if (set_pick == breaks_set_current())
        say("SET %.24s IS IN", breaks_set_name(set_pick));
    else if (breaks_switch_start(set_pick)) {
        song_pending = -1;
        say("LOADING SET %.24s...", breaks_set_name(set_pick));
    }
}

static void rec_len_name(char *s, int n)
{
    int bars = rec_lens[rec_len];
    if (bars)
        snprintf(s, (size_t)n, "%d BAR%s", bars, bars > 1 ? "S" : "");
    else
        snprintf(s, (size_t)n, "FREE");
}

/* the SAMPLE stop: X / Y the length, B the source, A records (and stops, or
 * calls it off). Each channel its own sampler: its own source and input pair,
 * and several can record at once (A on one, right, A on the next: armed
 * together, they start on the same bar line) */
static void sample_action(int b, int repeats)
{
    char len[16];
    int v = chop_v, st = sampler_state(v);
    if (held[BTN_B] && (b == BTN_X || b == BTN_Y))
        b = BTN_B; /* B + X / Y: the source (its second setting) */
    switch (b) {
    case BTN_X:
    case BTN_Y:
        rec_len = (rec_len + (b == BTN_X ? 1 : NREC_LEN - 1)) % NREC_LEN;
        rec_len_name(len, sizeof len);
        say("SAMPLE: %s", len);
        return;
    case BTN_B:
        if (repeats)
            return;
    {
        /* INPUT 1-2, INPUT 3-4 ... (a multichannel interface's pairs: this channel's own), RESAMPLE, LINK, and
         * the channel's own sound (BRKn: after its effects, its live input with them) */
        char nm[64];
        int pair = 0, np = 1;
        int have = ui_input_info && ui_input_info(v, nm, sizeof nm, &pair, &np);
        int back = held[BTN_Y], at = pair;
        if (back) { /* B + Y: the sources the other way (an interface's pair as it is) */
            rec_src[v] = (rec_src[v] + NSRC - 2) % NSRC;
            pair = np;
        }
        if (rec_src[v] == SRC_IN && have && np > 1 && ui_input_next_pair && pair < np) {
            ui_input_next_pair(v); /* wraps to 1-2: then on to RESAMPLE */
            if (pair + 1 < np) {
                say("REC%d SAMPLES %.16s %d-%d", v + 1, nm, 2 * pair + 3, 2 * pair + 4);
                return;
            }
        }
        rec_src[v] = (rec_src[v] + 1) % NSRC;
        sampler_monitor(v, rec_src[v]);
        if (rec_src[v] == SRC_IN && have && np > 1)
            say("REC%d SAMPLES %.16s %d-%d", v + 1, nm, back ? 2 * at + 1 : 1, back ? 2 * at + 2 : 2);
        else
            say(rec_src[v] == SRC_IN     ? (have ? "SAMPLE THE INPUT" : "SAMPLE THE INPUT (NONE: PLUG IN A USB INTERFACE)")
                : rec_src[v] == SRC_OUT  ? "RESAMPLE: THE SOUND OF THIS BRICK"
                : rec_src[v] == SRC_CHAN ? "RESAMPLE THIS CHANNEL, AFTER ITS FX"
                                         : "SAMPLE THE LINK: THE LEADING BRICK'S SOUND");
        return;
    }
    case BTN_A:
        if (repeats)
            return;
        if (st == REC_ARMED || st == REC_RECORDING) {
            int free_run = st == REC_RECORDING && !rec_lens[rec_len];
            sampler_press(v);
            say(free_run ? "REC%d: STOPPED, CUTTING..." : "REC%d: CALLED OFF", v + 1);
            return;
        }
        if (st == REC_CHOPPING) {
            say("REC%d: STILL CUTTING...", v + 1);
            return;
        }
        if (rec_src[v] == SRC_IN && !(ui_audio_input && ui_audio_input())) {
            say("NO INPUT: PLUG IN A USB INTERFACE, OR B+X/Y: RESAMPLE");
            return;
        }
        if (rec_src[v] == SRC_LINK && !midi_link_audio(NULL)) {
            say("NO BRICK SENDING ON THE LINK (BOTTOM PORT TO ITS HUB)");
            return;
        }
        rec_len_name(len, sizeof len);
        if (!sampler_arm(v, rec_lens[rec_len], rec_src[v]))
            say("THE SAMPLER IS BUSY");
        else if (sampler_state(v) == REC_ARMED)
            say("REC%d: %s FROM THE NEXT BAR", v + 1, len);
        else
            say(rec_lens[rec_len] ? "REC%d: RECORDING %s" : "REC%d: RECORDING, A TO STOP", v + 1, len);
        return;
    }
}

/* the CHOP stop's A: the name pop-up (brickio's namepop) for the channel's break, a recording (RECn in rec/) or a
 * break of one of your own sets: a name of its own, and the folder (set) it goes in, or a new one. DIRT's own
 * breaks stay where updates put them */
static int name_bank = -1; /* the bank the pop-up is naming */
static char name_set[SET_NAME]; /* the set it was in: renamed only if that set is still the one loaded */
static char name_folders[MAX_SETS][SET_NAME];
static void name_open(void)
{
    if (!nbanks)
        return;
    if (breaks_switch_state() != SWITCH_IDLE) { /* (the banks are about to change under it) */
        say("A SET IS LOADING: NAME IT ONCE IT'S IN");
        return;
    }
    int bi = song.pat.param[chop_v][B_BANK], what = 0;
    char path[1100];
    if (bi < 0 || bi >= nbanks || !breaks_bank_file(bi, path, sizeof path, &what)) {
        say("%s HAS NO FILE TO NAME", bi >= 0 && bi < nbanks ? banks[bi].name : "?");
        return;
    }
    if (what == 2 && breaks_set_is_curated(breaks_set_current())) {
        say("DIRT'S BREAKS STAY: SAMPLE ONE TO NAME IT");
        return;
    }
    /* its name now: the file's, up to its first '_' (or its extension): brickio's samplefs */
    char nm[64];
    sfs_split(path, nm, sizeof nm, NULL, 0);
    /* the folders: every set but DIRT; the set it is in at first (a recording in rec/: + NEW FOLDER) */
    const char *fl[MAX_SETS];
    int nf = 0, at = -1;
    for (int i = 0; i < breaks_nsets() && nf < MAX_SETS && nf < NP_FOLDERS_MAX; i++) {
        if (breaks_set_is_curated(i))
            continue;
        if (what == 2 && i == breaks_set_current())
            at = nf;
        snprintf(name_folders[nf], SET_NAME, "%s", breaks_set_name(i));
        fl[nf] = name_folders[nf];
        nf++;
    }
    char fresh[SET_NAME];
    for (int k = 1; k < 1000; k++) {
        snprintf(fresh, sizeof fresh, SAMPLE_SET "%d", k);
        if (breaks_find_set(fresh) < 0)
            break;
    }
    char title[48];
    snprintf(title, sizeof title, "NAME %s  (BRK%d)", banks[bi].name, chop_v + 1);
    NpOpen o = {title, nm, fl, nf, at >= 0 ? at : nf, 1, fresh};
    np_open(&o);
    name_bank = bi;
    snprintf(name_set, sizeof name_set, "%s", breaks_set_name(breaks_set_current()));
}

static void name_saved(void)
{
    char nm[NP_NAME_MAX + 1], nf[NP_NAME_MAX + 1], label[8], err[64];
    int fo = -1;
    np_result(nm, sizeof nm, &fo, nf, sizeof nf);
    const char *to = fo >= 0 ? name_folders[fo] : nf;
    int bi = name_bank;
    name_bank = -1;
    if (bi < 0 || bi >= nbanks || strcmp(name_set, breaks_set_name(breaks_set_current()))) {
        say("THE SET CHANGED MEANWHILE: NOTHING RENAMED");
        return;
    }
    char was[8];
    snprintf(was, sizeof was, "%s", banks[bi].name);
    if (!breaks_bank_move(bi, nm, to, label, err, sizeof err)) {
        say("%s: %s", was, err);
        return;
    }
    /* the bank goes by its new label (the lock held: ui_button's); in another set, it stays here until the set
     * changes */
    snprintf(banks[bi].name, sizeof banks[bi].name, "%s", label);
    int here = breaks_set_current() >= 0 && !strcmp(breaks_set_name(breaks_set_current()), to);
    if (here)
        say("%s IS %s NOW", was, nm);
    else
        say("%s -> %.16s/%.16s (IN THAT SET FROM NOW ON)", was, to, nm);
}

void name_button(int b)
{
    static const int map[BTN_COUNT] = {[BTN_UP] = NP_UP + 1,     [BTN_DOWN] = NP_DOWN + 1, [BTN_LEFT] = NP_LEFT + 1,
                                       [BTN_RIGHT] = NP_RIGHT + 1, [BTN_A] = NP_A + 1,       [BTN_B] = NP_B + 1,
                                       [BTN_X] = NP_X + 1,         [BTN_Y] = NP_Y + 1,       [BTN_L1] = NP_L1 + 1,
                                       [BTN_R1] = NP_R1 + 1,       [BTN_START] = NP_START + 1,
                                       [BTN_SELECT] = NP_SELECT + 1, [BTN_MENU] = NP_B + 1};
    if (b < 0 || b >= BTN_COUNT || !map[b])
        return;
    int r = np_button(map[b] - 1);
    if (r == NP_SAVED)
        name_saved();
    else if (r == NP_CANCELLED)
        name_bank = -1, say("NOTHING RENAMED");
}

int chop_param(void) { return chop_p >= 0 ? chop_p : -1; }
int ui_naming(void) { return np_is_open(); }

/* the CHOP stop: X / Y cut the channel's break again, live */
static void recut_action(int b)
{
    if ((b != BTN_X && b != BTN_Y) || !nbanks)
        return;
    int bi = song.pat.param[chop_v][B_BANK];
    const Bank *bk = &banks[bi < nbanks ? bi : 0];
    if (bk->chop == CHOP_CUT) {
        say("%s IS PRE-CHOPPED: ITS OWN SLICES", bk->name);
        return;
    }
    int style = (bk->chop + (b == BTN_X ? 1 : NCHOP - 1)) % NCHOP;
    if (sampler_chop(chop_v, style, ui_lock, ui_unlock))
        say("%s CUT AT %s: %d SLICES", bk->name, chop_name(style), bk->nslices);
}

/* the CHOP page's params as laid out: the first column picks the slice and its pitch, the second plays and shapes it
 * and colours it, the third is its filter and what moves it */
static const int8_t chop_order[NP] = {
    B_BANK, B_SLICE, B_MODE, B_RANGE, B_PITCH, B_FIT,   B_GRAIN, B_ROLL,
    B_ALT,  B_LEN,   B_GATE, B_ATK,   B_REL,   B_BITS,  B_RATE,  B_COMP,
    B_TONE, B_RESO,  B_ENV,  B_DECAY, B_LFO,   B_SHAPE, B_DEPTH, B_TO,
};
#define CHOP_ROWS 8

static int chop_at(int p)
{
    for (int i = 0; i < NP; i++)
        if (chop_order[i] == p)
            return i;
    return p;
}

/* the stop dir away from p, up or down the page: the stops above the params
 * (SAMPLE, CHOP, SET), then the params in chop_order */
static int chop_step(int p, int dir)
{
    int at = p < 0 ? p : chop_at(p);
    at = wrap(at - CHOP_TOP + dir, NP - CHOP_TOP) + CHOP_TOP;
    return at < 0 ? at : chop_order[at];
}

void chop_action(int b, int repeats)
{
    if (chop_p == CHOP_TOP && b != BTN_UP && b != BTN_DOWN && b != BTN_LEFT && b != BTN_RIGHT) {
        sample_action(b, repeats);
        return;
    }
    if (chop_p == CHOP_TOP + 1 && (b == BTN_X || b == BTN_Y)) {
        if (!repeats)
            recut_action(b);
        return;
    }
    if (chop_p == -1 && (b == BTN_X || b == BTN_Y || b == BTN_A)) {
        set_action(b, repeats);
        return;
    }
    switch (b) {
    case BTN_UP:
    case BTN_DOWN:
        /* above the params: SET (-1), CHOP (-2), SAMPLE (-3) */
        chop_p = chop_step(chop_p, b == BTN_DOWN ? 1 : -1);
        if (chop_p == -1 && breaks_nsets() && (set_pick < 0 || breaks_switch_state() == SWITCH_IDLE))
            set_pick = breaks_set_current() >= 0 ? breaks_set_current() : 0;
        break;
    case BTN_LEFT:
    case BTN_RIGHT:
        if (held[BTN_B] && chop_p >= 0) /* B + left / right: the next column */
            chop_p = chop_order[wrap(chop_at(chop_p) + (b == BTN_RIGHT ? CHOP_ROWS : -CHOP_ROWS), NP)];
        else
            chop_v = wrap(chop_v + (b == BTN_RIGHT ? 1 : -1), NBRK);
        break;
    case BTN_X: adjust_param(chop_v, chop_p, +1, repeats); break;
    case BTN_Y: adjust_param(chop_v, chop_p, -1, repeats); break;
    case BTN_A: engine_audition(chop_v); break;
    }
}

/* B + A or B + START on the CHOP stop: the name pop-up (keep the break: named, in a set) */
int chop_pop(void)
{
    if (chop_p != CHOP_TOP + 1)
        return 0;
    name_open();
    return 1;
}


void draw_chop(void)
{
    int v = chop_v;
    /* channel tabs */
    for (int i = 0; i < NBRK; i++) {
        int x = 8 + i * 157, w = 150;
        int s = i == v;
        gfx_fill(x, BODY_Y, w, 26, s ? vcol[i] : C_PANEL);
        char t[24], b[16];
        param_format(i, B_BANK, b, sizeof b);
        snprintf(t, sizeof t, "%s %s", voice_names[i], b);
        gfx_text(x + 8, BODY_Y + 2, t, s ? 0x000000 : (song.pat.mute[i] ? C_DIM : vcol[i]), FONT_SMALL);
        gfx_fill(x, BODY_Y + 24, (int)(w * flash[i]), 2, s ? 0xffffff : vcol[i]);
        /* its sampler armed (hollow), recording (filled) or cutting (dim): several can at once */
        int rs = sampler_state(i);
        if (rs != REC_IDLE) {
            uint32_t rc = rs == REC_CHOPPING ? 0x803030 : 0xff3030;
            gfx_fill(x + w - 16, BODY_Y + 7, 10, 10, rc);
            if (rs == REC_ARMED)
                gfx_fill(x + w - 14, BODY_Y + 9, 6, 6, s ? vcol[i] : C_PANEL);
        }
    }
    /* waveform with slice markers */
    int wx = 8, wy = BODY_Y + 32, ww = 624, wh = 120;
    gfx_fill(wx, wy, ww, wh, C_PANEL);
    if (!nbanks)
        return;
    const int *P = song.pat.param[v];
    const Bank *b = &banks[P[B_BANK] < nbanks ? P[B_BANK] : 0];
    for (int s = 0; s < b->nslices; s++) {
        if (!brk_in_play(v, s))
            continue;
        int x0 = wx + (int)((long long)ww * b->start[s] / b->len);
        int x1 = wx + (int)((long long)ww * b->start[s + 1] / b->len);
        gfx_fill(x0, wy, x1 - x0, wh, gfx_mix(C_PANEL, vcol[v], 0.18f));
    }
    int ls = live.slice[v];
    if (live.play_pos[v] >= 0.f && ls < b->nslices) {
        int x0 = wx + (int)((long long)ww * b->start[ls] / b->len);
        int x1 = wx + (int)((long long)ww * b->start[ls + 1] / b->len);
        gfx_fill(x0, wy, x1 - x0, wh, gfx_mix(C_PANEL, vcol[v], 0.45f));
    }
    int mid = wy + wh / 2;
    for (int i = 0; i < ww; i++) {
        float pk = b->peak[i * NPEAK / ww];
        int h = (int)(pk * (wh / 2 - 4));
        gfx_fill(wx + i, mid - h, 1, 2 * h + 1, gfx_mix(C_DIM, C_TEXT, pk));
    }
    for (int s = 0; s < b->nslices; s++) {
        int x = wx + (int)((long long)ww * b->start[s] / b->len);
        int in = brk_in_play(v, s);
        gfx_fill(x, wy, 1, wh, in ? vcol[v] : C_LINE + 0x101010);
        uint32_t tc = b->tag[s] & TAG_KICK ? 0xff5a46 : b->tag[s] & TAG_SNARE ? 0xffd23c : 0x46b4ff;
        gfx_fill(x, wy + wh - 5, 5, 5, tc);
    }
    /* where the RANGE starts and ends, by number (it can go round past the last slice to the first) */
    if (brk_ranged(v) && b->nslices > 1) {
        int n = b->nslices, r = brk_range(v), end = (P[B_SLICE] + (r < n ? r : n) - 1) % n;
        for (int e = 0; e < 2; e++) {
            int s = e ? end : P[B_SLICE];
            char t[24];
            snprintf(t, sizeof t, e ? "%d END" : "START %d", s + 1);
            int tw = gfx_text_w(t, FONT_SMALL), x = wx + (int)((long long)ww * b->start[e ? s + 1 : s] / b->len);
            gfx_fill(e ? x - 2 : x, wy, 2, wh, vcol[v]);
            x = clampi(e ? x - tw - 6 : x + 4, wx + 2, wx + ww - tw - 4);
            int ty = e ? wy + wh - 24 : wy + 2; /* apart, however short the range */
            gfx_fill_a(x - 2, ty, tw + 4, 18, 0x000000, 150);
            gfx_text(x, ty, t, vcol[v], FONT_SMALL);
        }
    }
    /* how a slice is shaped: each one in play dimmed past where LENGTH or GATE
     * cuts it, and the base slice's shape drawn large in the corner */
    if (P[B_LEN] < 100 || P[B_GATE] || P[B_ATK] || P[B_REL]) {
        float fa, fr;
        for (int s = 0; s < b->nslices; s++) {
            if (!brk_in_play(v, s))
                continue;
            double run = brk_shape(v, s, &fa, &fr);
            int x1 = wx + (int)((long long)ww * b->start[s + 1] / b->len);
            int xe = wx + (int)(ww * (b->start[s] + run) / b->len);
            if (xe < x1)
                gfx_fill_a(xe, wy, x1 - xe, wh, C_PANEL, 200);
        }
        int s0 = clampi(P[B_SLICE], 0, b->nslices - 1);
        double run = brk_shape(v, s0, &fa, &fr), whole = b->start[s0 + 1] - b->start[s0];
        int bw = 132, bh = 48, bx = wx + ww - bw - 6, by = wy + 6;
        gfx_fill_a(bx, by, bw, bh, 0x000000, 170);
        gfx_rect(bx, by, bw, bh, 1, vcol[v]);
        int pw = (int)((bw - 8) * (run < whole ? run / whole : 1.0));
        if (pw < 2)
            pw = 2;
        for (int i = 0; i < bw - 8; i++) {
            if (i >= pw) {
                gfx_fill(bx + 4 + i, by + bh - 6, 1, 1, C_LINE);
                continue;
            }
            float t = (float)i / (float)(pw - 1), e = 1.f;
            if (fa > 0.f && t < fa)
                e = t / fa;
            if (fr > 0.f && 1.f - t < fr)
                e *= ((1.f - t) / fr) * ((1.f - t) / fr);
            int y = by + 5 + (int)((1.f - e) * (bh - 12));
            gfx_fill(bx + 4 + i, y, 1, by + bh - 5 - y, gfx_mix(0x000000, vcol[v], 0.35f));
            gfx_fill(bx + 4 + i, y, 1, 2, vcol[v]);
        }
    }
    if (live.play_pos[v] >= 0.f)
        gfx_fill(wx + (int)(ww * live.play_pos[v]), wy, 2, wh, 0xffffff);
    /* a recording into this channel: how far it has got, over the waveform */
    int rst = sampler_state(v);
    float lv = sampler_level(v); /* once a frame: it falls each time it is read */
    if (rst == REC_RECORDING || rst == REC_ARMED || rst == REC_CHOPPING) {
        int pw = rst == REC_RECORDING ? (int)(ww * sampler_progress(v)) : rst == REC_CHOPPING ? ww : 0;
        gfx_fill(wx, wy, pw, wh, gfx_mix(C_PANEL, 0xff3030, 0.35f));
        gfx_fill(wx, wy + wh - 4, (int)(ww * lv), 4, 0xff3030);
        gfx_text(wx + 8, wy + 4, rst == REC_ARMED ? "ARMED" : rst == REC_RECORDING ? "REC" : "CUTTING", 0xff5050, FONT_SMALL);
    }
    char info[96];
    int iy = wy + wh + 4;
    if (chop_p == CHOP_TOP) {
        /* the SAMPLE stop: length, source, and what the sampler is doing */
        char len[16];
        rec_len_name(len, sizeof len);
        gfx_fill(wx, iy - 2, ww, 24, C_PANEL2);
        gfx_rect(wx, iy - 2, ww, 24, 2, 0xff3030);
        gfx_text(wx + 8, iy, "SAMPLE", C_TEXT, FONT_SMALL);
        BlinkName ln = {""};
        int lk = rec_src[v] == SRC_LINK && midi_link_audio(&ln);
        char inm[64], src_s[48];
        int pair = 0, np = 1;
        if (rec_src[v] == SRC_IN && ui_input_info && ui_input_info(v, inm, sizeof inm, &pair, &np))
            np > 1 ? snprintf(src_s, sizeof src_s, "IN: %.12s %d-%d", inm, 2 * pair + 1, 2 * pair + 2)
                   : snprintf(src_s, sizeof src_s, "IN: %.16s", inm);
        else if (rec_src[v] == SRC_IN)
            snprintf(src_s, sizeof src_s, "INPUT (NONE)");
        else if (rec_src[v] == SRC_OUT)
            snprintf(src_s, sizeof src_s, "RESAMPLE");
        else if (rec_src[v] == SRC_CHAN)
            snprintf(src_s, sizeof src_s, "RESAMPLE %s", voice_names[v]);
        else
            snprintf(src_s, sizeof src_s, lk ? "LINK: %.10s" : "LINK (NONE)", ln.s);
        snprintf(info, sizeof info, "< %s >  %s", len, src_s);
        gfx_text(wx + 90, iy, info, C_TEXT, FONT_SMALL);
        /* the source's level, always: is there sound to sample? (red near clipping) */
        gfx_fill(wx + 2, iy + 18, ww - 4, 3, C_LINE);
        gfx_fill(wx + 2, iy + 18, (int)((ww - 4) * lv), 3, lv > 0.95f ? 0xff3030 : 0x40d060);
        if (rst == REC_ARMED)
            snprintf(info, sizeof info, "REC%d ARMED: NEXT BAR", v + 1);
        else if (rst == REC_RECORDING)
            snprintf(info, sizeof info, "REC%d %d%%", v + 1, (int)(100.f * sampler_progress(v)));
        else if (rst == REC_CHOPPING)
            snprintf(info, sizeof info, "REC%d CUTTING...", v + 1);
        else if (breaks_set_takes_more())
            snprintf(info, sizeof info, "A: NEW BREAK IN %.10s", breaks_set_name(breaks_set_current()));
        else
            snprintf(info, sizeof info, "A: REC INTO %s (REC%d)", voice_names[v], v + 1);
        text_r(wx + ww - 8, iy, info, rst != REC_IDLE ? 0xff5050 : C_DIM, FONT_SMALL);
    }
    else if (chop_p == CHOP_TOP + 1) {
        /* the CHOP stop: how this break is cut */
        gfx_fill(wx, iy - 2, ww, 24, C_PANEL2);
        gfx_rect(wx, iy - 2, ww, 24, 2, vcol[v]);
        gfx_text(wx + 8, iy, "CHOP", C_TEXT, FONT_SMALL);
        snprintf(info, sizeof info, b->chop == CHOP_CUT ? "%s (ITS FILES)" : "< %s >", chop_name(b->chop));
        gfx_text(wx + 90, iy, info, C_TEXT, FONT_SMALL);
        snprintf(info, sizeof info, "%.6s  %d SLICES", b->name, b->nslices);
        text_r(wx + ww - 8, iy, info, C_DIM, FONT_SMALL);
    }
    else if (chop_p < 0) {
        /* the SET stop: the set picked, and whether it is the one in */
        int n = breaks_nsets(), pk = set_pick >= 0 && set_pick <= n ? set_pick : breaks_set_current();
        int loading = breaks_switch_state() != SWITCH_IDLE, in = pk >= 0 && pk == breaks_set_current();
        int fresh = pk == n || pk < 0; /* + NEW SET */
        gfx_fill(wx, iy - 2, ww, 24, C_PANEL2);
        gfx_rect(wx, iy - 2, ww, 24, 2, vcol[v]);
        gfx_text(wx + 8, iy, "SET", C_TEXT, FONT_SMALL);
        snprintf(info, sizeof info, "< %.24s >", fresh ? "+ NEW SET" : breaks_set_name(pk));
        gfx_text(wx + 50, iy, info, in ? C_TEXT : C_ACCENT, FONT_SMALL);
        if (loading)
            snprintf(info, sizeof info, "LOADING %.20s...", breaks_set_name(breaks_switch_target()));
        else if (fresh)
            snprintf(info, sizeof info, "A:MAKE ONE TO SAMPLE INTO");
        else
            snprintf(info, sizeof info, in ? "%d/%d  IN" : "%d/%d  A:LOAD", pk + 1, n);
        text_r(wx + ww - 8, iy, info, loading || !in ? C_ACCENT : C_DIM, FONT_SMALL);
    }
    else {
        float fit = song.bpm / b->bpm;
        const char *set = breaks_set_current() >= 0 ? breaks_set_name(breaks_set_current()) : "";
        snprintf(info, sizeof info, "%.12s%s%.6s  %.0f BPM  %d STEPS  %d SLICES  FIT x%.2f", set, *set ? "/" : "",
                 b->name, b->bpm, b->steps, b->nslices, fit);
        gfx_text(10, iy, info, C_DIM, FONT_SMALL);
        snprintf(info, sizeof info, "SLICE %d", ls + 1);
        text_r(SCREEN_W - 10, iy, info, vcol[v], FONT_SMALL);
    }
    draw_params(v, NP, chop_order, chop_p, 8, wy + wh + 28, 211, CHOP_ROWS, 26);
}

static void np_fill(int x, int y, int w, int h, unsigned rgb, void *ud) { (void)ud, gfx_fill(x, y, w, h, rgb); }
static void np_text(int x, int y, const char *t, unsigned rgb, void *ud) { (void)ud, gfx_text(x, y, t, rgb, FONT_SMALL); }
void draw_name(void)
{
    if (!np_is_open())
        return;
    /* drawn like the audio pop-up: Columbia Street's colours */
    const UapDraw d = {np_fill, np_text, gfx_text_w("M", FONT_SMALL), gfx_font_h(FONT_SMALL) + 4, 0, C_PANEL, C_LINE,
                       C_ACCENT, C_TEXT, C_DIM, C_PANEL2, C_PLAY, C_MUTE, NULL};
    gfx_fill_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 150);
    np_draw(&d, 8, 8, SCREEN_W - 16, SCREEN_H - 16);
}


const char *chop_hint(void)
{
    if (chop_p == CHOP_TOP)
        return "X/Y:LENGTH  B+X/Y:SOURCE  A:REC / STOP  B:MUTE";
    if (chop_p == CHOP_TOP + 1)
        return held[BTN_B] ? "B+ A or START:NAME IT, MOVE IT" : "X/Y:CUT IT AGAIN, LIVE  A:PLAY  B+A:NAME / MOVE";
    if (chop_p < 0)
        return "^v:PARAMS  X/Y:PICK A SET (OR + NEW)  A:LOAD IT  B:MUTE";
    return held[BTN_B] ? "B+ <>:COLUMN  A:KEEP  L1/R1:COPY/PASTE  START:MOTION" : "<>:CHANNEL  X/Y:+/-  A:PLAY  B:MUTE  HOLD B:MORE";
}
