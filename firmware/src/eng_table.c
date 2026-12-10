/* SPDX-License-Identifier: GPL-3.0-only */
/* (mutable-seq, ms14) TABLE: a wavetable oscillator. BANK picks one of six banks of eight single cycles
 * (tools/gen_wavetables.py: HARM PULSE VOWEL FOLD ORGAN SYNC), WAVE sweeps through them (crossfading neighbours; the
 * SHP routings move it: ENV DEST, LFO DEST, the matrix's SHP), DETUNE adds a second oscillator that many cents up
 * (0: none), SUB a sine an octave down, then DRIVE and ANALOG's low-pass (CUTOFF RES KEYTRK).
 *
 * Antialiasing: each wave is stored as its integral; a sample is the integral's change since the last one over the
 * phase step (a box filter over the sample's time), so a high note's harmonics past the Nyquist fold back far
 * quieter, with no mipmaps (Mutable Instruments' Plaits does the same; none of its code or tables are here).
 * Voice state: s[0] s[1] the filter, s[2] s[3] the two waves' integrals a sample ago (osc 1), s[5] s[6] osc 2's,
 * s[4] the bank and wave pair they are of (-1: none yet: taken again from the phase a step back) */
#include "felucca_wt.h"
static const char *const N_TABLE_BANK[] = {"HARM", "PULSE", "VOWEL", "FOLD", "ORGAN", "SYNC"};
_Static_assert(NELEM(N_TABLE_BANK) == WT_BANKS, "a name a bank");

static inline int32_t wt_at(const int16_t *w, uint32_t ph)    /* the integral at ph, linearly interpolated */
{
    uint32_t x = ph >> 24;
    int32_t a = w[x];
    return a + (((w[x + 1u] - a) * (int32_t)((ph >> 9) & 0x7FFFu)) >> 15);
}
/* the gain from an integral's change to the wave (Q15) at step inc, Q12: its scale (WT_G, Q8) * 2^24 / inc */
static inline uint32_t wt_gain(uint32_t g, uint32_t inc)
{
    uint32_t q = 0xFFFFFFFFu / ((inc >> 8) | 1u);      /* 2^32 / inc, Q8 */
    return (q >> 6) * g >> 6;                         /* ((ms19) 32-bit: q < 2^26 over every note, g < 2^14) */
}

static void table_note_on(track_t *t, voice_t *v)
{
    (void)t;
    v->ph[1] = v->ph[0] + 0x55555555u;
    v->ph[2] = v->ph[0] >> 1;
    v->s[4] = -1;                                     /* (the integrals a step back taken again) */
}

static void table_render(track_t *t, voice_t *v, int32_t *out, uint32_t n, const vmod_t *m)
{
    const int16_t *p = t->p;
    uint32_t bank = (uint32_t)p[P_E0] % WT_BANKS, i, wa, wb;
    int32_t pos = clamp((p[P_E1] << 8) + m->shape - (64 << 8), 0, 127 << 8);
    uint32_t wp = (uint32_t)pos * 7u;                 /* (then << 8 / 127: 0 .. 7 << 16, the wave and its fraction) */
    int32_t det = p[P_E2], sub = p[P_E3] * 258, drv = p[P_E6], f;
    int32_t cut = (p[P_E4] << 8) + m->cutoff + (p[P_E7] * (v->pitch16 - 60 * 16) >> 4);
    int32_t drive = 32768 + drv * 512;
    uint32_t inc1 = m->inc, inc2 = det ? cents_inc(m->pitch16, det, 0) : inc1, inc3 = inc1 >> 1;
    uint32_t ph0 = v->ph[0], ph1 = v->ph[1], ph2 = v->ph[2], key;
    int32_t ic1 = v->s[0], ic2 = v->s[1], pa = v->s[2], pb = v->s[3], qa = v->s[5], qb = v->s[6];
    const int16_t *A, *B;
    int32_t ra, rb, ra2, rb2;
    tsvf_t flt;
    wp = (wp << 8) / 127u;                            /* 0 .. 7 << 16 */
    wa = wp >> 16;
    wb = wa < 7u ? wa + 1u : 7u;
    f = (int32_t)((wp >> 1) & 0x7FFFu);
    if (wa >= 7u) {
        wa = 7u;
        f = 0;
    }
    A = WT_I[bank * 8u + wa];
    B = WT_I[bank * 8u + wb];
    ra = (int32_t)wt_gain(WT_G[bank * 8u + wa], inc1);
    rb = (int32_t)wt_gain(WT_G[bank * 8u + wb], inc1);
    ra2 = (int32_t)wt_gain(WT_G[bank * 8u + wa], inc2);
    rb2 = (int32_t)wt_gain(WT_G[bank * 8u + wb], inc2);
    key = bank * 8u + wa;
    if ((int32_t)key != v->s[4]) {                    /* another pair (or a new note): where they were a step back */
        pa = wt_at(A, ph0 - inc1);
        pb = wt_at(B, ph0 - inc1);
        qa = wt_at(A, ph1 - inc2);
        qb = wt_at(B, ph1 - inc2);
        v->s[4] = (int32_t)key;
    }
    tsvf_coef(&flt, cut, p[P_E5]);
    for (i = 0; i < n; i++) {
        int32_t a = wt_at(A, ph0), b = wt_at(B, ph0), s, wa, wb;
        /* (32-bit: the change times its gain is the wave, Q15, under 2^27; ms19: no 64-bit multiply on the unit) */
        wa = ((a - pa) * ra) >> 12;
        wb = ((b - pb) * rb) >> 12;
        pa = a;
        pb = b;
        s = clamp(wa + (((wb - wa) * f) >> 15), -65535, 65535);
        ph0 += inc1;
        if (det) {
            int32_t c = wt_at(A, ph1), d = wt_at(B, ph1), za = ((c - qa) * ra2) >> 12, zb = ((d - qb) * rb2) >> 12;
            qa = c;
            qb = d;
            s = (s + clamp(za + (((zb - za) * f) >> 15), -65535, 65535)) * 5 >> 3;
            ph1 += inc2;
        }
        if (sub) {
            s += mulq15(osc_sine(ph2), sub);
            ph2 += inc3;
        }
        if (drv)
            s = softclip(((s >> 2) * (drive >> 2)) >> 11);
        s = soft_knee(tsvf_lp(&flt, clamp(s, -65535, 65535) >> 1, &ic1, &ic2), 16000) << 1;
        out[i] += voice_amp2(s, m, i);
    }
    if (!det) {                                       /* (osc 2 silent: kept where it would be, no jump at DETUNE up) */
        ph1 += inc2 * n;
        qa = wt_at(A, ph1 - inc2);
        qb = wt_at(B, ph1 - inc2);
    }
    if (!sub)
        ph2 += inc3 * n;
    v->ph[0] = ph0;
    v->ph[1] = ph1;
    v->ph[2] = ph2;
    v->s[0] = ic1;
    v->s[1] = ic2;
    v->s[2] = pa;
    v->s[3] = pb;
    v->s[5] = qa;
    v->s[6] = qb;
}

