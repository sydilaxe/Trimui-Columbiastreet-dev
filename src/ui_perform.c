/* PERFORM: the page to play on. Five tiles, one for each channel, each with the button that mutes it (tapped: on or
 * off; held: only while held), ENERGY on X / Y, the slots, the JOURNEY and the ANCHOR on B + the same buttons, and
 * L1 + R1 together to the page you edit on (and back, on the same channel). Everything deeper is on the other pages
 * and in the JOURNEY pop-up (B + START). */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "gfx.h"
#include "ui_int.h"

int perf_v; /* the channel last touched here (or on the page edited): L1 + R1 takes it along */
static int jp_open, jp_f;
enum { JP_BARS, JP_ORDER, JP_MIX, JP_FILL, JP_MUTES, JP_DOUBLE, JP_N };
#define C_THEIRS 0xffb43c /* the other slot, in a double drop */

/* the buttons that mute: the d-pad round the four breaks, A the bass */
static int btn_chan(int b)
{
    switch (b) {
    case BTN_LEFT: return 0;
    case BTN_UP: return 1;
    case BTN_RIGHT: return 2;
    case BTN_DOWN: return 3;
    case BTN_A: return V_BASS;
    }
    return -1;
}
static const char *const chan_key[NV] = {"<", "^", ">", "v", "A"};

/* each channel's press: the time and what it was before, so a hold lets it back */
static uint32_t down_at[NV];
static int8_t was[NV], down[NV];
#define HOLD_MS 300

static int muted_now(int v) { return live.mute_due[v] ? live.mute_due[v] == 2 : song.pat.mute[v]; }

int perform_takes(int b)
{
    if (held[BTN_R2] || held[BTN_L2])
        return 0;
    return btn_chan(b) >= 0 || b == BTN_X || b == BTN_Y;
}

/* the next saved slot from `from` by d, not `skip`; -1 none */
static int slot_after(int from, int d, int skip)
{
    int k = from < 0 ? (d > 0 ? -1 : NSLOT) : from;
    for (int i = 0; i < NSLOT; i++) {
        k = wrap(k + d, NSLOT);
        if (k != skip && *song_slot_used(&song, k))
            return k;
    }
    return -1;
}

static void double_say(void)
{
    const char *at = live.playing ? " AT THE BAR" : "";
    if (live.dd_due == 2)
        say("DOUBLE DROP OUT%s: BACK TO YOURS", at);
    else if (live.dd || live.dd_due)
        say("DOUBLE DROP WITH %c%s", 'A' + (live.dd_due ? live.dd_next : live.dd_slot), live.dd_due ? at : "");
    else
        say("DOUBLE DROP OFF");
}

/* with the slot it had last, or the next one saved after the one playing */
void double_toggle(void)
{
    if (live.dd_due == 2) /* on its way out: stay */
        engine_double(live.dd_slot);
    else if (live.dd || live.dd_due)
        engine_double(-1);
    else {
        int k = live.dd_slot;
        if (k < 0 || k == live.cur_slot || !*song_slot_used(&song, k))
            k = slot_after(live.cur_slot, 1, live.cur_slot);
        if (k < 0) {
            say("A DOUBLE DROP NEEDS ANOTHER SLOT SAVED (B+A ON SONG)");
            return;
        }
        engine_double(k);
    }
    double_say();
}

static void slot_step(int d)
{
    if (live.dd || live.dd_due == 1) { /* the double drop's other slot */
        int home = live.dd ? live.dd_home : live.cur_slot, k = slot_after(live.dd_due ? live.dd_next : live.dd_slot, d, home);
        if (k >= 0)
            engine_double(k), double_say();
        return;
    }
    int from = live.queued_slot >= 0 ? live.queued_slot : live.cur_slot, n = 0;
    for (int i = 0; i < NSLOT; i++)
        n += *song_slot_used(&song, i);
    if (!n) {
        say("NO SLOTS SAVED YET: SAVE ONE WITH B+A ON A SONG SLOT");
        return;
    }
    slot_load_say(slot_after(from, d, -1)); /* (the journey off with it) */
}

static void energy_say(void)
{
    int e = (int)lroundf(live.energy * 100.f);
    if (!e)
        say("ENERGY 0: THE PATTERN AS IT IS");
    else
        say("ENERGY %+d: %s", e, e > 0 ? "MORE GHOSTS, ROLLS, DRIVE" : "THINNER, DARKER");
}

/* a channel's button let go: a hold ends (back as it was), whatever is held with it, whatever page or pop-up is up
 * now (ui_button calls it on every release) */
