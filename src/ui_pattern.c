/* PATTERN: a 5 x 4 grid of Euclidean cells, a row (lane) per channel: HIT, ROLL and ALT, and ACC (the accents); or a
 * lane on the step sequencer (Pattern.step_seq), its cells' steps set one by one in the SEQUENCER pop-up (B + START,
 * which also switches the lane either way; A on a step lane's cell) */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "aclock.h"
#include "engine.h"
#include "gfx.h"
#include "ui_int.h"

#define NCOL (NROW + 1) /* the three rows, then ACC */
#define COL_ACC NROW
static const char *const row_names[NCOL] = {"HIT", "ROLL", "ALT", "ACC"};
static int pat_v, pat_r;
void pattern_set_channel(int v) { pat_v = clampi(v, 0, NV - 1); }
/* the SEQUENCER pop-up: up, its lane, its row (0 the sequencer, SP_RATE the lane's rate under it, 1 + a cell) and the
 * step picked */
static int sp_open, sp_v, sp_row, sp_k;
#define SP_RATE (1 + NCOL)
static const char *rate_name(int v) { return lane_rate_names[clampi(song.pat.rate[v], RATE_SLOW, RATE_FAST) - RATE_SLOW]; }
/* what X / Y change on the HIT row (SELECT goes round them): the length, or the step's slice, pitch or chance */
enum { LY_LEN, LY_SLICE, LY_PITCH, LY_CHANCE, LY_ROLL, LY_ALT, LY_COND, NLAYER };
static const char *const layer_names[NLAYER] = {"LENGTH", "SLICE", "PITCH", "CHANCE", "ROLL", "ALT", "COND"};
static StepLock lclip; /* a HIT step's locks copied (B + L1), to paste (B + R1 on one step; again, on every one set) */
static int lclip_ok, lpaste_at; /* lpaste_at: the step just pasted on + 1, so B + R1 again pastes on all */
static int sp_layer, er_merge; /* er_merge: L1 held has erased this hold (one edit to undo) */
static int er_on;              /* the hold began as L1 alone (not B + L1, the locks' copy): it erases */

static Cell *cell_at(int v, int r) { return pattern_cell(&song.pat, v, r); }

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
    int8_t rate;
    int steps;                 /* from the step sequencer: its steps */
    uint32_t mask[NROW + 1];
    StepLock lock[MAX_STEPS]; /* its steps' locks */
    Mover mv[NMOVE];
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
    clip.rate = p->rate[v];
    clip.steps = p->step_seq[v];
    memcpy(clip.mask, p->step_mask[v], sizeof clip.mask);
    memcpy(clip.lock, p->lock[v], sizeof clip.lock);
    memcpy(clip.mv, p->mv[v], sizeof clip.mv);
    say("%s COPIED  B+R1: PASTE ON A CHANNEL OR A SLOT", voice_names[v]);
}

void chan_copy_here(int v)
{
    if (v < 0 || v >= NV)
        say("B+L1 COPIES THE CHANNEL YOU'RE ON (B+R1 PASTES)");
    else
        chan_copy(v);
}

/* into channel v of p: 1 all of it, 2 the cells only */
static int chan_paste(Pattern *p, int v)
{
    memcpy(p->cell[v], clip.cell, sizeof clip.cell);
    p->acc[v] = clip.acc;
    memcpy(p->skip[v], clip.skip, sizeof clip.skip);
    p->acc_depth[v] = clip.acc_depth;
    /* the lane comes with its rate, its sequencer, and its steps */
    p->rate[v] = clip.rate;
    p->step_seq[v] = (uint8_t)clip.steps;
    memcpy(p->step_mask[v], clip.mask, sizeof clip.mask);
    memcpy(p->lock[v], clip.lock, sizeof clip.lock);
    if ((v == V_BASS) != (clip.v == V_BASS))
        return 2;
    memcpy(p->param[v], clip.param, sizeof clip.param);
    memcpy(p->mv[v], clip.mv, sizeof clip.mv);
    if (v == V_BASS)
        memcpy(p->riff, clip.riff, sizeof clip.riff), p->riff_n = clip.riff_n;
    return 1;
}

