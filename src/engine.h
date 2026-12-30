/* Columbia Street audio engine: four break channels that play slices of
 * sampled drum breaks and one bass channel, each sequenced by three
 * polymetric Euclidean cells (HIT, ROLL, ALT). Per break channel: pitch,
 * filter, bit depth (1-24), sample-rate reduction and a compressor. On the
 * bus: reverb, a glue compressor, drive, the L2 filter sweep and punch-in
 * repeat / reverse / tape-stop effects. */
#pragma once
#include "motion.h"
#include <stddef.h>
#include <stdint.h>

#include "breaks.h" /* SET_NAME */

/* the app offers any release newer than this. Release builds set it from the tag
 * (make VERSION=x.y.z, which CI does); this is the version of a plain build. */
#ifndef CS_VERSION
#define CS_VERSION "0.14.0"
#endif

#define NV 5    /* channels */
#define NBRK 4  /* break channels 0..3; channel 4 is the bass */
#define V_BASS 4
#define NROW 3
#define NP 24   /* params per channel */
#define NP_V18 16 /* up to v0.18 ("CST5"): no GRAIN, resonance, filter envelope and LFO */
#define NP_V11 13 /* up to v0.11: the breaks had no ATTACK, RELEASE and GATE */
#define MAX_STEPS 32
#define NSLOT 10 /* pattern memory A..J */
#define NSLOT_V4 8 /* A..H, where they were saved up to v0.4; I and J come after */
#define NSONG 16 /* song files 1..16 in songs/ */
#define NCHAIN 16  /* the chain: up to 16 slots played in turn, each for so many bars */
#define RIFF_MAX 8 /* notes in the bass's own riff (USER) */
#define RIFF_REST (-128) /* a rest in the USER riff: that hit plays no note */
#define RIFF_LO (-24)
#define RIFF_HI 24

enum { ROW_HIT, ROW_ROLL, ROW_ALT };
enum { TRIG_HIT = 1, TRIG_ROLL = 2, TRIG_ALT = 4 };

/* break channel params */
enum {
    B_BANK, B_SLICE, B_MODE, B_RANGE, B_PITCH, B_FIT, B_LEN,
    B_ROLL, B_ALT, B_TONE, B_BITS, B_RATE, B_COMP,
    /* v0.12: the slice's attack and release, in % of the length it plays
     * (after LENGTH), so the shape follows the slice as LENGTH shortens it;
     * 0 and 0 (the default, and older songs) play the slice as before;
     * GATE cuts every hit at most a 1/32, 1/16 or 1/8 long (0 off), and the
     * envelope shapes what is left */
    B_ATK, B_REL, B_GATE,
    /* v0.19: GRAIN the size of STRETCH's grains (GRAIN_SMOOTH, or a fixed one: the smaller, the more metallic); the
     * filter's resonance; its envelope, opened (or closed) ENV far by each hit, as loud as it is, and back in DECAY;
     * and an LFO in time with the song: LFO its rate (LFO_*), SHAPE_*, DEPTH (0, the default, is off) and what it moves
     * (TO_*) */
    B_GRAIN, B_RESO, B_ENV, B_DECAY, B_LFO, B_SHAPE, B_DEPTH, B_TO
};
/* how a break keeps to the tempo: not, by its speed (its pitch with it, as jungle does), or stretched at its own pitch */
enum { FIT_OFF, FIT_ON, FIT_STRETCH, NFIT };
#define GRAIN_SMOOTH 0
#define NGRAIN 8
#define NLFO 9
#define LFO_1_4 4
#define LFO_1_8 5
#define LFO_1_8T 6
#define LFO_1_16 7
#define LFO_1_32 8
enum { SHAPE_SINE, SHAPE_TRI, SHAPE_SAW, SHAPE_SQUARE, SHAPE_RANDOM, NSHAPE };
enum { TO_FILTER, TO_PITCH, TO_LEVEL, TO_PAN, TO_CRUSH, NTO };
enum { GATE_OFF, GATE_32, GATE_16, GATE_8, NGATE };
/* how a hit picks its slice */
/* how a break channel's hits pick their slice (its MODE): FIX SLICE every hit; WALK steps through RANGE slices from
 * SLICE; GRID the slice under the step; RAND one of the RANGE at random; and from v0.18 BACK walks them backwards,
 * BOUNCE there and back, SHUF every one of the RANGE once in a shuffled order then again in another, BEAT one a beat
 * (SLICE on the first, the next on the second...), KIT by kind: a kick slice on beats 1 and 3, a snare on 2 and 4,
 * a hat between (the break's own, a different one each bar; SLICE where it has none of the kind) */
enum { MODE_FIX, MODE_WALK, MODE_GRID, MODE_RAND, MODE_BACK, MODE_BOUNCE, MODE_SHUF, MODE_BEAT, MODE_KIT, NMODE };
/* what the ALT cell does to a hit */
enum { ALT_REV, ALT_OCTUP, ALT_OCTDN, ALT_NEXT, ALT_RAND, ALT_STOP, NALT };

/* bass params */
enum {
    S_WAVE, S_ROOT, S_OCT, S_RIFF, S_LEN, S_GLIDE, S_CUT, S_RES,
    S_WIDTH, S_DRIVE, S_ROLL, S_ALT,
    /* v0.19: the filter's envelope, as the breaks', and its wobble, a sine in time with the song (S_WOBBLE LFO_*) */
    S_ENV, S_DECAY, S_WOBBLE, S_DEPTH,
    /* a second oscillator (OSC2_*); two formants, a mouth: how much of it (0: none), its VOWEL (OO to EE), how far the
     * wobble moves that (TALK); the wobble's shape (SHAPE_*) and STEPS: a rate for each beat of the bar in WOBBLE's
     * place (0: WOBBLE's), which GROWL's own growl follows too. All 0 in an older song, VOWEL aside: as it was */
    S_OSC2, S_FORMANT, S_VOWEL, S_TALK, S_SHAPE, S_STEPS,
    /* v0.23: OSC 2's detune in cents, from the little it always had (0, as in an older song) */
    S_DETUNE
};
#define NBASS_P 23
enum { OSC2_OFF, OSC2_SAME, OSC2_FIFTH, OSC2_UP, OSC2_DOWN, NOSC2 };
#define NBSTEPS 7 /* OFF, five patterns, a rate at random each beat */
#define NBASS_P_V18 12
enum { WAVE_SUB, WAVE_REESE, WAVE_808, WAVE_GROWL, NWAVE_SYNTH }; /* then the bass/ samples */
enum { BALT_OCTUP, BALT_FIFTH, BALT_OCTDN, BALT_SLIDE, BALT_REST, NBALT };

