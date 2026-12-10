/* The sampler: records into a break channel while the sequencer plays, and
 * chops what it recorded into a bank that channel plays at once.
 *
 * Source: the input (a USB interface's, through brickio: another Brick, a
 * drum machine, a record), the output (resampling Columbia Street itself), or
 * the Brick link (LINK: the sound of the Brick leading this one, Jaffedrone
 * say, over the cable on this one's bottom port, brickio's blinkauto).
 * Length: 1, 2, 4 or 8 bars, starting on the next bar line while playing (the
 * recording is then exactly that long at the tempo, so it plays in time with
 * no stretching), or FREE: from the press to the next press (or stopped: on
 * the press). The input is lined up by its latency: what plays on the beat
 * at the other end, in time with this Brick's clock, lands on the beat here.
 * LINK needs no latency: each block comes with where it falls in the sender's
 * music, and the recording starts on the sender's own bar line.
 *
 * Done, the recording is cut on a thread of its own (at its hits, on the
 * 16th grid), and swapped in under the audio lock as RECn (n the channel),
 * replacing the last one; the channel plays it from then on. It is kept in
 * rec/ (RECn_<bars>BAR.wav) and comes back with every set and start-up.
 *
 * Each break channel has a sampler of its own (its source, its input pair, its state), so several can
 * record at once: armed together, they start on the same bar line. On a multichannel interface each
 * takes its own pair (route.h's rec_in: an MCHStreamer's 1-2 into BREAK 1, 3-4 into BREAK 2 ...).
 * The ones that finish together are cut one after the other.
 *
 * The audio thread calls sampler_audio after the engine renders (holding the
 * audio lock); everything else is the main thread's. */
#pragma once
#include <stdint.h>

#include "breaks.h" /* NREC */

/* SRC_CHAN: the channel's own sound (engine_chan_out: after its filter, bits, rate and comp, before its level,
 * mute and solo), so a channel playing its live input (IN: CHOP, GATED...) can be kept as a break */
enum { SRC_IN, SRC_OUT, SRC_LINK, SRC_CHAN, NSRC };
enum { REC_IDLE, REC_ARMED, REC_RECORDING, REC_CHOPPING };

void sampler_init(int rate, const char *dir); /* the recording buffer (REC_MAX_SECS), and where they are kept */
/* the input's lateness against the heard sound, in frames: the output's queue
 * and the input's (the round trip), and any trim (CS_REC_OFFSET) */
void sampler_set_latency(int frames);

/* audio thread, audio locked, after engine_render: in (stereo float, NULL or
 * silence when there is none: every channel's input), link (the leading Brick's sound, stereo float,
 * or NULL) with the music's position of its first frame (the sender's, in
 * 16ths; -1 when it gave none), out (what was just made, 16-bit stereo), the
 * engine's position before the block and how far it moves a frame */
void sampler_audio(const float *in, const float *link, double link_pos, const int16_t *out, int frames, double pos0,
                   double steps_per_frame);
/* the same, each break channel its own input (in[v]: stereo float, or NULL; in NULL: none for any) */
void sampler_audio_mc(const float *const in[NREC], const float *link, double link_pos, const int16_t *out, int frames,
                      double pos0, double steps_per_frame);

/* main thread; v the break channel (0..NREC-1) */
int sampler_arm(int v, int bars, int src); /* 1 armed (or recording, FREE); 0 that channel's busy */
void sampler_press(int v);    /* armed: called off; recording FREE: done; in time: called off */
int sampler_state(int v);     /* REC_* */
int sampler_busy(void);       /* any channel armed, recording or being cut */
float sampler_progress(int v); /* 0..1 of the length (FREE: of the buffer) */
float sampler_level(int v);   /* its source's peak lately, 0..1 (recording or not: a meter to see there is sound) */
void sampler_monitor(int v, int src); /* the source its meter shows while not recording (SRC_*) */
/* each frame: a finished recording cut and swapped in (lock / unlock around
 * the swap); 1 with msg set when one went in (or failed). One a call: several
 * finished together go in on the calls after */
int sampler_poll(void (*lock)(void), void (*unlock)(void), char *msg, int n);
/* cut channel v's bank again (CHOP_*), live: 1 done, 0 not a loop */
int sampler_chop(int v, int style, void (*lock)(void), void (*unlock)(void));
/* stand-in output for the host harness: no thread, the cut done at once */
void sampler_sync_mode(int on);