static const preset_t TABLE_PRESETS[] = {
    {"GLASS PAD", {0, 40, 8, 0, 100, 10, 0, 48}, {70, 90, 110, 90}, 10, 0, FX(0, 60, 25, 75), MORE({P_LD_SHP, 30}, {P_LRATE, 40}), TAG(PT_PAD)},
    {"HARM SWEEP", {0, 10, 0, 0, 120, 20, 0, 64}, {10, 80, 90, 60}, 0, 1, FX(0, 20, 40, 40), MORE({P_ED_SHP, 50}), TAG(PT_LEAD)},
    {"THIN PULSE", {1, 70, 0, 40, 110, 15, 0, 64}, {0, 70, 80, 40}, 10, 1, FX(0, 10, 30, 20), TAG(PT_BASS)},
    {"PWM DRIFT", {1, 30, 12, 0, 96, 10, 0, 48}, {50, 90, 110, 80}, 0, 0, FX(0, 70, 20, 60), MORE({P_LD_SHP, 40}, {P_LRATE, 31}), TAG(PT_PAD)},
    {"VOWEL LEAD", {2, 64, 0, 0, 120, 10, 10, 64}, {8, 80, 100, 50}, 0, 1, FX(0, 20, 40, 40), MORE({P_LD_SHP, 30}, {P_LRATE, 60}), TAG(PT_LEAD)},
    {"CHOIR", {2, 30, 10, 0, 90, 5, 0, 48}, {90, 90, 115, 100}, 0, 0, FX(0, 80, 15, 90), MORE({P_LD_SHP, 20}, {P_LRATE, 29}), TAG(PT_PAD)},
    {"FOLD BASS", {3, 50, 0, 60, 80, 20, 20, 64}, {0, 64, 60, 30}, 0, 1, FX(10, 0, 10, 10), MORE({P_ED_SHP, 40}), TAG(PT_BASS)},
    {"FOLD PLUCK", {3, 20, 0, 0, 110, 10, 0, 64}, {0, 70, 0, 50}, 0, 0, FX(0, 20, 45, 40), MORE({P_ED_SHP, 63}), TAG(PT_PLUCK)},
    {"DRAWBARS", {4, 40, 4, 0, 127, 0, 10, 0}, {2, 80, 127, 30}, 0, 0, FX(0, 70, 10, 40), TAG(PT_KEYS)},
    {"PERC ORGAN", {4, 90, 0, 0, 127, 0, 20, 0}, {0, 60, 60, 30}, 0, 0, FX(15, 50, 15, 40), MORE({P_ED_SHP, -40}), TAG(PT_KEYS)},
    {"SYNC SCREAM", {5, 20, 0, 0, 110, 30, 30, 64}, {0, 80, 100, 40}, 20, 1, FX(10, 10, 40, 30), MORE({P_ED_SHP, 63}), TAG(PT_LEAD)},
    {"SYNC BELLS", {5, 100, 15, 0, 127, 0, 0, 32}, {0, 70, 40, 90}, 0, 0, FX(0, 30, 50, 70), MORE({P_LD_SHP, 25}, {P_LRATE, 70}), TAG(PT_KEYS)},
};

static const engine_t ENG_TABLE = {
    .name = "TABLE",
    .page_title = {"WAVE", "FLT"},
    .edit = {
        {"BANK", N_TABLE_BANK, 0, WT_BANKS - 1, 0, F_ENUM, 0},
        {"WAVE", 0, 0, 127, 0, F_INT, 0},
        {"DETUNE", 0, 0, 127, 0, F_INT, U_CT},
        {"SUB", 0, 0, 127, 0, F_PCT, 0},
        {"CUTOFF", 0, 0, 127, 110, F_CUTOFF, 0},
        {"RES", 0, 0, 127, 10, F_PCT, 0},
        {"DRIVE", 0, 0, 127, 0, F_PCT, 0},
        {"KEYTRK", 0, 0, 127, 64, F_PCT, 0},
    },
    .presets = TABLE_PRESETS,
    .npresets = NELEM(TABLE_PRESETS),
    .note_on = table_note_on,
    .render = table_render,
    .knob = {P_E1, P_E4, P_ATK, P_REL},
    .keep = 0x03,                /* the filter */
};