#include "sync.h" /* brickio's Wi-Fi sync (HI5S): SYNC_OFF, SYNC_AUTO, SYNC_LEAD, SYNC_FOLLOW */
#define NSYNCMODE 4
/* the output, as on HI5: stereo, or the sound in mono on one side and clock
 * pulses on the other (clk_side 0 = clock on the right), clk_ppqn pulses per
 * quarter note (an index into 1, 2, 4, 8, 16, 24, 32), clk_width ms wide.
 * In mono + clock every channel plays from the centre (the pans are kept). */
enum { OUT_STEREO, OUT_MONO_CLOCK };
#define NPPQN 7
/* punch-in effects on R2 + up / right / left / down */
enum { FX_REPEAT8, FX_REPEAT16, FX_REVERSE, FX_TAPESTOP };

typedef struct {
    uint8_t on, steps, hits, rot;
} Cell;

typedef struct {
    const char *name;
    int min, max, def;
} ParamDef;

#define NSCENE 2 /* mute scenes M1, M2 */

/* a step lane's HIT step's own settings, all 0 (none) as it starts:
 *   slice  a break's slice for that step, + 1
 *   pitch  LOCK_PITCH0 + semitones: added to a break's PITCH; the bass's note from its root (the riff left out)
 *   skip   the chance (in %) that step is left out, as a cell's PROB
 *   cond   when it plays (COND_*): on some passes of the lane, in a fill or not, the first pass or not
 *   roll   LOCK_OFF: no roll there; LOCK_OFF + 1 + i: rolls ×2, ×3, ×4, ×6, ×8 (i 0-4), whatever the ROLL cell
 *   alt    LOCK_OFF: no ALT there; LOCK_OFF + 1 + i: the ALT action i (ALT_* / BALT_*), whatever the ALT cell */
typedef struct {
    uint8_t slice, pitch, skip, cond, roll, alt;
} StepLock;
#define LOCK_OFF 1
#define NROLL_LOCK 5
enum {
    COND_NONE, COND_1OF2, COND_2OF2, COND_1OF3, COND_2OF3, COND_3OF3, COND_1OF4, COND_2OF4, COND_3OF4, COND_4OF4,
    COND_FILL, COND_NOFILL, COND_FIRST, COND_NOTFIRST, NCOND
};
extern const char *const cond_names[NCOND];

/* what SELECT makes (the NEW BEAT pop-up), all 0 by default:
 *   feel  FEEL_*: TIGHT one break, locked to the bar, the sound only lightly coloured; LOOSE mixes breaks and lets
 *         the ghost hits drift; WILD draws nearly everything freely
 *   talk  1: the bass may talk (OSC 2, FORMANT, VOWEL, TALK, STEPS); 0 never
 *   keep  GEN_*: 1 leaves that part of the pattern as it is */
enum { FEEL_TIGHT, FEEL_LOOSE, FEEL_WILD, NFEEL };
enum { GEN_RHYTHM, GEN_BREAKS, GEN_SOUND, GEN_BASSLINE, GEN_BASSSND, GEN_KEY, NGEN };
typedef struct {
    uint8_t feel, talk, keep[NGEN];
} BeatSet;

/* one pattern: what the slots A..J store and recall */
typedef struct {
    Cell cell[NV][NROW];
    int param[NV][NP];
    uint8_t mute[NV];
    /* v0.13 (song files "CST3"), all 0 in older songs, which is off:
     *   acc        each channel's ACC cell: hits on its steps play full, the others acc_depth % softer
     *              (off, or no hits: every hit as before)
     *   skip       the chance (in %) a hit of each cell is left out, 0 always plays (the PATTERN page's PROB
     *              shows 100 - skip)
     *   riff       the bass's own riff (RIFF USER): riff_n notes in semitones from the root, RIFF_LO..RIFF_HI,
     *              or RIFF_REST; riff_n 0 plays the root */
    Cell acc[NV];
    uint8_t skip[NV][NROW];
    uint8_t acc_depth[NV];
    int8_t riff[RIFF_MAX];
    uint8_t riff_n;
    /* v0.16 (song files "CST4"), 0 in older songs, which is the Euclidean sequencer:
     *   step_seq   each channel (lane) is a step sequencer instead: its cells (ROW_* and ROW_ACC) play the steps set in
     *              step_mask (bit i = step i of its length, before its rotation), and their hits and on follow them
     *              (cell_step_sync); pattern_set_step switches a lane either way, Euclidean to steps keeping the sound
     *              (the rotation goes into the steps, which then turn themselves: cell_step_turn) */
    uint32_t step_mask[NV][NROW + 1];
    uint8_t step_seq[NV];
    StepLock lock[NV][MAX_STEPS]; /* each HIT step's locks on a step lane, by its bit in step_mask */
    /* v0.22 (song files "CST7"), 0 in older songs: how long a step of each channel (lane) is, RATE_SLOW .. RATE_FAST
     * (lane_rate_names), 0 a 16th; Euclidean or steps, all its cells together */
    int8_t rate[NV];
    /* (song files "CST8"), 0 in older songs, which is off: MOTION, each channel's modulators (motion.h) */
    Mover mv[NV][NMOVE];
} Pattern;
#define RATE_SLOW (-5) /* 1/2 */
#define RATE_FAST 3    /* 1/64 */
#define NLRATE 9
extern const char *const lane_rate_names[NLRATE]; /* by rate - RATE_SLOW */
#define LOCK_PITCH0 64
#define NOTE_SLICE0 36 /* MIDI in on channels 1-4: note 36 + n plays slice n */
#define ROW_ACC NROW /* the ACC cell, after the three rows, where a function takes a row */
/* a pattern as saved up to v0.18 ("CST5"), whose channels had NP_V18 params: so much smaller, and the older ones */
#define PARAMS_LESS (NV * (NP - NP_V18) * sizeof(int))
/* a pattern as saved in v0.22 ("CST7"), without MOTION, its size rounded as the struct was */
#define PATTERN_V22_SIZE ((offsetof(Pattern, mv) + _Alignof(Pattern) - 1) / _Alignof(Pattern) * _Alignof(Pattern))
/* a pattern as saved up to v0.21 ("CST6"), without the lanes' rates, its size rounded as the struct was */
#define PATTERN_V21_SIZE ((offsetof(Pattern, rate) + _Alignof(Pattern) - 1) / _Alignof(Pattern) * _Alignof(Pattern))
#define PATTERN_V18_SIZE (PATTERN_V21_SIZE - PARAMS_LESS)
#define PATTERN_V13_SIZE (offsetof(Pattern, step_mask) - PARAMS_LESS) /* as saved in v0.13 .. v0.15 ("CST3") */
/* a pattern as saved by v0.9.0 ("CST4", the steps without their locks), its size rounded as the struct was */
#define PATTERN_V16_SIZE \
    ((offsetof(Pattern, lock) + _Alignof(Pattern) - 1) / _Alignof(Pattern) * _Alignof(Pattern) - PARAMS_LESS)
