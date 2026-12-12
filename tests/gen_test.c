/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 slicetwo */
/* (mutable-seq) The generators (src/gen.c: SEQ > GENERATE, EUCLID, GRIDS, MARBLES) on the real sequencer and UI sources
 * (with the stubs of tests/ui_test.c):
 *   EUCLID     each lane's ring (HITS STEPS ROTATE) against the reference spread, past the pattern's LENGTH (polymeters);
 *              a lane at GRID plays its pattern; RESET LOOP restarts the rings with each pass.
 *   GRIDS      the map's node at MAP X / Y 0 (DENSITY full: every step with a level), density 0 silent; KICK SNARE
 *              CL HAT only, the other lanes their pattern; a melodic track ignores it.
 *   MARBLES    T ALL a note each step, COIN by T BIAS, PATTERN on the pattern's notes only (a chord's shape kept);
 *              STEPS on the SCALE, its strongest notes at the top; RANGE; SPREAD 0 all BIAS; DEJA VU at the middle a
 *              loop of LENGTH; a RATCH step's parts at the generated pitch.
 *   LOCKS      T LOCK / X LOCK (SEQ TOOLS' black keys 1, 2): that section's loop exactly, DEJA VU at 0 or past the
 *              middle; the other free; the keys latch them (a kit's black keys still pick lanes).
 *   MOD        the matrix's G1..G8 at each step: MOD WHEEL on MARBLES' BIAS (G2) takes the notes up, on EUCLID's
 *              KICK HITS (G1) brings the lane in; the DEST named by the generator.
 *   PAGES      EUCLID / GRIDS / MARBLES shown with GENERATE on them, only where the engine can play it; the block
 *              takes a generator's defaults when it changes (gen_adopt).
 *   PRINT      KNOB 4 + OCT+ writes the generator into steps 1..LEN (DEJA VU's loop as it plays), GENERATE OFF, one undo.
 *   STORED     the ids 148..174 by SID; a user preset record holds them all.
 * Built and run by tests/run_tests.sh. */
#define UI_TEST_NO_MAIN 1
#include "ui_test.c"

/* track 1: LEN len at 1/16, GATE full, no swing, the engine e, empty; GENERATE g (its block's defaults) */
static track_t *gen_track(uint32_t e, uint32_t len, uint32_t g)
{
    track_t *t;
    ui_power_on();
    sel_set(0);
    t = &trk[0];
    track_defaults_steps(t);
    motion_clear(t);
    t->eng_req = t->engine = (uint8_t)e;
    t->p[P_SLEN] = (int16_t)len;
    t->p[P_SDIV] = 2;
    t->p[P_SGATE] = 127;
    t->p[P_SSWING] = 0;
    t->p[P_VOICE] = V_POLY;
    t->p[P_GOWN] = 0;
    song.g[G_SWING] = 0;
    song.g[G_BPM] = 120;
    t->p[P_GEN] = (int16_t)g;
    gen_adopt(t);
    return t;
}

/* n steps played from PLAY: each step's sounding notes (out[i][0] the count, then the notes), as it starts */
#define MAXS 96
static uint8_t played[MAXS][1 + 4 + NLANE];
static void play_steps(track_t *t, uint32_t n)
{
    uint32_t got = 0, b, last = 0xFFFFu, i;
    memset(played, 0, sizeof played);
    seq_start();
    for (b = 0; got < n && b < 4000000u; b++) {
        seq_tick(t, CTL);
        if (t->seq_idx != last) {
            last = t->seq_idx;
            played[got][0] = t->seq_n;
            for (i = 0; i < t->seq_n && i < 4u + NLANE; i++)
                played[got][1 + i] = t->seq_notes[i];
            got++;
        }
    }
    seq_stop();
}
static uint32_t lanes_of(uint32_t i)                    /* step i's lane hits, a bit each */
{
    uint32_t m = 0, k, l;
    for (k = 0; k < played[i][0]; k++)
        for (l = 0; l < NLANE; l++)
            if (played[i][1 + k] == DRUM_LANE_NOTE[l])
                m |= 1u << l;
    return m;
}
static int ref_eu(uint32_t i, uint32_t k, uint32_t n, uint32_t r)
{
    return ((((i % n) + n - r % n) % n) * k) % n < k;
}

