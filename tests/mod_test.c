/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Host test of the modulation matrix (firmware/src/mod.c), same sources as the firmware (through hostsim.c):
 *   build/host/mod_test [DEMO_DIR]      (run_tests.sh builds and runs it; demos in build/mod_demo/)
 * 1. off: slots that do nothing (SRC, DST or AMT at 0) render bit-identically to no matrix at all; the
 *    stored parameters are never left modulated after a block.
 * 2. the math: every source on each kind of destination (per voice: PITCH CUT SHP AMP; per block: PAN, the
 *    sends, RATE, VIB, an engine parameter), bipolar sources and amounts, sums, clamping to the ranges,
 *    per-voice sources on per-block destinations (the latest note-on), RAND without the shared rng.
 * 3. MIDI: CC1 / CC11 / CC121 and channel aftertouch over USB (packets) and TRS (bytes, running status) reach
 *    the matrix of the channel's track (ch 1..4 the parts, others ignored with ROUT CH1-4; with ROUT SEL every
 *    channel the selected track).
 * 4. cost: instructions per sample (kernel-counted) of the heaviest PHYS preset and of a 4-part mix with every
 *    slot of every part active, against the same with the matrix off; fails above MOD_COST_MAX.
 * 5. demos: LFO -> CUT, VEL -> AMP, MODW -> VIB, LFO -> TRIO PW, AT -> WHEEL DRV as WAVs in DEMO_DIR.
 * 6. (Skiff 1.3.2) LFO DEST PITCH squared (voice.c lfo_pitch): its depths, its sign, a smooth wobble. */
#define main hostsim_main
#include "hostsim.c"
#undef main
#ifdef __APPLE__
#include <libproc.h>
#include <sys/resource.h>
#endif

#define MOD_COST_MAX 7.0          /* % more instructions per sample with every slot active, at most (the 4-part
                                   * mix is +5.4 % with Apple clang 21 on arm64: LFO -> CUT on the 8-voice
                                   * DIGITAL and PHASE parts, a cutoff that moves every block) */

static int bad;
static void check(const char *what, int ok)
{
    printf("mod: %-74s %s\n", what, ok ? "ok" : "FAIL");
    bad += !ok;
}

static int32_t out_buf[2 * CTL];
static uint64_t hash;
static void blocks(uint32_t n)
{
    uint32_t i, k;
    while (n--) {
        mix_block(out_buf, CTL);
        for (i = 0; i < 2u * CTL; i++)
            for (k = 0; k < 4u; k++) {
                hash ^= ((uint32_t)out_buf[i] >> (8u * k)) & 0xFFu;
                hash *= 0x100000001B3ull;
            }
    }
}

static void slot(track_t *t, uint32_t k, int32_t s, int32_t d, int32_t a)
{
    t->p[P_M1SRC + 3u * k] = (int16_t)s;
    t->p[P_M1DST + 3u * k] = (int16_t)d;
    t->p[P_M1AMT + 3u * k] = (int16_t)a;
}

static uint32_t eng_by_name(const char *n)
{
    uint32_t e;
    for (e = 0; e < NENGINES; e++)
        if (str_eq(ENGINES[e]->name, n))
            return e;
    return 0;
}
static uint32_t edit_by_label(uint32_t e, const char *l, uint32_t fallback)   /* E index 0..7 */
{
    uint32_t k;
    for (k = 0; k < 8u; k++)
        if (str_eq(ENGINES[e]->edit[k].label, l))
            return k;
    return fallback;
}
static uint32_t preset_by_name(uint32_t e, const char *n)
{
    uint32_t k;
    for (k = 0; k < ENGINES[e]->npresets; k++)
        if (str_eq(ENGINES[e]->presets[k].name, n))
            return k;
    return 0;
}

static void fresh(uint32_t e, uint32_t pi)        /* the boot state (no FX tails), track 1 = engine e preset pi */
{
    uint32_t k;
    memset(dly_buf, 0, sizeof dly_buf);
    memset(cho_buf, 0, sizeof cho_buf);
    memset(rev_comb, 0, sizeof rev_comb);
    memset(rev_ap, 0, sizeof rev_ap);
    memset(&fx, 0, sizeof fx);
    lim_env = LIM_T;
    memset(trk, 0, sizeof trk);
    MOD_W_CLEAR();
    host_tracks_init();
    for (k = 0; k < NPART; k++)
        host_preset(&trk[k], k ? 0u : e, k ? 0u : pi);
    sel_set(0);
    hash = 0xCBF29CE484222325ull;
}

/* a phrase on track 1: a chord, a note, releases; the hash of the output */
static uint64_t phrase(void)
{
    track_t *t = &trk[0];
    trk_note_on(t, 60, 100);
    trk_note_on(t, 64, 70);
    trk_note_on(t, 67, 120);
    blocks(FS / 2u / CTL);
    trk_note_on(t, 72, 90);
    blocks(FS / 4u / CTL);
    trk_note_off(t, 60);
    trk_note_off(t, 64);
    trk_note_off(t, 67);
    trk_note_off(t, 72);
    blocks(FS / CTL);
    return hash;
}

/* ------------------------------------------------------------------ 1 --- */
/* the phrase's hash in a fork()ed child (the seeds as they were: the same in each); setup k:
 * 0 no matrix, 1 slots that do nothing, 2 an active matrix. The child answers 0 when p[] was left changed */