#define ACC_DEPTH_DEF 40 /* the ACC cell's depth when it is first switched on */

/* a pattern as saved in v0.12 (song files "CST2"): this layout up to acc */
typedef struct {
    Cell cell[NV][NROW];
    int param[NV][NP_V18];
    uint8_t mute[NV];
} PatternV12;

/* a pattern as saved up to v0.11 (song files "CST1"), which song_load brings up to date */
typedef struct {
    Cell cell[NV][NROW];
    int param[NV][NP_V11];
    uint8_t mute[NV];
} PatternV11;

/* Everything the user edits; saved to disk as-is. */
typedef struct {
    uint32_t magic, size;
    float bpm;
    Pattern pat;
    int vol[NV], pan[NV], send[NV];
    uint8_t solo[NV];
    int master, glue, master_drive, verb_time, verb_tone, sweep_rate;
    int sync_mode;
    Pattern slot[NSLOT_V4]; /* A..H; song_slot(i) reaches all ten */
    uint8_t slot_used[NSLOT_V4];
    /* v0.2: new fields go at the end, so an older save still loads */
    int out_mode, clk_side, clk_ppqn, clk_width;
    /* v0.4: two mute scenes, the mixer's mutes and solos saved to switch on
     * and off in one press (F1 / F2 on the TrimUI, R2 + L1 / R1 anywhere) */
    uint8_t scene_mute[NSCENE][NV], scene_solo[NSCENE][NV], scene_used[NSCENE];
    /* v0.5: slots I and J; the groove kept with the pattern and with each slot
     * (-100..100, as live.groove_lock / groove_ghost below, which override it
     * while the stick or R2 + the d-pad plays); when a slot or song switches in */
    Pattern slot_more[NSLOT - NSLOT_V4];
    uint8_t slot_more_used[NSLOT - NSLOT_V4];
    int8_t groove_lock, groove_ghost;
    int8_t slot_groove[NSLOT][2];
    uint8_t switch_div; /* SW_* */
    /* the groove's feel, kept with the pattern and each slot as the lock and
     * ghosts are: swing 0..25 (50% straight to 75%), breath 0..100 (the
     * beat's dynamics and lean, engine_step_gain) */
    int8_t swing, breath;
    int8_t slot_feel[NSLOT][2];
    /* v0.6: MIDI clock over USB (MIDI_*), the device's like the Wi-Fi sync mode;
     * midi_clock_only: follow the clock's tempo (and over the Brick link, its
     * bar) but not START, STOP, CONTINUE or song position */
    uint8_t midi_mode, midi_clock_only;
    /* v0.10: the set of breaks the song was saved with (a folder in breaks/),
     * brought in when it loads; empty in older songs, which keep the set in */
    char break_set[SET_NAME];
    /* v0.11: half time on when the song was saved (its bpm is still the full
     * tempo); a song switching in brings it back, older songs at full time */
    uint8_t half_time;
    /* v0.12: the live input through a break channel (IN_*), each channel's own; 0 (OFF) in older songs. Its
     * trim in dB (IN_TRIM_MIN..IN_TRIM_MAX), and the IN kept with each slot as the groove is (a slot loading
     * brings its IN back) */
    uint8_t in_mode[NBRK];
    int8_t in_trim[NBRK];
    uint8_t slot_in[NSLOT][NBRK];
    /* v0.13: the chain, the fill's length and style, and the MIDI notes out; 0 in older songs, which is
     * none, the fill as before (to the bar line, the drummer's) and no notes out.
     *   chain_on    the chain plays (while the sequencer does): chain_slot[k] for chain_bars[k] bars (1..16),
     *               k = 0 .. chain_n - 1 and round again, each switching in at a bar line (live.chain_pos)
     *   fill_len    FILL_* : how long the one-touch fill is
     *   fill_style  FST_* : what it plays
     *   notes_out   NOTES_*: the hits out as MIDI notes, the device's own setting (kept when a song loads,
     *               as the MIDI clock's is)
     *   remix_style RST_*: what the one-touch remix plays (v0.14; 0, FUNK, the remix as before, in older songs)
     * v0.14: each style's settings, in the FILL and REMIX pop-ups; all 0 (in older songs too) play as before:
     *   fill_shape      the drummer's (and the CHOPS fill's) shape: 0 AUTO (a different one each time), 1..NFILL_SHAPE
     *   fill_no_climb   CHOPS: 1 leaves out the last beat's climb into the one
     *   fill_drop_bass  DROP: 1 drops the bass out too
     *   remix_flams     FUNK: the most flams, REMIX_FLAMS_DEF + this (0..REMIX_FLAMS_MAX)
     *   remix_ghosts    FUNK: the most ghost notes, REMIX_GHOSTS_DEF + this (0..REMIX_GHOSTS_MAX)
     *   remix_roll      FUNK: ROLL_* (AUTO: in a little over half of them)
     *   remix_keep      CHOPS: the % of the hits left as they are (0: all cut up)
     *   remix_half_bass HALF: 1 plays the bass in half time too
     * v0.15: how each chain entry ends (CHAIN_END_*: nothing as before, the fill or the remix into the next), and
     * the new styles' settings, 0 the default:
     *   fill_roll_rate  ROLL-UP: 0 16ths then 32nds on the last beat, 1 32nds, 2 16ths
     *   fill_roll_kick  ROLL-UP: 1 the kick drops out too
     *   fill_tape       TAPE: the tape winds down over 0 a beat, 1 two beats, 2 the bar
     *   remix_echoes    DUB: the echoes after each snare, 2 + this (1..4)
     *   remix_space     DUB: how much of the snare goes to the reverb, 60% + 20% * this (20%..100%)
     *   remix_swap      SWAP: 0 the kick and snare trade, 1 every break plays the next one's rhythm
     *   remix_rev       REVERSE: 0 every hit, 1 the off-beats, 2 the snare's */
    uint8_t chain_on, chain_n;
    uint8_t chain_slot[NCHAIN], chain_bars[NCHAIN];
    uint8_t fill_len, fill_style;
    uint8_t notes_out;
    uint8_t remix_style;
    uint8_t fill_shape, fill_no_climb, fill_drop_bass;
    int8_t remix_flams, remix_ghosts;
    uint8_t remix_roll, remix_keep, remix_half_bass;
    uint8_t chain_end[NCHAIN];
    uint8_t fill_roll_rate, fill_roll_kick, fill_tape;
    int8_t remix_echoes, remix_space;
    uint8_t remix_swap, remix_rev;
    /* v0.16: each chain entry's tempo (0 KEEP, the tempo playing; else its bpm, 40..250, the full tempo, halved in half
     * time) and how it gets there (CHANGE_JUMP at the entry's first bar line, CHANGE_GLIDE across its first bar) */
    uint8_t chain_bpm[NCHAIN], chain_ramp[NCHAIN];
    /* v0.17: each chain entry's mute scene (0 the slot's own mutes, 1 M1, 2 M2: on as it starts) and each break
     * channel's choke group (0 none, 1-2: a hit cuts the others of its group still sounding) */
    uint8_t chain_scene[NCHAIN];
    uint8_t choke[NBRK];
    /* v0.18: the PERFORM page's settings (its JOURNEY pop-up), all 0 the defaults:
     *   jr_bars   JOURNEY: the bars each pattern plays, JR_BARS_* (4 bars the default)
     *   jr_order  JR_ORDER_*: which saved slot comes next (WALK A, B, C..., RANDOM, BOUNCE there and back, CHAIN:
     *             the chain's entries, their bars, tempos and scenes)
     *   jr_mix    JR_MIX_*: WHOLE the slot as saved, BLEND one or two channels a time toward it (slowly), SPLICE
     *             each channel from a saved slot of its own
     *   jr_fill   JR_FILL_*: the fill into each one: AUTO by how much changes, the song's FILL, RANDOM, NONE
     *   perf_beat the PERFORM page's mutes land on the next beat (0: at once) */
    uint8_t jr_bars, jr_order, jr_mix, jr_fill, perf_beat;
    /* v0.20: DOUBLE DROP: how often the two slots trade breaks and bass, JR_BARS_* or DD_NEVER (0: every 4 bars) */
    uint8_t dd_bars;
    /* v0.21: how long the one-touch remix is, RLEN_* (0: to the bar line, as before) */
    uint8_t remix_len;
    /* v0.23: how SELECT makes a new beat */
    BeatSet beat;
} Song;
enum { JR_BARS_4, JR_BARS_2, JR_BARS_8, JR_BARS_16, NJR_BARS };
enum { JR_ORDER_WALK, JR_ORDER_RANDOM, JR_ORDER_BOUNCE, JR_ORDER_CHAIN, NJR_ORDER };
enum { JR_MIX_WHOLE, JR_MIX_BLEND, JR_MIX_SPLICE, NJR_MIX };
enum { JR_FILL_AUTO, JR_FILL_SONG, JR_FILL_RANDOM, JR_FILL_NONE, NJR_FILL };
#define DD_NEVER NJR_BARS
int jr_bars_n(int i); /* JR_BARS_* -> bars */
const char *jr_bars_name(int i);
const char *jr_order_name(int i);
const char *jr_mix_name(int i);
const char *jr_fill_name(int i);
#define NCHOKE 3
enum { CHANGE_JUMP, CHANGE_GLIDE, NCHANGE };
#define IN_TRIM_MIN -24
#define IN_TRIM_MAX 12