static int euclid_live(void)
{
    int bad = 0, ok = 1;
    uint32_t i;
    track_t *t = gen_track(ENGI_DRUM, 16, GEN_EUCLID);
    ok &= t->p[P_GOWN] == GEN_EUCLID && t->p[P_EUSTP0] == 16 && t->p[P_EUHIT0] == 0;
    bad += check("gen: GENERATE EUCLID: the block takes EUCLID's defaults (STEPS 16, HITS GRID)", ok);
    t->p[P_EUHIT0 + 0] = 3; t->p[P_EUSTP0 + 0] = 8;                      /* KICK 3 / 8 */
    t->p[P_EUHIT0 + 1] = 2; t->p[P_EUSTP0 + 1] = 5; t->p[P_EUROT0 + 1] = 1;   /* SNARE 2 / 5, turned 1 */
    t->p[P_EUHIT0 + 3] = 7; t->p[P_EUSTP0 + 3] = 7;                      /* CL HAT every step */
    t->step[4].time = ST_NOTE; t->step[4].hit = 1u << 2;                 /* CLAP: its pattern, step 5 */
    t->step[2].time = ST_NOTE; t->step[2].hit = 1u << 0;                 /* a KICK in the pattern: the ring's instead */
    play_steps(t, 48);
    for (ok = 1, i = 0; i < 48u; i++) {
        uint32_t m = lanes_of(i);
        ok &= ((m >> 0) & 1u) == (uint32_t)ref_eu(i, 3, 8, 0);
        ok &= ((m >> 1) & 1u) == (uint32_t)ref_eu(i, 2, 5, 1);
        ok &= ((m >> 3) & 1u) == 1u;
        ok &= ((m >> 2) & 1u) == (i % 16u == 4u);
        ok &= !((m >> 4) & 1u);
    }
    bad += check("gen: EUCLID: KICK 3/8, SNARE 2/5 +1, HAT 7/7 ring on over 3 passes of LEN 16 (polymeters); CLAP at "
                 "GRID plays its pattern; the pattern's own KICK gives way to the ring", ok);
    t->p[P_GRST] = GRST_LOOP;
    play_steps(t, 48);
    for (ok = 1, i = 0; i < 48u; i++)
        ok &= ((lanes_of(i) >> 1) & 1u) == (uint32_t)ref_eu(i % 16u, 2, 5, 1);
    bad += check("gen: EUCLID RESET LOOP: the rings start again with each pass of the pattern", ok);
    t->p[P_EUHIT0 + 0] = 32; t->p[P_EUSTP0 + 0] = 4;                     /* HITS past STEPS: every step */
    play_steps(t, 8);
    for (ok = 1, i = 0; i < 8u; i++)
        ok &= (lanes_of(i) & 1u) == 1u;
    bad += check("gen: EUCLID: HITS above STEPS clamped (every step)", ok);
    t->p[P_GEN] = GEN_OFF;
    play_steps(t, 16);
    for (ok = 1, i = 0; i < 16u; i++)
        ok &= lanes_of(i) == (i == 2u ? 1u : i == 4u ? 4u : 0u);
    bad += check("gen: GENERATE OFF: the pattern exactly as it is", ok);
    return bad;
}

static int grids(void)
{
    int bad = 0, ok = 1;
    uint32_t i, nd = GRD_MAP[0][0];
    track_t *t = gen_track(ENGI_DRUM, 16, GEN_GRIDS);
    ok &= t->p[P_GOWN] == GEN_GRIDS && t->p[P_GRX] == 64 && t->p[P_GRDK] == 80;
    bad += check("gen: GENERATE GRILL: the block takes GRILL' defaults (MAP X 64, KICK 80)", ok);
    t->p[P_GRX] = 0; t->p[P_GRY] = 0; t->p[P_GRCHAOS] = 0;
    t->p[P_GRDK] = 127; t->p[P_GRDS] = 127; t->p[P_GRDH] = 127;          /* every step with a level above 1 */
    t->step[3].time = ST_NOTE; t->step[3].hit = 1u << 5;                 /* TOM: the pattern's */
    play_steps(t, 64);
    for (ok = 1, i = 0; i < 64u; i++) {
        uint32_t m = lanes_of(i), s = i % 32u;
        ok &= (m & 1u) == (GRD_NODE[nd][s] > 1u);
        ok &= ((m >> 1) & 1u) == (GRD_NODE[nd][32u + s] > 1u);
        ok &= ((m >> 3) & 1u) == (GRD_NODE[nd][64u + s] > 1u);
        ok &= ((m >> 5) & 1u) == (i % 16u == 3u);
    }
    bad += check("gen: GRILL at X 0 Y 0: node 10's 32 steps on KICK SNARE CL HAT, twice over LEN 16; TOM its pattern", ok);
    t->p[P_GRDK] = 0; t->p[P_GRDS] = 0; t->p[P_GRDH] = 0;
    t->step[0].time = ST_NOTE; t->step[0].hit = 1u;
    play_steps(t, 32);
    for (ok = 1, i = 0; i < 32u; i++)
        ok &= (lanes_of(i) & 0xBu) == 0u;
    bad += check("gen: GRILL densities 0: KICK SNARE CL HAT silent (the pattern's KICK too)", ok);
    t->p[P_GRX] = 127; t->p[P_GRY] = 127; t->p[P_GRCHAOS] = 127;
    t->p[P_GRDK] = 64; t->p[P_GRDS] = 64; t->p[P_GRDH] = 64;
    play_steps(t, 64);                                  /* (the map's far corner, CHAOS full: in range, no crash) */
    bad += check("gen: GRILL at the map's far corner with CHAOS full plays", 1);
    {
        track_t *m = gen_track(ENGI_FM6, 16, GEN_GRIDS);
        m->step[0] = (step_t){.note = {60}, .n = 1, .time = ST_NOTE};
        play_steps(m, 16);
        for (ok = 1, i = 0; i < 16u; i++)
            ok &= played[i][0] == (i == 0u) && (i || played[i][1] == 60);
        bad += check("gen: GRILL on a melodic track: nothing generated (its pattern plays)", ok && gen_mode(m) == GEN_OFF);
    }
    return bad;
}