int pattern_channel(void) { return pat_v; }

void chan_paste_here(int v)
{
    if (!clip.have) {
        say("NOTHING COPIED: B+L1 COPIES THE CHANNEL YOU'RE ON");
        return;
    }
    int r, sl = page == PAGE_SONG ? song_slot_picked() : -1;
    if (sl >= 0) { /* into the slot, on the channel it came from (an empty slot starts as the pattern playing) */
        if (!*song_slot_used(&song, sl)) {
            int playing = live.cur_slot;
            slot_save(sl);
            live.cur_slot = playing; /* (the pattern playing isn't that slot: the paste is only in it) */
        }
        r = chan_paste(song_slot(&song, sl), clip.v);
        say("%s PASTED INTO SLOT %c%s", voice_names[clip.v], 'A' + sl, r == 2 ? ": ITS CELLS" : "");
    }
    else if (v >= 0 && v < NV) {
        r = chan_paste(&song.pat, v);
        song_clamp();
        say("%s PASTED ON %s%s", voice_names[clip.v], voice_names[v], r == 2 ? ": ITS CELLS" : "");
    }
    else
        say("B+R1 PASTES ON THE CHANNEL YOU'RE ON, OR INTO A SLOT ON SONG");
}

/* B + START: the lane's SEQUENCER pop-up, on its sequencer; A on a step lane's cell: on that cell */
static void steppop_open(int row)
{
    sp_open = 1, sp_v = pat_v, sp_row = row, sp_k = 0;
}
void pattern_seq_toggle(void)
{
    if (steps_is_open()) { /* on: from every channel's HIT steps to all this one's rows */
        steps_close();
        steppop_open(0);
    }
    else {
        sp_open = 0;
        steps_open();
    }
}
int steppop_is_open(void) { return sp_open || steps_is_open(); }

static void seq_switch(void)
{
    int v = sp_v;
    pattern_set_step(&song.pat, v, !song.pat.step_seq[v]);
    say(song.pat.step_seq[v] ? "%s STEPS  THE SAME BEAT, NOW SET STEP BY STEP" : "%s EUCLID  THE HITS SPREAD EVENLY",
        voice_names[v]);
}

/* the position heard now, in 16ths: the audio clock's (the output's latency taken off), or the engine's */
double ui_heard(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    double pos, eng = engine_position();
    /* the audio clock, if it is running this sound (no further from the engine than a bar: not a stale one) */
    if (aclock_position((uint64_t)t.tv_sec * 1000000ull + (uint64_t)t.tv_nsec / 1000, &pos) && fabs(pos - eng) < 16.0)
        return pos;
    return eng;
}

/* R1 while it plays: the step nearest what is heard set on the row (the sequencer's row: HIT), never cleared, so
 * the beat can be tapped in as it goes round */
static void step_tap(int v)
{
    if (!live.playing) {
        say("TAP IN STEPS WHILE IT PLAYS (START)");
        return;
    }
    if (sp_row == 0 || sp_row == SP_RATE)
        sp_row = 1 + ROW_HIT;
    int r = sp_row - 1;
    Cell *c = cell_at(v, r);
    int n = c->steps < 1 ? 1 : c->steps;
    long s = (long)floor(lane_pos(&song.pat, v, ui_heard()) + 0.5);
    int k = (int)((s % n + n) % n);
    sp_k = k;
    if (!cell_hit(&song.pat, v, r, k) || !c->on) {
        cell_step_flip(&song.pat, v, r, k);
        if (r == COL_ACC && !song.pat.acc_depth[v])
            song.pat.acc_depth[v] = ACC_DEPTH_DEF;
    }
    say("%s %s  TAP STEP %d  %d/%d", voice_names[v], row_names[r], k + 1, c->hits, c->steps);
}

