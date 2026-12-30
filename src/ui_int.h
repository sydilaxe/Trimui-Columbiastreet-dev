/* What the UI's files share (src/ui*.c), not for the rest of the program: ui.h is.
 *
 *   ui.c          the state every page shares, the buttons, the tick, the header and footer, the
 *                 groove, the fill, half time, the mute scenes, the update prompt, the pages' drawing
 *   ui_perform.c  PERFORM: the page to play on, and its JOURNEY pop-up
 *   ui_pattern.c  PATTERN
 *   ui_chop.c     CHOP: the SAMPLE, CHOP and SET stops, the name pop-up, the params
 *   ui_bass.c     BASS, and its riff editor
 *   ui_mix.c      MIX
 *   ui_song.c     SONG: the slots, the chain, the song files, the settings rows
 *   ui_midi.c     the MIDI CCs and their chart
 *
 * Each page has its <page>_action (a button pressed, or repeating while held), draw_<page> and
 * <page>_hint (the footer's keys). */
#pragma once
#include <stdint.h>

#include "engine.h"
#include "ui.h"

#define C_BG 0x0b0c10
#define C_PANEL 0x15171e
#define C_PANEL2 0x20232d
#define C_LINE 0x323644
#define C_TEXT 0xeceef4
#define C_DIM 0x858ba2
#define C_ACCENT 0xff5a2a /* brick orange */
#define C_PLAY 0x3cdc78
#define C_MUTE 0xff3c50
#define C_SOLO 0xffd23c
#define C_GROOVE 0x7ad87a

#define HEADER_H 44
#define BODY_Y 58
#define FOOTER_Y 452

extern const uint32_t vcol[NV]; /* each channel's colour */

/* ui.c: what every page sees */
extern int page;
extern int held[BTN_COUNT]; /* the buttons down now */
extern unsigned presses;     /* the buttons pressed so far */
extern int changed;         /* something to save (ui_take_changed) */
extern uint32_t now_ms;
extern float meter_disp[NV + 1], flash[NV];
extern int scene_on; /* the mute scene on (0, 1) or -1 */
extern int b_used;   /* B was a modifier this press: letting go of it rolls no rhythm on PATTERN */