static int in_scale(const track_t *t, uint32_t n)
{
    return (int)((scale_mask(t) >> ((n - (uint32_t)t->p[P_ROOT] + 120u) % 12u)) & 1u);
}
static int marbles(void)
{
    int bad = 0, ok = 1;
    uint32_t i, k, same;
    track_t *t = gen_track(ENGI_FM6, 16, GEN_MARBLES);
    ok &= t->p[P_GOWN] == GEN_MARBLES && t->p[P_MBT] == MBT_ALL && t->p[P_MBLEN] == 8 && t->p[P_MBRANGE] == 2;
    bad += check("gen: GENERATE BOXIES: the block takes BOXIES' defaults (T ALL, LENGTH 8, RANGE 2)", ok);
    t->p[P_SCALE] = 1;                                  /* MAJ */
    t->p[P_ROOT] = 2;                                   /* D */
    play_steps(t, 64);
    for (ok = 1, i = 0; i < 64u; i++)
        ok &= played[i][0] == 1u && in_scale(t, played[i][1]) && played[i][1] >= 50u && played[i][1] <= 74u;
    bad += check("gen: BOXIES T ALL: a note every step, in D major (STEPS 64), within RANGE 2 (D3..D5)", ok);
    t->p[P_MBSTEPS] = 127;
    play_steps(t, 32);
    for (ok = 1, i = 0; i < 32u; i++)
        ok &= played[i][0] == 1u && (played[i][1] + 10u) % 12u == 0u;
    bad += check("gen: BOXIES STEPS full: the root alone (D)", ok);
    t->p[P_MBSTEPS] = 106;                              /* about half of the 7: the root, fifth, third (and seventh) */
    play_steps(t, 64);
    for (ok = 1, i = 0; i < 64u; i++) {
        uint32_t pc = (played[i][1] + 10u) % 12u;
        ok &= pc == 0u || pc == 7u || pc == 4u || pc == 11u;
    }
    bad += check("gen: BOXIES STEPS 106: the scale's strongest notes only (root, fifth, third, seventh)", ok);
    t->p[P_MBSTEPS] = 0;
    t->p[P_MBSPRD] = 0;
    t->p[P_MBBIAS] = 127;
    play_steps(t, 16);
    for (ok = 1, i = 0; i < 16u; i++)
        ok &= played[i][0] == 1u && played[i][1] == 74u;
    bad += check("gen: BOXIES SPREAD 0 BIAS full: always the range's top (D5), chromatic (STEPS 0)", ok);
    t->p[P_MBSPRD] = 64; t->p[P_MBBIAS] = 64; t->p[P_MBSTEPS] = 64;
    t->p[P_MBDEJA] = 64; t->p[P_MBLEN] = 4;
    play_steps(t, 40);
    for (ok = 1, i = 0; i + 4u < 40u; i++)
        ok &= played[i][1] == played[i + 4u][1];
    bad += check("gen: BOXIES DEJA VU at the middle, LENGTH 4: a loop of 4 notes", ok);
    t->p[P_MBDEJA] = 0;
    play_steps(t, 40);
    for (same = 0, i = 0; i + 4u < 40u; i++)
        same += played[i][1] == played[i + 4u][1];
    bad += check("gen: BOXIES DEJA VU 0: new notes (no loop of 4)", same < 30u);
    t->p[P_MBT] = MBT_COIN; t->p[P_MBTBIAS] = 0;
    play_steps(t, 32);
    for (ok = 1, i = 0; i < 32u; i++)
        ok &= played[i][0] == 0u;
    t->p[P_MBTBIAS] = 127;
    play_steps(t, 32);
    for (i = 0; i < 32u; i++)
        ok &= played[i][0] == 1u;
    t->p[P_MBTBIAS] = 64;
    play_steps(t, 64);
    for (k = 0, i = 0; i < 64u; i++)
        k += played[i][0];
    ok &= k > 12u && k < 52u;
    bad += check("gen: BOXIES T COIN: T BIAS 0 never, full always, half about half", ok);
    t->p[P_MBT] = MBT_PATTERN;
    t->step[0] = (step_t){.note = {60, 64, 67}, .n = 3, .time = ST_NOTE};
    t->step[8] = (step_t){.note = {48}, .n = 1, .time = ST_NOTE};
    play_steps(t, 32);
    for (ok = 1, i = 0; i < 32u; i++) {
        if (i % 16u == 0u)
            ok &= played[i][0] == 3u && played[i][2] == played[i][1] + 4u && played[i][3] == played[i][1] + 7u;
        else if (i % 16u == 8u)
            ok &= played[i][0] == 1u && in_scale(t, played[i][1]);
        else
            ok &= played[i][0] == 0u;
    }
    bad += check("gen: BOXIES T PATTERN: the pattern's NOTE steps only, re-pitched; a chord keeps its shape", ok);
    {                                                   /* ((ms15) T MODE VARY: Marbles' X fed the pattern's notes) */
        int16_t keep[P_COUNT];
        step_t ks[NSTEP];
        uint32_t n60, n62, n67, other, oct, j, x;
        memcpy(keep, t->p, sizeof keep);
        memcpy(ks, t->step, sizeof ks);
        t->p[P_MBT] = MBT_VARY; t->p[P_MBSPRD] = 64; t->p[P_MBBIAS] = 64; t->p[P_MBRANGE] = 1; t->p[P_MBDEJA] = 0;
        t->p[P_MBXLOCK] = 0; t->p[P_SLEN] = 16;
        memset(t->step, 0, sizeof t->step);
        t->step[0] = (step_t){.note = {60, 64, 67}, .n = 3, .time = ST_NOTE};
        t->step[8] = (step_t){.note = {62}, .n = 1, .time = ST_NOTE};
        play_steps(t, 96);
        for (ok = 1, i = 0; i < 96u; i++)
            ok &= i % 8u ? played[i][0] == 0u :
                  i % 16u ? played[i][0] == 1u && (played[i][1] == 60u || played[i][1] == 62u) :
                  played[i][0] == 3u && (played[i][1] == 60u || played[i][1] == 62u) &&
                  played[i][2] == played[i][1] + 4u && played[i][3] == played[i][1] + 7u;
        bad += check("gen: (ms15) BOXIES VARY: the pattern's beats, every note one of the pattern's own; a chord's shape kept",
                     ok);
        t->step[4] = (step_t){.note = {60}, .n = 1, .time = ST_NOTE};   /* 60 three times, 62 once, 67 once */
        t->step[12] = (step_t){.note = {60}, .n = 1, .time = ST_NOTE};
        t->step[10] = (step_t){.note = {67}, .n = 1, .time = ST_NOTE};
        t->step[8].note[0] = 62;
#define DRAWS(sp, bi, rg)                                                                                          \
        do {                                                                                                       \
            t->p[P_MBSPRD] = (sp); t->p[P_MBBIAS] = (bi); t->p[P_MBRANGE] = (rg);                                  \
            n60 = n62 = n67 = other = oct = 0;                                                                     \
            for (j = 0; j < 4000u; j++) {                                                                          \
                x = mb_vary(t, 0, rng());                                                                          \
                n60 += x % 12u == 0u; n62 += x % 12u == 2u; n67 += x % 12u == 7u;                                  \
                other += x != 60u && x != 62u && x != 67u && (x < 72u || (x - 60u) % 12u != 0u) &&                 \
                         (x < 72u || (x - 62u) % 12u != 0u) && (x < 72u || (x - 67u) % 12u != 0u);                  \
                oct += x >= 72u;                                                                                   \
            }                                                                                                      \
        } while (0)
        DRAWS(64, 64, 1);
        ok = !other && !oct && n60 > 2200u && n60 < 2600u && n62 > 600u && n62 < 1000u && n67 > 600u && n67 < 1000u;
        DRAWS(0, 64, 1);
        ok &= n60 > 1100u && n60 < 1600u && n62 > 1100u && n67 > 1100u;
        DRAWS(127, 64, 1);
        ok &= n60 > 3100u;                             /* (9 against 1 and 1, as counts: 82 %) */
        bad += check("gen: (ms15) VARY: a note as likely as it is common (SPREAD 64: 3 of 5), 0 all alike, 127 the common "
                     "far more", ok);
        DRAWS(0, 0, 1);
        ok = n60 > n62 && n62 > n67 && n60 > 2000u;
        DRAWS(0, 127, 1);
        ok &= n67 > n62 && n62 > n60 && n67 > 2000u;
        DRAWS(64, 64, 3);
        ok &= !other && oct > 2000u && oct < 3300u;
        bad += check("gen: (ms15) VARY: BIAS leans to the low or the high notes; RANGE 3 up to two octaves higher", ok);
#undef DRAWS
        memcpy(t->p, keep, sizeof keep);
        memcpy(t->step, ks, sizeof ks);
    }
    t->p[P_MBT] = MBT_ALL; t->p[P_MBDEJA] = 64; t->p[P_MBLEN] = 1;
    memset(t->step, 0, sizeof t->step);
    t->step[0] = (step_t){.n = 0, .time = ST_REST};
    {
        uint32_t b, ons = 0, want, v0, note0 = 0;
        t->p[P_MBT] = MBT_PATTERN;
        t->step[0] = (step_t){.note = {30}, .n = 1, .time = ST_NOTE};
        step_set_ratchet(&t->step[0], 3);
        seq_start();
        for (b = 0; b < 2u * step_samples(t, div_samples(2), 0) / CTL; b++) {
            v0 = vage;
            seq_tick(t, CTL);
            if (vage != v0) {
                ons += vage - v0;
                if (!note0)
                    note0 = t->seq_notes[0];
                ok &= t->seq_notes[0] == note0;
            }
        }
        seq_stop();
        want = 3u;
        bad += check("gen: BOXIES on a RATCH x3 step: its three parts all at the generated pitch (not the pattern's)",
                     ons >= want && note0 != 30u && ok);
    }
    return bad;
}