static uint64_t phrase_child(uint32_t k)
{
    int fd[2];
    uint64_t h = 0;
    pid_t pid;
    if (pipe(fd))
        return 0;
    fflush(stdout);
    if (!(pid = fork())) {
        int16_t keep[P_COUNT];
        fresh(0, 0);
        if (k == 1u) {
            slot(&trk[0], 0, MS_LFO, MD_CUT, 0);   /* AMT 0 */
            slot(&trk[0], 1, MS_OFF, MD_PAN, 40);  /* SRC OFF */
            slot(&trk[0], 2, MS_VEL, MD_OFF, -30); /* DST OFF */
        } else if (k == 2u) {
            slot(&trk[0], 0, MS_LFO, MD_CUT, 40);
            slot(&trk[0], 1, MS_MODW, MD_PAN, 63);
            slot(&trk[0], 2, MS_LFO, MD_E1 + 4, -50);
            slot(&trk[0], 3, MS_ENV, MD_REV, 30);
            trk[0].mw = 100;
        }
        memcpy(keep, trk[0].p, sizeof keep);
        h = phrase();
        if (memcmp(keep, trk[0].p, sizeof keep) || MOD(&trk[0]).on)
            h = 0;
        if (write(fd[1], &h, sizeof h) != sizeof h)
            _exit(1);
        _exit(0);
    }
    close(fd[1]);
    if (read(fd[0], &h, sizeof h) != sizeof h)
        h = 0;
    close(fd[0]);
    waitpid(pid, 0, 0);
    return h;
}

static void test_off(void)
{
    uint64_t h0 = phrase_child(0), h1 = phrase_child(1), h2 = phrase_child(2);
    check("slots that do nothing: bit-identical to the matrix off", h0 && h0 == h1);
    check("an active matrix changes the sound, and leaves no modulated value in p[]", h2 && h2 != h0);
}

/* ------------------------------------------------------------------ 2 --- */
static void lfo_at(track_t *t, int32_t v)          /* the LFO value the next block's matrix sees */
{
    t->lfo_val = v;
    t->lfo_fade = 32767;
}