void perform_release(int b)
{
    int v = btn_chan(b);
    if (v < 0 || !down[v])
        return;
    down[v] = 0;
    if (now_ms - down_at[v] >= HOLD_MS)
        engine_perf_mute(v, was[v]);
}

/* the page's buttons, down and up (the rest go where they always do) */
void perform_button(int b, int isdown, int repeats)
{
    int v = btn_chan(b);
    if (!isdown) {
        perform_release(b);
        return;
    }
    if (held[BTN_B]) {
        if (!isdown)
            return;
        b_used = 1;
        changed = 1;
        switch (b) {
        case BTN_LEFT: slot_step(-1); return;
        case BTN_RIGHT: slot_step(1); return;
        case BTN_UP:
            if (repeats)
                return;
            engine_journey(!live.journey);
            say(live.journey ? "JOURNEY ON: %s, %s, EVERY %s (B+START: HOW)" : "JOURNEY OFF%s",
                live.journey ? jr_order_name(song.jr_order) : "", live.journey ? jr_mix_name(song.jr_mix) : "",
                live.journey ? jr_bars_name(song.jr_bars) : "");
            return;
        case BTN_DOWN:
            if (repeats)
                return;
            if (!live.anchor)
                say("NO ANCHOR YET: B+A DROPS ONE HERE");
            else if (engine_anchor_back())
                say(live.anchor_due == 2 ? "BACK OUT TO WHERE YOU WERE%s" : "BACK TO THE ANCHOR%s",
                    live.playing ? " AT THE BAR" : "");
            return;
        case BTN_A:
            if (repeats)
                return;
            engine_anchor_drop();
            say("ANCHOR DROPPED: B+v COMES BACK HERE");
            return;
        case BTN_X: fill_toggle(); return;
        case BTN_Y: remix_toggle(); return;
        }
        return;
    }
    if (b == BTN_X || b == BTN_Y) {
        if (!isdown)
            return;
        float e = live.energy + (b == BTN_X ? 0.1f : -0.1f);
        e = roundf(e * 10.f) / 10.f;
        live.energy = e > 1.f ? 1.f : e < -1.f ? -1.f : e;
        energy_say();
        return;
    }
    if (v < 0 || repeats)
        return;
    perf_v = v;
    down[v] = 1, down_at[v] = now_ms, was[v] = (int8_t)muted_now(v);
    engine_perf_mute(v, !was[v]);
    flash[v] = 1.f;
}

/* ------- the JOURNEY pop-up */
int perfpop_is_open(void) { return jp_open; }
void perfpop_open(void) { jp_open = 1, jp_f = 0; }
void perfpop_button(int b)
{
    if (b == BTN_A || b == BTN_B || b == BTN_MENU) {
        jp_open = 0;
        return;
    }
    if (b == BTN_UP || b == BTN_DOWN) {
        jp_f = wrap(jp_f + (b == BTN_DOWN ? 1 : -1), JP_N);
        return;
    }
    if (b != BTN_X && b != BTN_Y && b != BTN_LEFT && b != BTN_RIGHT)
        return;
    int d = b == BTN_Y || b == BTN_LEFT ? -1 : 1;
    changed = 1;
    switch (jp_f) {
    case JP_BARS: {
        static const uint8_t order[NJR_BARS] = {JR_BARS_2, JR_BARS_4, JR_BARS_8, JR_BARS_16}; /* shortest first */
        int i = 0;
        while (i < NJR_BARS && order[i] != song.jr_bars)
            i++;
        song.jr_bars = order[clampi(i + d, 0, NJR_BARS - 1)];
        say("JOURNEY: A NEW PATTERN EVERY %s", jr_bars_name(song.jr_bars));
        break;
    }
    case JP_ORDER: {
        song.jr_order = (uint8_t)wrap(song.jr_order + d, NJR_ORDER);
        static const char *const what[NJR_ORDER] = {"THE SAVED SLOTS IN TURN", "A SAVED SLOT AT RANDOM",
                                                    "THE SLOTS THERE AND BACK", "THE CHAIN'S ENTRIES, ITS BARS"};
        say("ORDER %s: %s", jr_order_name(song.jr_order), what[song.jr_order]);
        break;
    }
    case JP_MIX: {
        song.jr_mix = (uint8_t)wrap(song.jr_mix + d, NJR_MIX);
        static const char *const what[NJR_MIX] = {"EACH SLOT AS SAVED", "ONE OR TWO CHANNELS AT A TIME, SLOWLY",
                                                  "EACH CHANNEL FROM A SLOT OF ITS OWN"};
        say("MIX %s: %s", jr_mix_name(song.jr_mix), what[song.jr_mix]);
        break;
    }
    case JP_FILL: {
        song.jr_fill = (uint8_t)wrap(song.jr_fill + d, NJR_FILL);
        static const char *const what[NJR_FILL] = {"BY HOW MUCH CHANGES", "THE FILL PAGE'S STYLE", "ANY STYLE",
                                                   "NO FILL"};
        say("FILL INTO EACH %s: %s", jr_fill_name(song.jr_fill), what[song.jr_fill]);
        break;
    }
    case JP_DOUBLE: {
        static const uint8_t order[NJR_BARS + 1] = {JR_BARS_2, JR_BARS_4, JR_BARS_8, JR_BARS_16, DD_NEVER};
        int i = 0;
        while (i < NJR_BARS && order[i] != song.dd_bars)
            i++;
        song.dd_bars = order[clampi(i + d, 0, NJR_BARS)];
        if (song.dd_bars == DD_NEVER)
            say("DOUBLE DROP (B+SELECT): YOUR BREAKS, THEIR BASS");
        else
            say("DOUBLE DROP (B+SELECT): THEY TRADE EVERY %s", jr_bars_name(song.dd_bars));
        break;
    }
    case JP_MUTES:
        song.perf_beat = !song.perf_beat;
        say(song.perf_beat ? "MUTES LAND ON THE NEXT BEAT" : "MUTES AT ONCE");
        break;
    }
}