/* the live input (the channel's own, engine_input_mc) through a break channel, trimmed by its TRIM, through its
 * filter, bits, rate and comp, then its level, pan, send and own output as the slices would be:
 *   OFF    the channel plays its slices
 *   THRU   the input plays all the time (the channel's hits play nothing)
 *   GATED  the input opens on the channel's hits (HIT, ROLL and its ratchets, ALT, ghosts, fills, MIDI notes),
 *          each opening as long as the slice the hit would have played (its LENGTH, PITCH and FIT, cut by GATE)
 *          and shaped by ATTACK and RELEASE as a slice is; ALT's REV opens forwards, STOP closes it
 *   CHOP   the channel's hits play the last bar of the input as 16 slices, one a 16th: SLICE, MODE and RANGE
 *          pick which (GRID: the hit's own step, so a full HIT cell plays the bar before straight), with PITCH,
 *          REV, ROLL, LENGTH, GATE, ATTACK and RELEASE as on a break (FIT: none, it is at the tempo). The input
 *          is lined up by its latency (engine_set_input_latency), so a 16th holds what was played on it
 *   DUCK   the slices play, and the input plays all the time, dipping under them (as deep as the hit is loud,
 *          for as long and in the shape the slice has: LENGTH, GATE, ATTACK, RELEASE)
 *   RING   the slices ring modulated by the input: the two multiplied (IN_RING_GAIN up), so nothing sounds
 *          without both
 *   GMIX   the slices play, and the input with them only while they do: DUCK the other way round, opened by the
 *          slices' own gain (the same LENGTH, GATE, ATTACK, RELEASE)
 * Saved as numbers: a new one goes at the end */
enum { IN_OFF, IN_THRU, IN_GATED, IN_CHOP, IN_DUCK, IN_RING, IN_GMIX, NINMODE };
#define IN_RING_GAIN 2.f /* (inputs peak well under full scale: at half of it a slice keeps its level) */
const char *in_mode_name(int m);