static void test_math(void)
{
    track_t *t = &trk[0];
    int32_t lfo;
    vmod_t m;
    voice_t *v;
    uint32_t e_trio, k_pw;

    /* per-track sources on per-voice destinations */
    fresh(0, 0);
    lfo_at(t, 32767);
    lfo = mulq15(32767, 32767);
    slot(t, 0, MS_LFO, MD_CUT, 63);
    mod_begin(t);
    check("LFO -> CUT +63: +63 steps at the top of the LFO (as ENV DEST)", MOD(&trk[0]).on && MOD(&trk[0]).cut == (lfo * 63) >> 7 && MOD(&trk[0]).cut / 256 == 62);
    mod_end(t);
    slot(t, 0, MS_LFO, MD_PITCH, 63);
    mod_begin(t);
    check("LFO -> PITCH +63: +11.8 semitones (as LFO DEST PIT)", MOD(&trk[0]).pit == (lfo * 63 * 3) >> 15 && MOD(&trk[0]).pit == 188);
    mod_end(t);
    lfo_at(t, -32768);
    slot(t, 0, MS_LFO, MD_SHP, 63);
    mod_begin(t);
    check("LFO bipolar: the bottom of the LFO pulls SHP down", MOD(&trk[0]).shp < -16000);
    mod_end(t);
    slot(t, 0, MS_LFO, MD_SHP, -64);
    mod_begin(t);
    check("a negative AMT inverts it", MOD(&trk[0]).shp > 16000);
    mod_end(t);
    lfo_at(t, 0);
    slot(t, 0, MS_MODW, MD_AMP, 64 - 1);
    t->mw = 0;
    mod_begin(t);
    check("MODW -> AMP +63: the wheel down closes the amp (gain 1.6 %)", MOD(&trk[0]).amp && MOD(&trk[0]).gain >= 500 && MOD(&trk[0]).gain <= 512);
    mod_end(t);
    t->mw = 127;
    mod_begin(t);
    check("MODW -> AMP +63: the wheel up opens it fully", MOD(&trk[0]).gain >= 32760);
    mod_end(t);
    slot(t, 0, MS_AT, MD_AMP, -64);
    t->at = 127;
    mod_begin(t);
    check("AT -> AMP -64: full pressure closes it", MOD(&trk[0]).gain < 200);
    mod_end(t);
    slot(t, 0, MS_EXPR, MD_AMP, 63);
    mod_begin(t);
    check("EXPR before any CC11 is full (the MIDI default): AMP open", MOD(&trk[0]).gain >= 32760);
    mod_end(t);
    slot(t, 0, MS_LFO, MD_AMP, 64 - 1);
    mod_begin(t);
    check("LFO -> AMP: bipolar as 0..1 (half way at an LFO of 0)", MOD(&trk[0]).gain > 16000 && MOD(&trk[0]).gain < 17000);
    mod_end(t);

    /* per-voice sources on per-voice destinations (mod_voice) */
    fresh(0, 0);
    t->p[P_VOICE] = V_POLY;
    slot(t, 0, MS_KEY, MD_CUT, 63);
    slot(t, 1, MS_VEL, MD_AMP, 63);
    slot(t, 2, MS_ENV, MD_SHP, 40);
    slot(t, 3, MS_RAND, MD_PITCH, 20);
    {
        uint32_t rs = rng_state;
        trk_note_on(t, 72, 127);
        trk_note_on(t, 48, 1);
        check("RAND per note-on: its own generator (the shared rng untouched)", rng_state == rs && t->v[0].mrnd != t->v[1].mrnd);
    }
    mod_begin(t);
    memset(&m, 0, sizeof m);
    m.envq15 = 16384;
    m.shape = 64 << 8;
    m.pitch16 = 1000;
    m.inc = pitch_inc(1000);
    m.amp1 = 20000;
    v = &t->v[0];
    mod_voice(t, v, &m, 0);
    check("KEY -> CUT +63: an octave above C4 = +12 steps (key tracking 1:1)", m.cutoff == (12 * 512 * 63) >> 7 && m.cutoff / 256 == 11);
    check("VEL -> AMP +63: velocity 127 keeps the amplitude", m.amp1 == mulq15(20000, mulq15(32767, mod_gain(MS_VEL, 127 * 258, 63))) && m.amp1 > 19900 && v->env_out == m.amp1);
    check("ENV -> SHP +40: half the envelope = +20 steps", m.shape == (64 << 8) + ((16384 * 40) >> 7));
    check("RAND -> PITCH: the voice's own random offset", m.pitch16 == 1000 + ((v->mrnd * 20 * 3) >> 15) && m.inc == pitch_inc(m.pitch16));
    memset(&m, 0, sizeof m);
    m.amp1 = 20000;
    mod_voice(t, &t->v[1], &m, 0);
    check("KEY below C4 negative, VEL 1 -> AMP almost closed", m.cutoff == -((12 * 512 * 63) >> 7) && m.amp1 < 600);
    mod_end(t);

    /* clamping of the per-voice sums */
    fresh(0, 0);
    lfo_at(t, 32767);
    for (k_pw = 0; k_pw < 4u; k_pw++)
        slot(t, k_pw, MS_LFO, k_pw < 2u ? MD_CUT : MD_PITCH, 63);
    trk_note_on(t, 120, 100);
    lfo_at(t, 32767);                              /* (a note-on restarts the LFO and its FADE) */
    mod_begin(t);
    memset(&m, 0, sizeof m);
    m.cutoff = 100 << 8;
    m.pitch16 = 1920;
    mod_voice(t, &t->v[0], &m, 0);
    check("CUT sums clamp to what the fixed routings reach (+150), PITCH to 2047", m.cutoff == 150 * 256 && m.pitch16 == 2047);
    mod_end(t);

    /* per-block destinations: AMT 64 = the whole range, clamped, restored */
    fresh(0, 0);
    t->p[P_PAN] = 0;
    t->mw = 127;
    slot(t, 0, MS_MODW, MD_PAN, 16);
    mod_begin(t);
    check("MODW -> PAN +16: a quarter of the range (+31)", t->p[P_PAN] == ((((127 * 258) * 16) >> 6) * 127 >> 15) && t->p[P_PAN] == 31);
    mod_end(t);
    check("PAN restored after the block", t->p[P_PAN] == 0);
    slot(t, 1, MS_MODW, MD_PAN, 16);
    mod_begin(t);
    check("two slots on PAN add up (+62)", t->p[P_PAN] == 62);
    mod_end(t);
    slot(t, 1, MS_MODW, MD_PAN, 63);
    mod_begin(t);
    check("PAN clamps to +63", t->p[P_PAN] == 63);
    mod_end(t);
    slot(t, 1, MS_OFF, MD_OFF, 0);
    slot(t, 0, MS_AT, MD_REV, -64);
    t->at = 127;
    t->p[P_REV] = 50;
    mod_begin(t);
    check("AT -> REV -64: the send down to 0 (clamped)", t->p[P_REV] == 0);
    mod_end(t);
    lfo_at(t, -32768);
    slot(t, 0, MS_LFO, MD_DIST, 32);
    slot(t, 1, MS_LFO, MD_CHO, -32);
    slot(t, 2, MS_LFO, MD_RATE, 32);
    slot(t, 3, MS_LFO, MD_VIB, 32);
    t->p[P_DIST] = t->p[P_CHOR] = 64;
    t->p[P_LRATE] = 100;
    t->p[P_LD_PIT] = 0;
    lfo = mulq15(-32768, 32767);
    mod_begin(t);
    {
        int32_t up = (((lfo * 32) >> 6) * 127) >> 15, dn = (((lfo * -32) >> 6) * 127) >> 15;
        check("LFO -> DIST / CHO (+-32), RATE, VIB: bipolar, half the range each",
              up < -30 && dn > 30 && t->p[P_DIST] == 64 + up && t->p[P_CHOR] == 64 + dn && t->p[P_LRATE] == 100 + up &&
              t->p[P_LD_PIT] == up);
    }
    mod_end(t);
    check("every per-block value restored", t->p[P_DIST] == 64 && t->p[P_CHOR] == 64 && t->p[P_LRATE] == 100 && t->p[P_LD_PIT] == 0);

    /* an engine parameter: its descriptor's range */
    e_trio = eng_by_name("TRIO");
    k_pw = edit_by_label(e_trio, "PW", 7);
    fresh(e_trio, 0);
    lfo_at(t, 32767);
    t->p[P_E0 + k_pw] = 100;
    slot(t, 0, MS_LFO, MD_E1 + (int32_t)k_pw, 40);
    mod_begin(t);
    check("LFO -> TRIO PW: clamped to its range (0..127)", t->p[P_E0 + k_pw] == 127);
    mod_end(t);
    t->p[P_E0 + 1] = 0;                            /* INT2: -24..24 */
    slot(t, 0, MS_MODW, MD_E1 + 1, -32);
    t->mw = 127;
    mod_begin(t);
    check("MODW -> E2 -32: half its range down (TRIO INT2 -24..24: -24)",
          t->p[P_E0 + 1] == (((((127 * 258) * -32) >> 6) * (ENGINES[e_trio]->edit[1].max - ENGINES[e_trio]->edit[1].min)) >> 15) &&
          t->p[P_E0 + 1] < -10);
    mod_end(t);
    check("the engine parameters restored", t->p[P_E0 + k_pw] == 100 && t->p[P_E0 + 1] == 0);
    check("DST names: E1..E8 by the engine's labels", str_eq(mod_dst_name(t, MD_E1 + (int32_t)k_pw), "PW") &&
                                                          str_eq(mod_dst_name(t, MD_CUT), "CUT"));

    /* per-voice sources on a per-block destination: the latest note-on */
    fresh(0, 0);
    slot(t, 0, MS_VEL, MD_PAN, 63);
    trk_note_on(t, 60, 20);
    mod_begin(t);
    {
        int32_t p1 = t->p[P_PAN];
        mod_end(t);
        trk_note_on(t, 64, 127);
        mod_begin(t);
        check("VEL -> PAN: the latest note-on's velocity", p1 == ((((20 * 258) * 63) >> 6) * 127 >> 15) && t->p[P_PAN] == 63);
        mod_end(t);
    }
    slot(t, 0, MS_KEY, MD_DLY, 63);
    t->p[P_DLY] = 64;
    mod_begin(t);
    check("KEY -> DLY: the latest note (E4: +4 semitones)", t->p[P_DLY] == 64 + ((((4 * 512) * 63) >> 6) * 127 >> 15));
    mod_end(t);
    slot(t, 0, MS_ENV, MD_PAN, 63);
    blocks(FS / 10u / CTL);
    mod_begin(t);
    check("ENV -> PAN: the latest note's envelope (sounding: > 0)", t->p[P_PAN] > 20 && t->m_env > 0);
    mod_end(t);
}