static void bkey(uint32_t p) { key_down(key_at(1, p)); frame(); key_up(key_at(1, p)); frame(); }   /* black key p+1 */
static int locks(void)
{
    int bad = 0, ok = 1;
    uint32_t i, k, same;
    uint8_t gate[40];
    track_t *t = gen_track(ENGI_FM6, 16, GEN_MARBLES);
    ok &= t->p[P_MBTLOCK] == 0 && t->p[P_MBXLOCK] == 0;
    t->p[P_MBLEN] = 4; t->p[P_MBDEJA] = 0; t->p[P_MBXLOCK] = 1;
    play_steps(t, 40);
    for (i = 0; i + 4u < 40u; i++)
        ok &= played[i][1] == played[i + 4u][1];
    t->p[P_MBDEJA] = 127;                               /* (past the middle: shuffled, but not with the lock) */
    play_steps(t, 40);
    for (i = 0; i + 4u < 40u; i++)
        ok &= played[i][1] == played[i + 4u][1];
    bad += check("gen: X LOCK: the notes a loop of LENGTH 4, DEJA VU at 0 or full", ok);
    t->p[P_MBXLOCK] = 0; t->p[P_MBTLOCK] = 1; t->p[P_MBDEJA] = 0;
    t->p[P_MBT] = MBT_COIN; t->p[P_MBTBIAS] = 64;
    play_steps(t, 40);
    for (ok = 1, i = 0; i < 40u; i++)
        gate[i] = played[i][0];
    for (i = 0; i + 4u < 40u; i++)
        ok &= gate[i] == gate[i + 4u];
    for (same = 0, k = 0, i = 0; i < 40u; i++)          /* (the notes free: not a loop of 4 notes) */
        if (gate[i]) {
            uint32_t j;
            for (j = i + 1u; j < 40u && !gate[j]; j++)
                ;
            k++;
            same += j < 40u && played[j][1] == played[i][1];
        }
    bad += check("gen: T LOCK: the rhythm (COIN) a loop of 4 steps; X free", ok && k > 4u);
    t = gen_track(ENGI_FM6, 16, GEN_MARBLES);
    go_page(GR_ROLL); frame();
    btn_down(B_SEQ); frames(500);
    bkey(0);
    ok = t->p[P_MBTLOCK] == 1 && t->p[P_MBXLOCK] == 0 && msg_is("T LOCK ON");
    bkey(1);
    ok &= t->p[P_MBXLOCK] == 1 && msg_is("X LOCK ON");
    {                                                   /* the keys: X LOCK on lit, T LOCK off breathing */
        uint32_t br, lit = layer_leds(&br), kt = key_at(1, 0), kx = key_at(1, 1);
        ok &= ((lit >> kx) & 1u) && ((lit >> kt) & 1u) && !((br >> kt) & 1u);   /* (both on here) */
    }
    bkey(0);
    ok &= t->p[P_MBTLOCK] == 0 && msg_is("T LOCK OFF");
    {
        uint32_t br, lit = layer_leds(&br), kt = key_at(1, 0), kx = key_at(1, 1);
        ok &= ((lit >> kx) & 1u) && !((lit >> kt) & 1u) && ((br >> kt) & 1u) && !((br >> key_at(1, 2)) & 1u);
    }
    btn_up(B_SEQ); frame();
    bad += check("gen: SEQ TOOLS black keys 1, 2 latch T LOCK, X LOCK on BOXIES; their keys lit on, breathing off", ok);
    t = gen_track(ENGI_DRUM, 16, GEN_EUCLID);
    go_page(GR_STEPS); frame();
    ui.lane = 0;
    btn_down(B_SEQ); frames(500);
    bkey(1);
    ok = ui.lane == 1u && t->p[P_EUSTP0 + 1] == 16;    /* (the block untouched: EUCLID's lane 2 STEPS, P_MBXLOCK's slot) */
    btn_up(B_SEQ); frame();
    bad += check("gen: on a kit the black keys still pick the lane", ok);
    return bad;
}

