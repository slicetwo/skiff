/* SPDX-License-Identifier: GPL-3.0-only */
/* (mutable-seq) LFO B, C, D: three more LFOs a track, after Mutable Instruments' Tides (its ideas, none of its code).
 * Each is one slope: a rise then a fall (SLOPE: where the rise ends, ramp down .. triangle .. ramp up), the rise and the
 * fall bent by SHAPE (exponential .. linear .. sine .. logarithmic .. steps), then SMOOTH (below the middle a lowpass
 * whose corner follows the rate, so it rounds the same at any speed; above it a wavefolder).
 *
 * MODE: CYCLE runs free (bipolar); TRIG the same, from its start at every note-on of the track (LFO 1's TRIG NOTE). ONE-SHOT runs one cycle from every note-on of the track and rests at its end
 * (unipolar 0..+1: an envelope, its attack the rise, its decay the fall). RANDOM moves to a new value each cycle,
 * gliding there along SHAPE's curve (steps at its top: a jump, sample and hold); RND TRG the same, a new value from
 * every note-on.
 * SYNC: as LFO 2's (a note value of the tempo; RATE then does nothing). RATE: LFO's table. The matrix reaches each LFO's
 * RATE SHAPE SLOPE (mod.c MD_LX). Included in voice.c (its LFO_INC, div_samples); the state is mod.c's lfox[] */

/* SHAPE's five curves at u (Q15, 0..32767): 0 exponential, 1 linear, 2 sine (smoothstep), 3 logarithmic, 4 five steps */
static int32_t lfox_curve(int32_t u, uint32_t c)
{
    int32_t v;
    switch (c) {
    case 0:
        return (((u * u) >> 15) * u) >> 15;
    case 1:
        return u;
    case 2:
        v = (u * u) >> 15;
        return (v * ((98304 - 2 * u) >> 1)) >> 14;
    case 3:
        v = 32767 - u;
        return 32767 - ((((v * v) >> 15) * v) >> 15);
    default:
        return clamp(((u * 5) >> 15) * 8192, 0, 32767);
    }
}
static int32_t lfox_warp(int32_t u, int32_t shape)    /* SHAPE 0..127 between the curves (127: the steps alone) */
{
    uint32_t c;
    int32_t f, a, b;
    shape = clamp(shape, 0, 127);
    if (shape >= 127)
        return lfox_curve(u, 4);
    c = (uint32_t)shape >> 5;
    f = (shape & 31) << 10;
    a = lfox_curve(u, c);
    b = lfox_curve(u, c + 1u);
    return a + (((b - a) * f) >> 15);
}
/* the slope at phase ph: 0..32767 up to SLOPE's point, back down after it */
static int32_t lfox_tri(uint32_t ph, int32_t slope)
{
    uint32_t r = 512u + (uint32_t)clamp(slope, 0, 127) * 508u, p = ph >> 16;   /* (Q16: 512 .. 65028) */
    return p < r ? (int32_t)((p << 15) / r) : (int32_t)(((65536u - p) << 15) / (65536u - r));
}
/* SMOOTH above the middle: the wavefolder (x bipolar Q15; g 1..63: up to 4 x, folded back at the rails) */
static int32_t lfox_fold(int32_t x, int32_t g)
{
    x = (x * (32 + g * 96 / 63)) >> 5;
    while (x > 32767 || x < -32767)
        x = x > 0 ? 65534 - x : -65534 - x;
    return x;
}
/* SMOOTH below the middle: the lowpass coefficient (Q15) for n steps a cycle (the unit: blocks of inc a cycle of 2^32;
 * the graph: its points). SMOOTH 0: a time constant of half a cycle; 63: almost none */
static int32_t lfox_alpha_n(uint32_t n, int32_t smooth)
{
    uint32_t d = (uint32_t)(64 - clamp(smooth, 0, 63)) * n;
    return d ? (int32_t)clamp((int32_t)(4194304u / d), 1, 32767) : 32767;
}

/* LFO j's (0..2: B..D) value before SMOOTH at phase ph (bipolar Q15; RANDOM: from .. to) */
static int32_t lfox_raw(uint32_t mode, uint32_t ph, int32_t shape, int32_t slope, int32_t from, int32_t to)
{
    if (mode == LXM_RANDOM)
        return from + (((to - from) * lfox_warp((int32_t)(ph >> 17), shape)) >> 15);
    return 2 * lfox_warp(lfox_tri(ph, slope), shape) - 32767;
}

static uint32_t lfox_rng(lfox_t *l)
{
    uint32_t s = l->rs ? l->rs : 0x9E3779B9u ^ (uint32_t)(uintptr_t)l;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    l->rs = s;
    return s;
}

