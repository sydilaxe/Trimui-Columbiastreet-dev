/* Where the sound goes on a multichannel interface, and where the sampler's input comes from (brickio 0.7.2's
 * process_mc: every channel of the interface comes to the app, and the app routes it).
 *
 * MULTICHANNEL OFF (the default): the mix on the pop-up's OUT CH pair (1-2 unless chosen), the sampler's input
 * from its IN CH pair, exactly as brickio did it before (a mono interface: the mix as (L + R) / 2 out, its one
 * channel on both sides in).
 * MULTICHANNEL ON: 1-2 the mix; each source (breaks 1-4, the bass) to the mix only, a mono channel (3-8) or a
 * pair (3-4, 5-6, 7-8), by default 3, 4, 5, 6 and 7, mono. A source on its own output stays in the mix too, or
 * leaves it (one setting for all). A lane past the interface's channels is dropped and its source stays in the
 * mix. The sampler records the pair chosen here (a pair the interface hasn't: silence).
 * EACH BREAK CHANNEL'S SAMPLER (REC1-REC4) records from the pair above (SAME, the default) or from a pair of its
 * own, multichannel on or off, so several channels can sample from one bar at once, each its own input (an
 * MCHStreamer's 1-2 into BREAK 1, 3-4 into BREAK 2 ...). A channel's own pair the interface hasn't: silence.
 * pair (3-4, 5-6, 7-8), by default 3, 4, 5, 6 and 7, mono. The reverb's return is one more source (by default the
 * mix only; 7-8 to rebuild the whole sound from the outputs). A source on its own output stays in the mix too, or
 * leaves it (one setting for all); the reverb leaving the mix takes every send with it, those of the sources out
 * of the mix included. A lane past the interface's channels is dropped and its source stays in the mix. The
 * sampler records the pair chosen here (a pair the interface hasn't: silence).
 *
 * The audio thread reads precomputed tables only (route_out, route_in: no allocation, locks or I/O); the main
 * thread builds a new table when a setting changes and hands it over with route_publish (two tables and an
 * atomic index, so the callback never sees half of one). */
#pragma once
#include <stdatomic.h>
#include <stdint.h>

#include "engine.h" /* NSTEM, V_VERB, STEM_W */

#define RT_NSRC NSTEM /* breaks 1-4, the bass, the reverb's return (V_VERB) */
#define RT_LANES 8  /* the channels a layout uses, at most */
#define RT_TABCH 32 /* the tables go up to brickio's most channels (an interface with more: as 32) */
#define RT_NREC (NV - 1) /* the break channels' samplers (REC1-REC4, NREC) */
#define RT_INPAIRS (RT_TABCH / 2) /* a channel's own input pair: 1-2 up to 31-32 */
#define RT_SAME -1                /* a channel's input: the sampler's pair (in_pair, or IN CH with it off) */

/* where a source goes with multichannel on */
enum { RD_MIX, RD_CH3, RD_CH4, RD_CH5, RD_CH6, RD_CH7, RD_CH8, RD_PAIR34, RD_PAIR56, RD_PAIR78, RD_COUNT };

typedef struct {
    int multichannel;              /* 0: the mix on the pop-up's pair, as before */
    int dest[RT_NSRC];             /* RD_*, with multichannel on */
    int leave_mix;                 /* a source on its own output leaves the mix (0: it stays in it too) */
    int in_pair;                   /* the sampler's input with multichannel on: 0 is 1-2, 1 is 3-4 ... */
    int pop_in_pair, pop_out_pair; /* the pop-up's IN CH and OUT CH (ua_status), with it off */
    int rec_in[RT_NREC];           /* each break channel's sampler: RT_SAME, or its own pair (0 is 1-2 ...) */
} RouteSettings;

typedef struct {
    int8_t mix_l, mix_r;     /* the mix's channels; mix_l == mix_r: one channel, (L + R) / 2; -1: none */
    int8_t lane[RT_NSRC][2]; /* a source's own channels: [0] -1 none; [1] -1 a mono lane */
    uint8_t leave;           /* the sources out of the mix (bit v; V_VERB the reverb), for engine_render_mc */
    uint8_t lanes;           /* any lane at all: the engine's stems are wanted */
} RouteOut;
typedef struct {
    int8_t l, r; /* the input's channels into the sampler's left and right; -1: silence */
} RouteIn;

typedef struct {
    RouteOut out[RT_TABCH + 1]; /* for each number of output channels */
    RouteIn in[RT_TABCH + 1];   /* ... and of input channels: the sampler's pair */
    RouteIn rec[RT_NREC][RT_TABCH + 1]; /* ... each break channel's sampler's (the same as in[] for RT_SAME) */
} RouteTable;

void route_default(RouteSettings *s);
void route_build(RouteTable *t, const RouteSettings *s);
static inline const RouteOut *route_out_for(const RouteTable *t, int out_ch)
{
    return &t->out[out_ch < 0 ? 0 : out_ch > RT_TABCH ? RT_TABCH : out_ch];
}
static inline const RouteIn *route_in_for(const RouteTable *t, int in_ch)
{
    return &t->in[in_ch < 0 ? 0 : in_ch > RT_TABCH ? RT_TABCH : in_ch];
}
static inline const RouteIn *route_rec_for(const RouteTable *t, int v, int in_ch)
{
    return &t->rec[v][in_ch < 0 ? 0 : in_ch > RT_TABCH ? RT_TABCH : in_ch];
}
/* channel v's sampler's pair on an interface's input now (rec_in, or the sampler's pair for RT_SAME) */
int route_rec_pair(const RouteSettings *s, int v);

/* the audio thread's. route_out: the engine's 16-bit stereo mix and its stems (STEM_W floats a frame, or NULL
 * when o->lanes is 0) into out (out_ch interleaved, zeroed by brickio before the call). route_in: the
 * interface's in_ch interleaved channels into the sampler's stereo st */
void route_out(const RouteOut *o, const int16_t *mix, const float *stems, float *out, int out_ch, int frames);
void route_in(const RouteIn *r, const float *in, int in_ch, float *st, int frames);

/* the hand-over: route_publish on the main thread, route_acquire / route_release around each callback */
typedef struct {
    RouteTable t[2];
    atomic_int cur;     /* the table to read */
    atomic_int reading; /* the table the callback is reading, or -1 */
} RouteBox;
void route_box_init(RouteBox *b, const RouteSettings *s);
void route_publish(RouteBox *b, const RouteSettings *s);
const RouteTable *route_acquire(RouteBox *b);
void route_release(RouteBox *b);

/* for the rows: "MIX ONLY", "OUT 3", "OUT 3-4"; whether a destination is on an interface of out_ch channels;
 * whether the sampler's pair is on one of in_ch */
const char *route_dest_name(int d);
int route_dest_fits(int d, int out_ch);
int route_in_fits(int pair, int in_ch);

/* kept in the app's folder (routing.txt), one "name=value" a line; 0 if the file isn't there (s keeps its
 * defaults) */
int route_load(RouteSettings *s, const char *path);
int route_save(const RouteSettings *s, const char *path);
