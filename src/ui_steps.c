/* STEPS (B + START on PATTERN; A on a step lane's HIT cell): every channel's HIT steps on one page, on brickio's step
 * editor (stepedit.h, the same in RadioScan). B + START again goes to the channel's other rows, ROLL, ALT and ACC
 * (ui_pattern.c's pop-up).
 *
 * The editor works on copies: fill makes them from what plays, a Euclidean cell's pattern too, and `take` gives a lane
 * back to the pattern, which keeps its own shape (step_mask, its rotation, StepLock). A lane's first step changed
 * switches it to steps with the beat as it was (pattern_set_step). */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "gfx.h"
#include "stepedit.h"
#include "ui_int.h"

enum { SL_SLICE, SL_PITCH, SL_CHANCE, SL_ROLL, SL_ALT, SL_COND };
#define NOTE0 (1 - RIFF_LO) /* the bass's PITCH lock is a note, the root one of them: kept from 1 up, 0 none */

static void t_num(int v, char *b, int n) { snprintf(b, (size_t)n, "%d", v); }
static void t_semi(int v, char *b, int n) { snprintf(b, (size_t)n, "%+d", v); }
static void t_note(int v, char *b, int n) { snprintf(b, (size_t)n, "%+d", v - NOTE0); }
static void t_pct(int v, char *b, int n) { snprintf(b, (size_t)n, "%d%%", 100 + 5 * v); }
static void t_roll(int v, char *b, int n)
{
    static const int rolls[NROLL_LOCK] = {2, 3, 4, 6, 8};
    if (v <= LOCK_OFF)
        snprintf(b, (size_t)n, "NO");
    else
        snprintf(b, (size_t)n, "x%d", rolls[clampi(v - LOCK_OFF - 1, 0, NROLL_LOCK - 1)]);
}
static void t_alt(int v, char *b, int n)
{
    static const char *const s[NALT] = {"REV", "OCT+", "OCT-", "NEXT", "RAND", "STOP"};
    snprintf(b, (size_t)n, "%s", v <= LOCK_OFF ? "NO" : s[clampi(v - LOCK_OFF - 1, 0, NALT - 1)]);
}
static void t_balt(int v, char *b, int n)
{
    static const char *const s[NBALT] = {"OCT+", "5TH", "OCT-", "SLID", "REST"};
    snprintf(b, (size_t)n, "%s", v <= LOCK_OFF ? "NO" : s[clampi(v - LOCK_OFF - 1, 0, NBALT - 1)]);
}
static void t_cond(int v, char *b, int n)
{
    static const char *const s[NCOND] = {"", "1:2", "2:2", "1:3", "2:3", "3:3", "1:4", "2:4", "3:4", "4:4",
                                         "FILL", "!FIL", "1ST", "!1ST"};
    snprintf(b, (size_t)n, "%s", s[clampi(v, 0, NCOND - 1)]);
}

static const SteLock brk_locks[] = {{"SLICE", SL_SLICE, 0, MAX_SLICES, t_num},
                                    {"PITCH", SL_PITCH, RIFF_LO, RIFF_HI, t_semi},
                                    {"CHANCE", SL_CHANCE, -19, 0, t_pct},
                                    {"ROLL", SL_ROLL, 0, LOCK_OFF + NROLL_LOCK, t_roll},
                                    {"ALT", SL_ALT, 0, LOCK_OFF + NALT, t_alt},
                                    {"COND", SL_COND, 0, NCOND - 1, t_cond}},
                     bass_locks[] = {{"NOTE", SL_PITCH, 0, NOTE0 + RIFF_HI, t_note},
                                     {"CHANCE", SL_CHANCE, -19, 0, t_pct},
                                     {"ROLL", SL_ROLL, 0, LOCK_OFF + NROLL_LOCK, t_roll},
                                     {"ALT", SL_ALT, 0, LOCK_OFF + NBALT, t_balt},
                                     {"COND", SL_COND, 0, NCOND - 1, t_cond}};

static SqLane lanes[NV];
static int er_merge; /* this hold of L1 has erased: more is the same edit to undo */
static int x_press; /* X itself: a lock turned up from none starts where the channel is (not one pasted, or turned round) */
static SteLane info[NV];