/* ------------------------------------------------------------------ 3 --- */
static void pkt(uint32_t st, uint32_t d1, uint32_t d2)
{
    midi_in_q[mi_w++ % MQ] = (st >> 4) | st << 8 | d1 << 16 | d2 << 24;
}
/* fn() in a fork()ed child (the tests' state stays as it was); its result */
static int in_child(int (*fn)(void))
{
    int st = 0;
    pid_t pid;
    fflush(stdout);
    if (!(pid = fork()))
        _exit(fn() ? 0 : 1);
    waitpid(pid, &st, 0);
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}
static int pan_e2e(void)                       /* MODW -> PAN moves the pan the mix uses */
{
    int64_t l = 0, r = 0;
    uint32_t i, k;
    fresh(0, 0);
    slot(&trk[0], 0, MS_MODW, MD_PAN, 63);
    trk[0].p[P_CHOR] = trk[0].p[P_DLY] = trk[0].p[P_REV] = 0;   /* (the buses are in the middle) */
    pkt(0xB0, 1, 127);
    trk_note_on(&trk[0], 60, 100);
    blocks(FS / 10u / CTL);
    for (k = 0; k < FS / 10u / CTL; k++) {
        blocks(1);
        for (i = 0; i < CTL; i++) {
            l += labs(out_buf[2u * i]);
            r += labs(out_buf[2u * i + 1u]);
        }
    }
    return r > 20 * l && l > 0 && trk[0].p[P_PAN] == 0;
}

static void test_midi(void)
{
    static const uint8_t TRS[] = {0xB0, 1, 0x40, 1, 0x7F, 0xF8, 11, 0x20, 0xD2, 0x33, 0x34, 0x90, 60, 0, 0xB4, 1, 9};
    uint32_t i;
    fresh(0, 0);
    sel_set(1);
    pkt(0xB0, 1, 100);                           /* ch 1 CC1 */
    pkt(0xB2, 11, 40);                           /* ch 3 CC11 */
    pkt(0xD3, 77, 0);                            /* ch 4 aftertouch */
    pkt(0xB6, 1, 55);                            /* ch 7: ignored with ROUT CH1-4 (#68) */
    pkt(0xB0, 7, 10);                            /* other CCs: ignored */
    blocks(1);
    check("USB: CC1 ch 1 -> part 1, CC11 ch 3 -> part 3, AT ch 4 -> part 4",
          trk[0].mw == 100 && trk[2].ex_off == 127 - 40 && trk[3].at == 77 && trk[0].at == 0 && trk[0].ex_off == 0);
    check("USB: ROUT CH1-4: CC1 on ch 7 reaches no track", trk[1].mw == 0 && trk[2].mw == 0);
    song.g[G_ROUTE] = 1;
    pkt(0xB6, 1, 55);                            /* ROUT SEL: ch 7 -> the selected track (2) */
    blocks(1);
    check("USB: ROUT SEL: CC1 on ch 7 -> the selected track (2)", trk[1].mw == 55 && trk[2].mw == 0);
    song.g[G_ROUTE] = 0;
    pkt(0xB0, 121, 0);                           /* reset all controllers */
    blocks(1);
    check("CC121 resets MODW / AT / EXPR of the channel's track", trk[0].mw == 0 && trk[1].mw == 55);
    fresh(0, 0);
    sel_set(1);
    for (i = 0; i < sizeof TRS; i++)
        um_byte(TRS[i]);
    blocks(1);
    check("TRS: CC1, running status, realtime between, CC11, AT (1 data byte, running status) -> parts",
          trk[0].mw == 0x7F && trk[0].ex_off == 127 - 0x20 && trk[2].at == 0x34 && trk[0].at == 0);
    check("TRS: ROUT CH1-4: ch 5 is ignored", trk[1].mw == 0);
    song.g[G_ROUTE] = 1;
    for (i = 14; i < sizeof TRS; i++)           /* the ch 5 CC1 again with ROUT SEL */
        um_byte(TRS[i]);
    blocks(1);
    song.g[G_ROUTE] = 0;
    check("TRS: ROUT SEL: ch 5 -> the selected track (2)", trk[1].mw == 9);
    check("MODW -> PAN +63 through MIDI: the part is on the right (fresh FX)", in_child(pan_e2e));
}
/* ------------------------------------------------------------------ 4 --- */
static uint64_t instr_now(void)
{
#ifdef __APPLE__
    struct rusage_info_v4 ri;
    if (!proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&ri))
        return ri.ri_instructions;
#endif
    return 0;
}

/* instructions per sample: parts[k] = {engine, preset, notes}; on: every slot of every sounding part active
 * (LFO -> CUT, VEL -> AMP, MODW -> VIB, LFO -> E3: per voice and per block) */
static double cost(const uint8_t parts[NPART][3], int on)
{
    static const uint8_t NOTES[8] = {48, 52, 55, 59, 60, 64, 67, 71};
    uint32_t p, i, rep;
    double best = 1e30;
    fresh(0, 0);
    for (p = 0; p < NPART; p++) {
        track_t *t = &trk[p];
        host_preset(t, parts[p][0], parts[p][1]);
        t->p[P_VOICE] = V_POLY;
        t->p[P_SUS] = 127;
        t->p[P_AMODE] = 0;
        t->mw = 90;
        if (on && parts[p][2]) {
            slot(t, 0, MS_LFO, MD_CUT, 30);
            slot(t, 1, MS_VEL, MD_AMP, 40);
            slot(t, 2, MS_MODW, MD_VIB, 8);
            slot(t, 3, MS_LFO, MD_E1 + 2, 20);
        }
        for (i = 0; i < parts[p][2]; i++)
            trk_note_on(t, NOTES[i] + 12u * p, 100);
    }
    blocks(FS / 2u / CTL);
    for (rep = 0; rep < 3u; rep++) {
        uint64_t i0 = instr_now();
        double ipc;
        blocks(FS / CTL);
        ipc = (double)(instr_now() - i0) / FS;
        best = ipc < best ? ipc : best;
    }
    return best;
}