/* the pop-up's buttons: up / down the rows, on the sequencer's A or left / right switches it; on a cell's row left /
 * right pick a step, A sets it, X / Y the cell's length; on RATE left / right (or X / Y) change it, A is 1/16; R1 taps a step in as it plays; B closes it (START still
 * plays and stops) */
/* a step's lock as text ("" none): SLICE 1-based, PITCH +n, CHANCE n%, ROLL xn, ALT its action, COND when; full:
 * the words said on screen, else the few letters in its box */
static void lock_text(int v, int bit, int layer, char *s, int n, int full)
{
    static const char *const altb[NALT][2] = {{"RV", "REVERSE"}, {"O+", "OCTAVE UP"}, {"O-", "OCTAVE DOWN"},
                                               {"NX", "NEXT SLICE"}, {"RN", "RANDOM SLICE"}, {"ST", "STOP"}};
    static const char *const alts[NBALT][2] = {{"O+", "OCTAVE UP"}, {"5", "FIFTH"}, {"O-", "OCTAVE DOWN"},
                                                {"SL", "SLIDE"}, {"RS", "REST"}};
    static const char *const condb[NCOND] = {"", "1:2", "2:2", "1:3", "2:3", "3:3", "1:4", "2:4", "3:4", "4:4",
                                             "F", "!F", "1S", "!1"};
    static const int rolls[NROLL_LOCK] = {2, 3, 4, 6, 8};
    const StepLock *L = &song.pat.lock[v][bit];
    s[0] = 0;
    if (layer == LY_SLICE && L->slice)
        snprintf(s, (size_t)n, "%d", L->slice);
    else if (layer == LY_PITCH && L->pitch)
        snprintf(s, (size_t)n, "%+d", L->pitch - LOCK_PITCH0);
    else if (layer == LY_CHANCE && L->skip)
        snprintf(s, (size_t)n, "%d%s", 100 - L->skip, full ? "%" : "");
    else if (layer == LY_ROLL && L->roll)
        snprintf(s, (size_t)n, L->roll == LOCK_OFF ? (full ? "NONE" : "-") : "x%d",
                 rolls[clampi(L->roll - LOCK_OFF - 1, 0, NROLL_LOCK - 1)]);
    else if (layer == LY_ALT && L->alt) {
        int a = L->alt - LOCK_OFF - 1;
        snprintf(s, (size_t)n, "%s", a < 0 ? (full ? "NONE" : "-") : v == V_BASS ? alts[clampi(a, 0, NBALT - 1)][full]
                                                                                : altb[clampi(a, 0, NALT - 1)][full]);
    }
    else if (layer == LY_COND && L->cond)
        snprintf(s, (size_t)n, "%s", full ? cond_names[L->cond] : condb[L->cond]);
}

static int step_locked(const Pattern *p, int v, int bit)
{
    const StepLock *L = &p->lock[v][bit];
    return L->slice || L->pitch || L->skip || L->cond || L->roll || L->alt;
}