static void lane_locks(int v, const StepLock *L, int8_t *k)
{
    memset(k, 0, SQ_LOCKS);
    k[SL_SLICE] = (int8_t)L->slice;
    k[SL_PITCH] = (int8_t)(!L->pitch ? 0 : L->pitch - LOCK_PITCH0 + (v == V_BASS ? NOTE0 : 0));
    k[SL_CHANCE] = (int8_t)-(L->skip / 5);
    k[SL_ROLL] = (int8_t)L->roll, k[SL_ALT] = (int8_t)L->alt, k[SL_COND] = (int8_t)L->cond;
}

static void fill(void)
{
    const Pattern *p = &song.pat;
    for (int v = 0; v < NV; v++) {
        const Cell *c = &p->cell[v][ROW_HIT];
        SqLane *l = &lanes[v];
        memset(l, 0, sizeof *l);
        l->len = (uint8_t)clampi(c->steps, 1, MAX_STEPS);
        l->own = p->step_seq[v] != 0;
        l->off = !l->own && !c->on;
        for (int s = 0; s < SQ_STEPS; s++) {
            int in = s < l->len, bit = in ? cell_step_bit(p, v, ROW_HIT, s) : s;
            if (in ? cell_hit(p, v, ROW_HIT, s) : l->own && (p->step_mask[v][ROW_HIT] >> s & 1u))
                l->on |= 1u << s; /* (past its end: kept for when it's longer again) */
            if (l->own)
                lane_locks(v, &p->lock[v][bit], l->lock[s]);
        }
        info[v] = (SteLane){voice_names[v], vcol[v], v == V_BASS ? bass_locks : brk_locks,
                            v == V_BASS ? (int)(sizeof bass_locks / sizeof bass_locks[0])
                                        : (int)(sizeof brk_locks / sizeof brk_locks[0])};
    }
}

/* the lane's locks on a step back as the pattern keeps them; only what was changed is written */
static void put_locks(int v, const int8_t *k, StepLock *L)
{
    int8_t was[SQ_LOCKS];
    lane_locks(v, L, was);
    if (k[SL_SLICE] != was[SL_SLICE]) /* from none, X starts at the channel's own slice */
        L->slice = (uint8_t)(x_press && !was[SL_SLICE] && k[SL_SLICE] == 1 ? song.pat.param[v][B_SLICE] + 1
                                                                : clampi(k[SL_SLICE], 0, param_max(v, B_SLICE) + 1));
    if (k[SL_PITCH] != was[SL_PITCH]) {
        int x = k[SL_PITCH];
        if (v == V_BASS) /* from none, at the root */
            L->pitch = (uint8_t)(!x ? 0 : x_press && !was[SL_PITCH] && x == 1 ? LOCK_PITCH0 : LOCK_PITCH0 + x - NOTE0);
        else
            L->pitch = (uint8_t)(x ? LOCK_PITCH0 + x : 0);
    }
    if (k[SL_CHANCE] != was[SL_CHANCE])
        L->skip = (uint8_t)(-5 * k[SL_CHANCE]);
    L->roll = (uint8_t)k[SL_ROLL], L->alt = (uint8_t)k[SL_ALT], L->cond = (uint8_t)k[SL_COND];
}

static void take(int v, int what, void *ud)
{
    (void)ud;
    Pattern *p = &song.pat;
    Cell *c = &p->cell[v][ROW_HIT];
    const SqLane *l = &lanes[v];
    changed = 1;
    if (what == STE_ON) {
        c->on = 1;
        if (!c->hits)
            c->hits = 1;
    }
    else if (what == STE_EVEN)
        pattern_set_step(p, v, 0);
    else if (what == STE_LEN && !p->step_seq[v]) {
        c->steps = l->len;
        if (c->hits > c->steps)
            c->hits = c->steps;
        c->rot %= c->steps;
    }
    else {
        static StepLock was[MAX_STEPS], now_[MAX_STEPS];
        pattern_set_step(p, v, 1); /* (its other rows to steps too, all as they were) */
        int n = c->steps < 1 ? 1 : c->steps;
        for (int s = 0; s < MAX_STEPS; s++)
            was[s] = p->lock[v][s < n ? cell_step_bit(p, v, ROW_HIT, s) : s];
        for (int s = 0; s < MAX_STEPS; s++)
            now_[s] = was[s], put_locks(v, l->lock[s], &now_[s]);
        memcpy(p->lock[v], now_, sizeof now_);
        p->step_mask[v][ROW_HIT] = l->on;
        c->steps = l->len, c->rot = 0;
        cell_step_sync(p, v, ROW_HIT);
    }
    fill();
}