static void test_cost(void)
{
    uint32_t e_phys = eng_by_name("PHYS"), pp = preset_by_name(e_phys, "BOWED METAL");
    uint8_t phys[NPART][3] = {{(uint8_t)e_phys, (uint8_t)pp, 8}}, idle[NPART][3] = {{0}};
    uint8_t mix[NPART][3] = {{1, 0, 8}, {2, 0, 8}, {(uint8_t)e_phys, (uint8_t)pp, 4}, {6, 0, 4}};
    double c_idle, c0, c1, m0, m1;
    if (!instr_now()) {
        printf("mod: cost: no instruction counter on this host (proc_pid_rusage), skipped\n");
        return;
    }
    c_idle = cost(idle, 0);
    c0 = cost(phys, 0);
    c1 = cost(phys, 1);
    m0 = cost(mix, 0);
    m1 = cost(mix, 1);
    printf("mod: cost: PHYS %s (plays 4 voices): %.0f -> %.0f instructions / sample with 4 slots (+%.0f, +%.1f %% of "
           "the part over the idle mix %.0f)\n", ENGINES[e_phys]->presets[pp].name, c0, c1, c1 - c0,
           (c1 - c0) * 100 / (c0 - c_idle), c_idle);
    printf("mod: cost: 4 parts (DIGITAL / its FM6 conversion 8 + PHASE 8 + PHYS 4 + TRIO 4 asked, the budget plays 8), every slot of "
           "every part active: %.0f -> %.0f (+%.1f %%)\n", m0, m1, (m1 - m0) * 100 / m0);
    check("cost: 4 active slots add at most a few percent (PHYS part, the 4-part mix)",
          (c1 - c0) * 100 / (c0 - c_idle) <= MOD_COST_MAX && (m1 - m0) * 100 / m0 <= MOD_COST_MAX);
}

/* ------------------------------------------------------------------ 5 --- */
static FILE *demo_open(const char *dir, const char *name, uint32_t frames)
{
    char path[512];
    FILE *f;
    snprintf(path, sizeof path, "%s/%s.wav", dir, name);
    f = fopen(path, "wb");
    if (f)
        wav_hdr(f, frames);
    return f;
}
static void demo_blocks(FILE *f, uint32_t n)
{
    uint32_t i;
    while (n--) {
        blocks(1);
        for (i = 0; i < CTL; i++)
            wav_put(f, out_buf[2u * i], out_buf[2u * i + 1u]);
    }
}

static int demos(const char *dir)
{
    uint32_t e, k, n = 0;
    FILE *f;
    track_t *t = &trk[0];
    /* LFO -> CUT: ANALOG SAW LEAD, a held chord, a slow sine LFO opens and closes the filter */
    fresh(0, 0);
    t->p[P_LRATE] = 30;
    slot(t, 0, MS_LFO, MD_CUT, 48);
    if ((f = demo_open(dir, "lfo_cut", 6u * FS / CTL * CTL))) {
        trk_note_on(t, 48, 100);
        trk_note_on(t, 55, 100);
        trk_note_on(t, 60, 100);
        demo_blocks(f, 5u * FS / CTL);
        trk_note_off(t, 48);
        trk_note_off(t, 55);
        trk_note_off(t, 60);
        demo_blocks(f, FS / CTL);
        fclose(f);
        n++;
    }
    /* VEL -> AMP: DIGITAL E.PIANO (without FELUCCA_FM4: converted, FM6), the same note at velocities 10 .. 127, twice as much dynamics */
    fresh(1, 0);
    slot(t, 0, MS_VEL, MD_AMP, 63);
    slot(t, 1, MS_VEL, MD_CUT, 30);
    if ((f = demo_open(dir, "vel_amp", 16u * (FS / 4u / CTL) * CTL + FS / CTL * CTL))) {
        for (k = 0; k < 16u; k++) {
            trk_note_on(t, 60u + (k & 3u) * 4u, 10u + k * 117u / 15u);
            demo_blocks(f, FS / 4u / CTL);
            trk_note_off(t, 60u + (k & 3u) * 4u);
        }
        demo_blocks(f, FS / CTL);
        fclose(f);
        n++;
    }
    /* MODW -> VIB: LOFI WAVE LEAD, the mod wheel (CC1) rises over 4 s: vibrato from none to deep */
    e = eng_by_name("LOFI");
    fresh(e, preset_by_name(e, "WAVE LEAD"));
    t->p[P_LRATE] = 70;
    t->p[P_LD_PIT] = 0;
    t->p[P_LFADE] = 0;
    slot(t, 0, MS_MODW, MD_VIB, 12);
    if ((f = demo_open(dir, "modw_vib", 5u * FS / CTL * CTL))) {
        trk_note_on(t, 69, 100);
        for (k = 0; k < 4u * FS / CTL; k++) {
            if (k % 32u == 0u)
                pkt(0xB0, 1, k * 127u / (4u * FS / CTL));
            demo_blocks(f, 1);
        }
        trk_note_off(t, 69);
        demo_blocks(f, FS / CTL);
        fclose(f);
        n++;
    }
    /* LFO -> TRIO PW: TRIO ARP LEAD's pulse width swept by a triangle LFO */
    e = eng_by_name("TRIO");
    fresh(e, preset_by_name(e, "ARP LEAD"));
    t->p[P_LRATE] = 45;
    t->p[P_LWAVE] = 1;
    t->p[P_AMODE] = 0;
    t->p[P_VOICE] = V_POLY;
    slot(t, 0, MS_LFO, MD_E1 + (int32_t)edit_by_label(e, "PW", 7), 40);
    if ((f = demo_open(dir, "lfo_trio_pw", 5u * FS / CTL * CTL))) {
        trk_note_on(t, 57, 100);
        demo_blocks(f, 4u * FS / CTL);
        trk_note_off(t, 57);
        demo_blocks(f, FS / CTL);
        fclose(f);
        n++;
    }
    /* AT -> WHEEL DRV: an organ chord, channel aftertouch pushes the drive up and down */
    e = eng_by_name("WHEEL");
    fresh(e, 0);
    slot(t, 0, MS_AT, MD_E1 + (int32_t)edit_by_label(e, "DRIVE", 6), 63);
    slot(t, 1, MS_AT, MD_CUT, 20);
    if ((f = demo_open(dir, "at_wheel_drv", 6u * FS / CTL * CTL))) {
        trk_note_on(t, 48, 100);
        trk_note_on(t, 55, 100);
        trk_note_on(t, 64, 100);
        for (k = 0; k < 5u * FS / CTL; k++) {
            uint32_t ph = k * 254u / (5u * FS / CTL);
            if (k % 16u == 0u)
                pkt(0xD0, ph < 127u ? ph : 254u - ph, 0);
            demo_blocks(f, 1);
        }
        trk_note_off(t, 48);
        trk_note_off(t, 55);
        trk_note_off(t, 64);
        demo_blocks(f, FS / CTL);
        fclose(f);
        n++;
    }
    printf("mod: %u demos in %s (lfo_cut, vel_amp, modw_vib, lfo_trio_pw, at_wheel_drv)\n", n, dir);
    return n == 5u;
}