/* X / Y on the HIT row's step k with a lock layer: the step set, and its lock changed */
static void lock_adjust(int v, int k, int d)
{
    Pattern *p = &song.pat;
    int i = cell_step_set(p, v, ROW_HIT, k);
    char t[16];
    switch (sp_layer) {
    case LY_SLICE: {
        int x = p->lock[v][i].slice, hi = param_max(v, B_SLICE) + 1;
        x = x ? x + d : d > 0 ? p->param[v][B_SLICE] + 1 : 0; /* from none: the channel's own slice */
        p->lock[v][i].slice = (uint8_t)clampi(x, 0, hi);
        break;
    }
    case LY_PITCH: {
        int x = p->lock[v][i].pitch;
        if (v == V_BASS) /* the bass: none, then a note from the root (none below the lowest) */
            x = !x ? LOCK_PITCH0 : x + d < LOCK_PITCH0 + RIFF_LO ? 0 : clampi(x + d, 0, LOCK_PITCH0 + RIFF_HI);
        else { /* a break: + semitones, 0 none */
            int st = (x ? x - LOCK_PITCH0 : 0) + d;
            st = clampi(st, RIFF_LO, RIFF_HI);
            x = st ? LOCK_PITCH0 + st : 0;
        }
        p->lock[v][i].pitch = (uint8_t)x;
        break;
    }
    case LY_ROLL: /* none (the ROLL cell's), then no roll, then x2 .. x8 */
        p->lock[v][i].roll = (uint8_t)clampi(p->lock[v][i].roll + d, 0, LOCK_OFF + NROLL_LOCK);
        break;
    case LY_ALT: /* none (the ALT cell's), then no ALT, then each action */
        p->lock[v][i].alt = (uint8_t)clampi(p->lock[v][i].alt + d, 0, LOCK_OFF + (v == V_BASS ? NBALT : NALT));
        break;
    case LY_COND: p->lock[v][i].cond = (uint8_t)clampi(p->lock[v][i].cond + d, 0, NCOND - 1); break;
    default: p->lock[v][i].skip = (uint8_t)clampi(p->lock[v][i].skip - 5 * d, 0, 95); break; /* X: likelier */
    }
    lock_text(v, i, sp_layer, t, sizeof t, 1);
    say("%s STEP %d  %s %s", voice_names[v], k + 1, layer_names[sp_layer], t[0] ? t : "AS SET");
}

/* L1 held while it plays: the steps under what is heard cleared as it goes (the HIT row's locks with them), on
 * the row picked, or on every row from the top one */
static int erase_now(void)
{
    int v = sp_v, n = 0;
    long s = (long)floor(lane_pos(&song.pat, v, ui_heard()) + 1e-6);
    for (int r = 0; r < NCOL; r++) {
        if (sp_row && sp_row != SP_RATE && r != sp_row - 1)
            continue;
        if (cell_at(v, r)->on && cell_hit(&song.pat, v, r, (int)s)) {
            cell_step_flip(&song.pat, v, r, (int)s);
            n++;
        }
    }
    return n;
}

void steppop_tick(void)
{
    if (!held[BTN_L1])
        er_on = 0;
    if (!sp_open || !er_on || !live.playing || !song.pat.step_seq[sp_v])
        return;
    undo_begin();
    if (erase_now()) {
        changed = 1;
        undo_end(er_merge);
        er_merge = 1;
    }
    else
        undo_end(1); /* nothing changed: nothing kept */
}

/* the HIT step picked's locks copied (paste 0), or pasted on it (set); pasted again right after, on every HIT
 * step set (pasted: the step pasted on + 1, or 0) */
static void lock_clip(int v, int paste, int pasted)
{
    Pattern *p = &song.pat;
    if (!p->step_seq[v] || sp_row != 1 + ROW_HIT) {
        say("B+L1 / R1: A HIT STEP'S LOCKS, ON THE HIT ROW");
        return;
    }
    Cell *c = cell_at(v, ROW_HIT);
    int k = clampi(sp_k, 0, c->steps - 1);
    changed = 1;
    if (!paste) {
        lclip = p->lock[v][cell_step_bit(p, v, ROW_HIT, k)];
        lclip_ok = 1;
        say("STEP %d'S LOCKS COPIED: B+R1 PASTES (AGAIN: ON EVERY STEP)", k + 1);
    }
    else if (!lclip_ok)
        say("NOTHING COPIED: B+L1 ON A STEP COPIES ITS LOCKS");
    else if (pasted == k + 1) {
        int n = 0;
        for (int i = 0; i < c->steps; i++)
            if (cell_hit(p, v, ROW_HIT, i))
                p->lock[v][cell_step_bit(p, v, ROW_HIT, i)] = lclip, n++;
        say("LOCKS PASTED ON %d STEPS", n);
    }
    else {
        p->lock[v][cell_step_set(p, v, ROW_HIT, k)] = lclip;
        lpaste_at = k + 1;
        say("LOCKS PASTED ON STEP %d  (B+R1 AGAIN: ON EVERY STEP)", k + 1);
    }
}

