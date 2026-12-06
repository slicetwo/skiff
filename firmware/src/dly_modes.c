/* (mutable-seq) the DELAY's MODEs of their own (G_DMODE TAPE .. MULTI), each in the one line (dly_buf: fx.dlen long,
 * 1.49 s; 1.11 s with PLATE on, which has the rest) at the full rate, mono in, the stereo ones' difference into sd. My
 * code; the ideas are the classic ones. TIME, FEEDBACK, COLOR (the feedback's low-pass), MIX as MONO's; A .. D each
 * MODE's own (params.c DLY_DESC; fxg: as the matrix moves them). Included by fx.c after dly_stereo.
 *   TAPE: the line read with a slow WOW and a quick FLUTTER of its length; DRIVE a soft saturation in the feedback,
 *     its gain at low levels 1 whatever DRIVE (louder echoes squashed, never grown: FEEDBACK as MONO's); AGE a darker
 *     loop, a little hiss under the echoes (none once they are gone).
 *   (SHIMMER and CLOUDS were here: too thin at this rate and size; gone, project.c PROJ_F_DM7.)
 *   REVERSE: the last TIME of the line played backwards, a TIME at a time, faded at its ends.
 *   DIFFUSE: each echo through four allpasses (their lines: the line's last 2048 samples), DIFFUSE their gain, MOD a
 *     drift of the first two: the echoes smear into a wash.
 *   MULTI: four taps up to TIME (PATTERN: where), the last fed back, SPREAD them across the stereo field. */

static struct {
    uint32_t ph[2];                      /* TAPE: WOW, FLUTTER; DIFFUSE: [0] the drift */
    int32_t lp2, sat, hev;               /* TAPE: AGE's low-pass; (ms12.1) its hiss's level: the loop's */
    uint32_t rs;                         /* the hiss's own generator (never the shared rng: renders) */
    uint32_t rc;                         /* REVERSE: where in its TIME */
    uint32_t rw0;                        /* REVERSE: where the line was as this TIME began */
    uint16_t api[4];                     /* DIFFUSE: the allpasses' write indices */
} dm;

static void dly_modes_reset(void)
{
    uint32_t rs = dm.rs;
    memset(&dm, 0, sizeof dm);
    dm.rs = rs;
    fx.dlq = 0;
}
static uint32_t dm_rng(void)
{
    uint32_t s = dm.rs ? dm.rs : 0x2545F491u;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    dm.rs = s;
    return s;
}
static inline uint32_t dwrap(int32_t i, uint32_t L) { return (uint32_t)(i < 0 ? i + (int32_t)L : i >= (int32_t)L ? i - (int32_t)L : i); }
/* the line q (Q8 samples) behind w, between samples */
static inline int32_t dget(uint32_t w, int32_t q, uint32_t L)
{
    int32_t b = q >> 8, f = q & 255;
    int32_t a = dly_buf[dwrap((int32_t)w - b, L)], c = dly_buf[dwrap((int32_t)w - b - 1, L)];
    return a + (((c - a) * f) >> 8);
}
/* the delay's length as read, Q8: dl, DLY TIME's modulation on it, gliding there (a step a block; tape-like) */
static int32_t dly_target(uint32_t dl)
{
    int32_t t = (int32_t)dl + (int32_t)dl * fx.tmod / 254;
    return clamp(t, 16, (int32_t)fx.dlen - 4) << 8;
}
static uint32_t dly_glide(uint32_t dl)                  /* (STEREO, PING; none: dl, as before) */
{
    int32_t t = dly_target(dl);
    if (!fx.tmod && !fx.dlq)
        return dl;
    if (!fx.dlq)
        fx.dlq = (int32_t)dl << 8;
    fx.dlq += (t - fx.dlq) / 16;
    if (fx.dlq - t < 256 && t - fx.dlq < 256) {
        fx.dlq = fx.tmod ? t : 0;                       /* (back where it was: as before) */
        return (uint32_t)t >> 8;
    }
    return (uint32_t)fx.dlq >> 8;
}
/* the glide a sample at a time (the modes reading between samples) */
static inline int32_t dly_step(int32_t t)
{
    fx.dlq += (t - fx.dlq) >> 12;
    return fx.dlq;
}

/* MONO with DLY TIME modulated: as dly_mono, the line read between samples as its length glides */
static __attribute__((noinline)) void dly_mono_mod(const int32_t *in, int32_t *wet, uint32_t n, int32_t fb, int32_t col,
                                                   int32_t dmix, uint32_t dl)
{
    uint32_t i, L = fx.dlen, w = fx.dly_w % L;
    int32_t t = dly_target(dl);
    if (!fx.dlq)
        fx.dlq = (int32_t)dl << 8;
    for (i = 0; i < n; i++) {
        int32_t x = dget(w, dly_step(t), L), f = dly_fbf(x, col);   /* ((ms12) DLY TONE's, or COLOR's as before) */
        dly_buf[w] = (int16_t)clamp((in[i] >> 1) + mulq15(f, fb), -32768, 32767);
        w = w + 1u == L ? 0u : w + 1u;
        wet[i] += mulq15(x << 1, dmix);
    }
    fx.dly_w = w;
    if (!fx.tmod && fx.dlq - t < 256 && t - fx.dlq < 256)
        fx.dlq = 0;                                     /* (back where it was: dly_mono's own loop again) */
}