/* (Skiff phase 9) ENV 2 (voice.c env2_tick), a MOD source of its own: its own times (a pluck under a slow amp attack),
 * released with the gate, back to 0; not run without a slot of it */
static void test_env2(void)
{
    track_t *t = &trk[0];
    uint32_t i, peak_at = 0;
    int32_t top = 0, amp_at_top = 0;
    fresh(0, 0);
    t->p[P_ATK] = 100;                                  /* a slow amp attack */
    t->p[P_EG2_ATK] = 0;
    t->p[P_EG2_DEC] = 30;
    t->p[P_EG2_SUS] = 0;
    t->p[P_EG2_REL] = 20;
    slot(t, 0, MS_ENV2, MD_CUT, 60);
    trk_note_on(t, 60, 100);
    for (i = 0; i < 400u; i++) {                        /* 290 ms */
        blocks(1);
        if (t->v[t->m_vi].env2 > top) {
            top = t->v[t->m_vi].env2;
            peak_at = i;
            amp_at_top = t->v[t->m_vi].env;
        }
    }
    check("ENV 2 (phase 9): its own times, a pluck at once under a slow amp attack",
          top == 1 << 24 && peak_at < 4u && amp_at_top < (1 << 20) && t->v[t->m_vi].env2 < top / 4 &&
          t->v[t->m_vi].env > (1 << 21) && t->m_env2 == t->v[t->m_vi].env2 >> 9);
    t->p[P_EG2_SUS] = 127;
    trk_note_off(t, 60);
    blocks(400);
    check("  released with the gate, back to 0", !t->v[t->m_vi].env2 && !t->v[t->m_vi].stage2);
    fresh(0, 0);
    trk_note_on(t, 60, 100);
    blocks(50);
    check("  no slot of it: not run (ENV 2 stays 0)", !t->v[t->m_vi].env2 && t->v[t->m_vi].stage2 == 1u);
}

/* (mutable-seq) ENV 3 (voice.c eg3_tick): ENV 2's twin, its own times; the CURVES (eg_curved): the times kept, the
 * shapes bent (SOFT a slow start up and a near-linear way down, PUNCH the other way), no jump at a turn */
static int32_t eg_run(int32_t c, uint32_t stage, uint32_t ticks, uint32_t at, int32_t *at_v)
{
    int32_t e = stage == 1u ? 0 : 1 << 24;
    uint8_t st = (uint8_t)stage;
    uint32_t i;
    for (i = 1; i <= ticks && st == stage; i++) {
        if (c)
            e = eg_curved(e, &st, 0, (1u << 24) / 100u, 0, 301466u / 100u, c);
        else if (stage == 1u)
            e += (1 << 24) / 100, st = e >= (1 << 24) ? 2 : 1;
        else
            e -= mulq16(e, 301466u / 100u);
        if (i == at)
            *at_v = e;
    }
    return (int32_t)i - 1;
}
static void test_env3_curves(void)
{
    track_t *t = &trk[0];
    uint32_t i;
    int32_t top = 0, vs, vp, vl, ve, n;
    int ok;
    fresh(0, 0);
    t->p[P_EG3_ATK] = 0;
    t->p[P_EG3_DEC] = 30;
    t->p[P_EG3_SUS] = 0;
    t->p[P_EG3_REL] = 20;
    slot(t, 0, MS_ENV3, MD_CUT, 60);
    trk_note_on(t, 60, 100);
    for (i = 0; i < 400u; i++) {
        blocks(1);
        if (t->v[t->m_vi].env3 > top)
            top = t->v[t->m_vi].env3;
    }
    ok = top == 1 << 24 && t->v[t->m_vi].env3 < top / 4 && !t->v[t->m_vi].env2 && t->m_env3 == t->v[t->m_vi].env3 >> 9;
    t->p[P_EG3_SUS] = 127;
    trk_note_off(t, 60);
    blocks(400);
    check("(mutable-seq) ENV 3: its own times, a MOD source (ENV 2 not run), released with the gate",
          ok && !t->v[t->m_vi].env3 && !t->v[t->m_vi].stage3 && str_eq(N_MSRC[MS_ENV3], "ENV 3"));
    ok = 1;                                             /* the attack over 100 ticks: SOFT halfway low, PUNCH high */
    n = eg_run(63, 1, 200, 50, &vs); ok &= n >= 90 && n <= 110 && vs < (1 << 23) * 6 / 10;
    n = eg_run(-63, 1, 200, 50, &vp); ok &= n >= 90 && n <= 110 && vp > (1 << 23) * 14 / 10;
    n = eg_run(20, 1, 200, 50, &vl); ok &= n >= 90 && n <= 110 && vl < (1 << 23) && vl > vs;
    check("  CURVE: the attack's time kept (100 ticks +-10 %), SOFT starts slow, PUNCH fast, between as turned", ok);
    eg_run(0, 3, 50, 25, &ve);                          /* the release: ~99 % in 100 ticks as ever */
    n = eg_run(63, 3, 300, 25, &vs); ok = n >= 85 && n <= 115 && vs > ve && vs > (1 << 24) / 10 * 7;   /* (SOFT: to 0, more of it held) */
    eg_run(-63, 3, 300, 25, &vp); ok &= vp < ve;
    check("  CURVE: the release SOFT near linear (to 0 in its time), PUNCH faster at first", ok);
    fresh(0, 0);
    t->p[P_ATK] = 60; t->p[P_REL] = 60;                 /* a turn mid-note: no jump */
    trk_note_on(t, 60, 100);
    blocks(20);
    vs = t->v[0].env;
    t->p[P_ECRV] = 63;
    blocks(1);
    ok = t->v[0].env >= vs && t->v[0].env - vs < (1 << 21);
    trk_note_off(t, 60);
    blocks(1);
    vs = t->v[0].env;
    t->p[P_ECRV] = -63;
    blocks(1);
    ok &= t->v[0].env <= vs && vs - t->v[0].env < (1 << 22);
    blocks(2000);
    check("  CURVE turned mid-note: the amp envelope goes on from where it is, ends, its voice free",
          ok && !t->v[0].env && !t->v[0].active);
}

