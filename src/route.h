/* Where the sound goes on a multichannel interface, and where each break channel's sampler records from, on
 * brickio's routing page (lib/brickio/uaroute.h, the same page in every app; brickio 0.7.2's process_mc: every
 * channel of the interface comes to the app, and the app routes it).
 *
 * The lanes are the engine's sources: BREAK 1-4, BASS and REVERB (the reverb's return, V_VERB). Each has an OUT:
 * the main mix only (the pop-up's OUT CH pair), a pair or one channel; on an output of its own, IN MAIN MIX
 * says whether it stays in the mix too. A source out of the mix leaves it with its reverb send; the reverb out of
 * the mix keeps every send, those of the sources out of it included, so the outputs add up to the whole sound.
 * A break channel's IN is what its sampler (REC1-REC4) records, and what its MIX > IN plays: MAIN IN (the pop-up's
 * IN CH, as before: SAME), a pair, or one channel on both sides. A lane past the interface's channels stays in the
 * mix; an input past them is silence.
 *
 * Presets: MIX ONLY (every source in the main mix, as before), STEMS (breaks 1-4 and the bass on 3-7, mono, in the
 * mix too), STEMS ONLY (the same, out of the mix), TWO OUTS (the breaks on the main pair, the bass and the reverb on
 * 3-4) and FOUR OUTS (breaks 1-2 on the main pair, breaks 3-4 on 3-4, the bass on 5-6, the reverb on 7-8), for a stereo
 * interface on each pair (brickio's OUTPUT 2 to 4). None of them changes the inputs; only the last two set the
 * reverb's lane, and stepping on from them puts it back in the mix.
 *
 * The routing is the main thread's (the page, routing.txt); the audio thread follows it through brickio's UarBox
 * (uar_follow: a 10 ms dip around a change) and makes the plan for the interface each callback (uar_resolve).
 * The first routing.txt ("multichannel=1", "break1=3" ...) is read into the page once. */
#pragma once
#include <stdint.h>

#include "engine.h" /* NSTEM, V_VERB, STEM_W */
#include "uaroute.h"

#define RT_NSRC NSTEM    /* breaks 1-4, the bass, the reverb's return (V_VERB): the page's lanes, in that order */
#define RT_NREC (NV - 1) /* the break channels' samplers (REC1-REC4, NREC) */
#define RT_PAIRS (UAR_MAXCH / 2) /* a channel's own input pair: 1-2 up to 7-8 */

enum { RT_P_MIX, RT_P_STEMS, RT_P_STEMS_ONLY, RT_P_TWO_OUTS, RT_P_FOUR_OUTS, RT_PRESETS };
extern const UarLaneInfo route_lanes[RT_NSRC];
extern const UarPreset route_presets[RT_PRESETS];
/* the main thread's routing and its page (the app sets route_page.channels and .changed: publish with
 * route_publish, save with route_save) */
extern UarRouting route_r;
extern UarPage route_page;
extern UarBox route_box;

void route_default(UarRouting *r); /* MIX ONLY, every sampler on MAIN IN */
void route_publish(void);          /* route_r to the audio thread */
/* routing.txt: brickio's, or the first one read into the page (and written back as brickio's). 0 if there's no
 * file (the defaults) */
int route_load(const char *path);
int route_save(const char *path);

/* channel v's sampler's pair on the interface's input now (for its SAMPLE stop): its own pair, a channel's pair,
 * or MAIN IN's (in_pair, the pop-up's IN CH) */
int route_rec_pair(int v, int in_pair);
/* channel v's sampler on its own next pair, of npairs (B on its SAMPLE stop); the others keep theirs */
void route_rec_next(int v, int in_pair, int npairs);

/* the audio thread's. route_out: the engine's 16-bit stereo mix on the main pair and its stems (STEM_W floats a
 * frame, or NULL when p->any_own is 0) on each lane's own output (one channel: the stem's mono; a pair: its
 * panned pair), into out (out_ch interleaved, zeroed by brickio before the call). route_leave: the sources out of
 * the mix (bit v; V_VERB the reverb), for engine_render_mc. route_in: break channel v's sampler's stereo st from
 * the interface's in_ch interleaved channels (silence, and 0, when it has none); NaNs read as 0 */
void route_out(const UarPlan *p, const int16_t *mix, const float *stems, float *out, int out_ch, int frames);
unsigned route_leave(const UarPlan *p);
int route_in(const UarPlan *p, int v, const float *in, int in_ch, float *st, int frames);
