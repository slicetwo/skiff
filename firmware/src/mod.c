/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Modulation matrix: per track four slots, each SRC -> DST by AMT (-64..63), added to the fixed
 * routings (ENV DEST, LFO DEST). Runs in the audio ISR (fx.c mix_part, voice.c track_render).
 *
 * Sources, Q15:
 *   LFO   the track LFO with its FADE (as LFO DEST), bipolar
 *   ENV   the amp envelope of the voice (after the engine's own amp curve, as ENV DEST), 0..1
 *   VEL   the note-on velocity (before UNISON's level scaling), 0..1
 *   KEY   the note relative to C4, bipolar: +-64 semitones = +-1 (an octave = 0.19)
 *   RAND  a new random value per note-on (its own generator: the shared rng is not touched), bipolar
 *   MODW  MIDI CC1, AT channel aftertouch, EXPR CC11 of the track's channel (seq.c), 0..1; until a
 *         controller arrives (and after CC121 RESET ALL CONTROLLERS) MODW and AT are 0, EXPR 1
 *   S&H   ((Skiff 1.3, from Felucca 1.5's #132) a random value held for one cycle of the track LFO: the value LFO WAVE
 *         S&H steps through (voice.c lfo_rand, drawn as each cycle starts, whatever the WAVE), without the LFO's FADE,
 *         POL or DEPTH; bipolar, 0 until the LFO's first cycle ends. It follows RATE and SYNC
 *   SLEW  (1.3) S&H slewed: it glides linearly from the cycle before's value to this cycle's over the cycle (a smooth
 *         random line, one cycle behind S&H); bipolar. Both per track (one value for every voice)
 * Destinations:
 *   per voice (vmod_t, like the fixed routings):
 *     PITCH  AMT 63 at a full source = +-11.8 semitones (as LFO DEST PIT at 63; linear here, LFO DEST PIT squared
 *            since Skiff 1.3.2: voice.c lfo_pitch)
 *     CUT    m->cutoff, SHP m->shape: AMT 63 = +-63 steps (as ENV DEST); the sums are clamped to what
 *            the fixed routings can reach, so the engines see no new range
 *     AMP    a gain <= 1: AMT > 0 the source opens it (AMT 64: silent at 0, full at 1), AMT < 0 closes it
 *            (bipolar sources as 0..1, as LFO DEST AMP); several AMP slots multiply
 *   per track, once per block: PAN, DIST CHO DLY REV (the sends), RATE (LFO rate), VIB (LFO DEST PIT, the
 *     vibrato depth), E1..E8 (the engine's parameters P_E0..P_E7, named by the engine): AMT 64 at a full
 *     source = the parameter's whole range; the sum is clamped to its range
 *   DEPTH ((1.3, from Felucca's #132) per track): the track LFO's depth, a gain <= 1 on it as AMP is on the voice (AMT
 *     > 0 the source opens it, AMT < 0 closes it; several multiply): it scales the LFO wherever it goes, the LFO DEST
 *     routings and the matrix's LFO source (not S&H / SLEW). MODW -> DEPTH: a mod-wheel vibrato
 *   at a note ((1.3, from Felucca 1.5.6's Discussion #213) humanizing; read once per note-on / step):
 *   VEL   the note-on velocity: AMT 64 at a full source = +-127 (clamped to 1..127), before the note starts, so the
 *         voice, the engine and the matrix's own VEL source all take the new one; RAND is the note's own
 *   TIME  a sequencer step plays late: 0 .. 30 ms at AMT 64 of a full source (never past 7/16 of the step), added to
 *         its NUDGE (seq.c seq_enter). Bipolar sources as 0..1, AMT < 0 the other way round (as AMP); the step's VEL
 *         and its first note are VEL and KEY, RAND a new value per step. Late only; a ratcheted step plays on time
 *   Both cost nothing while no slot has them (mod_begin skips them)
 * A per-voice source on a per-block destination takes the latest note-on's value (VEL, KEY, RAND), ENV the
 * envelope of the latest note-on's voice (one block late, 0 when it has ended).
 *
 * Per-block destinations are modulated in place: mod_begin writes the modulated values into t->p for the
 * part's block (its render and its mix in fx.c mix_part) and mod_end puts the stored values back. Both run
 * in the audio ISR, so nothing outside it ever sees a modulated value (the UI, the editor, projects and
 * presets read and write t->p from the main loop, which the ISR preempts; TIMER5 only fills the MIDI rings),
 * and the engines read t->p as before. An engine reads its parameters in note_on (events_block) unmodulated.
 * Nothing active (every slot with SRC, DST or AMT at 0): no work, and the sound is bit-identical. */
enum { MS_OFF, MS_LFO, MS_ENV, MS_VEL, MS_KEY, MS_RAND, MS_MODW, MS_AT, MS_EXPR, MS_ENV2, MS_SH, MS_SLEW,
       MS_LFOB, MS_LFOC, MS_LFOD,   /* ((mutable-seq) LFO B, C, D: lfox.c) */
       MS_M1, MS_M8 = MS_M1 + 7,    /* ((mutable-seq) the MACROs, -1 .. +1 (0 at noon): mac_val) */
       MS_ENV3,                     /* ((mutable-seq) ENV 3: voice.c eg3_tick) */
       MS_N };   /* (append only) */
enum { MD_OFF, MD_PITCH, MD_CUT, MD_SHP, MD_AMP, MD_PAN, MD_DIST, MD_CHO, MD_DLY, MD_REV, MD_RATE, MD_VIB, MD_E1,
       MD_DEPTH = MD_E1 + 8, MD_VEL, MD_TIME, MD_G1, MD_LX = MD_G1 + 8, MD_INS = MD_LX + 9, MD_FX = MD_INS + 4, MD_MAC = MD_FX + 17, MD_GATE = MD_MAC + 8,
       MD_ENVP, MD_N = MD_ENVP + 12 };   /* ((ms15) ENVP: ENV 1..3's ATK DEC SUS REL, per block) */   /*
                                                         * ((mutable-seq) INS: the INSERT's A B C MIX, per block) */   /* ((mutable-seq) LX: LFO
                                                         * B, C, D's RATE SHAPE SLOPE, lfox.c lfox_tick) */   /* (append only: the stored values keep
                                                         * their meaning; (mutable-seq) G1..G8: mod_gen) */
_Static_assert(NELEM(N_MSRC) == MS_N && NELEM(N_MDST) == MD_N, "N_MSRC / N_MDST == MS_* / MD_*");
_Static_assert(P_M2SRC == P_M1SRC + 3 && P_M4AMT == P_M1SRC + 11 && P_M7SRC == P_M6SRC + 3 && P_M8AMT == P_M6SRC + 8,
               "matrix slots: 3 ids each (mod.c MSL)");
#define MS_VOICE(s) ((1u << (s)) & (1u << MS_ENV | 1u << MS_VEL | 1u << MS_KEY | 1u << MS_RAND | 1u << MS_ENV2 | 1u << MS_ENV3))   /* a
                                                                  * value per voice */
#define MS_BIPOLAR(s) ((s) == MS_LFO || (s) == MS_KEY || (s) == MS_RAND || ((s) >= MS_SH && (s) != MS_ENV3))
/* (#16) a UNI LFO is one-sided, as ENV; ((mutable-seq) so is a ONE-SHOT LFO B..D) */
#define MS_ONESIDED(t, s) (((s) == MS_LFO && (t)->p[P_LPOL]) || \
                           ((s) >= MS_LFOB && (s) <= MS_LFOD && ((t)->p[P_LX((s) - MS_LFOB, LXF_MODE)] == LXM_SHOT || \
                                                                 (t)->p[P_XPOL((s) - MS_LFOB)])))   /* ((ms14) or UNI) */
#define MD_ENGINE(d) ((d) >= MD_E1 && (d) < MD_E1 + 8)           /* E1..E8: P_E0..P_E7 */

/* ((mutable-seq, ms15) the order MOD's SOURCE and DEST knobs step through (the stored values keep their meaning).
 * Sources: the LFOs, the envelopes, the random ones, the MACROs, the player's. Destinations: PITCH, the engine's (its
 * EDIT page, CUT SHP), the voice's level and pan, the track's FX (the sends, the INSERT), the global FX, the
 * sequencer's (VEL TIME GATE, the generator's G1..G8), the LFOs', the envelopes', the MACROs */
static const uint8_t MSRC_ORDER[MS_N] = {
    MS_OFF, MS_LFO, MS_LFOB, MS_LFOC, MS_LFOD, MS_ENV, MS_ENV2, MS_ENV3, MS_SLEW, MS_RAND, MS_SH,
    MS_M1, MS_M1 + 1, MS_M1 + 2, MS_M1 + 3, MS_M1 + 4, MS_M1 + 5, MS_M1 + 6, MS_M1 + 7,
    MS_KEY, MS_VEL, MS_MODW, MS_AT, MS_EXPR};
#define MDO8(b) (b), (b) + 1, (b) + 2, (b) + 3, (b) + 4, (b) + 5, (b) + 6, (b) + 7
static const uint8_t MDST_ORDER[] = {
    MD_OFF, MD_PITCH, MDO8(MD_E1), MD_CUT, MD_SHP, MD_AMP, MD_PAN,
    MD_DIST, MD_CHO, MD_DLY, MD_REV, MD_INS, MD_INS + 1, MD_INS + 2, MD_INS + 3,
    MDO8(MD_FX), MDO8(MD_FX + 8), MD_FX + 16,
    MD_VEL, MD_TIME, MD_GATE, MDO8(MD_G1),
    MD_RATE, MD_VIB, MD_DEPTH, MDO8(MD_LX), MD_LX + 8,
    MDO8(MD_ENVP), MD_ENVP + 8, MD_ENVP + 9, MD_ENVP + 10, MD_ENVP + 11,
    MDO8(MD_MAC)};
#undef MDO8
_Static_assert(NELEM(MDST_ORDER) == MD_N, "MDST_ORDER: every destination once");
/* the value steps places on from v in order o (n long), stopping at its ends */
static int32_t mod_order_step(const uint8_t *o, uint32_t n, int32_t v, int32_t steps)
{
    int32_t r = 0;
    while ((uint32_t)r < n && o[r] != v)
        r++;
    if ((uint32_t)r == n)
        r = 0;
    return o[clamp(r + steps, 0, (int32_t)n - 1)];
}
#define MD_BLOCK(d) ((d) < MD_DEPTH || ((d) >= MD_INS && (d) < MD_INS + 4u) || (d) >= MD_ENVP)   /* (set into t->p for
                                                         * the block; (ms15) the envelopes' too: voice.c reads them each tick) */
/* (mutable-seq) FX: the delay's, the reverb's, the chorus's globals, every track's slots on them summed (mod_fx; fx.c
 * fx_mod): DLY TIME (the delay's length, -/+ half), then each one's G_ (0xFF: TIME's) */
#define MD_NFX 17u
static const uint8_t FXD_G[MD_NFX] = {0xFF, G_DFDBK, G_DCOLOR, G_DMIX, G_DA, G_DB, G_DC, G_DD, G_DREV, G_DCHO,
                                      G_RSIZE, G_RDAMP, G_RDIFF, G_RMOD, G_CRATE, G_CDEPTH, G_CFDBK};
_Static_assert(MD_MAC == MD_FX + MD_NFX, "a DST a FX global");
_Static_assert(P_IB == P_IA + 1 && P_IC == P_IA + 2 && P_IMIX == P_IA + 3, "the INSERT's A B C MIX in a row");

/* the track parameter of a per-block destination */
static uint32_t mod_param(uint32_t d)
{
    static const uint8_t ID[MD_E1] = {[MD_PAN] = P_PAN, [MD_DIST] = P_DIST, [MD_CHO] = P_CHOR, [MD_DLY] = P_DLY,
                                      [MD_REV] = P_REV, [MD_RATE] = P_LRATE, [MD_VIB] = P_LD_PIT};
    static const uint8_t EP[12] = {P_ATK, P_DEC, P_SUS, P_REL, P_EG2_ATK, P_EG2_DEC, P_EG2_SUS, P_EG2_REL,
                                   P_EG3_ATK, P_EG3_DEC, P_EG3_SUS, P_EG3_REL};   /* ((ms15) MD_ENVP) */
    return MD_ENGINE(d) ? P_E0 + d - MD_E1 : d >= MD_ENVP ? EP[d - MD_ENVP] : d >= MD_INS ? P_IA + d - MD_INS : ID[d];
}

typedef struct {                 /* a track's, while mix_part renders it ((Skiff 1.3) one per track: two cores render at once,
                                  * fx.c mix_block; one core: one for all, as up to 1.2) */
    uint8_t on;                  /* a slot is active: track_render calls mod_voice */
    uint8_t env2;                /* (Skiff phase 9) a slot's source is ENV2: track_render ticks it (voice.c env2_tick);
                                  * ((mutable-seq) bit 1: ENV3, eg3_tick) */
    uint8_t amp;                 /* an AMP slot: the voice gain applies */
    uint8_t nv, nk;              /* voice terms, per-block parameters held */
    int32_t pit, cut, shp, gain; /* per voice, from the per-track sources (gain Q15) */
    int32_t ldep;                /* (1.3) DEPTH: the track LFO's gain (Q15; 32767 = none, track_render leaves it alone) */
    uint8_t vsrc[NMSLOT], vdst[NMSLOT];
    int8_t vamt[NMSLOT];
    uint8_t kid[NMSLOT];         /* per-block: the parameter, its stored value */
    int16_t keep[NMSLOT];
} modw_t;
#if FELUCCA_CPU2
static modw_t mod_w[NTRK];
#define MOD(t) (mod_w[C1_PI(t)])
#else
static modw_t mod;
#define MOD(t) mod
#endif
#define MOD_W_CLEAR() memset(&MOD(&trk[0]), 0, C1_NP * sizeof(modw_t))   /* (the host tests: every track's) */

static uint32_t mod_seed = 0x2545F491u;
static int16_t mod_rand(void)    /* RAND of a note-on: xorshift32, bipolar */
{
    mod_seed ^= mod_seed << 13;
    mod_seed ^= mod_seed >> 17;
    mod_seed ^= mod_seed << 5;
    return (int16_t)(mod_seed >> 16);
}

static int32_t mod_key(uint32_t note) { return clamp(((int32_t)note - 60) * 512, -32767, 32767); }

/* (mutable-seq) LFO B, C, D's state (lfox.c, ticked in track_render on the track's own core; .bss, not the pool): its
 * phase, own generator (never the shared rng: the golden renders), the value the matrix reads (Q15, bipolar; ONE-SHOT
 * 0..32767), SMOOTH's lowpass, RANDOM's cycle from .. to, ONE-SHOT running */
typedef struct {
    uint32_t ph, rs;
    int16_t out, lp, from, to;
    uint8_t run, pad[3];
} lfox_t;
static lfox_t lfox[NTRK][3];
/* (mutable-seq) the 8 MACROs as this block plays them (mod_macros): G_M1.. with every track's slots on MACRO 1..8 (the
 * values of the block before: a MACRO on itself drifts, no loop), 0 .. 127 */
static int16_t mac_val[8];

/* (1.3) S&H: the value of the LFO's cycle (voice.c lfo_rand; 0 before its first one ends), bipolar (LFO 1's S&H wave) */
static int32_t mod_sh(const track_t *t) { return t->lfo_rnd ? (int32_t)(t->lfo_rnd >> 16) - 32768 : 0; }
/* ((ms16) the S&H and SLEW sources: a clock of their own, the S&H page's RATE or SYNC (lfox.c shx_tick): S&H a new
 * random value each tick of it, SLEW gliding from the one before to it over SLEW of the cycle (0: a step, as S&H;
 * 127: the whole cycle, as before) */
static struct shx {
    uint32_t ph, rs;
    int16_t prev, cur;
} shx[NTRK];
static int32_t shx_slew(const track_t *t)
{
    const struct shx *s = &shx[(uint32_t)(t - trk) % NTRK];
    uint32_t sl = (uint32_t)clamp(t->p[P_SHSLEW], 0, 127), g;
    if (!sl)
        return s->cur;
    g = ((s->ph >> 16) * 127u) / sl;                    /* (the glide's part done, Q16) */
    if (g > 65535u)
        g = 65535u;
    return s->prev + (((int32_t)(s->cur - s->prev) * (int32_t)g) >> 16);
}

/* source s of the track: the per-track ones, the per-voice ones of the latest note-on */
static int32_t mod_tsrc(const track_t *t, uint32_t s, int32_t lfo)
{
    switch (s) {
    case MS_SH:                                         /* ((ms16) the S&H page's clock) */
        return shx[(uint32_t)(t - trk) % NTRK].cur;
    case MS_SLEW:                                       /* (1.3) the cycle before's value .. this one's, ((ms16) over SLEW;
                                                         * in flash: AUDIO_FAR, from the ISR's RAM code) */
        return AUDIO_FAR(shx_slew)(t);
    case MS_LFO:
        return lfo;
    case MS_LFOB:
    case MS_LFOC:
    case MS_LFOD:
        return lfox[(uint32_t)(t - trk) % NTRK][s - MS_LFOB].out;
    case MS_M1: case MS_M1 + 1: case MS_M1 + 2: case MS_M1 + 3:
    case MS_M1 + 4: case MS_M1 + 5: case MS_M1 + 6: case MS_M8:
        return mac_val[s - MS_M1] * 520;                 /* (-63..63: about -1..+1) */
    case MS_ENV:
        return t->m_env;
    case MS_VEL:
        return t->m_vel * 258;
    case MS_KEY:
        return mod_key(t->m_key);
    case MS_RAND:
        return t->m_rnd;
    case MS_ENV2:                                       /* ((Skiff phase 9) the latest note's ENV 2) */
        return t->m_env2;
    case MS_ENV3:                                       /* ((mutable-seq) .. its ENV 3) */
        return t->m_env3;
    case MS_MODW:
        return t->mw * 258;
    case MS_AT:
        return t->at * 258;
    default:
        return (127 - t->ex_off) * 258;
    }
}

/* (mutable-seq) G1..G8: the generator's value id (its block's first 8: MARBLES' SPREAD .. T BIAS, GRIDS' MAP X .. HAT,
 * EUCLID's lanes' HITS) as a step reads it (gen.c), with every slot routed to it: the source now (the track's: its
 * latest note's ENV VEL KEY RAND ENV2; a UNI LFO one-sided), AMT 64 the whole range lo..hi, as a per-block destination.
 * The sequencer runs outside mod_begin .. mod_end, so the generator asks here; any other id: its stored value */
static int32_t mod_dsum(const track_t *t, uint32_t dst, int32_t range)   /* ((mutable-seq) every slot on dst: the offset,
                                                         * AMT 64 = range (G1..G8, LFO B..D's LX) */
{
    const int16_t *p = t->p;
    int32_t off = 0;
    uint32_t k;
    for (k = 0; k < NMSLOT; k++) {
        uint32_t s = (uint32_t)p[MSL(k, 0)], d = (uint32_t)p[MSL(k, 1)];
        int32_t a = p[MSL(k, 2)], x;
        if (d != dst || !s || !a || s >= MS_N)
            continue;
        x = mod_tsrc(t, s, mulq15(t->lfo_val, t->lfo_fade));   /* (a UNI LFO: 0..+1 already, voice.c) */
        off += (((x * a) >> 6) * range) >> 15;
    }
    return off;
}
/* (mutable-seq) every track's slots on the FX (MD_FX ..): their offsets into off[MD_NFX] (AMT 64: the global's whole
 * range; DLY TIME's 127, fx.c fx_mod). 0: none */
/* (mutable-seq) the MACROs for this block (fx.c, before the tracks): each set value with every track's slots on its
 * MACRO n (AMT 64: the whole 0 .. 127); the sources as the block before left them */
static void mod_macros(void)
{
    int32_t off[8] = {0};
    uint32_t t, k;
    for (t = 0; t < NTRK; t++) {
        const track_t *tr = &trk[t];
        const int16_t *p = tr->p;
        for (k = 0; k < NMSLOT; k++) {
            uint32_t s = (uint32_t)p[MSL(k, 0)], d = (uint32_t)p[MSL(k, 1)];
            int32_t a = p[MSL(k, 2)];
            if (d < MD_MAC || d >= MD_MAC + 8u || !s || !a || s >= MS_N)
                continue;
            off[d - MD_MAC] += (((mod_tsrc(tr, s, mulq15(tr->lfo_val, tr->lfo_fade)) * a) >> 6) * 127) >> 15;
        }
    }
    for (k = 0; k < 8u; k++)
        mac_val[k] = (int16_t)clamp(song.g[G_M1 + k] + off[k], -63, 63);
}
/* how many slots, every track's, take MACRO k (0..7) as their source (the MACRO pages) */
static uint32_t mac_routes(uint32_t m)
{
    uint32_t t, k, n = 0;
    for (t = 0; t < NTRK; t++)
        for (k = 0; k < NMSLOT; k++)
            n += trk[t].p[MSL(k, 0)] == (int16_t)(MS_M1 + m) && trk[t].p[MSL(k, 1)] && trk[t].p[MSL(k, 2)];
    return n;
}
static int mod_fx(int32_t *off)
{
    uint32_t t, k;
    int any = 0;
    for (k = 0; k < MD_NFX; k++)
        off[k] = 0;
    for (t = 0; t < NTRK; t++) {
        const track_t *tr = &trk[t];
        const int16_t *p = tr->p;
        for (k = 0; k < NMSLOT; k++) {
            uint32_t s = (uint32_t)p[MSL(k, 0)], d = (uint32_t)p[MSL(k, 1)], g;
            int32_t a = p[MSL(k, 2)], x, r;
            if (d < MD_FX || d >= MD_FX + MD_NFX || !s || !a || s >= MS_N)   /* ((mutable-seq) the FX alone: the MACROs
                                                         * and GATE after them are not (ms8..11 read past FXD_G there) */
                continue;
            g = FXD_G[d - MD_FX];
            r = g == 0xFFu || (g >= G_DA && g <= G_DD) ? 127 : GP[g].max - GP[g].min;
            x = mod_tsrc(tr, s, mulq15(tr->lfo_val, tr->lfo_fade));
            off[d - MD_FX] += (((x * a) >> 6) * r) >> 15;
            any = 1;
        }
    }
    return any;
}
static int32_t mod_gen(const track_t *t, uint32_t id, int32_t lo, int32_t hi)
{
    int32_t v = t->p[id];
    if (id < P_G0 || id >= P_G0 + 8u)
        return clamp(v, lo, hi);
    return clamp(v + mod_dsum(t, MD_G1 + id - P_G0, hi - lo), lo, hi);
}

/* AMP: the gain (Q15, 0..32767) of source x (bipolar: as 0..1) at amount a */
static AUDIO_RAM int32_t mod_gain(uint32_t s, int32_t x, int32_t a)
{
    int32_t u = MS_BIPOLAR(s) ? (x + 32768) >> 1 : x;
    return clamp(32767 - (a > 0 ? ((32767 - u) * a) >> 6 : (u * -a) >> 6), 0, 32767);
}

/* a per-voice destination d by source value x, amount a */
static void mod_voice_add(uint32_t s, uint32_t d, int32_t x, int32_t a, int32_t *pit, int32_t *cut, int32_t *shp,
                          int32_t *gain)
{
    if (d == MD_PITCH)
        *pit += (x * a * 3) >> 15;
    else if (d == MD_CUT)
        *cut += (x * a) >> 7;
    else if (d == MD_SHP)
        *shp += (x * a) >> 7;
    else
        *gain = mulq15(*gain, mod_gain(s, x, a));
}

/* (1.3) DEPTH: the track LFO's gain (Q15) from the DEPTH slots, 32767 = none (lfo: the LFO unscaled; a per-voice
 * source takes the latest note's value, as on the other per-block destinations) */
static __attribute__((noinline)) int32_t mod_depth(const track_t *t, int32_t lfo)
{
    const int16_t *p = t->p;
    int32_t g = 32767;
    uint32_t k;
    for (k = 0; k < NMSLOT; k++) {
        uint32_t s = (uint32_t)p[MSL(k, 0)];
        if (p[MSL(k, 1)] == MD_DEPTH && p[MSL(k, 2)] && s && s < MS_N)
            g = mulq15(g, AUDIO_FAR(mod_gain)(MS_ONESIDED(t, s) ? MS_ENV : s, mod_tsrc(t, s, lfo), p[MSL(k, 2)]));
    }
    return g;
}

/* before a part's block (fx.c mix_part): the per-track offsets, the per-block destinations into t->p.
 * 0 = no slot active (then nothing changed) */
static __attribute__((noinline)) AUDIO_RAM int mod_begin(track_t *t)
{
    modw_t *mw = &MOD(t);
    const int16_t *p = t->p;
    int32_t lfo, off[NMSLOT];
    uint32_t k, j;
    mw->on = 0;
    for (k = 0; k < NMSLOT; k++)                        /* ((1.3) VEL and TIME: at the notes, not here) */
        if (p[MSL(k, 0)] && p[MSL(k, 1)] && p[MSL(k, 2)] && (p[MSL(k, 1)] < MD_VEL ||   /* ((mutable-seq) and the */
                                                              (p[MSL(k, 1)] >= MD_INS && p[MSL(k, 1)] < MD_FX) ||   /* INSERT's, */
                                                              (p[MSL(k, 1)] >= MD_ENVP && p[MSL(k, 1)] < MD_N)))   /* (ms15) the
                                                                                                * envelopes') */
            break;
    if (k == NMSLOT)
        return 0;
    lfo = mulq15(t->lfo_val, t->lfo_fade);              /* (the LFO of the block before: track_render ticks it) */
    mw->on = 1;
    mw->amp = 0;
    for (j = 0, mw->env2 = 0; j < NMSLOT; j++)           /* (a slot off too: a tick for nothing, the loop below as it
                                                         * was) */
        mw->env2 |= (uint8_t)((p[MSL(j, 0)] == MS_ENV2) | (p[MSL(j, 0)] == MS_ENV3) << 1);
    mw->nv = mw->nk = 0;
    mw->pit = mw->cut = mw->shp = 0;
    mw->gain = 32767;
    mw->ldep = AUDIO_FAR(mod_depth)(t, lfo);            /* ((1.3) DEPTH first: the other slots see the LFO it leaves;
                                                         * (2.5) XIP, from RAM) */
    if (mw->ldep < 32767)
        lfo = mulq15(lfo, mw->ldep);
    for (; k < NMSLOT; k++) {
        uint32_t s = (uint32_t)p[MSL(k, 0)], d = (uint32_t)p[MSL(k, 1)];
        int32_t a = p[MSL(k, 2)], x;
        if (!s || !d || !a || s >= MS_N || d >= MD_N || !MD_BLOCK(d))
            continue;
        if (d <= MD_AMP) {                              /* per voice */
            mw->amp |= d == MD_AMP;
            if (MS_VOICE(s)) {
                mw->vsrc[mw->nv] = (uint8_t)s;
                mw->vdst[mw->nv] = (uint8_t)d;
                mw->vamt[mw->nv++] = (int8_t)a;
            } else {
                mod_voice_add(MS_ONESIDED(t, s) ? MS_ENV : s, d, mod_tsrc(t, s, lfo), a, &mw->pit, &mw->cut,
                              &mw->shp, &mw->gain);   /* ((#16) a UNI LFO is one-sided, as ENV) */
            }
            continue;
        }
        {                                               /* per block: AMT 64 = the whole range */
            uint32_t id = mod_param(d);
            const param_desc_t *pd = id >= P_E0 ? &ENGINES[t->engine]->edit[id - P_E0] : &TP[id];
            x = mod_tsrc(t, s, lfo);
            for (j = 0; j < mw->nk && mw->kid[j] != id; j++)
                ;
            if (j == mw->nk) {
                mw->kid[j] = (uint8_t)id;
                mw->keep[j] = p[id];
                off[j] = 0;
                mw->nk++;
            }
            off[j] += (((x * a) >> 6) * (pd->max - pd->min)) >> 15;
        }
    }
    for (j = 0; j < mw->nk; j++) {
        uint32_t id = mw->kid[j];
        const param_desc_t *pd = id >= P_E0 ? &ENGINES[t->engine]->edit[id - P_E0] : &TP[id];
        t->p[id] = (int16_t)clamp(mw->keep[j] + off[j], pd->min, pd->max);
    }
    return 1;
}

/* after the part's block (when mw->on): the stored values back */
static __attribute__((noinline)) AUDIO_RAM void mod_end(track_t *t)
{
    modw_t *mw = &MOD(t);
    uint32_t j;
    for (j = 0; j < mw->nk; j++)
        t->p[mw->kid[j]] = mw->keep[j];
    mw->on = 0;
}

/* a voice's modulation (voice.c track_render, when mw->on), onto its vmod_t m as track_render made it:
 * pitch (the increment again, with the fine factor fine as there), cutoff and shape (clamped to what the
 * fixed routings can reach), the amplitude (and v->env_out, the next block's start). env: its envelope */
static __attribute__((noinline)) AUDIO_RAM void mod_voice(track_t *t, voice_t *v, vmod_t *m, int32_t fine)
{
    const modw_t *mw = &MOD(t);
    int32_t pit = mw->pit, cut = mw->cut, shp = mw->shp, gain = mw->gain, env = m->envq15;
    uint32_t k;
    if (v == &t->v[t->m_vi]) {
        t->m_env = env;                                 /* ENV of the latest note, for per-block destinations */
        t->m_env2 = v->env2 >> 9;                       /* ((Skiff phase 9) its ENV 2 too) */
        t->m_env3 = v->env3 >> 9;                       /* ((mutable-seq) and ENV 3) */
    }
    for (k = 0; k < mw->nv; k++) {
        uint32_t s = mw->vsrc[k];
        int32_t x = s == MS_ENV ? env : s == MS_VEL ? v->mvel * 258 : s == MS_KEY ? mod_key(v->note) :
                    s == MS_ENV2 ? v->env2 >> 9 : s == MS_ENV3 ? v->env3 >> 9 : v->mrnd;
        mod_voice_add(s, mw->vdst[k], x, mw->vamt[k], &pit, &cut, &shp, &gain);
    }
    if (pit) {
        m->pitch16 = clamp(m->pitch16 + pit, 0, 2047);
        m->inc = pitch_inc(m->pitch16);
        if (fine)
            m->inc += (uint32_t)((int32_t)(m->inc >> 12) * fine);
    }
    m->cutoff = clamp(m->cutoff + cut, -150 * 256, 150 * 256);
    m->shape = clamp(m->shape + shp, -62 * 256, 190 * 256);
    if (mw->amp) {
        m->amp1 = mulq15(m->amp1, gain);
        v->env_out = m->amp1;
    }
}

/* (1.3) a slot on destination d (VEL, TIME) is active (not inlined: its loop stays off the ISRs' own) */
static __attribute__((noinline)) int mod_has(const track_t *t, uint32_t d)
{
    const int16_t *p = t->p;
    uint32_t k;
    for (k = 0; k < NMSLOT; k++)
        if (p[MSL(k, 1)] == (int16_t)d && p[MSL(k, 2)] && p[MSL(k, 0)] > 0 &&
            p[MSL(k, 0)] < MS_N)
            return 1;
    return 0;
}

/* (1.3) the slots on destination d (VEL, TIME) at a note of velocity vel, RAND rnd: VEL its offset (AMT 64 at a full
 * source = 127), TIME its share of the longest delay (Q15, 0..; bipolar sources as 0..1, AMT < 0 inverted, as AMP).
 * The per-track sources as now (the LFO with its FADE and DEPTH), ENV the latest note's */
static __attribute__((noinline)) int32_t mod_at_note(const track_t *t, uint32_t d, uint32_t note, uint32_t vel,
                                                     int32_t rnd)
{
    const int16_t *p = t->p;
    int32_t sum = 0, lfo = mulq15(t->lfo_val, t->lfo_fade), g = mod_depth(t, lfo);
    uint32_t k;
    if (g < 32767)
        lfo = mulq15(lfo, g);
    for (k = 0; k < NMSLOT; k++) {
        uint32_t s = (uint32_t)p[MSL(k, 0)];
        int32_t a = p[MSL(k, 2)], x;
        if (p[MSL(k, 1)] != (int16_t)d || !a || !s || s >= MS_N)
            continue;
        x = s == MS_VEL ? (int32_t)vel * 258 : s == MS_KEY ? mod_key(note) : s == MS_RAND ? rnd : mod_tsrc(t, s, lfo);
        if (d == MD_VEL) {
            sum += (((x * a) >> 6) * 127) >> 15;
        } else {
            int32_t u = MS_BIPOLAR(s) && !MS_ONESIDED(t, s) ? (x + 32768) >> 1 : x;
            u = clamp(u, 0, 32767);
            sum += a > 0 ? (u * a) >> 6 : ((32767 - u) * -a) >> 6;
        }
    }
    return sum;
}

/* a note-on of track t (voice.c trk_note_on): the per-voice sources of the latest note; the velocity it plays at
 * ((1.3) the matrix's VEL, when a slot has it) */
static uint32_t mod_note(track_t *t, uint32_t note, uint32_t vel)
{
    int16_t r = mod_rand();
    if (mod_has(t, MD_VEL))
        vel = (uint32_t)clamp((int32_t)vel + mod_at_note(t, MD_VEL, note, vel, r), 1, 127);
    t->m_vel = (uint8_t)vel;
    t->m_key = (uint8_t)note;
    t->m_rnd = r;
    return vel;
}

/* (1.3) TIME on a step of velocity vel, its first note: how late it plays, in samples (0: on time). At most 30 ms,
 * and 7/16 of the step (cur: its samples) */
#define MOD_TIME_MAX ((uint32_t)FS * 30u / 1000u)
static __attribute__((noinline)) uint32_t mod_time(track_t *t, uint32_t note, uint32_t vel, uint32_t cur)
{
    uint32_t mx = cur * 7u / 16u, d;
    int32_t q;
    if (!mod_has(t, MD_TIME))
        return 0;
    q = clamp(mod_at_note(t, MD_TIME, note, vel, mod_rand()), 0, 32767);
    d = ((uint32_t)q * MOD_TIME_MAX) >> 15;
    return d < mx ? d : mx;
}

/* (mutable-seq) GATE (MD_GATE): the track's GATE id (P_SGATE, P_AGATE) with every slot on it (AMT 64: its whole range;
 * the sources as the last block left them; a voice's own, ENV VEL KEY RAND ENV2/3, as the latest note's); 1 .. 127 */
static __attribute__((noinline)) uint32_t mod_gate(track_t *t, uint32_t id)
{
    if (!mod_has(t, MD_GATE))
        return (uint32_t)t->p[id];
    return (uint32_t)clamp(t->p[id] + mod_dsum(t, MD_GATE, 127), 1, 127);
}

/* a MIDI controller for track t (seq.c events_block): CC1 / CC11 / channel aftertouch; CC121 resets them */
static __attribute__((noinline)) void mod_midi(track_t *t, uint32_t st, uint32_t d1, uint32_t d2)
{
    if (st == 0xD0u) {
        t->at = (uint8_t)d1;
    } else if (st == 0xB0u) {
        if (d1 == 1u)
            t->mw = (uint8_t)d2;
        else if (d1 == 11u)
            t->ex_off = (uint8_t)(127u - d2);
        else if (d1 == 121u)
            t->mw = t->at = t->ex_off = 0;
    }
}

/* the name of destination value v for track t (UI, <= 5 characters): E1..E8 by the engine's labels (of the
 * engine the UI shows), "E5" for a parameter the engine does not use */
static const char *mod_dst_name(const track_t *t, int32_t v)
{
    v = clamp(v, 0, MD_N - 1);
    if (v >= MD_G1 && v < MD_LX && t->p[P_GOWN]) {                   /* ((mutable-seq) G1..G8: the generator's names; EUCLID's */
        static char b[10];                              /* the lane's too: "BD HITS") */
        const char *l = track_desc(t, P_G0 + (uint32_t)(v - MD_G1))->label;
        if (t->p[P_GOWN] != GEN_EUCLID || !drum_engine(eng_idx(t->eng_req)))
            return l;
        str_cpy(b, drum_lane_abbr(t, (uint32_t)(v - MD_G1)), sizeof b);
        str_cpy(b + str_len(b), " HITS", sizeof b - str_len(b));
        return b;
    }
    if (v >= MD_FX + 4 && v < MD_FX + 8 && dly_desc((uint32_t)song.g[G_DMODE], (uint32_t)(v - MD_FX - 4)))   /*
                                                         * ((mutable-seq) DLY A..D by the MODE's names) */
        return dly_desc((uint32_t)song.g[G_DMODE], (uint32_t)(v - MD_FX - 4))->label;
    if (v >= MD_INS && v < MD_INS + 3 && t->p[P_ITYPE])   /* ((mutable-seq) the INSERT's A B C by its TYPE's labels) */
        return track_desc(t, P_IA + (uint32_t)(v - MD_INS))->label;
    if (MD_ENGINE(v)) {
        const char *l = track_desc(t, P_E0 + (uint32_t)(v - MD_E1))->label;
        if (l && l[0] && l[0] != '-')
            return l;
    }
    return N_MDST[v];
}