static int modg(void)
{
    int bad = 0, ok = 1;
    uint32_t i;
    track_t *t = gen_track(ENGI_FM6, 16, GEN_MARBLES);
    t->p[P_ROOT] = 2; t->p[P_SCALE] = 0; t->p[P_MBSTEPS] = 0;
    t->p[P_MBSPRD] = 0; t->p[P_MBBIAS] = 0;
    play_steps(t, 8);
    for (i = 0; i < 8u; i++)
        ok &= played[i][1] == 50u;                      /* (BIAS 0: the range's bottom, D3) */
    t->p[P_M1SRC] = MS_MODW; t->p[P_M1DST] = MD_G1 + 1; t->p[P_M1AMT] = 64;
    t->mw = 127;
    play_steps(t, 8);
    for (i = 0; i < 8u; i++)
        ok &= played[i][1] >= 73u;
    ok &= str_eq(mod_dst_name(t, MD_G1 + 1), "BIAS") && str_eq(mod_dst_name(t, MD_G1 + 3), "DEJA VU");
    t->mw = 0;
    bad += check("gen: MOD WHEEL -> G2 (BOXIES' BIAS) at AMT 64: the notes from D3 to the top; DEST named BIAS", ok);
    t = gen_track(ENGI_DRUM, 16, GEN_EUCLID);
    play_steps(t, 16);
    for (ok = 1, i = 0; i < 16u; i++)
        ok &= !(lanes_of(i) & 1u);
    t->p[P_M1SRC] = MS_MODW; t->p[P_M1DST] = MD_G1; t->p[P_M1AMT] = 64;
    t->mw = 127;
    play_steps(t, 16);
    for (i = 0; i < 16u; i++)
        ok &= (lanes_of(i) & 1u) == 1u;
    {
        char want[12];
        str_cpy(want, drum_lane_abbr(t, 0), sizeof want);
        str_cpy(want + str_len(want), " HITS", sizeof want - str_len(want));
        ok &= str_eq(mod_dst_name(t, MD_G1), want);
    }
    t->mw = 0;
    bad += check("gen: MOD WHEEL -> G1 (EUCLID's KICK HITS): the lane in, every step at full; DEST named by its lane", ok);
    {   /* (mutable-seq) the INSERT's A B C MIX: per block, in slot 6, back after it; named by the TYPE */
        t = gen_track(ENGI_FM6, 16, GEN_OFF);
        t->p[P_ITYPE] = 9; t->p[P_IA] = 20; t->p[P_IMIX] = 30;
        t->p[P_M6SRC] = MS_MODW; t->p[P_M6DST] = MD_INS; t->p[P_M6AMT] = 32;
        t->p[P_M7SRC] = MS_MODW; t->p[P_M7DST] = MD_INS + 3; t->p[P_M7AMT] = -64;
        t->mw = 127;
        mod_begin(t);
        ok = t->p[P_IA] >= 20 + 60 && t->p[P_IA] <= 20 + 64 && t->p[P_IMIX] == TP[P_IMIX].min;
        if (MOD(t).on)
            mod_end(t);
        ok &= t->p[P_IA] == 20 && t->p[P_IMIX] == 30 && str_eq(mod_dst_name(t, MD_INS), track_desc(t, P_IA)->label) &&
              str_eq(mod_dst_name(t, MD_INS + 3), "INS MIX");
        t->p[P_ITYPE] = 0;
        ok &= str_eq(mod_dst_name(t, MD_INS + 1), "INS B");
        t->mw = 0;
        bad += check("mod: MOD WHEEL -> INS A (+half) and INS MIX (-all) for the block, then back; named CUTOFF .. / INS B", ok);
    }
    return bad;
}

