/* Pages, controls and drawing. Platform code feeds button edges and time. */
#pragma once
#include <stdint.h>
#include "engine.h"
#include <stdio.h>

enum {
    BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT,
    BTN_A, BTN_B, BTN_X, BTN_Y,
    BTN_L1, BTN_R1, BTN_L2, BTN_R2,
    BTN_SELECT, BTN_START, BTN_MENU,
    BTN_F1, BTN_F2, /* the TrimUI's function buttons: mute scenes M1 and M2 (R2 + L1 / R1 elsewhere) */
    BTN_COUNT
};

enum { PAGE_PERFORM, PAGE_PATTERN, PAGE_CHOP, PAGE_BASS, PAGE_MIX, PAGE_SONG, PAGE_COUNT };

/* Set by the platform to serialise UI edits against the audio callback. */
extern void (*ui_lock)(void);
extern void (*ui_unlock)(void);

/* The self-update prompt (src/update.h): the platform passes the updater's status
 * and a function that starts the install. Without it the prompt never shows. */
struct UpdateStatus;
void ui_set_update(const struct UpdateStatus *status, void (*install)(void));

void ui_init(void);
void ui_button(int btn, int down);
void ui_tick(int ms);
void ui_draw(uint32_t *fb);
void ui_draw_loading(uint32_t *fb, const char *msg);
int ui_quit_requested(void);
int ui_take_changed(void);
int ui_page(void);
void ui_notice(const char *msg); /* a message on screen (main thread only): USB devices coming and going */
void ui_warn(const char *msg); /* the same, up for 6 s: something lost or refused */
/* MIDI CC: the important settings, by CC number (any channel); 1 if it was
 * one. Main thread. ui_midi_chart writes the CC table of the MIDI chart. */
int ui_midi_cc(int ch, int cc, int v);
const char *ui_hint(int *w); /* the footer's hint now, and its width in pixels */
void ui_midi_chart(FILE *f);
/* the Brick Pro's sticks: a punch-in effect (FX_*) while the right stick is
 * pushed, or -1 */
void ui_stick_fx(int fx);
/* the Brick, which has no sticks: L2 tapped alone plays the fill, L2 + the d-pad (any
 * way) closes the filter as the left stick does, L2 + A B X Y play the right
 * stick's effects (X repeat 1/8, A repeat 1/16, Y reverse, B tape stop), and
 * R2 + the d-pad plays the groove as the left stick does with the switch up */
void ui_l2_sticks(int on);
/* the name pop-up (the CHOP stop's A) is up: it takes the buttons */
int ui_naming(void);
/* the main program's answer to "is there an input to sample?" (NULL: none) */
extern int (*ui_audio_input)(void);
/* the input's interface: its name and which pair of channels the sampler takes, of how many
 * (1 when stereo); and the next pair (wrapping to 1-2). The main program's; NULL: none */
extern int (*ui_input_info)(int v, char *name, int n, int *pair, int *npairs); /* channel v's sampler's input */
extern void (*ui_input_next_pair)(int v);
/* the Brick Pro's L3: the one-touch remix (engine_remix), again calls it
 * off; R2 + L3 lets the kept groove go */
void ui_l3(void);
/* the one-touch fill to the end of the bar (engine_fill); again calls it off.
 * R3 on the Brick Pro; on the Brick, L2 tapped alone does the same */
void ui_fill(void);
/* the Brick Pro's R3: ui_fill, or with R2 held every break channel's LENGTH
 * at 20%, and back to the lengths they had on the next R2 + R3 */
void ui_r3(void);
/* the Brick Pro's left stick (-1..1, up positive) and the side switch (groove
 * 1: it plays the groove, 0 the filter). With R2 held it changes the groove
 * kept with the pattern instead: up / down the lock toward the breakbeats /
 * the clave, right / left the ghost notes after / before the hits */
void ui_left_stick(float x, float up, int groove);
/* where the song files are (songs/ in the app folder by default) */
void ui_set_song_dir(const char *dir);
/* half time: the tempo halved on one press, back to what it was on the next
 * (the HOME key on the Brick Pro under MustardOS); ui_full_bpm is the tempo
 * to save, the full one while half time is on. ui_set_half_time puts it on
 * or off (the Brick's side switch); 0 if it couldn't yet (the update prompt is
 * up), so the caller tries again */