/* a soft saturation (x, its drive g Q12, kc its make-down Q15: 2 / (3 g)): 1.5 v - 0.5 v^3 of v = x g, the rails at
 * 1, back down by kc so a quiet x comes out as it went in and a loud one squashed: never more than x */
static inline int32_t dm_sat(int32_t x, int32_t g, int32_t kc)
{
    int32_t v = clamp((x * g) >> 12, -32767, 32767), v3 = (((v * v) >> 15) * v) >> 15;
    return mulq15z((3 * v - v3) >> 1, kc);   /* ((ms12.1) towards 0: no offset held round the loop) */
}

static __attribute__((noinline)) void dly_tape(const int32_t *in, int32_t *wet, uint32_t n, int32_t fb, int32_t col,
                                               int32_t dmix)
{
    uint32_t i, L = fx.dlen, w = fx.dly_w % L;
    int32_t wow = clamp(FXG(G_DA), 0, 127), flut = clamp(FXG(G_DB), 0, 127);
    int32_t g = 4096 + clamp(FXG(G_DC), 0, 127) * 96, age = clamp(FXG(G_DD), 0, 127);
    int32_t kc = (int32_t)((2u << 27) / (3u * (uint32_t)g));   /* (Q15: 2 / (3 g / 4096)) */
    int32_t ka = 32767 - age * 200, t = dly_target(delay_samples());
    t = clamp(t, 40 << 8, ((int32_t)L - 48) << 8);      /* (room for the wow either way) */
    if (!fx.dlq)
        fx.dlq = t;
    for (i = 0; i < n; i++) {
        int32_t q, x, y, f;
        dm.ph[0] += 48695u;                             /* WOW 0.5 Hz, FLUTTER 6.3 Hz */
        dm.ph[1] += 613566u;
        q = dly_step(t) + ((osc_sine(dm.ph[0]) * wow) >> 9) + ((osc_sine(dm.ph[1]) * flut) >> 12) + (34 << 8);
        x = dget(w, q, L);
        f = dx.on ? dly_fbf(x, col) : (fx.dly_lp += mulq15z(x - fx.dly_lp, col));   /* ((ms12.1) COLOR towards 0 */
        dm.lp2 += mulq15z(f - dm.lp2, ka);              /* (AGE: darker each time round) */
        y = dm_sat(dm.lp2, g, kc);
        if (age) {                                      /* (its hiss: (ms12.1) only under what the loop carries, as a
                                                         * tape's is heard: none in an empty loop, none piling up) */
            int32_t a = dm.lp2 < 0 ? -dm.lp2 : dm.lp2;
            dm.hev += a > dm.hev ? (a - dm.hev) >> 4 : (a - dm.hev) >> 11;
            y += mulq15((((int32_t)(dm_rng() >> 23) - 256) * age) >> 8, clamp((dm.hev - 256) * 8, 0, 32767));   /* (below -42 dB none: it never holds itself up) */
        }
        dly_buf[w] = (int16_t)clamp((in[i] >> 1) + mulq15z(y, fb), -32768, 32767);
        w = w + 1u == L ? 0u : w + 1u;
        wet[i] += mulq15(x << 1, dmix);
    }
    fx.dly_w = w;
}

static __attribute__((noinline)) void dly_reverse(const int32_t *in, int32_t *wet, uint32_t n, int32_t fb, int32_t col,
                                                  int32_t dmix)
{
    uint32_t i, L = fx.dlen, w = fx.dly_w, ch = delay_samples(), fd;
    ch = ch > L / 2u - 2u ? L / 2u - 2u : ch;
    fd = ch / 4u > 512u ? 512u : ch / 4u + 1u;
    for (i = 0; i < n; i++) {
        int32_t x, g;
        if (dm.rc >= ch) {                              /* a TIME begins: the one before it, backwards */
            dm.rc = 0;
            dm.rw0 = w;
        }
        x = dly_buf[dwrap((int32_t)dm.rw0 - 1 - (int32_t)dm.rc, L)];
        g = dm.rc < fd ? (int32_t)(dm.rc * 32767u / fd) : ch - dm.rc < fd ? (int32_t)((ch - dm.rc) * 32767u / fd) : 32767;
        x = mulq15(x, g);
        dm.rc++;
        dly_buf[w] = (int16_t)clamp((in[i] >> 1) + mulq15(dly_fbf(x, col), fb), -32768, 32767);
        w = w + 1u == L ? 0u : w + 1u;
        wet[i] += mulq15(x << 1, dmix);
    }
    fx.dly_w = w;
}