static int pages(void)
{
    int bad = 0, ok = 1;
    uint32_t i, eu = 0, gr = 0, mb = 0, gn = 0;
    track_t *t = gen_track(ENGI_DRUM, 16, GEN_OFF);
    for (i = 0; i < NPAGES; i++) {
        eu = PAGES[i].graph == GR_EUCLID ? i : eu;
        gr = PAGES[i].graph == GR_GRIDS && !gr ? i : gr;
        mb = PAGES[i].graph == GR_MARBLES && !mb ? i : mb;
        gn = PAGES[i].graph == GR_GEN ? i : gn;
    }
    ok &= page_visible(gn) && !page_visible(eu) && !page_visible(gr) && !page_visible(mb);
    t->p[P_GEN] = GEN_EUCLID;
    ok &= page_visible(eu) && !page_visible(gr) && !page_visible(mb);
    t->p[P_GEN] = GEN_GRIDS;
    ok &= !page_visible(eu) && page_visible(gr) && !page_visible(mb);
    t->p[P_GEN] = GEN_MARBLES;                          /* (a kit can't play it) */
    ok &= !page_visible(eu) && !page_visible(gr) && !page_visible(mb);
    t = gen_track(ENGI_FM6, 16, GEN_MARBLES);
    ok &= page_visible(mb) && !page_visible(eu);
    bad += check("gen: pages: GENERATE always; EUCLID / GRILL on a kit, BOXIES on the others, while GENERATE is on them", ok);
    {                                                   /* the block's names follow its owner */
        int16_t *vp;
        const param_desc_t *d;
        go_page(GR_MARBLES); frame();
        d = page_desc(cur_page(), 3, &vp);
        ok = d && str_eq(d->label, "DEJA VU") && vp == &t->p[P_MBDEJA];
        {                                               /* 0..127, LOOP at the middle (the loop exact) */
            char v[16];
            const char *u;
            param_format(d, 64, v, &u); ok &= str_eq(v, "LOOP");
            param_format(d, 63, v, &u); ok &= str_eq(v, "63") && !u[0];
            param_format(d, 127, v, &u); ok &= str_eq(v, "127");
        }
        t = gen_track(ENGI_DRUM, 16, GEN_EUCLID);
        go_page(GR_EUCLID); frame();
        ui.lane = 2;
        d = page_desc(cur_page(), 2, &vp);
        ok &= d && str_eq(d->label, "STEPS") && vp == &t->p[P_EUSTP0 + 2];
        d = page_desc(cur_page(), 1, &vp);
        ok &= d && str_eq(d->label, "HITS") && vp == &t->p[P_EUHIT0 + 2];
        bad += check("gen: the block's values named by their generator (BOXIES' DEJA VU; EUCLID's lane 3 HITS STEPS)", ok);
    }
    return bad;
}

static int print(void)
{
    int bad = 0, ok = 1;
    uint32_t i;
    track_t *t = gen_track(ENGI_FM6, 16, GEN_MARBLES);
    t->p[P_MBDEJA] = 64; t->p[P_MBLEN] = 4;            /* a loop of 4 */
    play_steps(t, 8);
    go_page(GR_GEN); frame();
    turn(EN_K4, 1);                                  /* KNOB 4: PRINT picked */
    press(B_OCTUP);
    ok &= t->p[P_GEN] == GEN_OFF && msg_is("PRINTED 16 STEPS");
    for (i = 0; i < 16u; i++)
        ok &= t->step[i].time == ST_NOTE && t->step[i].n == 1u && t->step[i].note[0] == t->step[i % 4u].note[0];
    bad += check("gen: PRINT (KNOB 4, OCT+): BOXIES' loop of 4 into steps 1..16, GENERATE OFF", ok);
    t = gen_track(ENGI_DRUM, 16, GEN_EUCLID);
    t->p[P_EUHIT0] = 5; t->p[P_EUSTP0] = 16;
    go_page(GR_GEN); frame();
    turn(EN_K4, 1);
    press(B_OCTUP);
    for (ok = 1, i = 0; i < 16u; i++)
        ok &= (uint32_t)(t->step[i].hit & 1u) == (uint32_t)ref_eu(i, 5, 16, 0);
    ok &= t->p[P_GEN] == GEN_OFF;
    bad += check("gen: PRINT: EUCLID's KICK 5/16 into the grid", ok);
    hold(B_SAVE);
    for (ok = 1, i = 0; i < 16u; i++)
        ok &= !t->step[i].hit;
    bad += check("gen: PRINT is one undo (SAVE held)", ok);
    return bad;
}

static int stored(void)
{
    int bad = 0, ok = 1;
    int16_t p[P_COUNT], q[P_COUNT];
    uint8_t b[1u + 2u * SID_COUNT];
    uint32_t i;
    for (i = 0; i < P_COUNT; i++)
        p[i] = q[i] = 0;
    p[P_GEN] = GEN_GRIDS; p[P_GRST] = GRST_LOOP; p[P_GOWN] = GEN_GRIDS;
    for (i = 0; i < 24u; i++)
        p[P_G0 + i] = (int16_t)(i * 5);
    ok &= sid_put(b, p) != 0u && P_GEN == 140 && p_sid(P_GEN) == 148u && p_sid(P_G23) == 174u;
    ok &= sid_get(q, b, sizeof b) != 0;
    for (i = P_GEN; i <= P_G23; i++)
        ok &= q[i] == p[i];
    for (i = 0; i < P_COUNT; i++)                       /* ((ms17) every sound id within the bitmap: past it the track's) */
        ok &= sound_kept(i) || p_sid(i) < UP_MAPB * 8u;
    ok &= sound_kept(P_LNNOTE) && sound_kept(P_TRS7) && !sound_kept(P_SLCR) && sound_kept(P_GEN) && sound_kept(P_G23) && sound_kept(P_AMODE);
    bad += check("gen: stored: GENERATE RESET and the block by SID 148..174, back as they were; a user preset's bitmap "
                 "reaches every sound SID, holds SLICER, not the generators, the arp or (ms17) LANES", ok);
    return bad;
}

/* ((ms17) LANES: NOTE VEL CHANCE RATCH each loop their own LENGTH (DIV: a move every DIV steps) through the pattern,
 * the rhythm the pattern's; a lane where nothing is written: the last written before it */