/* the MIDI clock: AUTO sends it and follows one that comes in, SEND always
 * sends it and ignores one coming in, FOLLOW only follows, OFF neither (notes
 * and CCs still come in). AUTO is 0, what older songs have */
enum { MIDI_AUTO, MIDI_SEND, MIDI_FOLLOW, MIDI_OFF, NMIDIMODE };

/* the one-touch fill's length (always ending on a bar line): to the bar line from the next 16th (as before),
 * the second half of the bar, or the rest of this bar and the next; and its style: the drummer's fill on the
 * kick and snare, CHOPS (the other break channels' hits cut up: reversed, an octave up, stuttered), or DROP
 * (every break channel out until the bar line, the bass on: the beat slams back in on the one) */
enum { FILL_BAR, FILL_HALF, FILL_2BARS, NFILL_LEN };
enum { FST_DRUM, FST_CHOPS, FST_DROP, FST_ROLL, FST_TAPE, NFILL_STYLE };
const char *fill_len_name(int i);
const char *fill_style_name(int i);
/* the remix's styles: FUNK the snare channel played as a drummer's second pass (flams, ghosts, a roll; as
 * before), CHOPS the breaks other than the kick and the snare cut up (reversed, an octave up or down, stuttered)
 * on the pattern's own hits, HALF the breaks in half time (the bar's first half spread over it), the bass as set */
enum { RST_FUNK, RST_CHOPS, RST_HALF, RST_DUB, RST_SWAP, RST_REV, NREMIX_STYLE };
enum { ROLL_AUTO, ROLL_ALWAYS, ROLL_NEVER, NROLL };
enum { CHAIN_END_NONE, CHAIN_END_FILL, CHAIN_END_REMIX, NCHAIN_END };
#define NFILL_SHAPE 8
#define REMIX_FLAMS_DEF 2
#define REMIX_FLAMS_MAX 6
#define REMIX_GHOSTS_DEF 3
#define REMIX_GHOSTS_MAX 8
#define REMIX_KEEP_MAX 90
const char *remix_style_name(int i);
/* the remix's length, as the fill's: to the bar line, the second half of the bar, or the rest of this bar and on
 * until so many bars are played */
enum { RLEN_BAR, RLEN_HALF, RLEN_2, RLEN_4, RLEN_8, RLEN_16, RLEN_32, NREMIX_LEN };
int remix_len_bars(int i); /* RLEN_* -> the bars it's in, 1..32 */
const char *remix_len_name(int i);
uint32_t fill_style_rgb(int i);  /* each style's colour: the header's steps, the LEDs */
uint32_t remix_style_rgb(int i);
/* the hits out as MIDI notes (engine_take_note_out), to every MIDI port:
 *   OFF     none (the default)
 *   CH 1-5  as Columbia Street takes them in: channels 1-4 the break channels, note 36 + the slice played,
 *           channel 5 the bass at its pitch, held for its LENGTH; so another Columbia Street plays the same
 *   GM      the breaks as a General MIDI drum kit on channel 10 (by the slice's kind: kick 36, snare 38, the
 *           rest a closed hat 42), the bass on channel 5 as above */
enum { NOTES_OFF, NOTES_CH, NOTES_GM, NNOTES };
const char *notes_out_name(int i);

/* when a queued slot or song switches in */
enum { SW_BEAT, SW_HALF, SW_BAR, SW_2BARS, SW_4BARS, NSWITCH };
int switch_steps(int div); /* in 16ths: 4, 8, 16, 32, 64 */
const char *switch_name(int div);

Pattern *song_slot(Song *s, int i); /* slot i of A..J */
uint8_t *song_slot_used(Song *s, int i);

/* Shared between UI and audio thread. The UI writes these only while
 * holding the audio lock; the audio thread publishes the rest. */