void steppop_button(int b)
{
    int v = sp_v, steps = song.pat.step_seq[v];
    if (b == BTN_B || b == BTN_MENU) {
        sp_open = 0;
        return;
    }
    int pasted = lpaste_at;
    lpaste_at = 0;
    if (held[BTN_B] && (b == BTN_L1 || b == BTN_R1)) { /* the HIT step's locks: B + L1 copies, B + R1 pastes */
        lock_clip(v, b == BTN_R1, pasted);
        return;
    }
    if (held[BTN_R2] && b == BTN_Y) { /* R2 + Y: the HIT step's locks cleared (the step stays) */
        if (steps && sp_row == 1 + ROW_HIT) {
            Cell *c = cell_at(v, ROW_HIT);
            int k = clampi(sp_k, 0, c->steps - 1);
            if (cell_hit(&song.pat, v, ROW_HIT, k)) {
                song.pat.lock[v][cell_step_bit(&song.pat, v, ROW_HIT, k)] = (StepLock){0};
                changed = 1;
                say("STEP %d: NO LOCKS", k + 1);
            }
        }
        return;
    }
    if (b == BTN_L1) {
        er_merge = 0;
        er_on = 1;
        if (!steps)
            return;
        if (!live.playing)
            say("HOLD L1 WHILE IT PLAYS TO ERASE THE STEPS AS THEY PASS");
        else if (erase_now())
            er_merge = 1, changed = 1;
        return;
    }
    if (b == BTN_SELECT && steps) {
        do
            sp_layer = (sp_layer + 1) % NLAYER;
        while (sp_layer == LY_SLICE && v == V_BASS);
        say("X/Y: %s%s", layer_names[sp_layer], sp_layer ? " OF THE HIT STEP PICKED" : "");
        return;
    }
    changed = 1;
    if (b == BTN_R1 && steps) {
        step_tap(v);
        return;
    }
    if (b == BTN_UP || b == BTN_DOWN) { /* down the screen: EUCLID / STEPS, RATE, and in STEPS the cells */
        int at = !sp_row ? 0 : sp_row == SP_RATE ? 1 : sp_row + 1;
        at = wrap(at + (b == BTN_DOWN ? 1 : -1), steps ? NCOL + 2 : 2);
        sp_row = !at ? 0 : at == 1 ? SP_RATE : at - 1;
        return;
    }
    if (sp_row == SP_RATE) {
        int d = b == BTN_LEFT || b == BTN_Y ? -1 : b == BTN_RIGHT || b == BTN_X ? 1 : 0;
        if (d || b == BTN_A) {
            song.pat.rate[v] = (int8_t)(b == BTN_A ? 0 : clampi(song.pat.rate[v] + d, RATE_SLOW, RATE_FAST));
            say("%s RATE %s", voice_names[v], rate_name(v));
        }
        return;
    }
    if (sp_row == 0) {
        if (b == BTN_A || b == BTN_LEFT || b == BTN_RIGHT)
            seq_switch();
        return;
    }
    int r = sp_row - 1;
    Cell *c = cell_at(v, r);
    switch (b) {
    case BTN_LEFT:
    case BTN_RIGHT: sp_k = wrap(clampi(sp_k, 0, c->steps - 1) + (b == BTN_RIGHT ? 1 : -1), c->steps); break;
    case BTN_A: {
        int k = clampi(sp_k, 0, c->steps - 1), set = cell_step_flip(&song.pat, v, r, k);
        if (r == COL_ACC && set && !song.pat.acc_depth[v])
            song.pat.acc_depth[v] = ACC_DEPTH_DEF;
        say("%s %s  STEP %d %s  %d/%d", voice_names[v], row_names[r], k + 1, set ? "ON" : "OFF", c->hits, c->steps);
        break;
    }
    case BTN_X:
    case BTN_Y:
        if (r == ROW_HIT && sp_layer != LY_LEN) {
            lock_adjust(v, clampi(sp_k, 0, c->steps - 1), b == BTN_X ? 1 : -1);
            break;
        }
        c->steps = (uint8_t)clampi(c->steps + (b == BTN_X ? 1 : -1), 1, MAX_STEPS);
        c->rot %= c->steps;
        cell_step_sync(&song.pat, v, r);
        say("%s %s  %d STEPS", voice_names[v], row_names[r], c->steps);
        break;
    }
}