void say(const char *fmt, ...) __attribute__((format(printf, 1, 2))); /* a message on screen for a moment */
void say_long(const char *fmt, ...) __attribute__((format(printf, 1, 2))); /* something lost or refused: up for 6 s */
int ui_modal(void); /* (ui.h) the update prompt, the name pop-up or the MIDI pop-up is up: the buttons are theirs */
static inline int wrap(int x, int n) { return (x % n + n) % n; }
static inline int clampi(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline int is_dpad(int b) { return b <= BTN_RIGHT; }
void adjust_param(int v, int p, int dir, int repeats); /* X / Y on a channel's param */
void scene_toggle(int k);
void chain_toggle(void); /* the SONG page's chain on or off, said on screen */
void remix_toggle(void); /* the one-touch remix on or off, said on screen */
void fill_toggle(void);  /* the one-touch fill on or off, said on screen */
void new_beat(void);     /* SELECT: a new beat, as the NEW BEAT pop-up sets it, said on screen */
void mutate(void);       /* L2 + SELECT: a few small changes to the pattern, said on screen */
void chan_copy_here(int v);  /* B + L1: the channel v copied (-1: none here) */
void chan_paste_here(int v); /* B + R1: the channel copied, on channel v, or into the SONG page's slot picked */
int song_slot_picked(void); /* the SONG page's slot picked, or -1 */
/* BOUNCE (src/bounce.c, the rest in ui.h): again while it catches stops it */
void bounce_status(int len_pick, char *val, int n); /* len_pick 0 CHAIN, 1.. 4, 8, 16, 32 BARS */
/* ui_undo.c: undo_begin before a press, undo_end after it keeps what it changed; undo_step(0) undoes, (1) redoes
 * (undo_forget, undo_count in ui.h) */
void undo_begin(void);
void undo_end(int repeats);
void undo_end_cc(int cc); /* after a MIDI CC: a run of the same CC one edit (0: never run on) */
int undo_step(int redo);
void groove_say(const char *what);
int groove_kept(void);
void text_c(int cx, int y, const char *s, uint32_t c, int font);
void text_r(int rx, int y, const char *s, uint32_t c, int font);
/* order: the params in the order they're laid out, or NULL for 0..n-1 */
void pop_frame(int x, int y, int w, int h, uint32_t ring);
void ui_field(int x, int y, int w, int h, int sel, uint32_t ring, const char *name, const char *val, uint32_t vc);
void draw_params(int v, int n, const int8_t *order, int sel, int x0, int y0, int colw, int rows, int rowh);

/* the pages */
/* ui_perform.c */
extern int perf_v;            /* the channel last touched on PERFORM (or the page edited): L1 + R1 takes it along */
int perform_takes(int b);     /* the button is the PERFORM page's (down and up) */
void perform_release(int b);  /* a channel button let go: a PERFORM hold ends */
void perform_button(int b, int isdown, int repeats);
int perfpop_is_open(void);
void perfpop_open(void);
void double_toggle(void); /* DOUBLE DROP in or out, and say so */
void perfpop_button(int b);
void draw_perform(void);
const char *perform_hint(void);
int mix_channel(void);
void mix_set_channel(int v);

void pattern_action(int b, int repeats);
void pattern_roll(void);   /* B + SELECT: a new rhythm for the cell picked */
void pattern_keep(void);   /* B + A: the pattern kept in the slot playing */
int chop_pop(void);        /* B + START / B + A on the CHOP stop: the name pop-up (0: not there) */
int song_pop(void);        /* B + START on the SONG page: the pop-up of what's picked (0: none) */
void pattern_seq_toggle(void); /* B + START: STEPS, every channel's HIT steps; again: the channel's SEQUENCER, its other rows */
void steps_open(void);
void steps_close(void);
void steps_button(int b, int repeat);
void steps_tick(void);
void draw_steps(void);
void steppop_button(int b);
void steppop_tick(void); /* L1 held in it while it plays: the steps erased as they pass */
double ui_heard(void);   /* the position heard now, in 16ths (the audio clock's, else the engine's) */
/* ui_pads.c: the PADS pop-up (L2 + R1) and REC */
void padpop_open(void);
void padpop_button(int b, int down);
void padpop_tick(void);
void draw_padpop(void);
int rec_hit(int v, int x); /* a slice (a break) or note (the bass) played live, into the steps while REC: 1 if kept */
void draw_steppop(void);
/* ui_motion.c: MOTION, B + START on CHOP, BASS and MIX (motpop_is_open in ui.h); target the TG_* to offer first */
void motpop_open(int v, int target);
void motpop_button(int b);
void draw_motpop(void);
int chop_param(void); /* the param picked on the page, or -1 */
int bass_param(void);
void draw_pattern(void);
const char *pattern_hint(void);

void chop_action(int b, int repeats);
void draw_chop(void);
const char *chop_hint(void);
void draw_name(void);
/* (songpop_is_open in ui.h) */
void songpop_button(int b);
void draw_songpop(void);
void name_button(int b);
extern int set_pick; /* the set the SET stop has picked */

int bass_on_riff(void); /* the BASS page is on the RIFF stop */
void bass_action(int b, int repeats);
void draw_bass(void);
const char *bass_hint(void);

void mix_action(int b, int repeats);
void draw_mix(void);
const char *mix_hint(void);

void song_io_run(void); /* the song files the SONG page asked for, read and written (call it unlocked) */
int song_clears(void); /* R2 + Y clears what is picked on SONG */
void song_action(int b, int repeats);
void draw_song(void);
const char *song_hint(void);
int song_repeatable(int b); /* X / Y repeat while held on the SONG page's stop */
void songs_scan(void);
void song_set_poll(void);    /* a set of breaks loaded: in, and the song waiting for it */
extern int song_pending;     /* the song waiting for its set to load, or -1 */
void slot_load_say(int i);   /* slot i in (at the next SWITCH while playing), and say so */