static void draw_perfpop(void)
{
    int w = 440, h = 52 + JP_N * 48, x = (SCREEN_W - w) / 2, y = 60;
    pop_frame(x, y, w, h, C_PLAY);
    gfx_text(x + 14, y + 12, "JOURNEY, MUTES, DOUBLE DROP", C_TEXT, FONT_SMALL);
    static const char *const nm[JP_N] = {"EVERY", "ORDER", "MIX", "FILL", "MUTES", "TRADE"};
    for (int k = 0; k < JP_N; k++) {
        const char *val = "";
        switch (k) {
        case JP_BARS: val = jr_bars_name(song.jr_bars); break;
        case JP_ORDER: val = jr_order_name(song.jr_order); break;
        case JP_MIX: val = jr_mix_name(song.jr_mix); break;
        case JP_FILL: val = jr_fill_name(song.jr_fill); break;
        case JP_DOUBLE: val = song.dd_bars == DD_NEVER ? "NEVER" : jr_bars_name(song.dd_bars); break;
        case JP_MUTES: val = song.perf_beat ? "ON THE BEAT" : "AT ONCE"; break;
        }
        ui_field(x + 12, y + 40 + k * 48, w - 24, 40, jp_f == k, C_PLAY, nm[k], val, C_TEXT);
    }
}

/* ------- drawing */
static void draw_tile(int v, int x, int y, int w, int h)
{
    int m = muted_now(v), due = live.mute_due[v] != 0;
    float f = m ? 0.f : flash[v];
    uint32_t base = m ? C_PANEL : gfx_mix(C_PANEL2, vcol[v], 0.22f + 0.5f * f);
    gfx_fill(x, y, w, h, base);
    int blink = due && (now_ms / 150) % 2;
    gfx_rect(x, y, w, h, v == perf_v ? 3 : 2, blink ? C_TEXT : m ? C_MUTE : vcol[v]);
    text_c(x + w / 2, y + 12, voice_names[v], m ? C_DIM : C_TEXT, FONT_SMALL);
    /* what plays on it: the break, or the bass's wave */
    char what[24];
    param_format(v, v < NBRK ? B_BANK : S_WAVE, what, sizeof what);
    what[10] = 0;
    text_c(x + w / 2, y + 38, what, m ? C_DIM : gfx_mix(C_TEXT, vcol[v], 0.5f), FONT_SMALL);
    /* the button, big */
    text_c(x + w / 2, y + h / 2 - 14, chan_key[v], m ? C_DIM : C_TEXT, FONT_LARGE);
    if (m)
        text_c(x + w / 2, y + h - 30, due ? "UNMUTE.." : "MUTED", C_MUTE, FONT_SMALL);
    else if (due)
        text_c(x + w / 2, y + h - 30, "MUTE..", C_MUTE, FONT_SMALL);
    else if (engine_double_theirs(v)) {
        char from[8];
        snprintf(from, sizeof from, "FROM %c", 'A' + live.dd_slot);
        text_c(x + w / 2, y + h - 30, from, C_THEIRS, FONT_SMALL);
    }
}