void draw_steppop(void)
{
    if (!sp_open)
        return;
    int v = sp_v, steps = song.pat.step_seq[v];
    int x = 16, y = 48, w = SCREEN_W - 32, rh = 56, h = 152 + NCOL * rh;
    uint32_t col = vcol[v];
    pop_frame(x, y, w, h, col);
    char s[48];
    snprintf(s, sizeof s, "%s SEQUENCER", voice_names[v]);
    gfx_text(x + 14, y + 10, s, C_TEXT, FONT_SMALL);
    if (steps) {
        snprintf(s, sizeof s, "SEL  X/Y: %s", sp_row == 1 + ROW_HIT || !sp_layer ? layer_names[sp_layer] : "LENGTH");
        text_r(x + w - 14, y + 10, s, sp_layer ? C_SOLO : C_DIM, FONT_SMALL);
    }
    /* the sequencer: either, the one in use lit */
    int fy = y + 38, sel = sp_row == 0;
    ui_field(x + 12, fy, w - 24, 32, sel, col, "SEQ", NULL, 0);
    text_r(x + w / 2 + 40, fy + 5, "EUCLID", steps ? C_DIM : col, FONT_SMALL);
    text_r(x + w - 24, fy + 5, "STEPS", steps ? col : C_DIM, FONT_SMALL);
    /* how fast the lane goes: the nine rates, its own lit */
    int ry0 = fy + 36, rx = x + 74, rw = (w - 24 - 66) / NLRATE;
    ui_field(x + 12, ry0, w - 24, 32, sp_row == SP_RATE, col, "RATE", NULL, 0);
    for (int k = 0; k < NLRATE; k++) {
        int on = k == clampi(song.pat.rate[v], RATE_SLOW, RATE_FAST) - RATE_SLOW;
        if (on)
            gfx_fill(rx + k * rw + 1, ry0 + 4, rw - 2, 24, col);
        text_c(rx + k * rw + rw / 2, ry0 + 5, lane_rate_names[k], on ? 0x000000 : C_DIM, FONT_SMALL);
    }
    for (int r = 0; r < NCOL; r++) {
        const Cell *c = cell_at(v, r);
        int ry = y + 118 + r * rh, rs = sp_row == r + 1, n = c->steps;
        int acc = r == COL_ACC;
        uint32_t rc = acc ? gfx_mix(col, 0xffffff, 0.5f) : col;
        snprintf(s, sizeof s, "%s", row_names[r]);
        gfx_text(x + 14, ry + 4, s, rs ? C_TEXT : C_DIM, FONT_SMALL);
        snprintf(s, sizeof s, "%d/%d", c->hits, n);
        gfx_text(x + 14, ry + 26, s, C_DIM, FONT_SMALL);
        int gx = x + 78, gw = w - 92, gy = ry + 4, gh = rh - 12;
        int cur = live.playing ? lane_now(v) % n : -1, k = rs ? clampi(sp_k, 0, n - 1) : -1;
        for (int i = 0; i < n; i++) {
            int x0 = gx + gw * i / n, x1 = gx + gw * (i + 1) / n - 2;
            int hit = c->on && cell_hit(&song.pat, v, r, i);
            uint32_t fc = hit ? (steps ? rc : gfx_mix(C_PANEL2, rc, 0.4f)) : (i % 4 ? C_PANEL2 : C_LINE);
            if (i == cur)
                fc = hit ? 0xffffff : C_DIM;
            gfx_fill(x0, gy, x1 - x0, gh, fc);
            if (steps && r == ROW_HIT && hit) { /* its locks: the layer's value, or a mark for any */
                int bit = cell_step_bit(&song.pat, v, r, i);
                char t[8];
                lock_text(v, bit, sp_layer, t, sizeof t, 0);
                if (t[0] && gfx_text_w(t, FONT_SMALL) <= x1 - x0)
                    text_c((x0 + x1) / 2, gy + gh / 2 - 11, t, 0x000000, FONT_SMALL);
                else if (t[0] || (sp_layer == LY_LEN && step_locked(&song.pat, v, bit)))
                    gfx_fill(x0 + 2, gy + 2, 5, 5, 0x000000);
            }
            if (i == k)
                gfx_rect(x0 - 1, gy - 2, x1 - x0 + 2, gh + 4, 2, C_TEXT);
        }
    }
    gfx_text(x + 14, y + h - 26,
             sp_row == SP_RATE ? "<>: HOW FAST THIS LANE GOES   A: 1/16   B: CLOSE"
             : !steps ? "A or <>: EUCLID / STEPS   v: RATE   B: CLOSE"
             : sp_row == 1 + ROW_HIT && held[BTN_B] ? "B+  L1:COPY THE LOCKS  R1:PASTE (AGAIN: EVERY STEP)"
             : sp_row == 1 + ROW_HIT && held[BTN_R2] ? "R2+Y: THE STEP'S LOCKS CLEARED"
             : sp_row ? "<>:STEP  A:SET  R1:TAP  L1:ERASE  SEL:X/Y  B:CLOSE"
                      : "A or <>: EUCLID / STEPS  R1:TAP  L1:ERASE  B:CLOSE",
             C_DIM, FONT_SMALL);
}

