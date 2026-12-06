/* (mutable-seq) PLATE (G_RTYPE 3): Jon Dattorro's plate (Effect Design part 1, J. AES 1997), as Valley's Plateau
 * builds on it; my code from the paper. At half the rate (22.05 kHz, as HALL: his 29.8 kHz lengths scaled), the send
 * through PRE-DELAY (0 .. 186 ms) and four input diffusers (DIFFUSE their gain), into the tank: two halves, each a
 * drifting allpass (MOD: the drift's depth), a line, a low-pass (DAMP), the decay (SIZE), a second allpass, a second
 * line, each half fed the other's end. Left and right: his seven taps each. The tank's lines in the delay line's last
 * quarter (dly_buf from DLY_PLATE: the delay keeps 1.11 s while PLATE runs, fx.c), the pre-delay and the diffusers in
 * ROOM's own (rev_comb). Its stereo difference into rev_side, as HALL's. Included by fx.c after rev_spring */

enum { PL_PRE, PL_D1, PL_D2, PL_D3, PL_D4, PL_AA, PL_A1, PL_AA2, PL_A2, PL_AB, PL_B1, PL_AB2, PL_B2, PL_N };
static const uint16_t PL_LEN[PL_N] = {4096, 105, 79, 281, 205,          /* (rev_comb: 4766 of its 4937) */
                                      514, 3299, 1334, 2756, 689, 3124, 1968, 2343};   /* (dly_buf: 16027 of 16384) */
static struct {
    uint16_t w[PL_N];                    /* each line's next write */
    int32_t lpa, lpb, xp, mp, sp;        /* the halves' low-passes; the send's last sample, the last mid and side out */
    uint32_t ph;                         /* MOD's drift */
    int32_t l[HL_NC], r[HL_NC];
} pl;
static int16_t *pl_buf(uint32_t k)
{
    uint32_t i, at = 0;
    for (i = (k >= PL_AA ? PL_AA : 0u); i < k; i++)
        at += PL_LEN[i];
    return (k >= PL_AA ? dly_buf + DLY_PLATE : rev_comb) + at;
}
static inline uint32_t pl_back(uint32_t k, uint32_t n)   /* (the index of what line k took n samples ago) */
{
    uint32_t w = pl.w[k];
    return w >= n ? w - n : w + PL_LEN[k] - n;
}
static inline int32_t pl_tap(const int16_t *b, uint32_t k, uint32_t n) { return b[pl_back(k, n)]; }
static inline void pl_put(int16_t *b, uint32_t k, int32_t v)
{
    b[pl.w[k]] = (int16_t)clamp(v, -32768, 32767);
    pl.w[k] = (uint16_t)(pl.w[k] + 1u == PL_LEN[k] ? 0u : pl.w[k] + 1u);
}
/* an allpass of line k (its whole length; q8: shorter by that, Q8, between samples): x -> z + g u, u = x - g z */
static inline int32_t pl_ap(int16_t *b, uint32_t k, int32_t x, int32_t g, int32_t q8)
{
    int32_t z, u;
    if (q8) {
        uint32_t d = PL_LEN[k] - (uint32_t)(q8 >> 8);
        int32_t a = pl_tap(b, k, d), c = pl_tap(b, k, d + 1u);
        z = a + (((c - a) * (q8 & 255)) >> 8);
    } else
        z = b[pl.w[k]];
    u = clamp(x - mulq15(z, g), -32768, 32767);
    pl_put(b, k, u);
    return z + mulq15(u, g);
}