static void draw_journey(int x, int by, int bw, int bh, int bl)
{
    uint32_t jc = live.journey ? C_PLAY : C_LINE;
    gfx_fill(x, by, bw, bh, C_PANEL);
    gfx_rect(x, by, bw, bh, live.journey ? 2 : 1, jc);
    gfx_text(x + 10, by + 8, "JOURNEY", live.journey ? C_PLAY : C_DIM, FONT_SMALL);
    text_r(x + bw - 10, by + 8, bl ? "B+^" : live.journey ? "ON" : "OFF", live.journey ? C_PLAY : C_DIM, FONT_SMALL);
    char l1[48], l2[48];
    snprintf(l1, sizeof l1, "%s  %s  %s", jr_order_name(song.jr_order), jr_mix_name(song.jr_mix),
             jr_bars_name(song.jr_bars));
    gfx_text(x + 10, by + 36, l1, live.journey ? C_TEXT : C_DIM, FONT_SMALL);
    if (live.journey && live.jr_due)
        snprintf(l2, sizeof l2, "%c AT THE BAR LINE%s%s", live.jr_target >= 0 ? 'A' + live.jr_target : '-',
                 live.jr_fill >= 0 ? ", " : "", live.jr_fill >= 0 ? fill_style_name(live.jr_fill) : "");
    else if (live.journey && live.jr_left > 0)
        snprintf(l2, sizeof l2, "NEXT IN %d BAR%s%s%s", live.jr_left, live.jr_left == 1 ? "" : "S",
                 live.jr_fill >= 0 ? ", " : "", live.jr_fill >= 0 ? fill_style_name(live.jr_fill) : "");
    else
        snprintf(l2, sizeof l2, "%s", live.journey ? "FROM THE NEXT BAR" : "B+START: HOW IT GOES");
    gfx_text(x + 10, by + 62, l2, live.journey && live.jr_fill >= 0 ? fill_style_rgb(live.jr_fill) : C_DIM, FONT_SMALL);
}

/* the double drop: whose breaks over whose bass, and when they trade */
static void draw_double(int x, int by, int bw, int bh)
{
    char yours[4] = "-", l1[40], l2[40];
    int home = live.dd ? live.dd_home : live.cur_slot, their = 'A' + (live.dd ? live.dd_slot : live.dd_next);
    if (home >= 0)
        yours[0] = (char)('A' + home);
    gfx_fill(x, by, bw, bh, C_PANEL);
    gfx_rect(x, by, bw, bh, 2, C_THEIRS);
    gfx_text(x + 10, by + 8, "DOUBLE DROP", C_THEIRS, FONT_SMALL);
    text_r(x + bw - 10, by + 8, live.dd ? "ON" : "..", C_THEIRS, FONT_SMALL);
    if (live.dd && live.dd_side)
        snprintf(l1, sizeof l1, "BREAKS %c  BASS %s", their, yours);
    else
        snprintf(l1, sizeof l1, "BREAKS %s  BASS %c", yours, their);
    gfx_text(x + 10, by + 36, l1, live.dd ? C_TEXT : C_DIM, FONT_SMALL);
    if (live.dd_due == 1 && live.dd)
        snprintf(l2, sizeof l2, "%c AT THE BAR LINE..", 'A' + live.dd_next);
    else if (live.dd_due)
        snprintf(l2, sizeof l2, "%s AT THE BAR LINE..", live.dd_due == 1 ? "IN" : "OUT");
    else if (song.dd_bars == DD_NEVER)
        snprintf(l2, sizeof l2, "B+SELECT: OUT");
    else
        snprintf(l2, sizeof l2, "TRADE IN %d BAR%s", live.dd_left, live.dd_left == 1 ? "" : "S");
    gfx_text(x + 10, by + 62, l2, live.dd_due ? C_TEXT : C_DIM, FONT_SMALL);
}