void pattern_action(int b, int repeats)
{
    (void)repeats;
    Cell *c = cell_at(pat_v, pat_r);
    int steps = song.pat.step_seq[pat_v];
    if (held[BTN_B] && (b == BTN_X || b == BTN_Y)) {
        b_used = 1;
        chance_adjust(b == BTN_X ? 1 : -1);
        return;
    }
    /* B held is a modifier: up / down for the length, left / right rotate */
    if (held[BTN_B] && is_dpad(b)) {
        b_used = 1;
        if (steps && (b == BTN_LEFT || b == BTN_RIGHT)) { /* the steps themselves turn */
            cell_step_turn(&song.pat, pat_v, pat_r, b == BTN_RIGHT ? 1 : -1);
            say("%s %s  STEPS TURNED %s", voice_names[pat_v], row_names[pat_r], b == BTN_RIGHT ? "RIGHT" : "LEFT");
            return;
        }
        switch (b) {
        case BTN_UP: c->steps = (uint8_t)clampi(c->steps + 1, 1, MAX_STEPS); break;
        case BTN_DOWN: c->steps = (uint8_t)clampi(c->steps - 1, 1, MAX_STEPS); break;
        case BTN_LEFT: c->rot = (uint8_t)((c->rot + c->steps - 1) % c->steps); break;
        case BTN_RIGHT: c->rot = (uint8_t)((c->rot + 1) % c->steps); break;
        }
        if (c->hits > c->steps)
            c->hits = c->steps;
        c->rot %= c->steps;
        if (steps) {
            cell_step_sync(&song.pat, pat_v, pat_r);
            say("%s %s  %d STEPS, %d SET >%d", voice_names[pat_v], row_names[pat_r], c->steps, c->hits, c->rot);
        }
        else
            say("%s %s  E(%d,%d) >%d", voice_names[pat_v], row_names[pat_r], c->hits, c->steps, c->rot);
        return;
    }
    if (steps && b == BTN_A) { /* a step lane's cell: its steps, in the pop-up */
        if (pat_r == ROW_HIT)
            steps_open();
        else
            steppop_open(pat_r + 1);
        return;
    }
    if (steps && (b == BTN_X || b == BTN_Y)) { /* the hits spread evenly, one more or fewer */
        cell_spread(&song.pat, pat_v, pat_r, clampi(c->hits + (b == BTN_X ? 1 : -1), 0, c->steps));
        if (pat_r == COL_ACC && c->hits && !song.pat.acc_depth[pat_v])
            song.pat.acc_depth[pat_v] = ACC_DEPTH_DEF;
        say("%s %s  %d/%d SPREAD", voice_names[pat_v], row_names[pat_r], c->hits, c->steps);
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

/* B + A: the pattern kept in the slot playing (A if none has played), as X on the SONG page's slot did */
void pattern_keep(void)
{
    int i = live.cur_slot >= 0 ? live.cur_slot : 0;
    slot_save(i);
    say("PATTERN KEPT IN SLOT %c  (SONG: A LOADS IT BACK)", 'A' + i);
}

void pattern_roll(void)
{
    Cell *c = cell_at(pat_v, pat_r);
    int was = c->on;
    euclid_permute(c);
    if (song.pat.step_seq[pat_v]) { /* as steps: the rhythm rolled, set step by step from there */
        cell_spread(&song.pat, pat_v, pat_r, c->hits);
        if (pat_r == COL_ACC && !song.pat.acc_depth[pat_v])
            song.pat.acc_depth[pat_v] = ACC_DEPTH_DEF;
        say("%s %s  %d STEPS, %d SET >%d", voice_names[pat_v], row_names[pat_r], c->steps, c->hits, c->rot);
        return;
    }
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
    int steps = song.pat.step_seq[v];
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
    int cur = live.playing ? lane_now(v) % n : -1;
    for (int i = 0; i < n; i++) {
        int x0 = sx + sw * i / n, x1 = sx + sw * (i + 1) / n - 1;
        int hit = cell_hit(&song.pat, v, r, i);
        if (steps) { /* a box a step, the cursor's outlined */
            uint32_t fc = hit ? (on ? (k && !acc ? gfx_mix(C_PANEL2, col, 0.35f + 0.0065f * (100 - k)) : col) : C_LINE) : C_PANEL2;
            if (i == cur)
                fc = hit ? 0xffffff : C_DIM;
            gfx_fill(x0, sy, x1 - x0, sh, fc);
            if (!hit && i != cur)
                gfx_rect(x0, sy, x1 - x0, sh, 1, C_LINE);
            continue;
        }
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
        /* its rate, when it isn't at 1/16: by its name, or (muted) in the summary's place */
        if (song.pat.rate[v] && !muted)
            text_r(112, y + 6, rate_name(v), C_TEXT, FONT_SMALL);
        char s[40];
        voice_summary(v, s, sizeof s);
        if (song.pat.rate[v] && muted)
            snprintf(s, sizeof s, "%s", rate_name(v));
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
    int steps = song.pat.step_seq[pat_v];
    if (steps_is_open())
        return held[BTN_B] ? "B+ START:THIS CHANNEL'S ROLL, ALT AND ACC STEPS" : "START:PLAY  B+START:ROLL, ALT, ACC  R2+SEL/START:UNDO";
    if (sp_open) /* the SEQUENCER pop-up */
        return held[BTN_B]           ? "B+ L1:COPY LOCKS  R1:PASTE  START:EVERY CHANNEL'S HITS"
               : sp_row == SP_RATE   ? "<>:RATE  A:1/16  ^v:ROW  B:CLOSE"
               : held[BTN_R2]        ? "R2+ Y:THE STEP'S LOCKS CLEARED  SEL/START:UNDO/REDO"
                                     : "^v:ROW  <>:STEP  A:SET  X/Y:CHANGE  B:CLOSE  HOLD B:MORE";
    if (held[BTN_B])
        return steps                ? "B+ X/Y:PROB  ^v<>:LEN/TURN  SEL:NEW  START:SEQ  A:KEEP"
               : pat_r == COL_ACC ? "B+ X/Y:DEPTH  ^v<>:LEN/ROT  SEL:NEW  START:SEQ  A:KEEP"
                                  : "B+ X/Y:PROB  ^v<>:LEN/ROT  SEL:NEW  START:SEQ  A:KEEP";
    return steps ? "A:STEPS  X/Y:SPREAD  B:MUTE  HOLD B:MORE" : "A:ON / OFF  X/Y:HITS  B:MUTE  HOLD B:MORE";
}