static __attribute__((noinline)) void rev_plate(const int32_t *rev_in, int32_t *out, uint32_t n)
{
    int16_t *bp = pl_buf(PL_PRE), *bd[4], *ba = pl_buf(PL_AA), *b1 = pl_buf(PL_A1), *ba2 = pl_buf(PL_AA2);
    int16_t *b2 = pl_buf(PL_A2), *bb = pl_buf(PL_AB), *bb1 = pl_buf(PL_B1), *bb2 = pl_buf(PL_AB2), *bbo = pl_buf(PL_B2);
    uint32_t i, k, pre = 1u + (uint32_t)clamp(FXG(G_RPRE), 0, 127) * 32u;
    int32_t dec = 9830 + clamp(FXG(G_RSIZE), 0, 127) * 173, dif = clamp(FXG(G_RDIFF), 0, 127);
    int32_t gi1 = dif * 193, gi2 = dif * 161, gd2 = clamp(dec + 4915, 8192, 16384);   /* (0.75, 0.625 at the top) */
    int32_t damp = clamp(FXG(G_RDAMP), 0, 127) * 219, md = clamp(FXG(G_RMOD), 0, 127), mp = pl.mp, sp = pl.sp;
    (void)n;
    for (k = 0; k < 4u; k++)
        bd[k] = pl_buf(PL_D1 + k);
    for (i = 0; i < HL_NC; i++) {
        int32_t x = (pl.xp + 2 * rev_in[2u * i] + rev_in[2u * i + 1u]) >> 2, ea, eb, a, b, qa, qb;
        pl.xp = rev_in[2u * i + 1u];
        x = mulq15(clamp(x, -262143, 262143), 2580);   /* (ROOM's, HALL's level) */
        pl_put(bp, PL_PRE, x);
        x = pl_tap(bp, PL_PRE, pre);
        x = pl_ap(bd[0], PL_D1, x, gi1, 0);
        x = pl_ap(bd[1], PL_D2, x, gi1, 0);
        x = pl_ap(bd[2], PL_D3, x, gi2, 0);
        x = pl_ap(bd[3], PL_D4, x, gi2, 0);
        ea = b2[pl.w[PL_A2]];                           /* (the halves' ends, about to be written over) */
        eb = bbo[pl.w[PL_B2]];
        pl.ph += 155833u;                               /* (MOD's drift: 0.8 Hz; the halves a quarter apart) */
        qa = ((osc_sine(pl.ph) * md) >> 11) + (8 << 8);
        qb = ((osc_sine(pl.ph + 0x40000000u) * md) >> 11) + (8 << 8);
        a = pl_ap(ba, PL_AA, x + mulq15(eb, dec), -22938, qa);   /* (his -0.7) */
        b = b1[pl.w[PL_A1]];
        pl_put(b1, PL_A1, a);
        pl.lpa = b + mulq15(pl.lpa - b, damp);
        a = pl_ap(ba2, PL_AA2, mulq15(pl.lpa, dec), gd2, 0);
        pl_put(b2, PL_A2, a);
        b = pl_ap(bb, PL_AB, x + mulq15(ea, dec), -22938, qb);
        a = bb1[pl.w[PL_B1]];
        pl_put(bb1, PL_B1, b);
        pl.lpb = a + mulq15(pl.lpb - a, damp);
        b = pl_ap(bb2, PL_AB2, mulq15(pl.lpb, dec), gd2, 0);
        pl_put(bbo, PL_B2, b);
        pl.l[i] = pl_tap(bb1, PL_B1, 197) + pl_tap(bb1, PL_B1, 2203) - pl_tap(bb2, PL_AB2, 1417) +
                  pl_tap(bbo, PL_B2, 1479) - pl_tap(b1, PL_A1, 1474) - pl_tap(ba2, PL_AA2, 139) - pl_tap(b2, PL_A2, 790);
        pl.r[i] = pl_tap(b1, PL_A1, 262) + pl_tap(b1, PL_A1, 2687) - pl_tap(ba2, PL_AA2, 910) +
                  pl_tap(b2, PL_A2, 1980) - pl_tap(bb1, PL_B1, 1564) - pl_tap(bb2, PL_AB2, 248) - pl_tap(bbo, PL_B2, 90);
    }
    for (i = 0; i < HL_NC; i++) {                       /* back to 44.1 kHz, between samples */
        int32_t mm = (pl.l[i] + pl.r[i]) * PL_OUT, ss = (pl.l[i] - pl.r[i]) * PL_OUT;
        out[2u * i] += (mp + mm) >> 1;
        out[2u * i + 1u] += mm;
        rev_side[2u * i] = (sp + ss) >> 1;
        rev_side[2u * i + 1u] = ss;
        mp = mm;
        sp = ss;
    }
    pl.mp = mp, pl.sp = sp;
    hl.side = 1;
}
static void pl_clear(void)                              /* (its lines, both places, and its state) */
{
    uint32_t i;
    for (i = 0; i < DLY_LEN - DLY_PLATE; i++)
        dly_buf[DLY_PLATE + i] = 0;
    for (i = 0; i < sizeof rev_comb / 2u; i++)
        rev_comb[i] = 0;
    memset(&pl, 0, sizeof pl);
}