typedef struct {
    int playing;
    int filter_held;
    float sweep_hand;      /* the Brick Pro's left stick: 0 open .. 1 the L2 sweep closed */
    /* the groove played live (the side switch up: the left stick, or a set
     * amount on the Brick), never saved; 0 leaves the groove kept in the song
     * (song.groove_lock / groove_ghost, in hundredths), and either at 0 changes nothing.
     *   groove_lock   > 0 pulls the HIT cells toward breakbeat patterns, < 0
     *                 toward the clave family; 1 / -1 plays the pattern
     *   groove_ghost  quiet ghost notes on the empty 16ths: > 0 after a hit,
     *                 < 0 before one; the size is how many (from 0.6 they
     *                 reach two 16ths from the hit and the 8th offbeats) */
    float groove_lock, groove_ghost;
    int fx;                /* punch-in effect held, or -1 */
    int queued_slot;       /* pattern slot switching in at the next song.switch_div, or -1 */
    const Song *queued_song; /* a song switching in the same way, or NULL */
    /* the one-touch fill: steps fill_from .. fill_to - 1 (counted as
     * live.step), fill_to 0 when there's none; the channels playing its
     * snare and its kick (the same one when no other plays a kick), and
     * which of the fill shapes it plays */
    int fill_from, fill_to, fill_snare, fill_kick, fill_shape;
    int fill_style; /* FST_*: what this fill plays (song.fill_style when it was armed) */
    int remix_style; /* RST_*: what this remix plays (song.remix_style when it was armed) */
    /* the one-touch remix, the same way: steps remix_from .. remix_to - 1,
     * remix_to 0 when there's none; the channel it plays on (its snare), the
     * step of its one roll (-1 none), its seed, and the flams and ghost
     * notes it has played so far: these are each bar's own, picked anew at
     * its bar line in a remix of more than one */
    int remix_from, remix_to, remix_snare, remix_roll, remix_seed, remix_flams, remix_ghosts;
    int remix_turn; /* a remix of 2 bars or more is shaped in phrases: 0 a bar inside one, 1 a turnaround (every
                     * fourth bar), 2 the remix's last bar, a bigger one; 0 in a shorter remix, played as it always was */
    int remix_kick; /* the remix's kick channel (SWAP), or -1 */
    int tape;       /* the TAPE fill winding the sound down now */
    /* the chain: the entry playing (-1 until the next bar line starts it from the top), the bars it has left */
    int chain_pos, chain_left;
    volatile uint32_t songs_loaded; /* counts the songs switched in */
    volatile uint32_t pat_gen;      /* counts the patterns switched in (a slot, the chain, a song): the undo's edits
                                     * to the pattern belong to the one they were made on */
    int cur_slot;          /* slot last loaded or saved, or -1 */
    volatile int step;
    volatile uint32_t trig_count[NV];
    volatile int slice[NBRK];   /* slice each break channel last played */
    volatile float play_pos[NBRK]; /* playhead, 0..1 of the bank, -1 when silent */
    volatile int note;          /* MIDI note the bass last played */
    volatile float move_out[NV][NMOVE]; /* the modulators where they stand, -1..1 (FOLLOW 0..1), for the screen */
    volatile float meter[NV + 1];
    volatile float gr[NV + 1];  /* compressor gain reduction in dB (bass slot unused, last = glue) */
    volatile float cutoff_norm;
    volatile float in_meter[NBRK]; /* each break channel's input peak after its TRIM, the last block */
    /* the PERFORM page, never saved:
     *   energy      -1..1, 0 the pattern as it is (and nothing runs): below, the hits thin to the beats (16ths first,
     *               then the offbeats; the ROLL and ALT go, the ghosts too) and the bus closes; above, ghost notes
     *               come in, the hits roll more and the bus drives harder
     *   mute_due    each channel's mute due on the next beat (song.perf_beat): 0 none, 1 unmuted, 2 muted
     *   journey     JOURNEY on: every song.jr_bars bars another pattern (engine_journey); the chain waits while it
     *               plays (CHAIN order plays the chain's entries itself)
     *   jr_left     the bars before the next one; jr_target the slot it goes to (-1 none yet); jr_fill the fill
     *               style going into it (-1 none), from the bar before it
     *   anchor      an anchor dropped (engine_anchor_drop); anchor_due 1 back to it, 2 back to where it left,
     *               at the next bar line; away: where it left is kept (engine_anchor_back again goes there) */
    float energy;
    int8_t mute_due[NV];
    int journey, jr_left, jr_target, jr_fill, jr_due; /* jr_due: the next one made, in at the bar line */
    int anchor, anchor_due, away;
    /* DOUBLE DROP (engine_double), never saved: two slots at once, the breaks of one over the bass of the other.
     *   dd        it is on; the chain and the journey wait
     *   dd_side   0 yours under it: your breaks, their bass; 1 their breaks, your bass
     *   dd_slot   the other slot (-1 none picked yet), dd_next the one coming in, dd_home yours (-1 not a saved one)
     *   dd_due    at the next bar line: 1 in (or on to dd_next), 2 out, back to yours
     *   dd_left   the bars before they trade */
    int dd, dd_side, dd_slot, dd_next, dd_home, dd_due, dd_left;
} Live;

extern Song song;
extern Live live;
extern const char *const voice_names[NV];

const ParamDef *param_def(int v, int p);
int nparam(int v);
float engine_bass_wobble(void); /* the bass's wobble now, -1 .. 1 */
int param_min(int v, int p);
int param_max(int v, int p);
/* a break channel's RANGE: a number of slices from SLICE, round past the last one to the first, or RANGE_ALL, every slice the
 * break has. brk_range is how many that is now: over 16, never more than the break has (up to 16 it is played as set, going
 * round a shorter break, as it always was) */
#define RANGE_ALL (MAX_SLICES + 1)
int move_target_next(int v, int t, int dir); /* what a modulator of channel v can move, after TG_* t (TG_NONE among them) */
const char *move_target_name(int v, int t);
int brk_range(int v);
int brk_ranged(int v);       /* its MODE plays RANGE */
int brk_in_play(int v, int s); /* slice s is one its hits can play as set (the ALT cell and locks aside) */
/* RANGE as steps to turn it by, 1 .. the break's slices and then ALL (range_stops of them) */
int range_stops(int v);
int range_stop(int v);
int range_at_stop(int v, int i);
void param_format(int v, int p, char *buf, int n);
void param_set(int v, int p, int x); /* clamps */
const char *riff_name(int i);
int riff_len(int i);
int riff_note(int i, int k); /* RIFF_REST for a rest (the USER riff) */
int riff_user(void);          /* the index of RIFF USER, after the presets */
const char *sweep_rate_name(int i);
int clk_ppqn_value(int i); /* clk_ppqn index -> pulses per quarter note */
int nsweep(void);

void engine_init(int sample_rate);
/* the live input for the next engine_render / engine_render_mc: stereo floats, as many frames as it renders,
 * or NULL for none (silence). Taken by that one block only; the audio lock held. engine_input gives every break
 * channel the same; engine_input_mc each its own (in[v], NULL for none; in NULL: none at all) */
void engine_input(const float *in);
void engine_input_mc(const float *const *in);
/* how late the input comes in against the heard sound, in frames (the sampler's figure): CHOP lines it up */
void engine_set_input_latency(int frames);
/* break channel v in the last block rendered, after its own processing (filter, bits, rate, comp) and before
 * its level, mute and solo: mono floats, as many as the block had (the sampler's SRC_CHAN). Audio thread */
const float *engine_chan_out(int v);
void engine_render(int16_t *out, int frames);
/* engine_render, and each source on its own (a multichannel interface's outputs: src/route.h): stems, if not
 * NULL, gets STEM_W floats a frame, for each source v (breaks 0-3, the bass 4) at 3v its sound in mono, at 3v + 1
 * and 3v + 2 panned to a pair (the centre as loud as the mono). A stem is the channel after its own processing,
 * level, mute and solo, at the mix's headroom, before the bus (reverb, glue, sweep, punch-ins, drive, master).
 * The reverb's return is one more (V_VERB): at 3 V_VERB its two sides summed, (L + R) / 2, at + 1 and + 2 its
 * left and right, at the same headroom.
 * leave: bit v takes source v out of the mix (and its reverb send). Bit V_VERB takes the reverb out of the mix
 * (to its own output): the sources out of the mix then still feed it, so the outputs add up to the whole sound.
 * engine_render(out, n) is engine_render_mc(out, NULL, 0, n), sample for sample */
