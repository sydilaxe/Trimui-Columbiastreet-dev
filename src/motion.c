#include "motion.h"

#include <math.h>
#include <stdio.h>

static const char *const shape_names[NMSHAPE] = {"SINE",    "TRIANGLE", "RISE",  "FALL",   "SQUARE", "RANDOM", "DRIFT",
                                                "PATTERN", "BY BRK1", "BY BRK2", "BY BRK3",  "BY BRK4", "BY BASS"};
static const float rate_steps[NRATE_BEAT] = {64.f, 32.f, 16.f, 11.f, 8.f, 7.f, 5.f, 4.f, 3.f, 2.f, 4.f / 3.f, 1.f, 0.5f};
static const char *const rate_names[NRATE_BEAT] = {"4 BARS", "2 BARS", "1 BAR", "11/16", "1/2",   "7/16", "5/16",
                                                   "1/4",    "3/16",   "1/8",   "1/8T",  "1/16", "1/32"};
static const float rate_hz[NRATE - NRATE_BEAT] = {0.1f, 0.3f, 1.f, 3.f, 6.f, 12.f, 25.f};

const char *move_shape_name(int shape) { return shape_names[shape]; }

float move_release(const Mover *m) { return 0.02f * powf(2.f, 0.35f * (float)m->rate); }

void move_rate_name(const Mover *m, char *s, int n)
{
    if (m->shape >= SH_FOLLOW)
        snprintf(s, n, "%dms", (int)(1000.f * move_release(m) + 0.5f));
    else if (m->rate < NRATE_BEAT)
        snprintf(s, n, "%s", rate_names[m->rate]);
    else
        snprintf(s, n, "%gHz", rate_hz[m->rate - NRATE_BEAT]);
}

/* always the same number for the same seed and step: -1..1 */
static float numbered(unsigned seed, unsigned step)
{
    uint32_t h = (seed + 1u) * 0x9e3779b1u ^ step * 0x85ebca77u;
    h = (h ^ h >> 15) * 0x2c1b3c6du;
    h = (h ^ h >> 12) * 0x297a2d39u;
    h ^= h >> 15;
    return (float)(h >> 8) * (2.f / 16777215.f) - 1.f;
}

double move_cycles(const Mover *m, double steps, double seconds)
{
    return m->rate < NRATE_BEAT ? steps / rate_steps[m->rate] : seconds * rate_hz[m->rate - NRATE_BEAT];
}

int move_stepped(const Mover *m) { return m->shape == SH_SQUARE || m->shape == SH_RANDOM || m->shape == SH_PATTERN; }

float move_shape(const Mover *m, double cycles)
{
    double whole = floor(cycles + 1e-6); /* (a hit on the line belongs to what begins there) */
    float x = fmaxf(0.f, (float)(cycles - whole));
    unsigned n = (unsigned)(long long)whole;
    switch (m->shape) {
    case SH_SINE: return sinf(6.2831853f * x);
    case SH_TRIANGLE: return x < 0.25f ? 4.f * x : x < 0.75f ? 2.f - 4.f * x : 4.f * x - 4.f;
    case SH_RISE: return 2.f * x - 1.f;
    case SH_FALL: return 1.f - 2.f * x;
    case SH_SQUARE: return x < 0.5f ? 1.f : -1.f;
    case SH_RANDOM: return numbered(m->seed, n);
    case SH_DRIFT: {
        float a = numbered(m->seed, n), b = numbered(m->seed, n + 1u);
        return a + (b - a) * (0.5f - 0.5f * cosf(3.1415927f * x));
    }
    case SH_PATTERN: return numbered(m->seed, (unsigned)(x * 8.f + 1e-4f) & 7u);
    default: return 0.f;
    }
}
