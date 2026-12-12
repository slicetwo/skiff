/* SPDX-License-Identifier: GPL-3.0-only */
/* (mutable-seq, ms14) WEST: a west-coast complex oscillator (after the Buchla 259 and 292, Make Noise's DPO and
 * Optomix: their ideas, none of their circuits).
 *
 * OSC: a sine modulator at RATIO of the note frequency-modulates the carrier through zero (FM: up to an index of 4);
 * the carrier goes through a sine wavefolder whose drive FOLD sets (a plain sine at 0, eight times over at 127; the
 * SHP routings move it), MOD>FLD letting the modulator move the fold too, SYMM offsetting what goes in (even
 * harmonics).
 *
 * GATE: a low-pass gate, a filter and a level that open and close together, as a vactrol does (fast to open, slow to
 * close, slower still as it darkens). GATE picks what drives it:
 *   ENV   the voice's envelope: DEPTH how far it closes with it (0: a plain low-pass at TONE)
 *   PING  every note strikes the gate open, and it dies away by itself over DECAY (the bongo; the ADSR's SUSTAIN up)
 *   RING  as PING, the filter near self-oscillation and the strike's click into it too: it rings at its corner as
 *         that falls (the pinged filter)
 * TONE: the filter's corner with the gate open. A DC blocker last.
 * Voice state: ph[0] the carrier, ph[1] the modulator, s[0] s[1] the filter, s[2] s[3] the DC blocker, s[4] the
 * gate (Q15), s[5] a strike pending (note_on) */
static const char *const N_WEST_RATIO[] = {"1/2", "1", "3/2", "2", "5/2", "3", "7/2", "4", "5", "6", "7", "8"};
static const uint16_t WEST_RATIO_Q8[] = {128, 256, 384, 512, 640, 768, 896, 1024, 1280, 1536, 1792, 2048};
_Static_assert(NELEM(N_WEST_RATIO) == NELEM(WEST_RATIO_Q8), "a name a ratio");
static const char *const N_WEST_GATE[] = {"ENV", "PING", "RING"};
enum { WG_ENV, WG_PING, WG_RING };
static const param_desc_t WEST_DECAY = {"DECAY", 0, 0, 127, 80, F_TIME, 0};   /* GATE PING, RING: DEPTH's knob */

static const param_desc_t *west_desc(const track_t *t, uint32_t k)
{
    return k == 6u && t->p[P_E5] != WG_ENV ? &WEST_DECAY : 0;
}

static void west_note_on(track_t *t, voice_t *v)
{
    (void)t;
    v->ph[0] = 0;                                     /* (both from their start: every note the same strike) */
    v->ph[1] = 0;
    v->s[5] = 1;
}

static void west_render(track_t *t, voice_t *v, int32_t *out, uint32_t n, const vmod_t *m)
{
    const int16_t *p = t->p;
    uint32_t i, ph0 = v->ph[0], ph1 = v->ph[1], inc = m->inc, mode = (uint32_t)p[P_E5] % 3u;
    uint32_t incm = (inc >> 8) * WEST_RATIO_Q8[(uint32_t)p[P_E0] % NELEM(WEST_RATIO_Q8)];   /* (per block) */
    int32_t fm = p[P_E1] * 129;                       /* the index, Q12: 0 .. 4 */
    int32_t mf = p[P_E2] * 14;                        /* MOD>FLD: the modulator on the fold, up to +-7 (Q8) */
    int32_t g = 90 + clamp((p[P_E3] << 8) + m->shape - (64 << 8), 0, 127 << 8) * 15 / 256;   /* 0.35 .. 7.8, Q8 */
    /* (below 1 the folder only rounds: a level up to make for it, so FOLD 0 is a sine as loud as the rest) */
    int32_t mk = g < 256 ? (32767 << 12) / osc_sine((uint32_t)g << 22) : 4096;
    int32_t sym = (p[P_E4] - 64) * 256;
    int32_t ic1 = v->s[0], ic2 = v->s[1], dx = v->s[2], dy = v->s[3];
    int32_t g0 = clamp(v->s[4], 0, 32767), g1, open, cut, kick = 0, reso = 12;
    tsvf_t flt;
    if (mode == WG_ENV) {                             /* the envelope opens it, DEPTH how far it shuts */
        int32_t d = p[P_E6] * 258;
        open = 32767 - d + mulq15(d, clamp(m->envq15, 0, 32767));
        g0 = g1 = 32767;                              /* (the level: the ADSR's alone) */
    } else {                                          /* struck: the vactrol */
        if (v->s[5]) {                                /* a note: open over this block (0.7 ms) */
            v->s[5] = 0;
            g1 = 32767;
            kick = mode == WG_RING ? 32000 : 0;
        } else {                                      /* falling at DECAY's rate (the envelopes' table), a third of
                                                       * it as it nears shut */
            uint32_t k = ENV_EXP[40 + (p[P_E6] & 127) * 87 / 127];   /* (to a tenth: 17 ms .. seconds) */
            g1 = g0 - mulq16(g0, (k * (uint32_t)(10923 + g0 * 2 / 3)) >> 15);
        }
        open = g1;
        if (mode == WG_RING)
            reso = 126;
    }
    cut = mulq15(p[P_E7] << 8, open) + m->cutoff;
    tsvf_coef(&flt, clamp(cut, 0, 127 << 8), reso);
    for (i = 0; i < n; i++) {
        int32_t mod = osc_sine(ph1), c, x, gg, s;
        int32_t dev = (mod * fm) >> 15;               /* Q12 */
        ph1 += incm;
        c = osc_sine(ph0);
        ph0 += inc + ((uint32_t)((int32_t)(inc >> 14) * dev) << 2);   /* through zero ((ms19) 32-bit: inc dev / 4096) */
        gg = g + (mf ? (mod * mf) >> 15 : 0);
        x = clamp(c + sym, -49152, 49152);
        s = osc_sine((uint32_t)(x * clamp(gg, 0, 2304)) << 7);   /* (x g = 1: a quarter of the sine, its peak) */
        s = clamp((s * mk) >> 12, -32767, 32767);
        if (mode != WG_ENV)                           /* the gate's level, along the block */
            s = mulq15(s, g0 + (((g1 - g0) * (int32_t)i) >> CTL_LOG2));
        s = ((s * 3) >> 3) + kick;                    /* (some room under the knee; RING: the strike's click) */
        kick = 0;
        s = tsvf_lp(&flt, s, &ic1, &ic2);
        dy = s - dx + ((dy * 32604) >> 15);           /* (the DC blocker, about 20 Hz: last, as the gate shuts the
                                                       * filter holds where it was, and FM at whole ratios has sidebands
                                                       * at 0 Hz) */
        dx = s;
        s = soft_knee(clamp(dy, -65535, 65535), 16000) << 1;
        out[i] += voice_amp2(s, m, i);
    }
    v->ph[0] = ph0;
    v->ph[1] = ph1;
    v->s[0] = ic1;
    v->s[1] = ic2;
    v->s[2] = dx;
    v->s[3] = dy;
    v->s[4] = g1;
}