#define V_VERB NV           /* the reverb's return, after the sources */
#define NSTEM (NV + 1)
#define STEM_W (3 * NSTEM)
void engine_render_mc(int16_t *out, float *stems, unsigned leave, int frames);
void engine_audition(int v);
void engine_audition_note(int note); /* the bass at a MIDI note, as engine_audition plays it */
/* how a plain hit of slice on break channel v plays, for the CHOP page's picture:
 * the bank samples it runs over (after LENGTH and GATE), and its ATTACK and
 * RELEASE as fractions of that (0..1 together) */
double brk_shape(int v, int slice, float *atk, float *rel);
/* a MIDI note for channel ch (0-3 a break's slices, 4 the bass), velocity 0
 * a note off; any thread. Played at the start of the next block. */
void engine_note(int ch, int note, int vel);
/* the same, played on the frame t_ns (CLOCK_MONOTONIC) falls on; the audio thread says, before each
 * engine_render, what stretch of time the block stands for (not said: notes play at its start) */
void engine_note_at(int ch, int note, int vel, uint64_t t_ns);
void engine_note_time(uint64_t t0_ns, double ns_per_frame);
void engine_pad_repeat(int ch, int note, int rate);
/* the PERFORM page, under the lock. JOURNEY on or off (on: from the next bar line, its first pattern the one
 * playing); the anchor dropped here (the pattern, its mutes and solos, the groove and feel, the slot, the energy
 * and the chain on or off), and back to it at the next bar line (playing; stopped, at once): back while there
 * (nothing changed since) goes back to where it left instead. 1 if it did something */
void engine_journey(int on);
/* the chain's entries, every field of one at once: out of the chain (the playing one's position kept right), or as
 * a new one starts (no ending, tempo or scene; 4 bars) */
void chain_remove(int k);
/* the tempo chain entry k plays at (half time halved), or 0: it keeps the tempo playing */
float chain_entry_bpm(int k);
void chain_clear_entry(int k);
/* the 16ths until the next change of pattern lands (a slot or a song queued, the chain's next entry, the journey's
 * next, the anchor coming back), counted from the step playing; -1 none due, or stopped (the LEDs count it down) */
int engine_change_in(void);
/* the colour step s plays in: the fill's or the remix's style where one is armed, else 0 (the screen, the LEDs) */
uint32_t engine_step_rgb(int s);
/* DOUBLE DROP with a saved slot from the next bar line (stopped: at once), or, on already, on to that slot; -1 back
 * out to yours. What was asked for and hasn't landed yet is called off by asking for the other. Each side's edits and
 * mutes stay with it from trade to trade; yours are there when it ends. Under the lock; 1 if it did something */
int engine_double(int slot);
int engine_double_theirs(int v); /* channel v is playing the other slot's now */
void engine_anchor_drop(void);
int engine_anchor_back(void);
/* a channel's mute from the PERFORM page: at once, or (song.perf_beat, playing) on the next beat */
void engine_perf_mute(int v, int on);
/* the chain recorded from what is played (CHAIN REC): from the next bar line, each slot loaded and each mute
 * scene switched (engine_chain_rec_scene: -1 off, 0 M1, 1 M2) is an entry, its bars as long as it played; off
 * (or stopped) it ends at the bar line and becomes the chain, turned on. Under the lock */
void engine_chain_rec(int on, int scene);
void engine_chain_rec_scene(int scene);
int engine_chain_rec_state(int *entries); /* 0 off, 1 armed (from the next bar line), 2 recording */ /* a pad held repeating: rate 1 1/8, 2 1/16, 3 1/32; 0 stops */
enum { REP_OFF, REP_8, REP_16, REP_32, NREP };
/* the hits as MIDI notes (song.notes_out): status, note, velocity (0 a note off), at pos, the engine's
 * position in 16ths as engine_position has it (to be sent when that is heard). One reader; 0 when none */
typedef struct {
    double pos;
    uint8_t status, note, vel;
} NoteOut;
int engine_take_note_out(NoteOut *ev);
void engine_set_playing(int on);
/* the one-touch fill, from the next 16th to the end of the bar (on its last
 * 16th, the whole next bar). A drummer's fill on the pattern's own kick and
 * snare, one of several shapes (a lead-in over beats 1 and 2, the fill over 3
 * and 4), never the same twice running; the break running in GRID drops out.
 * 1 armed, -1 a fill already armed or playing called off, 0 stopped. Under the lock. */
int engine_fill(void);
/* the one-touch remix, armed and called off as the fill is (the two never
 * at once: arming one calls the other off): the pattern plays on, its snare
 * channel funked up with a tasteful few flams, ghost notes and at most one
 * short roll into the bar line, different each time. song.remix_len: on
 * through so many bars, each one a remix of its own
 * (a turnaround every fourth, a bigger one last), or the bar's second half. 1 armed, -1 called
 * off, 0 stopped. Under the lock. */
int engine_remix(void);
/* the chain from entry k at the next bar line (k -1: from the top), switching it on. Under the lock */
void chain_jump(int k);
/* fill shape i over the bar's 16ths (16 characters): K kick,
 * S snare, g ghost snare, f flammed snare, r a 32nd pair on the snare, . rest */
const char *engine_fill_shape(int i);
int engine_fill_shapes(void);
/* transport position in 16th steps with fraction, a hard jump, and a
 * playback speed trim for the Wi-Fi sync (1.0 = none); all under the lock */
double engine_position(void);
void engine_set_position(double steps);
void engine_set_rate(double r);
double engine_steps_per_frame(void); /* how far the position moves each frame */

int euclid_hit(const Cell *c, int step);
/* the step sequencer (Pattern.step_seq): r a ROW_* or ROW_ACC */
Cell *pattern_cell(Pattern *p, int v, int r);
int cell_hit(const Pattern *p, int v, int r, int step); /* the cell plays at step: its Euclid or its steps */
void pattern_set_step(Pattern *p, int v, int on);    /* lane v to steps (the same sound) or back to Euclid (re-spread) */
void cell_spread(Pattern *p, int v, int r, int hits); /* a step cell's steps: hits spread evenly, turned by its rotation
                                                       * (then 0) */