/* ((ms16) a block of track t's S&H clock (mod.c shx): its own RATE or SYNC; a new value each cycle, its own generator */
static void shx_tick(track_t *t)
{
    struct shx *s = &shx[(uint32_t)(t - trk) % NTRK];
    uint32_t old = s->ph, sync = (uint32_t)t->p[P_SHSYNC];
    int32_t was = shx_slew(t);                          /* (where the glide is: the next one starts there) */
    s->ph += sync ? lfo_sync_v(t, sync) : LFO_INC[t->p[P_SHRATE] & 127];
    if (s->ph < old) {
        uint32_t r = s->rs ? s->rs : 0x2545F491u ^ (uint32_t)(t - trk) * 0x9E3779B9u;
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        s->rs = r;
        s->prev = (int16_t)was;                         /* (from where the glide was: no jump if it had not ended) */
        s->cur = (int16_t)((int32_t)(r >> 16) - 32768);
    }
}

/* a block of track t's LFO B..D (track_render, on the track's own core) */
static __attribute__((noinline)) void lfox_tick(track_t *t)
{
    shx_tick(t);
    uint32_t i = (uint32_t)(t - trk) % NTRK, j, k;
    int32_t off[9] = {0};
    const int16_t *p = t->p;
    for (k = 0; k < NMSLOT; k++) {                      /* the matrix on their RATE SHAPE SLOPE: one pass */
        uint32_t d = (uint32_t)p[MSL(k, 1)];
        if (d >= MD_LX && d < MD_LX + 9u && p[MSL(k, 0)] && p[MSL(k, 2)])
            off[d - MD_LX] = 1;
    }
    for (k = 0; k < 9u; k++)
        if (off[k])
            off[k] = mod_dsum(t, MD_LX + k, 127);
    for (j = 0; j < 3u; j++) {
        lfox_t *l = &lfox[i][j];
        uint32_t mode = LXM_BASE((uint32_t)p[P_LX(j, LXF_MODE)] % LXM_N), sync = (uint32_t)p[P_LX(j, LXF_SYNC)], old = l->ph, inc;
        int32_t rate = clamp(p[P_LX(j, LXF_RATE)] + off[3u * j], 0, 127);
        int32_t shape = clamp(p[P_LX(j, LXF_SHAPE)] + off[3u * j + 1u], 0, 127);
        int32_t slope = clamp(p[P_LX(j, LXF_SLOPE)] + off[3u * j + 2u], 0, 127), sm = p[P_LX(j, LXF_SMOOTH)], x;
        inc = sync ? lfo_sync_v(t, sync) : LFO_INC[rate];
        if (mode != LXM_SHOT || l->run) {
            l->ph += inc;
            if (l->ph < old) {                          /* a cycle ended */
                if (mode == LXM_SHOT) {
                    l->run = 0;
                    l->ph = 0;
                }
                l->from = l->to;
                l->to = (int16_t)((int32_t)(lfox_rng(l) >> 16) - 32768);
            }
        }
        x = lfox_raw(mode, l->ph, shape, slope, l->from, l->to);
        if (sm < 64) {
            uint32_t n = inc ? 0xFFFFFFFFu / inc : 0xFFFFu;
            l->lp = (int16_t)(l->lp + (((x - l->lp) * lfox_alpha_n(n ? n : 1u, sm)) >> 15));
            x = l->lp;
        } else {
            l->lp = (int16_t)x;
            if (sm > 64)
                x = lfox_fold(x, sm - 64);
        }
        l->out = (int16_t)(mode == LXM_SHOT || p[P_XPOL(j)] ? (x + 32767) >> 1 : x);   /* ((ms14) UNI: 0..+1, as SHOT) */
    }
}

/* a note-on of track t: its ONE-SHOT LFOs run their cycle from the start; ((mutable-seq) TRIG ones restart theirs;
 * RND TRG ones head for a new value from where they are) */
static void lfox_note(track_t *t)
{
    uint32_t i = (uint32_t)(t - trk) % NTRK, j;
    for (j = 0; j < 3u; j++) {
        lfox_t *l = &lfox[i][j];
        int32_t m = t->p[P_LX(j, LXF_MODE)];
        if (m == LXM_SHOT || m == LXM_TRIG) {
            l->ph = 0;
            l->run = 1;
        } else if (m == LXM_RTRIG) {
            l->ph = 0;
            l->from = l->lp;
            l->to = (int16_t)((int32_t)(lfox_rng(l) >> 16) - 32768);
        }
    }
}