/* (mutable-seq) LFO B..D's MODEs at a note: CYCLE runs on, TRIG starts over, RND TRG heads somewhere new from where
 * it is, ONE-SHOT runs its cycle */
static void test_lfox_trig(void)
{
    track_t *t = &trk[0];
    lfox_t *l = lfox[0];
    uint32_t ph0;
    int ok;
    fresh(0, 0);
    t->p[P_XBMODE] = LXM_CYCLE; t->p[P_XCMODE] = LXM_TRIG; t->p[P_XDMODE] = LXM_RTRIG;
    t->p[P_XBRATE] = t->p[P_XCRATE] = t->p[P_XDRATE] = 40;
    slot(t, 0, MS_LFOB, MD_CUT, 10); slot(t, 1, MS_LFOC, MD_CUT, 10); slot(t, 2, MS_LFOD, MD_CUT, 10);
    blocks(300);
    ph0 = l[0].ph;
    l[2].to = 1234;
    trk_note_on(t, 60, 100);
    ok = l[0].ph == ph0 && l[1].ph == 0 && l[1].run && l[2].ph == 0 && l[2].from == l[2].lp && l[2].to != 1234;
    blocks(10);
    ok &= l[1].ph != 0 && l[0].ph != ph0;
    trk_note_off(t, 60);
    check("(mutable-seq) LFO B..D at a note: CYCLE runs on, TRIG starts over, RND TRG a new value from where it is",
          ok && str_eq(N_LXMODE[LXM_TRIG], "TRIG") && str_eq(N_LXMODE[LXM_RTRIG], "RND TRG"));
}

/* ((ms14) LFO 2..4's POLARITY: UNI runs 0..+1 (as ONE-SHOT), a one-sided source; BI around 0 as before */
static void test_lfox_pol(void)
{
    track_t *t = &trk[0];
    lfox_t *l = lfox[0];
    int32_t lo[3] = {99999, 99999, 99999}, hi[3] = {-99999, -99999, -99999};
    uint32_t i, j;
    int ok;
    fresh(0, 0);
    t->p[P_XBMODE] = t->p[P_XCMODE] = LXM_CYCLE; t->p[P_XDMODE] = LXM_RANDOM;
    t->p[P_XBRATE] = t->p[P_XCRATE] = t->p[P_XDRATE] = 90;
    t->p[P_XBPOL] = 1; t->p[P_XCPOL] = 0; t->p[P_XDPOL] = 1;
    for (i = 0; i < 2000u; i++) {
        blocks(1);
        for (j = 0; j < 3u; j++) {
            lo[j] = l[j].out < lo[j] ? l[j].out : lo[j];
            hi[j] = l[j].out > hi[j] ? l[j].out : hi[j];
        }
    }
    ok = lo[0] >= 0 && hi[0] > 30000 && lo[0] < 2000 && lo[1] < -30000 && hi[1] > 30000 && lo[2] >= 0 && hi[2] > 16000;
    ok &= MS_ONESIDED(t, MS_LFOB) && !MS_ONESIDED(t, MS_LFOC) && MS_ONESIDED(t, MS_LFOD);
    ok &= str_eq(N_MSRC[MS_LFOB], "LFO 2") && str_eq(N_MSRC[MS_LFOD], "LFO 4") && str_eq(N_MSRC[MS_LFO], "LFO 1");
    check("(ms14) LFO 2..4 POLARITY: UNI 0..+1 and one-sided, BI around 0; named LFO 1..4", ok);
}

/* ((ms15) the matrix in order: SOURCE and DEST step through MSRC_ORDER / MDST_ORDER, each value once; the envelopes'
 * ATK .. REL as destinations, for the block (the stored value back after); the LFOs to 200 s a cycle */
