/* Columbia Street's outputs and the samplers' inputs on brickio's routing page: see route.h */
#include "route.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const UarLaneInfo route_lanes[RT_NSRC] = {{"BREAK 1", UAR_LANE_INPUT}, {"BREAK 2", UAR_LANE_INPUT},
                                          {"BREAK 3", UAR_LANE_INPUT}, {"BREAK 4", UAR_LANE_INPUT},
                                          {"BASS", 0},                 {"REVERB", 0}};

/* TWO OUTS and FOUR OUTS, a stereo interface to each pair (brickio's OUTPUT 2 to 4) or one with as many channels: what each
 * lane plays on, 0 the main mix, else a pair of its own, out of the mix. The breaks lead, then the bass and the reverb */
static const unsigned char two_outs[RT_NSRC] = {0, 0, 0, 0, 1, 1}, four_outs[RT_NSRC] = {0, 0, 1, 1, 2, 3};
static void put_outs(UarRouting *r, const unsigned char *pair)
{
    for (int v = 0; v < RT_NSRC; v++)
        r->l[v].out = (unsigned char)(pair[v] ? UAR_OUT_PAIR + pair[v] : UAR_OUT_MAIN), r->l[v].keep = !pair[v];
}
static int is_outs(const UarRouting *r, const unsigned char *pair)
{
    for (int v = 0; v < RT_NSRC; v++)
        if (r->l[v].out != (pair[v] ? UAR_OUT_PAIR + pair[v] : UAR_OUT_MAIN) || (pair[v] && r->l[v].keep))
            return 0;
    return 1;
}
static void p_two_outs(UarRouting *r, int n) { (void)n, put_outs(r, two_outs); }
static void p_four_outs(UarRouting *r, int n) { (void)n, put_outs(r, four_outs); }
/* the other presets set breaks 1-4 and the bass, and leave the reverb's lane as it was, unless one of those two put it there */
static void verb_back(UarRouting *r)
{
    if (is_outs(r, two_outs) || is_outs(r, four_outs))
        r->l[V_VERB].out = UAR_OUT_MAIN, r->l[V_VERB].keep = 1;
}
/* (no preset changes the inputs) */
static void p_mix(UarRouting *r, int n)
{
    (void)n;
    verb_back(r);
    for (int v = 0; v < NV; v++)
        r->l[v].out = UAR_OUT_MAIN;
}
static void p_stems(UarRouting *r, int n)
{
    (void)n;
    verb_back(r);
    uar_fill_stems(r, NV); /* 3-7, mono, in the mix too */
}
static void p_stems_only(UarRouting *r, int n)
{
    p_stems(r, n);
    for (int v = 0; v < NV; v++)
        r->l[v].keep = 0;
}
const UarPreset route_presets[RT_PRESETS] = {{"MIX ONLY", p_mix}, {"STEMS", p_stems}, {"STEMS ONLY", p_stems_only},
                                             {"TWO OUTS", p_two_outs}, {"FOUR OUTS", p_four_outs}};

UarRouting route_r;
UarBox route_box;
UarPage route_page = {"ROUTING", "COLUMBIA STREET", route_lanes, RT_NSRC, &route_r, route_presets, RT_PRESETS, NULL,
                      NULL, NULL, NULL, "A break's IN is what its sampler records (MAIN: IN CH).", NULL, 0, 0};

void route_default(UarRouting *r)
{
    memset(r, 0, sizeof *r);
    for (int v = 0; v < RT_NSRC; v++)
        r->l[v].in = v < RT_NREC ? UAR_IN_MAIN : UAR_IN_OFF, r->l[v].out = UAR_OUT_MAIN, r->l[v].keep = 1;
}

void route_publish(void) { uar_box_publish(&route_box, &route_r); }

/* ------------------------------------------------------------- the file */