static uint8_t lvel[MAXS], lprob[MAXS], lrat[MAXS];
static void play_lanes(track_t *t, uint32_t n)
{
    uint32_t got = 0, b, last = 0xFFFFu, i;
    memset(played, 0, sizeof played);
    seq_start();
    for (b = 0; got < n && b < 4000000u; b++) {
        seq_tick(t, CTL);
        if (t->seq_idx != last) {
            last = t->seq_idx;
            played[got][0] = t->seq_n;
            for (i = 0; i < t->seq_n && i < 4u; i++)
                played[got][1 + i] = t->seq_notes[i];
            lvel[got] = gen_rt[0].last.vel;
            lprob[got] = gen_rt[0].last.probability;
            lrat[got] = gen_rt[0].last.flags;
            got++;
        }
    }
    seq_stop();
}
static int lanes(void)
{
    int bad = 0, ok;
    uint32_t i;
    track_t *t = gen_track(0, 8, GEN_OFF);
    for (i = 0; i < 8u; i++)
        t->step[i] = (step_t){.note = {(uint8_t)(60 + i)}, .n = 1, .time = ST_NOTE, .vel = (uint8_t)(10 + 10 * i),
                              .probability = 100, .flags = (uint8_t)(i == 1u ? (1u << SF_RATCH_SH) : 0u)};
    play_lanes(t, 24);
    for (ok = 1, i = 0; i < 24u; i++)
        ok &= played[i][0] == 1u && played[i][1] == 60u + i % 8u && lvel[i] == 10u + 10u * (i % 8u);
    bad += check("gen: (ms17) LANES all OFF: the pattern as written", ok);
    t->p[P_LNNOTE] = 3;
    play_lanes(t, 24);
    for (ok = 1, i = 0; i < 24u; i++)
        ok &= played[i][0] == 1u && played[i][1] == 60u + i % 3u && lvel[i] == 10u + 10u * (i % 8u);
    bad += check("gen: (ms17) LANES NOTE 3: the first 3 steps' notes over and over, the velocities the pattern's 8", ok);
    t->p[P_LDNOTE] = 2;
    t->p[P_LNVEL] = 5;
    t->p[P_LNRAT] = 2;
    play_lanes(t, 24);
    for (ok = 1, i = 0; i < 24u; i++)
        ok &= played[i][1] == 60u + (i / 2u) % 3u && lvel[i] == 10u + 10u * (i % 5u) &&
              ((lrat[i] & SF_RATCH) != 0) == (i % 2u == 1u);
    bad += check("gen: (ms17) LANES NOTE 3 / 2 (a move every 2 steps), VEL 5, RATCH 2: each its own loop", ok);
    t->p[P_LNNOTE] = 6; t->p[P_LDNOTE] = 1; t->p[P_LNVEL] = t->p[P_LNRAT] = 0;
    for (i = 0; i < 8u; i++)                            /* steps 0 and 4 written, the rest REST: a rhythm of two */
        if (i % 4u)
            t->step[i] = (step_t){.time = ST_REST};
    t->step[4].note[0] = 67;
    play_lanes(t, 24);
    for (ok = 1, i = 0; i < 24u; i++)                   /* the lane at i % 6: 0..3 -> 60, 4..5 -> 67 */
        ok &= i % 4u ? played[i][0] == 0u : played[i][0] == 1u && played[i][1] == ((i % 6u) < 4u ? 60u : 67u);
    bad += check("gen: (ms17) LANES on a rhythm of two: the pattern's beats; a lane step holding nothing plays the one "
                 "written before it", ok);
    t->p[P_LNNOTE] = 0;
    for (i = 0; i < 8u; i++)                            /* ((ms18) LANE DIR, TRANSP: the 8 steps again, C major */
        t->step[i] = (step_t){.note = {(uint8_t)(60 + i)}, .n = 1, .time = ST_NOTE, .vel = 100, .probability = 100};
    t->p[P_SCALE] = 1; t->p[P_ROOT] = 0;
    ok = scale_mask(t) == 0xAB5u;                       /* (major: C D E F G A B) */
    t->p[P_LNNOTE] = 4; t->p[P_LRNOTE] = DIR_REV;
    play_lanes(t, 16);
    for (i = 0; i < 16u; i++)
        ok &= played[i][1] == 63u - i % 4u;
    t->p[P_LRNOTE] = DIR_PING;
    play_lanes(t, 12);
    {
        static const uint8_t W[12] = {60, 61, 62, 63, 62, 61, 60, 61, 62, 63, 62, 61};
        for (i = 0; i < 12u; i++)
            ok &= played[i][1] == W[i];
    }
    t->p[P_LRNOTE] = DIR_SHUF;
    play_lanes(t, 16);
    {
        uint32_t m0 = 0, m1 = 0;
        for (i = 0; i < 4u; i++) {
            m0 |= 1u << (played[i][1] - 60u);
            m1 |= 1u << (played[4 + i][1] - 60u);
        }
        ok &= m0 == 0xFu && m1 == 0xFu;
    }
    bad += check("gen: (ms18) LANE DIR: NOTE 4 backward, ping-pong, shuffled (each once a loop)", ok);
    t->p[P_LNNOTE] = 0; t->p[P_LRNOTE] = DIR_FWD;
    for (i = 0; i < 8u; i++)
        t->step[i] = (step_t){.note = {60, 64, 67}, .n = 3, .time = ST_NOTE, .vel = 100, .probability = 100};
    t->p[P_LNTRN] = 3; t->p[P_TRS0] = 0; t->p[P_TRS1] = 1; t->p[P_TRS2] = 7;
    play_lanes(t, 9);
    ok = 1;
    for (i = 0; i < 9u; i++) {
        static const uint8_t W[3][3] = {{60, 64, 67}, {62, 65, 69}, {72, 76, 79}};
        const uint8_t *w = W[i % 3u];
        ok &= played[i][0] == 3u && played[i][1] == w[0] && played[i][2] == w[1] && played[i][3] == w[2];
    }
    t->p[P_TRS1] = -2; t->p[P_LDTRN] = 2;
    play_lanes(t, 4);
    ok &= played[0][1] == 60u && played[1][1] == 60u && played[2][1] == 57u && played[2][2] == 60u && played[2][3] == 64u &&
          played[3][1] == 57u;
    bad += check("gen: (ms18) TRANSP 3: 0, +1, +7 steps of C major (C E G, D F A, C E G an octave up); -2 / 2: A C E", ok);
    t->p[P_LNTRN] = 0; t->p[P_LDTRN] = 1; t->p[P_SCALE] = 0;
    return bad;
}