/* {RATIO FM MOD>FLD FOLD, SYMM GATE DEPTH/DECAY TONE} */
static const preset_t WEST_PRESETS[] = {
    {"BONGO LPG", {1, 20, 0, 40, 64, WG_PING, 40, 127}, {0, 90, 127, 40}, 0, 0, FX(0, 10, 35, 40), TAG(PT_PLUCK)},
    {"FOLD LEAD", {1, 10, 20, 70, 70, WG_ENV, 40, 110}, {4, 80, 100, 50}, 0, 1, FX(0, 15, 45, 30), MORE({P_LD_SHP, 30}, {P_LRATE, 50}), TAG(PT_LEAD)},
    {"FM BELL", {7, 60, 0, 10, 64, WG_PING, 85, 127}, {0, 110, 127, 90}, 0, 0, FX(0, 30, 40, 70), TAG(PT_KEYS)},
    {"WOOD DRUM", {2, 40, 10, 50, 50, WG_PING, 25, 100}, {0, 60, 127, 30}, 0, 0, FX(0, 0, 20, 30), MORE({P_ED_PIT, 20}), TAG(PT_DRUM)},
    {"COMPLEX PAD", {3, 25, 50, 50, 64, WG_ENV, 30, 90}, {80, 90, 110, 90}, 0, 0, FX(0, 70, 25, 80), MORE({P_LD_SHP, 40}, {P_LRATE, 31}), TAG(PT_PAD)},
    {"WEST GROWL", {0, 30, 0, 60, 80, WG_ENV, 20, 80}, {0, 60, 80, 30}, 0, 1, FX(15, 0, 5, 10), MORE({P_ED_SHP, 40}), TAG(PT_BASS)},
    {"PINGED FILTER", {1, 0, 0, 0, 64, WG_RING, 55, 110}, {0, 100, 127, 60}, 0, 0, FX(0, 20, 50, 50), TAG(PT_PLUCK)},
    {"RING PLUCK", {5, 80, 30, 30, 64, WG_RING, 45, 120}, {0, 90, 127, 60}, 0, 0, FX(0, 20, 50, 50), TAG(PT_PLUCK)},
    {"SYM SWEEP", {1, 0, 0, 90, 30, WG_ENV, 60, 110}, {20, 80, 100, 60}, 0, 1, FX(0, 20, 40, 40), MORE({P_ED_SHP, 50}), TAG(PT_LEAD)},
    {"GONG", {11, 90, 60, 40, 64, WG_PING, 110, 110}, {0, 120, 127, 110}, 0, 0, FX(0, 30, 30, 90), TAG(PT_FX)},
    {"WEST BLIP", {9, 50, 20, 60, 64, WG_PING, 15, 127}, {0, 60, 127, 20}, 0, 0, FX(0, 10, 60, 40), TAG(PT_PLUCK)},
};

static const engine_t ENG_WEST = {
    .name = "WEST",
    .page_title = {"OSC", "GATE"},
    .edit = {
        {"RATIO", N_WEST_RATIO, 0, NELEM(N_WEST_RATIO) - 1, 1, F_ENUM, 0},
        {"FM", 0, 0, 127, 0, F_PCT, 0},
        {"MOD>FLD", 0, 0, 127, 0, F_PCT, 0},
        {"FOLD", 0, 0, 127, 40, F_PCT, 0},
        {"SYMM", 0, 0, 127, 64, F_INT, 0},
        {"GATE", N_WEST_GATE, 0, 2, WG_ENV, F_ENUM, 0},
        {"DEPTH", 0, 0, 127, 80, F_PCT, 0},
        {"TONE", 0, 0, 127, 110, F_CUTOFF, 0},
    },
    .presets = WEST_PRESETS,
    .npresets = NELEM(WEST_PRESETS),
    .note_on = west_note_on,
    .render = west_render,
    .desc = west_desc,
    .knob = {P_E3, P_E1, P_E6, P_E7},
    .keep = 0x1F,                /* the filter, the DC blocker, the gate (a retrigger strikes it again from where it is);
                                  * (1.0.5) not s[5], the strike note_on asks for: kept, a retrigger lost its strike */
};