static double heard(int v, void *ud)
{
    (void)ud;
    double at = live.playing ? lane_pos(&song.pat, v, ui_heard()) : -1.0; /* (in the channel's own steps: its RATE) */
    return live.playing && at < 0 ? 0 : at;
}
static void tell(const char *s, void *ud)
{
    (void)ud;
    char t[64];
    int i = 0;
    for (; s[i] && i < (int)sizeof t - 1; i++)
        t[i] = (char)toupper((unsigned char)s[i]);
    t[i] = 0;
    say("%s", t);
}
static float chance01(void *ud) { (void)ud; return (float)rand() / ((float)RAND_MAX + 1.f); }

static StepEdit ed = {.title = "STEPS", .close = "B", .down = "Y", .hold = "B", .dice = "SEL", .info = info, .lane = lanes,
                      .n = NV, .max_len = MAX_STEPS, .changed = take, .now = heard, .say = tell, .rnd = chance01};

int steps_is_open(void) { return ste_is_open(&ed); }
void steps_open(void)
{
    fill();
    ed.step = 0;
    ste_open(&ed, pattern_channel());
}
void steps_close(void) { ste_close(&ed); }

/* the page's grammar: X / Y change, B held is the shift, B tapped closes, R2 + Y clears */
void steps_button(int b, int repeat)
{
    if (b == BTN_B || b == BTN_MENU) {
        steps_close();
        return;
    }
    unsigned mods = held[BTN_B] ? PN_BIT(PN_L2) : 0;
    int k = b;
    if (held[BTN_R2] && b == BTN_Y)
        mods = PN_BIT(PN_L2); /* the step's locks cleared */
    else if (mods && b == BTN_SELECT)
        k = PN_Y, mods = 0; /* B + SELECT: a new rhythm, as on the page */
    else if (!mods && b == BTN_Y)
        k = PN_B;
    fill();
    x_press = k == PN_X && !mods;
    uint32_t was = lanes[ed.sel].on;
    ste_button(&ed, k, mods, repeat);
    x_press = 0;
    if (k == PN_L1 && !mods)
        er_merge = lanes[ed.sel].on != was; /* (the press itself took one) */
    pattern_set_channel(ed.sel); /* the page under it follows */
    changed = 1;
}

/* L1 held alone erases what passes: one edit to undo a hold */
void steps_tick(void)
{
    if (!ste_is_open(&ed))
        return;
    if (!held[BTN_L1] || !ed.erasing) {
        er_merge = 0;
        ste_tick(&ed, 0);
        return;
    }
    fill();
    undo_begin();
    int drawn = changed;
    changed = 0;
    ste_tick(&ed, 1);
    undo_end(changed ? er_merge : 1);
    if (changed)
        er_merge = 1;
    changed |= drawn;
}

static void st_fill(int x, int y, int w, int h, unsigned rgb, void *ud) { (void)ud, gfx_fill(x, y, w, h, rgb); }
static void st_text(int x, int y, const char *t, unsigned rgb, void *ud) { (void)ud, gfx_text(x, y, t, rgb, FONT_SMALL); }
void draw_steps(void)
{
    if (!ste_is_open(&ed))
        return;
    const UapDraw d = {st_fill, st_text, gfx_text_w("M", FONT_SMALL), gfx_font_h(FONT_SMALL) + 2, 0, C_PANEL, C_LINE,
                       C_ACCENT, C_TEXT, C_DIM, C_PANEL2, C_PLAY, C_MUTE, NULL};
    fill();
    gfx_fill_a(0, 0, SCREEN_W, SCREEN_H - 30, 0x000000, 150);
    ste_draw(&ed, &d, 0, 0, SCREEN_W, SCREEN_H - 30, held[BTN_B]);
}