void ui_half_time(void);
int ui_set_half_time(int on);
float ui_full_bpm(void);
/* the Brick Pro's side switch: what the left stick plays (1 the groove, 0 the filter),
 * shown in the header; msg, if not NULL, on screen for a moment */
void ui_left_mode(int groove, const char *msg);
void ui_set_page(int p); /* for the test harness */
/* song file n (0-15) in, as A on the SONG page: its set of breaks first when it
 * was saved with another one (test harness) */
int ui_song_open(int n);
void ui_set_chop_row(int p); /* the CHOP page's stop: -1 SET, 0.. the params (test harness) */
void ui_set_chop_channel(int v); /* the CHOP page's channel (the test harness) */
int ui_scene_on(void);    /* the mute scene switched on (0 M1, 1 M2), or -1 */
int songpop_is_open(void); /* a SONG page pop-up (MIDI, or FILL & REMIX) is up */
int steppop_is_open(void); /* a pop-up of steps is up: STEPS (every channel's HIT steps) or a channel's SEQUENCER */
int steps_is_open(void);   /* STEPS (ui_steps.c) */
int motpop_is_open(void);  /* MOTION is up */
int padpop_is_open(void);  /* the PADS pop-up (L2 + R1) is up */
int ui_rec(void);          /* REC is on: pads and MIDI notes go into the steps as it plays */
void ui_rec_note(int ch, int note); /* a MIDI note on (channel 0-4), played already: into the steps while REC */
void ui_set_bass_row(int p); /* the BASS page's stop: -1 the riff's notes, 0.. the params (test harness) */
int ui_midi_note(int note); /* a bass note-on from MIDI: on the BASS page's RIFF stop, written into the riff; 1 if it was */
/* BOUNCE (src/bounce.c): bars 0 the chain once round; the files go to bounce/ (bounce_set_dir) */
void bounce_start(int bars, int stems); /* stems: each source's own file too, in bounce/BOUNCEnnn/ */
void bounce_poll(void);
void song_saves_poll(void); /* the song saves that have finished: said (ui_tick does it) */
int song_auto_result(void); /* the song kept by itself (songsave.h): 1 saved, -1 not (song_error), 0 nothing new */
void bounce_quit(void); /* once the sound has stopped: what was caught is kept, the file waited for */
const char *bounce_last(void);
int bounce_busy(void); /* catching or writing */
int bounce_writing(void);
void bounce_set_dir(const char *d);
/* for the test harness: the undo history, the PATTERN page's channel, the SONG page's stop */
void undo_forget(void);
int undo_count(int redo);
int pattern_channel(void);
void pattern_set_channel(int v);
void mix_set_channel(int v);
int perfpop_is_open(void);
int mix_channel(void);
void mix_set_row(int r);
int chop_channel(void);          /* the CHOP page's channel */
int ui_modal(void);              /* a pop-up has the buttons */ /* (the PATTERN page's channel; the test harness too) */
/* the SONG page's stops, top to bottom, on two views the cursor goes between by itself: ARRANGE, what is played (slots A..J in two
 * rows of five, then rows of fields, left / right picks one), and past its end SETUP, a setting to a row */
enum {
    SG_CHAIN = NSLOT, /* CHAIN (on / off), then its entries, then + */
    SG_FILL,          /* FILL and REMIX, as they are set: A plays, B + START their pop-up */
    SG_TEMPO,         /* TEMPO, SWITCH (when a slot or song comes in) */
    SG_GRV,           /* the groove kept with the pattern: LOCK, GHOSTS, SWING, BREATH */
    SG_SONG,          /* SETUP: the song files */
    SG_BOUNCE,        /* X / Y its length, A starts */
    SG_BEAT,          /* how SELECT makes a new beat: X / Y its FEEL, A the pop-up */
    SG_SYNC,
    SG_MIDI,          /* A: the MIDI pop-up */
    SG_START,
    SG_N
};
void ui_set_song_row(int i);