static void test_ms15(void)
{
    track_t *t = &trk[0];
    uint32_t i, seen;
    uint64_t seen2 = 0, seen3 = 0;
    int ok = 1;
    char v[16];
    const char *u;
    for (seen = 0, i = 0; i < MS_N; i++)
        seen |= 1u << MSRC_ORDER[i];
    ok &= seen == (1u << MS_N) - 1u;
    for (i = 0; i < MD_N; i++) {
        if (MDST_ORDER[i] < 64u) seen2 |= 1ull << MDST_ORDER[i];
        else seen3 |= 1ull << (MDST_ORDER[i] - 64u);
    }
    ok &= seen2 == ~0ull && seen3 == (1ull << (MD_N - 64u)) - 1u;
    ok &= mod_order_step(MSRC_ORDER, MS_N, MS_LFO, 1) == MS_LFOB && mod_order_step(MSRC_ORDER, MS_N, MS_LFOD, 1) == MS_ENV &&
          mod_order_step(MSRC_ORDER, MS_N, MS_ENV3, 1) == MS_SLEW && mod_order_step(MSRC_ORDER, MS_N, MS_SH, 1) == MS_M1 &&
          mod_order_step(MSRC_ORDER, MS_N, MS_M1 + 7, 1) == MS_KEY && mod_order_step(MSRC_ORDER, MS_N, MS_EXPR, 5) == MS_EXPR &&
          mod_order_step(MSRC_ORDER, MS_N, MS_OFF, -3) == MS_OFF;
    ok &= mod_order_step(MDST_ORDER, MD_N, MD_PITCH, 1) == MD_E1 && mod_order_step(MDST_ORDER, MD_N, MD_E1 + 7, 1) == MD_CUT &&
          mod_order_step(MDST_ORDER, MD_N, MD_INS + 3, 1) == MD_FX && mod_order_step(MDST_ORDER, MD_N, MD_FX + 16, 1) == MD_VEL &&
          mod_order_step(MDST_ORDER, MD_N, MD_G1 + 7, 1) == MD_RATE && mod_order_step(MDST_ORDER, MD_N, MD_LX + 8, 1) == MD_ENVP &&
          mod_order_step(MDST_ORDER, MD_N, MD_ENVP + 11, 1) == MD_MAC && MDST_ORDER[MD_N - 1] == MD_MAC + 7;
    ok &= str_eq(N_MDST[MD_ENVP], "ENV1 ATK") && str_eq(N_MDST[MD_ENVP + 11], "ENV3 REL") && str_eq(N_MSRC[MS_ENV], "ENV 1");
    check("(ms15) MOD's SOURCE and DEST in order: LFOs, ENVs, SLEW RAND S&H, MACROs, the player's; PITCH, EDIT, .., MACROs",
          ok);
    fresh(0, 0);                                        /* MODW (held at full) on ENV1 ATK and ENV2 SUS, for the block */
    t->p[P_ATK] = 10;
    t->p[P_EG2_SUS] = 100;
    t->mw = 127;
    slot(t, 0, MS_MODW, MD_ENVP, 32);
    slot(t, 1, MS_MODW, MD_ENVP + 6, -32);
    ok = mod_begin(t) && t->p[P_ATK] > 60 && t->p[P_ATK] < 80 && t->p[P_EG2_SUS] > 30 && t->p[P_EG2_SUS] < 50;
    mod_end(t);
    ok &= t->p[P_ATK] == 10 && t->p[P_EG2_SUS] == 100;
    check("(ms15) ENV1 ATK, ENV2 SUS .. as destinations: AMT 32 at a full source half the range, for the block", ok);
    ok = LFO_INC[0] > 0u && LFO_INC[0] * 50u < LFO_INC[32] && LFO_INC[32] < LFO_INC[33];
    param_format(&TP[P_LRATE], 0, v, &u);
    ok &= str_eq(v, "200") && str_eq(u, "s");
    param_format(&TP[P_LRATE], 60, v, &u);
    ok &= str_eq(u, "Hz");
    check("(ms15) LFO RATE down to 200 s a cycle (from 32 up as before), shown in seconds below 0.1 Hz", ok);
}

/* (Skiff 1.3.2) LFO DEST PITCH's curve (voice.c lfo_pitch): squared, 63 the +-11.8 semitones it always reached, 8 the
 * +-19 cents that 1 was up to 1.3.1, 1 under a cent; deeper with every step, its sign kept; and smooth: across a
 * cycle the pitch moves by less than half a cent at a time (whole 1/16 semitones alone moved in 6.25-cent stairs) */
static double lfo_cents(int32_t lfo, int32_t d)
{
    int32_t p16, fine;
    lfo_pitch(lfo, d, &p16, &fine);
    return p16 * 6.25 + fine / 2.367;
}
static void test_vibrato(void)
{
    char what[200];
    double c63 = lfo_cents(32767, 63), c8 = lfo_cents(32767, 8), c1 = lfo_cents(32767, 1), cm8 = lfo_cents(32767, -8);
    double prev = 0, jump = 0;
    int32_t d, i, up = 1;
    for (d = 1; d <= 63; d++) {
        up &= lfo_cents(32767, d) > prev;
        prev = lfo_cents(32767, d);
    }
    prev = lfo_cents(-32767, 4);
    for (i = -32767; i <= 32767; i += 256) {
        double c = lfo_cents(i, 4);
        jump = fabs(c - prev) > jump ? fabs(c - prev) : jump;
        prev = c;
    }
    snprintf(what, sizeof what, "LFO DEST PITCH squared: 63 %.0f ct, 8 %.1f, 1 %.2f, -8 %.1f; every step deeper; "
             "steps of %.2f ct at 4", c63, c8, c1, cm8, jump);
    check(what, c63 > 1170 && c63 < 1190 && c8 > 18 && c8 < 20 && c1 > 0 && c1 < 1 && cm8 < -18 && cm8 > -20.5 &&
          up && jump < 0.5);
}

int main(int argc, char **argv)
{
    test_off();
    test_math();
    test_midi();
    test_cost();
    test_env2();
    test_env3_curves();
    test_lfox_trig();
    test_lfox_pol();
    test_ms15();
    test_vibrato();
    if (argc > 1)
        check("demos written", demos(argv[1]));
    printf("%s\n", bad ? "MOD MATRIX TEST FAILED" : "mod matrix test passed");
    return bad != 0;
}