/* ((ms20) MARBLES 3: RATCH, a played step's chance of 2..4 hits; GATE RND, its GATE moved either way */
static int marbles3(void)
{
    int bad = 0, ok = 1;
    uint32_t i, rat = 0, h[5] = {0}, n = 0, gseen = 0;
    int32_t glo = 99, ghi = -99;
    track_t *t = gen_track(0, 16, GEN_MARBLES);
    ok &= t->p[P_MBRAT] == 0 && t->p[P_MBGRND] == 0;    /* (the defaults: none) */
    t->p[P_MBT] = MBT_ALL;
    t->p[P_MBRAT] = 127;
    t->p[P_MBGRND] = 20;
    seq_start();
    for (i = 0; i < 200000u && n < 300u; i++) {
        uint32_t was = t->seq_idx;
        seq_tick(t, CTL);
        if (t->seq_idx != was) {
            const step_t *l = &gen_rt[0].last;
            n++;
            rat += (l->flags & SF_RATCH) != 0;
            h[step_ratchet(l)]++;
            glo = gen_rt[0].goff < glo ? gen_rt[0].goff : glo;
            ghi = gen_rt[0].goff > ghi ? gen_rt[0].goff : ghi;
            gseen |= 1u << (gen_rt[0].goff + 20);
        }
    }
    seq_stop();
    ok &= n >= 300u && rat == n && h[2] > 60u && h[3] > 60u && h[4] > 60u && glo >= -20 && ghi <= 20 && glo < -15 && ghi > 15;
    t->p[P_MBRAT] = 40;                                 /* RATCH 40: about a third */
    t->p[P_MBGRND] = 0;
    rat = n = 0;
    seq_start();
    for (i = 0; i < 200000u && n < 600u; i++) {
        uint32_t was = t->seq_idx;
        seq_tick(t, CTL);
        if (t->seq_idx != was) {
            n++;
            rat += (gen_rt[0].last.flags & SF_RATCH) != 0;
            ok &= gen_rt[0].goff == 0;
        }
    }
    seq_stop();
    ok &= rat > 130u && rat < 250u;
    bad += check("gen: (ms20) BOXIES 3: RATCH 127 every step 2..4 hits, 40 a third; GATE RND 20: +-20, 0: none", ok);
    t->p[P_MBRAT] = 0;
    return bad;
}

/* (Coracle 1.1) BOXIES NOTES: a chord a step (up to 4 notes, all in the scale, none twice); 1 one note; DEJA VU at its
 * loop: the same chords again; a block of before (0 there): one note; PATTERN: a step's own notes and more */
static int boxies_notes(void)
{
    int bad = 0, ok = 1;
    uint32_t i, k, j, chords = 0, rep = 1;
    track_t *t = gen_track(ENGI_FM6, 16, GEN_MARBLES);
    ok &= t->p[P_MBPOLY] == 1;
    t->p[P_VOICE] = V_POLY;
    t->p[P_SCALE] = 1;                                  /* MAJ */
    t->p[P_MBRANGE] = 3;
    t->p[P_MBPOLY] = 3;
    play_steps(t, 64);
    for (i = 0; i < 64u; i++) {
        ok &= played[i][0] >= 1u && played[i][0] <= 3u;
        chords += played[i][0] == 3u;
        for (k = 0; k < played[i][0]; k++) {
            ok &= in_scale(t, played[i][1 + k]);
            for (j = 0; j < k; j++)
                ok &= played[i][1 + j] != played[i][1 + k];
        }
    }
    ok &= chords > 40u;
    bad += check("gen: (Coracle 1.1) BOXIES NOTES 3: up to 3 notes a step, mostly 3, in the scale, none twice", ok);
    t->p[P_MBDEJA] = 64; t->p[P_MBLEN] = 4;             /* (the loop exact: every 4 steps the same chord) */
    play_steps(t, 40);
    for (i = 16; i < 40u; i++)
        rep &= !memcmp(played[i], played[i - 4u], sizeof played[i]);
    bad += check("gen:   DEJA VU looping: the chords again whole, every LENGTH steps", rep);
    t->p[P_MBDEJA] = 0;
    for (ok = 1, j = 0; j < 2u; j++) {
        t->p[P_MBPOLY] = (int16_t)j;                    /* (1, and 0: a block of before) */
        play_steps(t, 32);
        for (i = 0; i < 32u; i++)
            ok &= played[i][0] == 1u;
    }
    bad += check("gen:   NOTES 1 (and 0, a project of before): one note a step, as before", ok);
    t->p[P_MBPOLY] = 4;
    t->p[P_MBT] = MBT_PATTERN;
    for (i = 0; i < 16u; i++)
        t->step[i] = (step_t){{60, 64}, 2, ST_NOTE, 0, 100};
    play_steps(t, 32);
    for (ok = 1, i = 0; i < 32u; i++)
        ok &= played[i][0] >= 2u && played[i][0] <= 4u;
    bad += check("gen:   T PATTERN, NOTES 4: a step's own two notes, moved, and more up to 4", ok);
    t->p[P_MBPOLY] = 1;
    return bad;
}

int main(void)
{
    int bad = 0;
    bad += lanes();
    bad += marbles3();
    bad += boxies_notes();
    bad += euclid_live();
    bad += grids();
    bad += marbles();
    bad += locks();
    bad += modg();
    bad += pages();
    bad += print();
    bad += stored();
    printf(bad ? "gen: %d failed\n" : "gen: all ok\n", bad);
    return bad != 0;
}