/* the first routing.txt's destinations: mix, 3 .. 8, 3-4, 5-6, 7-8 */
static int old_dest(const char *v)
{
    if (!strcmp(v, "mix"))
        return UAR_OUT_MAIN;
    int a, b;
    if (sscanf(v, "%d-%d", &a, &b) == 2 && a >= 1 && a <= 7 && a % 2 == 1 && b == a + 1)
        return UAR_OUT_PAIR + (a - 1) / 2;
    if (sscanf(v, "%d", &a) == 1 && a >= 1 && a <= UAR_MAXCH)
        return UAR_OUT_CH + a - 1;
    return UAR_OUT_MAIN;
}
/* 1 if path is the first routing.txt (multichannel=, break1=, rec1= ...), read into route_r */
static int load_old(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    static const char *const key[RT_NSRC] = {"break1", "break2", "break3", "break4", "bass", "reverb"};
    int old = 0, mc = 0, leave = 0, in_pair = 0, dest[RT_NSRC], rec[RT_NREC];
    for (int v = 0; v < RT_NSRC; v++)
        dest[v] = v < NV ? UAR_OUT_CH + 2 + v : UAR_OUT_MAIN; /* its defaults: 3-7, the reverb in the mix */
    for (int v = 0; v < RT_NREC; v++)
        rec[v] = -1;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *v = strchr(line, '=');
        if (!v || line[0] == '#')
            continue;
        *v++ = 0;
        if (!strcmp(line, "multichannel"))
            old = 1, mc = atoi(v) != 0;
        else if (!strcmp(line, "leave_mix"))
            leave = atoi(v) != 0;
        else if (!strcmp(line, "in")) {
            int p = (atoi(v) - 1) / 2; /* "1-2", "3-4" ... */
            in_pair = p >= 0 && p < RT_PAIRS ? p : 0;
        }
        else if (!strncmp(line, "rec", 3) && line[3] >= '1' && line[3] < '1' + RT_NREC && !line[4])
            rec[line[3] - '1'] = !strcmp(v, "same") ? -1 : (atoi(v) - 1) / 2;
        else
            for (int k = 0; k < RT_NSRC; k++)
                if (!strcmp(line, key[k]))
                    dest[k] = old_dest(v);
    }
    fclose(f);
    if (!old)
        return 0;
    route_default(&route_r);
    for (int v = 0; v < RT_NSRC; v++) {
        UarLane *L = &route_r.l[v];
        if (mc)
            L->out = (unsigned char)dest[v], L->keep = !leave;
        if (v < RT_NREC) {
            /* SAME: the pop-up's IN CH with it off; the SAMPLER IN pair with it on (1-2: MAIN IN, as it mostly is) */
            int p = rec[v] >= 0 ? rec[v] : mc && in_pair ? in_pair : -1;
            L->in = p < 0 ? UAR_IN_MAIN : p < RT_PAIRS ? (unsigned char)(UAR_IN_PAIR + p) : UAR_IN_MAIN;
        }
    }
    uar_page_fix(&route_page);
    return 1;
}

int route_load(const char *path)
{
    route_default(&route_r);
    if (load_old(path))
        return route_save(path), 1;
    return uar_load(&route_page, path) ? 1 : 0;
}

int route_save(const char *path) { return uar_save(&route_page, path); }

/* ------------------------------------------------------------- the samplers' pairs */

int route_rec_pair(int v, int in_pair)
{
    if (v < 0 || v >= RT_NREC)
        return 0;
    int in = route_r.l[v].in;
    if (in >= UAR_IN_PAIR && in < UAR_IN_CH)
        return in - UAR_IN_PAIR;
    if (in >= UAR_IN_CH && in < UAR_NIN)
        return (in - UAR_IN_CH) / 2;
    return in_pair > 0 ? in_pair : 0;
}

void route_rec_next(int v, int in_pair, int npairs)
{
    if (v < 0 || v >= RT_NREC)
        return;
    if (npairs < 1)
        npairs = 1;
    if (npairs > RT_PAIRS)
        npairs = RT_PAIRS;
    route_r.l[v].in = (unsigned char)(UAR_IN_PAIR + (route_rec_pair(v, in_pair) + 1) % npairs);
    route_r.l[v].mono = 0;
}

/* ------------------------------------------------------------- the audio thread's */

void route_out(const UarPlan *p, const int16_t *mix, const float *stems, float *out, int out_ch, int frames)
{
    if (out_ch <= 0 || frames <= 0)
        return;
    enum { BLK = 256 };
    float st[2 * BLK];
    for (int done = 0; done < frames; done += BLK) {
        int n = frames - done < BLK ? frames - done : BLK;
        float *o = out + (size_t)done * (size_t)out_ch;
        /* the mix: the same floats the stereo path made, s / 32768 */
        for (int i = 0; i < 2 * n; i++)
            st[i] = mix[2 * done + i] * (1.f / 32768.f);
        uar_put_main(p, o, out_ch, st, n);
        if (!stems || !p->any_own)
            continue;
        for (int v = 0; v < RT_NSRC; v++) {
            if (!p->l[v].own_n)
                continue;
            const float *s = stems + (size_t)done * STEM_W + 3 * v;
            if (p->l[v].own_n == 1) /* one channel: the stem's mono (uar_put takes (L + R) / 2) */
                for (int i = 0; i < n; i++)
                    st[2 * i] = st[2 * i + 1] = s[(size_t)i * STEM_W];
            else
                for (int i = 0; i < n; i++)
                    st[2 * i] = s[(size_t)i * STEM_W + 1], st[2 * i + 1] = s[(size_t)i * STEM_W + 2];
            uar_put_lane(p, v, o, out_ch, st, n);
        }
    }
}

unsigned route_leave(const UarPlan *p)
{
    unsigned m = 0;
    for (int v = 0; v < RT_NSRC; v++)
        if (p->l[v].own_n && !p->l[v].to_mix)
            m |= 1u << v;
    return m;
}

int route_in(const UarPlan *p, int v, const float *in, int in_ch, float *st, int frames)
{
    if (!uar_take_lane(p, v, in, in_ch, st, frames)) {
        memset(st, 0, sizeof(float) * 2 * (size_t)frames);
        return 0;
    }
    for (int i = 0; i < 2 * frames; i++)
        if (st[i] != st[i])
            st[i] = 0.f; /* (never a NaN into the sampler) */
    return 1;
}