#define DF_RES 2048u                                    /* DIFFUSE: the line's last samples, the allpasses' */
static const uint16_t DF_LEN[4] = {227, 175, 579, 426};   /* (Dattorro's 142 107 379 277 at 44.1 kHz, +16: the drift) */
static __attribute__((noinline)) void dly_diffuse(const int32_t *in, int32_t *wet, uint32_t n, int32_t fb, int32_t col,
                                                  int32_t dmix)
{
    uint32_t i, k, L = fx.dlen - DF_RES, w = fx.dly_w % L;
    int32_t g = clamp(FXG(G_DA), 0, 127) * 190, md = clamp(FXG(G_DB), 0, 127);   /* (0 .. 0.74) */
    int32_t t = clamp(dly_target(delay_samples()), 16 << 8, ((int32_t)L - 4) << 8);
    if (!fx.dlq)
        fx.dlq = t;
    for (i = 0; i < n; i++) {
        int32_t x = dget(w, dly_step(t), L), v;
        int16_t *a = dly_buf + L;
        v = dly_fbf(x, col);
        dm.ph[0] += 97391u;                             /* (MOD's drift: 1 Hz) */
        for (k = 0; k < 4u; k++) {                      /* v -> z + g u, u = v - g z: the allpass */
            uint32_t len = DF_LEN[k], wi = dm.api[k], ri;
            int32_t z, u, d = 0;
            if (k < 2u)
                d = ((osc_sine(dm.ph[0] + k * 0x40000000u) * md) >> 19) + 8;   /* (0 .. 16 samples short) */
            ri = wi >= len - 1u - (uint32_t)d ? wi - (len - 1u - (uint32_t)d) : wi + 1u + (uint32_t)d;
            z = a[ri];
            u = clamp(v - mulq15(z, g), -32768, 32767);
            a[wi] = (int16_t)u;
            v = z + mulq15(u, g);
            dm.api[k] = (uint16_t)(wi + 1u == len ? 0u : wi + 1u);
            a += len;
        }
        dly_buf[w] = (int16_t)clamp((in[i] >> 1) + mulq15(v, fb), -32768, 32767);
        w = w + 1u == L ? 0u : w + 1u;
        wet[i] += mulq15(clamp(v, -32768, 32767) << 1, dmix);
    }
    fx.dly_w = w;
}

static const uint8_t MT_AT[8][4] = {{64, 128, 192, 255}, {96, 192, 224, 255}, {85, 171, 213, 255}, {64, 149, 192, 255},
                                    {48, 64, 176, 255}, {128, 192, 224, 255}, {37, 110, 163, 255}, {160, 208, 240, 255}};
static const int16_t MT_G[4] = {14000, 18000, 23000, 32767}, MT_PAN[4] = {-32767, 32767, -16384, 16384};
static __attribute__((noinline)) void dly_multi(const int32_t *in, int32_t *wet, int32_t *sd, uint32_t n, int32_t fb,
                                                int32_t col, int32_t dmix)
{
    uint32_t i, k, L = fx.dlen, w = fx.dly_w, pat = (uint32_t)clamp(FXG(G_DA), 0, 7);
    int32_t spr = clamp(FXG(G_DB), 0, 127) * 258, t = dly_target(delay_samples());
    if (!fx.dlq)
        fx.dlq = t;
    for (i = 0; i < n; i++) {
        int32_t q = dly_step(t), m = 0, s = 0, x = 0;
        for (k = 0; k < 4u; k++) {
            int32_t y = dget(w, (int32_t)(((int64_t)q * (MT_AT[pat][k] + 1)) >> 8), L);
            m += mulq15(y, MT_G[k]);
            s += mulq15(mulq15(y, MT_G[k]), MT_PAN[k]);
            x = y;                                      /* (the last: TIME's) */
        }
        dly_buf[w] = (int16_t)clamp((in[i] >> 1) + mulq15(dly_fbf(x, col), fb), -32768, 32767);
        w = w + 1u == L ? 0u : w + 1u;
        wet[i] += mulq15(m, dmix);
        sd[i] += mulq15(mulq15(s, spr), dmix);
    }
    fx.dly_w = w;
}

/* the MODE running, its block (its return added to wet, a stereo one's difference to sd) */
static void dly_run(const int32_t *in, const int32_t *inr, int32_t *wet, int32_t *sd, uint32_t n, int32_t fb,
                    int32_t col, int32_t dmix)
{
    if (fx.dlen != DLY_LEN && fx.dlen != DLY_PLATE)     /* (a state zeroed outside: the full line) */
        fx.dlen = DLY_LEN;
    switch (fx.dmode) {
    case DM_MONO:
        dly_mono(in, wet, n, fb, col, dmix);
        break;
    case DM_STEREO:
    case DM_PING:
        dly_stereo(in, inr, wet, sd, fb, col, dmix);
        break;
    case DM_TAPE:
        dly_tape(in, wet, n, fb, col, dmix);
        break;
    case DM_REVERSE:
        dly_reverse(in, wet, n, fb, col, dmix);
        break;
    case DM_DIFFUSE:
        dly_diffuse(in, wet, n, fb, col, dmix);
        break;
    default:
        dly_multi(in, wet, sd, n, fb, col, dmix);
        break;
    }
}