int cell_step_flip(Pattern *p, int v, int r, int pos); /* the step heard at pos (after the rotation) on / off: its new state */
void cell_step_turn(Pattern *p, int v, int r, int dir); /* a step cell's steps moved dir steps round (rotation stays 0) */
void cell_step_sync(Pattern *p, int v, int r);        /* a step cell's hits and on from its steps */
int cell_step_set(Pattern *p, int v, int r, int pos);  /* the step heard at pos set (left set if it is): its bit */
int cell_step_bit(const Pattern *p, int v, int r, int pos); /* the bit of the step heard at pos */
void step_locks_clear(Pattern *p, int v, int bit);      /* a HIT step's locks off */
/* the groove's view of a step: TRIG_ flags after the lock, and the velocity
 * of the ghost note there, or 0 for none (channel v, any step) */
int groove_flags(int v, int step);
/* the lanes' rates: where lane v of p is, in its own steps, when the song is at `steps` 16ths; the step it is on now
 * (its cells' playheads); and whether any of its HIT steps begins within the song's 16th k (a slot's sketch) */
double lane_pos(const Pattern *p, int v, double steps);
int lane_now(int v);
int lane_hit_in(const Pattern *p, int v, int k);
float groove_ghost_at(int v, int step);
float groove_lock_now(void);  /* live.groove_lock, or the kept one: -1..1 */
float groove_ghost_now(void);
float engine_step_gain(int step); /* BREATH's dynamics for a step: 1 at 0 */
void euclid_permute(Cell *c);
void song_default(void);
/* a fresh jungle pattern, made as set says (NULL: the defaults); what it keeps is p's own */
int bank_backbeat(const Bank *b); /* a snare on steps 4 and 12, louder than the kick there */
void pattern_generate(Pattern *p, unsigned seed, const BeatSet *set);
/* the bounce: the sound as heard (the master, 16-bit stereo) caught into buf from a bar line, exactly bars long (or
 * the chain once round from its first entry, with chain set), max frames at most. engine_bounce_state says how it
 * goes (BNC_*): ARMED waiting for its bar line, REC catching, DONE with *frames caught (the buffer the caller's
 * again). stems, if not NULL: a buffer as long for each stem (the breaks, the bass, V_VERB the reverb), as they go
 * into the mix, before the bus: added up they are the mix before glue, sweep, punch-ins, drive and master.
 * engine_bounce_stop ends it early (DONE once the audio has seen it, or at once with nothing playing it) */
enum { BNC_IDLE, BNC_ARMED, BNC_REC, BNC_DONE };
void engine_bounce(int16_t *buf, int16_t *const *stems, int max, int bars, int chain);
int engine_bounce_state(int *frames, int *bars_left);
void engine_bounce_stop(void);
void engine_bounce_reset(void); /* back to IDLE: once DONE, or with the audio stopped */
int engine_sample_rate(void);
/* a few small changes to the song's pattern (a cell's hits or rotation, a break's slice, an ALT cell on or off), on
 * channels that are on; what changed, said in out (n bytes). Returns how many */
int pattern_mutate(unsigned seed, char *out, int n);
void song_clamp(void); /* after the banks change, keep params in range */
/* another set of breaks swapped into banks[] (audio locked): the hits playing
 * from the old samples stop, and the params come into range */
void engine_banks_changed(void);
/* banks[i] replaced or cut again (the sampler; audio locked): the hits playing
 * from its old samples stop, and the params come into range */
void engine_bank_replaced(int i);
int song_save(const char *path);
int song_load(const char *path);
/* a song saved by an older version (n bytes of it) into s in this layout, its patterns widened: from "CST1"
 * (up to v0.11, PatternV11, from 1), "CST2" (v0.12, PatternV12, from 2) "CST3" (v0.13 .. v0.15, PATTERN_V13_SIZE,
 * from 3), "CST4" (v0.9.0, the steps without their locks, PATTERN_V16_SIZE, from 4), "CST5" (up to v0.18,
 * PATTERN_V18_SIZE, from 5), "CST6" (up to v0.21, PATTERN_V21_SIZE, from 6) or "CST7" (v0.22, PATTERN_V22_SIZE, from 7). The size it has in this layout,
 * so the checks for still older versions work on it */
size_t song_upgrade(const unsigned char *in, size_t n, Song *s, int from);

void slot_save(int i);
void slot_load(int i); /* now when stopped, at the next switch_div when playing */
/* song files: the whole set (slots, grooves, mixer, tempo, scenes; not the
 * output, sync or clock settings, which belong to the device). song_file_load
 * switches it in as slot_load does; 0 if the file is missing or not a song */
int song_file_save(const char *path, float bpm);
int song_file_load(const char *path); /* song_file_read, then song_file_take */
/* the same in two halves, so the SD card is never waited on with the sound locked:
 *   song_save_prepare (locked) the song as it will be saved (bpm its tempo), its banks' names and its set;
 *   song_save_write (not locked) that into path; 0 (song_error says why) if it couldn't be
 *   song_file_read (not locked) a song file read, its banks not yet found; 0 if it won't read
 *   song_file_read_set its set of breaks ("" from before sets, or nothing read)
 *   song_file_take (locked) its banks found in the ones loaded, and switched in as slot_load does */
void song_save_prepare(float bpm);
int song_save_write(const char *path);
/* what song_save_prepare left, to write on another thread (songsave.h); free() it. song_file_put: 0, or errno, once
 * the card has it. song_save_failed: that error for song_error and the log, on the first thread */
typedef struct SongFile SongFile;
SongFile *song_save_copy(void);
int song_file_put(const SongFile *s, const char *path);
void song_save_failed(const char *path, int err);
int song_from_backup(void); /* the last song read was the save before (path.bak): path itself was damaged or gone */
int song_file_read(const char *path);
const char *song_file_read_set(void);
void song_file_take(void);
/* why the last save or load failed, in capitals for the screen ("THE SD CARD IS FULL");
 * the details go to the log */
const char *song_error(void);
/* the folder for the song files, made if it isn't there; 0 (and song_error says
 * why: THE SD CARD IS READ-ONLY...) if it can't be */
int song_folder_ready(const char *dir);
/* the set of breaks a song file was saved with, into out ("" for a song from
 * before sets); 0 if the file won't read */
int song_file_set(const char *path, char *out, int n);
void slot_clear(int i);