void draw_perform(void)
{
    int bl = held[BTN_B] && !ui_modal();
    /* the channels */
    for (int v = 0; v < NV; v++)
        draw_tile(v, 8 + v * 126, BODY_Y + 4, 120, 150);

    /* ENERGY: a bar from the middle */
    int ey = BODY_Y + 166, ex = 120, ew = 512;
    gfx_text(8, ey + 4, "ENERGY", C_DIM, FONT_SMALL);
    gfx_fill(ex, ey, ew, 30, C_PANEL);
    gfx_rect(ex, ey, ew, 30, 1, C_LINE);
    int mid = ex + ew / 2, len = (int)lroundf(live.energy * (ew / 2 - 4));
    uint32_t ec = live.energy >= 0.f ? C_ACCENT : 0x46b4ff;
    if (len > 0)
        gfx_fill(mid, ey + 4, len, 22, ec);
    else if (len < 0)
        gfx_fill(mid + len, ey + 4, -len, 22, ec);
    gfx_fill(mid - 1, ey, 2, 30, C_TEXT);
    char eb[24];
    snprintf(eb, sizeof eb, "%+d", (int)lroundf(live.energy * 100.f));
    text_r(ex + ew - 8, ey + 4, live.energy != 0.f ? eb : "0", C_TEXT, FONT_SMALL);
    gfx_text(ex + 8, ey + 4, bl ? "B+X:FILL  B+Y:REMIX" : "Y:LESS  X:MORE", C_DIM, FONT_SMALL);

    /* the slots: playing, queued (blinking), the journey's way */
    int sy = ey + 44;
    gfx_text(8, sy + 10, "SLOTS", C_DIM, FONT_SMALL);
    for (int i = 0; i < NSLOT; i++) {
        int x = 120 + i * 51, w = 46, used = *song_slot_used(&song, i);
        int cur = live.cur_slot == i, q = live.queued_slot == i, t = live.journey && live.jr_target == i;
        int dd = live.dd_due == 1 ? live.dd_next == i : live.dd && live.dd_slot == i;
        cur |= live.dd && live.dd_home == i;
        gfx_fill(x, sy, w, 40, cur ? C_ACCENT : used ? C_PANEL2 : C_PANEL);
        if (q && (now_ms / 200) % 2)
            gfx_rect(x, sy, w, 40, 2, C_TEXT);
        else if (dd && (!live.dd_due || (now_ms / 200) % 2))
            gfx_rect(x, sy, w, 40, 3, C_THEIRS);
        else if (t)
            gfx_rect(x, sy, w, 40, 2, C_PLAY);
        else
            gfx_rect(x, sy, w, 40, 1, C_LINE);
        char l[2] = {(char)('A' + i), 0};
        text_c(x + w / 2, sy + 9, l, cur ? 0x000000 : used ? C_TEXT : C_LINE, FONT_SMALL);
    }

    /* the JOURNEY (or the double drop, while it plays) and the ANCHOR */
    int by = sy + 54, bh = FOOTER_Y - by - 8, bw = 308;
    if (live.dd || live.dd_due)
        draw_double(8, by, bw, bh);
    else
        draw_journey(8, by, bw, bh, bl);

    int ax = 8 + bw + 8, aw = SCREEN_W - 8 - ax;
    uint32_t ac = live.anchor ? 0x46b4ff : C_LINE;
    gfx_fill(ax, by, aw, bh, C_PANEL);
    gfx_rect(ax, by, aw, bh, live.anchor ? 2 : 1, ac);
    gfx_text(ax + 10, by + 8, "ANCHOR", live.anchor ? 0x46b4ff : C_DIM, FONT_SMALL);
    text_r(ax + aw - 10, by + 8, bl ? "B+A / B+v" : live.anchor ? "SET" : "NONE", live.anchor ? 0x46b4ff : C_DIM,
           FONT_SMALL);
    const char *a1 = !live.anchor            ? "B+A DROPS ONE HERE"
                     : live.anchor_due == 1  ? "BACK AT THE BAR LINE.."
                     : live.anchor_due == 2  ? "OUT AGAIN AT THE BAR.."
                     : live.away             ? "B+v: OUT TO WHERE YOU WERE"
                                             : "B+v: BACK TO IT";
    gfx_text(ax + 10, by + 36, a1, live.anchor_due ? C_TEXT : C_DIM, FONT_SMALL);
    gfx_text(ax + 10, by + 62, live.anchor ? "B+A: DROP IT HERE INSTEAD" : "", C_DIM, FONT_SMALL);

    if (jp_open)
        draw_perfpop();
}

const char *perform_hint(void)
{
    if (jp_open)
        return "^v:SETTING  X/Y:CHANGE  A/B:CLOSE";
    if (held[BTN_B])
        return "B+ <>:SLOT ^:JOURNEY v:BACK A:ANCHOR SEL:DOUBLE START:HOW";
    return "<^>v A:MUTE (HOLD)  X/Y:ENERGY  B:MORE  L1+R1:EDIT";
}
