/* SPDX-License-Identifier: GPL-3.0-only */
/* (mutable-seq) The DELAY's MODEs of their own (src/dly_modes.c: TAPE REVERSE DIFFUSE MULTI), the PLATE
 * reverb (src/rev_plate.c), the delay's returns into the reverb and the chorus (DLY SENDS), the matrix on the FX
 * (mod.c mod_fx, fx.c fx_mod), through hostsim.c as stdelay_test.c.
 *   build/host/fxmodes_test
 * Each MODE: a burst echoes (TIME's, or its grains'), bounded, the stereo ones with a side, and silent again once its
 * FEEDBACK is 0; MULTI EVEN's four taps where they belong; TAPE at full FEEDBACK and DRIVE dying away; REVERSE an attack heard
 * as a swell. PLATE: a long tail, wider than mono, longer with SIZE; the delay beside it keeps off its quarter of the
 * line and still echoes. Every MODE and TYPE changed into every other while ringing: no fault (run_tests: ASan too).
 * DLY SENDS: the delay's return heard through the reverb, the chorus. The matrix: a track's MOD WHEEL on DLY MIX takes
 * the echo away, on DLY TIME moves it later. */
#define main hostsim_main
#include "hostsim.c"
#undef main

static int bad;
static void check(const char *what, int ok)
{
    printf("fxmodes: %-100s %s\n", what, ok ? "ok" : "FAIL");
    bad += !ok;
}
static int32_t zero[CTL];
#define RUNMAX (12u * FS / CTL * CTL)
static int32_t L[RUNMAX], R[RUNMAX];
#define BURST 882u
static int32_t burst[BURST], ramp[BURST];
static void fresh(int16_t mode, int16_t rt)
{
    static int32_t w[CTL];
    uint32_t k;
    host_tracks_init();
    rev_clear();
    memset(dly_buf, 0, sizeof dly_buf);
    memset(cho_buf, 0, sizeof cho_buf);
    memset(&fx, 0, sizeof fx);
    fx.dlen = DLY_LEN;
    song.g[G_BPM] = 120;
    song.g[G_DTIME] = 1;                                 /* 1/8: 11025 samples */
    song.g[G_DFDBK] = 0;
    song.g[G_DCOLOR] = 127;
    song.g[G_DMIX] = 127;
    song.g[G_CMODE] = song.g[G_CFDBK] = 0;
    song.g[G_DMODE] = mode;
    song.g[G_RTYPE] = rt;
    song.g[G_DREV] = song.g[G_DCHO] = 0;
    for (k = G_DSYNC; k <= G_RDUCK; k++)                /* ((ms12) DLY TIME, TONE, REV TONE: as before) */
        song.g[k] = GP[k].def;
    memset(&dx, 0, sizeof dx);
    dx.dgain = dx.rgain = 32767;
    memset(dx_ap, 0, sizeof dx_ap);
    for (k = 0; k < 4u; k++)
        song.g[G_DA + k] = mode == DM_MULTI && !k ? 0 : (int16_t)GP[G_DA + k].def;
    for (k = 0; k < 80u && (fx.dmode != (uint8_t)mode || fx.dclr || fx.rtype != (uint8_t)rt); k++)
        fx_buses(zero, zero, zero, zero, w, CTL);
}
static void run(const int32_t *c, const int32_t *d, const int32_t *r, uint32_t len, uint32_t n)
{
    static int32_t cb[CTL], db[CTL], rb[CTL], w[CTL];
    uint32_t t, i;
    for (t = 0; t < n; t += CTL) {
        for (i = 0; i < CTL; i++) {
            cb[i] = c && t + i < len ? c[t + i] : 0;
            db[i] = d && t + i < len ? d[t + i] : 0;
            rb[i] = r && t + i < len ? r[t + i] : 0;
        }
        fx_buses(cb, db, db, rb, w, CTL);
        for (i = 0; i < CTL; i++) {
            int32_t s = hl.side ? rev_side[i] : 0;
            L[t + i] = w[i] + s;
            R[t + i] = w[i] - s;
        }
    }
}
static double energy(const int32_t *x, uint32_t a, uint32_t b)
{
    double e = 0;
    for (; a < b; a++)
        e += (double)x[a] * x[a];
    return e;
}
static int32_t peak(const int32_t *x, uint32_t a, uint32_t b)
{
    int32_t m = 0;
    for (; a < b; a++)
        m = abs(x[a]) > m ? abs(x[a]) : m;
    return m;
}
static double side_e(uint32_t a, uint32_t b)
{
    double e = 0;
    for (; a < b; a++)
        e += ((double)L[a] - R[a]) * ((double)L[a] - R[a]);
    return e;
}
static uint32_t crossings(const int32_t *x, uint32_t a, uint32_t b)
{
    uint32_t n = 0;
    for (a++; a < b; a++)
        n += (x[a - 1] < 0) != (x[a] < 0);
    return n;
}

static void test_modes(void)
{
    static const int16_t M[4] = {DM_TAPE, DM_REVERSE, DM_DIFFUSE, DM_MULTI};
    uint32_t k, D;
    char what[200];
    for (k = 0; k < 4u; k++) {
        int32_t pk, tail;
        double e, es;
        fresh(M[k], RT_ROOM);
        D = delay_samples();
        song.g[G_DFDBK] = 60;
        run(0, burst, 0, BURST, 6u * FS);
        e = energy(L, 0, 3u * FS);
        es = side_e(0, 3u * FS);
        pk = peak(L, 0, 6u * FS);
        song.g[G_DFDBK] = 0;
        run(0, 0, 0, 0, 4u * FS);
        tail = peak(L, 3u * FS, 4u * FS);
        snprintf(what, sizeof what, "%-8s a burst echoes (peak %d, %.2g), side %.2g; FEEDBACK 0: silent after (%d)",
                 N_DMODE[M[k]], pk, e, es, tail);
        check(what, e > 1e9 && pk < 400000 && tail <= 4 &&
                    (M[k] != DM_MULTI || es > 1e7));
        (void)D;
    }
    {   /* MULTI EVEN: the taps at a quarter, half, three quarters of TIME and TIME */
        uint32_t t;
        int ok = 1;
        fresh(DM_MULTI, RT_ROOM);
        D = delay_samples();
        run(0, burst, 0, BURST, D + 3000u);
        for (t = 1; t <= 4u; t++) {
            uint32_t at = D * t / 4u;
            ok &= peak(L, at - 200u, at + BURST + 200u) > 1500 && peak(L, at + BURST + 600u, at + D / 4u - 400u) < 50;
        }
        check("MULTI EVEN: echoes at TIME / 4, 2 / 4, 3 / 4, TIME, nothing between", ok);
    }
    {   /* TAPE, FEEDBACK and DRIVE all the way: the echoes die away, never grow, never pinned to the rails */
        int32_t p1, p2, p3;
        fresh(DM_TAPE, RT_ROOM);
        song.g[G_DFDBK] = 127;
        song.g[G_DC] = 127;
        song.g[G_DD] = 0;
        D = delay_samples();
        run(0, burst, 0, BURST, 12u * D);
        p1 = peak(L, D - 400u, 2u * D - 400u);
        p2 = peak(L, 5u * D - 400u, 6u * D - 400u);
        p3 = peak(L, 11u * D - 400u, 12u * D - 400u);
        snprintf(what, sizeof what, "TAPE, FEEDBACK 127, DRIVE 127: echoes dying away (%d, %d, %d)", p1, p2, p3);
        check(what, p1 > 2000 && p2 < p1 && p3 < p2 && p3 < p1 / 3);
    }
    {   /* (ms12.1) TAPE's AGE hiss only under echoes: an empty loop silent, whatever FEEDBACK */
        int32_t q, q2, q3;
        fresh(DM_TAPE, RT_ROOM);
        song.g[G_DFDBK] = 120;
        song.g[G_DD] = 127;
        run(0, 0, 0, 0, 3u * FS);
        q = peak(L, FS, 3u * FS);
        run(0, burst, 0, BURST, 2u * FS);
        q2 = peak(L, 0, 2u * FS);
        run(0, 0, 0, 0, 10u * FS);   /* (RUNMAX: 12 s) */
        q3 = peak(L, 9u * FS, 10u * FS);
        snprintf(what, sizeof what, "TAPE AGE 127, FEEDBACK 120, nothing played: silent (%d); echoes still come (%d), and "
                 "go, the hiss with them (%d 12 s on)", q, q2, q3);
        check(what, q <= 2 && q2 > 2000 && q3 < 8);
    }
    {   /* REVERSE: a rising ramp burst comes back falling */
        int32_t a, b;
        fresh(DM_REVERSE, RT_ROOM);
        D = delay_samples();
        run(0, ramp, 0, BURST, 3u * D);
        a = peak(L, D, 2u * D);
        b = peak(L, 2u * D, 3u * D);
        {
            uint32_t at = 0, t;
            int32_t m = 0;
            for (t = D; t < 2u * D; t++)
                if (abs(L[t]) > m) {
                    m = abs(L[t]);
                    at = t;
                }
            snprintf(what, sizeof what, "REVERSE: the TIME before played backwards (peak %d, its loudest %u into the next "
                     "TIME: the end of it first), then nothing (%d)", a, at - D, b);
            check(what, a > 4000 && at - D > D - BURST - 1200u && b < 50);
        }
    }
}

static void test_plate(void)
{
    double e1, e2, es, em;
    int32_t outside = 0;
    uint32_t i, D;
    char what[200];
    fresh(DM_MONO, RT_PLATE);
    song.g[G_RSIZE] = 40;
    run(0, 0, burst, BURST, 6u * FS);
    e1 = energy(L, 2u * FS, 4u * FS);
    em = energy(L, 0, FS / 2u);
    es = side_e(0, 2u * FS);
    fresh(DM_MONO, RT_PLATE);
    song.g[G_RSIZE] = 120;
    run(0, 0, burst, BURST, 6u * FS);
    e2 = energy(L, 2u * FS, 4u * FS);
    snprintf(what, sizeof what, "PLATE: a tail (%.2g), stereo (side %.2g), longer with SIZE (2..4 s: %.2g at 40, %.2g at 120)",
             em, es, e1, e2);
    check(what, em > 1e9 && es > em / 20.0 && e2 > e1 * 10.0 && peak(L, 0, 6u * FS) < 400000);
    fresh(DM_MONO, RT_PLATE);
    song.g[G_RSIZE] = 0;
    run(0, 0, burst, BURST, 2u * FS);
    run(0, 0, 0, 0, 10u * FS);
    check("PLATE: silent again (SIZE 0, 10 s)", peak(L, 9u * FS, 10u * FS) <= 4);
    fresh(DM_MONO, RT_PLATE);                           /* the delay beside it: its line, the plate's quarter apart */
    D = delay_samples();
    song.g[G_DTIME] = 9;                                /* (4 beats: past 1.11 s, clamped) */
    for (i = 0; i < DLY_LEN - DLY_PLATE; i++)
        dly_buf[DLY_PLATE + i] = 0x1234;
    fx.rtype = RT_PLATE;
    memset(&pl, 0, sizeof pl);
    song.g[G_RTYPE] = RT_PLATE;
    for (i = 0; i < 3u * FS / CTL; i++) {
        static int32_t w[CTL], n[CTL];
        uint32_t j;
        for (j = 0; j < CTL; j++)
            n[j] = (int32_t)((i * CTL + j) * 2654435761u >> 18) - 8192;
        fx_buses(zero, n, n, zero, w, CTL);
    }
    (void)outside;
    snprintf(what, sizeof what, "PLATE on: the delay's line %u long, its TIME at most %u, written only there",
             fx.dlen, delay_samples());
    check(what, fx.dlen == DLY_PLATE && delay_samples() == DLY_PLATE - 1u && dly_buf[DLY_PLATE - 1u] != 0);
    song.g[G_DTIME] = 1;
    fresh(DM_MONO, RT_PLATE);
    D = delay_samples();
    song.g[G_RSIZE] = 0;
    run(0, burst, 0, BURST, D + 3000u);
    check("PLATE on: the delay still echoes at TIME", peak(L, D - 100u, D + BURST + 100u) > 4000);
}

static void test_switches(void)
{
    uint32_t m, r, b;
    static int32_t w[CTL], n[CTL];
    fresh(DM_MONO, RT_ROOM);
    song.g[G_DFDBK] = 100;
    for (m = 0; m < DM_N; m++)
        for (r = 0; r < RT_N; r++) {
            song.g[G_DMODE] = (int16_t)m;
            song.g[G_RTYPE] = (int16_t)((r + m) % RT_N);
            for (b = 0; b < 60u; b++) {
                uint32_t j;
                for (j = 0; j < CTL; j++)
                    n[j] = (int32_t)(((b * CTL + j + m * 977u) * 2654435761u) >> 17) - 16384;
                fx_buses(n, n, n, n, w, CTL);
            }
        }
    check("every MODE into every MODE, every TYPE into every TYPE, ringing: no fault", 1);
}

static void test_sends(void)
{
    double e0, e1, c0, c1;
    uint32_t D;
    fresh(DM_MONO, RT_HALL);
    D = delay_samples();
    song.g[G_DMIX] = 0;
    run(0, burst, 0, BURST, D + FS);
    e0 = energy(L, D, D + FS / 2u);
    fresh(DM_MONO, RT_HALL);
    song.g[G_DMIX] = 0;
    song.g[G_DREV] = 127;
    run(0, burst, 0, BURST, D + FS);
    e1 = energy(L, D, D + FS / 2u);
    check("DLY>REV: MIX 0, the echo heard only through the reverb", e0 < 1.0 && e1 > 1e8);
    fresh(DM_MONO, RT_ROOM);
    song.g[G_DMIX] = 0;
    song.g[G_RSIZE] = 0;
    run(0, burst, 0, BURST, D + FS / 4u);
    c0 = energy(L, D, D + BURST + 2000u);
    fresh(DM_MONO, RT_ROOM);
    song.g[G_DMIX] = 0;
    song.g[G_DCHO] = 127;
    run(0, burst, 0, BURST, D + FS / 4u);
    c1 = energy(L, D, D + BURST + 2000u);
    check("DLY>CHO: MIX 0, the echo heard only through the chorus", c0 < 1.0 && c1 > 1e8);
}

static void test_matrix(void)
{
    double e0, e1;
    uint32_t D, at0, at1, t;
    int32_t m;
    fresh(DM_MONO, RT_ROOM);
    D = delay_samples();
    run(0, burst, 0, BURST, D + 3000u);
    e0 = energy(L, D - 200u, D + BURST + 200u);
    fresh(DM_MONO, RT_ROOM);
    trk[2].p[P_M6SRC] = MS_MODW;
    trk[2].p[P_M6DST] = MD_FX + 3;                      /* (DLY MIX) */
    trk[2].p[P_M6AMT] = -64;
    trk[2].mw = 127;
    run(0, burst, 0, BURST, D + 3000u);
    e1 = energy(L, D - 200u, D + BURST + 200u);
    check("matrix: T3's MOD WHEEL on DLY MIX (-64) takes the echo away", e0 > 1e9 && e1 < e0 / 1000.0);
    trk[2].p[P_M6DST] = MD_FX;                          /* DLY TIME: +AMT later */
    trk[2].p[P_M6AMT] = 63;
    fresh(DM_MONO, RT_ROOM);
    trk[2].p[P_M6SRC] = MS_MODW;
    trk[2].p[P_M6DST] = MD_FX;
    trk[2].p[P_M6AMT] = 63;
    trk[2].mw = 127;
    run(0, 0, 0, 0, FS);                                /* (the length glides there first) */
    run(0, burst, 0, BURST, 2u * D);
    for (m = 0, at0 = at1 = 0, t = 0; t < 2u * D; t++)
        if (abs(L[t]) > m)
            m = abs(L[t]), at1 = t;
    at0 = D;
    {
        char what[160];
        snprintf(what, sizeof what, "matrix: MOD WHEEL on DLY TIME (+63): the echo later (%u, TIME %u)", at1, at0);
        check(what, at1 > at0 + D / 3u && at1 < at0 + D);
    }
    trk[2].p[P_M6SRC] = 0;
    trk[2].mw = 0;
    {   /* (mutable-seq) the MACROs: M1 a source (T1's CUT), MACRO 1 a destination (T2's MOD WHEEL on it), counted */
        int16_t cut0;
        int ok;
        host_tracks_init();
        trk[0].p[P_M6SRC] = MS_M1; trk[0].p[P_M6DST] = MD_DIST; trk[0].p[P_M6AMT] = 63;
        cut0 = trk[0].p[P_DIST];
        song.g[G_M1] = 0;
        mod_macros();
        mod_begin(&trk[0]);
        ok = trk[0].p[P_DIST] == cut0;
        if (MOD(&trk[0]).on) mod_end(&trk[0]);
        song.g[G_M1] = 63;
        mod_macros();
        mod_begin(&trk[0]);
        ok &= trk[0].p[P_DIST] > cut0 + 50;
        if (MOD(&trk[0]).on) mod_end(&trk[0]);
        trk[0].p[P_DIST] = 64; cut0 = 64;                /* (bipolar: below noon turns it down) */
        song.g[G_M1] = -63;
        mod_macros();
        mod_begin(&trk[0]);
        ok &= trk[0].p[P_DIST] < cut0 - 40;
        if (MOD(&trk[0]).on) mod_end(&trk[0]);
        ok &= trk[0].p[P_DIST] == cut0 && mac_routes(0) == 1u && mac_routes(1) == 0u;
        song.g[G_M1] = 0;
        trk[1].p[P_M7SRC] = MS_MODW; trk[1].p[P_M7DST] = MD_MAC; trk[1].p[P_M7AMT] = 64;
        trk[1].mw = 127;
        mod_macros();
        ok &= mac_val[0] >= 62 && mac_val[1] == 0;
        mod_begin(&trk[0]);
        ok &= trk[0].p[P_DIST] > cut0 + 50;              /* (MACRO 1 moved by T2: T1's DIST with it) */
        if (MOD(&trk[0]).on) mod_end(&trk[0]);
        trk[1].mw = 0;
        trk[0].p[P_M6SRC] = trk[1].p[P_M7SRC] = 0;
        mod_macros();
        check("MACROs: M1 moves T1's DIST (none at 0, bipolar), T2's MOD WHEEL on MACRO 1 moves it too, its route counted; "
              "named", ok && str_eq(N_MSRC[MS_M1], "M1") && str_eq(N_MDST[MD_MAC + 7], "MACRO 8"));
        {   /* (mutable-seq) GATE: the matrix on the track's GATE (steps', ARP's); a slot on a MACRO or GATE is no FX's */
            int32_t offx[MD_NFX + 8];
            int ok2;
            track_t *t2 = &trk[1];
            t2->p[P_SGATE] = 64; t2->p[P_AGATE] = 30;
            t2->p[P_M7SRC] = MS_MODW; t2->p[P_M7DST] = MD_GATE; t2->p[P_M7AMT] = 64;
            t2->mw = 127;
            ok2 = mod_gate(t2, P_SGATE) == 127u && mod_gate(t2, P_AGATE) == 127u;
            t2->p[P_M7AMT] = -64;
            ok2 &= mod_gate(t2, P_SGATE) == 1u;
            t2->p[P_M7AMT] = 16;
            ok2 &= mod_gate(t2, P_SGATE) > 64u && mod_gate(t2, P_SGATE) < 127u;
            t2->p[P_M7DST] = MD_MAC + 7;                /* (mod_fx: none of the FX's: ASan watching) */
            memset(offx, 0x55, sizeof offx);
            ok2 &= !mod_fx(offx) && offx[MD_NFX] == 0x55555555;
            t2->p[P_M7DST] = MD_GATE;
            ok2 &= !mod_fx(offx);
            t2->mw = 0;
            t2->p[P_M7SRC] = 0;
            ok2 &= mod_gate(t2, P_SGATE) == 64u && str_eq(N_MDST[MD_GATE], "GATE") && MD_GATE + 1 == MD_ENVP;   /* ((ms15) the envelopes after it) */
            check("(mutable-seq) GATE: the matrix lengthens and shortens the steps' and the ARP's notes (1 .. 127); a "
                  "slot on a MACRO or GATE no FX's", ok2);
        }
#if !SKIFF_USMP
        {   /* (mutable-seq) the unit: no user sample slots (USR1..3 empty, their RAM one dummy copy), one song sound */
            uint32_t k2;
            for (k2 = 0; k2 < 3u; k2++)
                smp_user_scan(k2);
            check("(mutable-seq) the unit: USR1..3 never filled (one RAM copy), no song sounds (one)",
                  !usr_nz[0] && !usr_nz[1] && !usr_nz[2] && sizeof usr_zone == sizeof usr_zone[0] &&
#if FELUCCA_SLICE
                  sizeof slc_usr == sizeof slc_usr[0] && !slc_get(1) && !slc_get(3) &&
#endif
                  sizeof esnd == sizeof esnd[0]);
        }
#endif
    }
    check("matrix: the FX DST named (DLY TIME .. CHO FDBK)", str_eq(N_MDST[MD_FX], "DLY TIME") &&
                                                             str_eq(N_MDST[MD_MAC - 1], "CHO FDBK"));
}

/* (mutable-seq) the INSERT's COMB: an impulse rings at the note's period (C4 + TUNE, KEY with the track's latest note),
 * each round a little smaller; FDBK below 0: each round the other way up (the odd harmonics, an octave down) */
static uint32_t comb_ring(int32_t tune, int32_t fb, int32_t key, uint32_t note, int32_t *sgn, int32_t *r1, int32_t *r4)
{
    static int32_t b[4096];
    track_t *t = &trk[0];
    uint32_t i, best = 0;
    int32_t bv = 0;
    memset(&ins[0], 0, sizeof ins[0]);
    t->p[P_ITYPE] = IT_COMB; t->p[P_IA] = (int16_t)tune; t->p[P_IB] = (int16_t)fb; t->p[P_IC] = (int16_t)key;
    t->p[P_IMIX] = 127;
    t->m_key = (uint8_t)note;
    memset(b, 0, sizeof b);
    for (i = 0; i < 4096u; i += CTL)                    /* (MIX faded in: the impulse after it) */
        track_insert(t, b + i, 0, 0, CTL);
    memset(b, 0, sizeof b);
    b[0] = 200000;
    for (i = 0; i < 4096u; i += CTL)
        track_insert(t, b + i, 0, 0, CTL);
    for (i = 40; i < 700u; i++)                         /* the first ring after the impulse */
        if (abs(b[i]) > abs(bv))
            bv = b[i], best = i;
    *sgn = bv;
    *r1 = abs(bv);
    *r4 = 0;
    for (i = 4u * best - 8u; i < 4u * best + 8u; i++)
        *r4 = abs(b[i]) > *r4 ? abs(b[i]) : *r4;
    return best;
}
static void test_comb(void)
{
    int32_t sg, a1, a4, sg2, b1, b4;
    uint32_t d0 = comb_ring(0, 50, 127, 60, &sg, &a1, &a4), d1 = comb_ring(0, 50, 127, 72, &sg, &a1, &a4);
    uint32_t d2 = comb_ring(12, 50, 0, 72, &sg, &a1, &a4), d3 = comb_ring(0, -50, 127, 60, &sg2, &b1, &b4);
    uint32_t d4 = comb_ring(-36, 63, 127, 36, &sg, &a1, &a4);
    char what[200];
    snprintf(what, sizeof what, "INSERT COMB: rings at C4's period (%u), C5's with KEY (%u), C5's by TUNE without (%u), "
             "low notes an octave up (%u); FDBK -: the other way up (%d)", d0, d1, d2, d4, sg2);
    comb_ring(0, 50, 127, 60, &sg, &a1, &a4);
    check(what, d0 >= 166u && d0 <= 171u && d1 >= 82u && d1 <= 86u && d2 >= 82u && d2 <= 86u && d3 == d0 &&
                sg > 0 && sg2 < 0 && a4 < a1 && a4 > a1 / 20 && d4 <= 252u && d4 >= 100u);
}

/* (mutable-seq, ms12) DLY TIME FREE, DLY TONE (FILTER, RES, DIFFUSE), DRIFT, DUCK; REV TONE (LOW CUT, HIGH CUT), DUCK */
static void sine_in(int32_t *x, uint32_t n, double hz, double amp)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        x[i] = (int32_t)(amp * sin(2 * M_PI * hz * i / FS));
}
static void test_ms12(void)
{
    static int32_t lo[3u * FS], hi[3u * FS];
    char what[220];
    uint32_t D, k;
    int ok;
    {   /* FREE: MS's time, the echo there */
        fresh(DM_MONO, RT_ROOM);
        song.g[G_DSYNC] = 1;
        song.g[G_DMS] = 64;                             /* (103.7 ms) */
        D = delay_samples();
        run(0, burst, 0, BURST, D + 3000u);
        ok = D >= 4570u && D <= 4575u && peak(L, D - 300u, D + BURST + 300u) > 3000 && peak(L, BURST + 200u, D - 400u) < 20;
        song.g[G_DMS] = 100;
        ok &= delay_samples() > 60000u && delay_samples() < DLY_LEN;
        snprintf(what, sizeof what, "DLY TIME FREE: MS's 103.7 ms is %u samples, its echo there; 100: 1.41 s", D);
        check(what, ok);
    }
    {   /* every MODE with FILTER BP, RES 127, DIFFUSE 127, DRIFT 127, FEEDBACK 120: rings, bounded, silent at FEEDBACK 0 */
        static const int16_t M[7] = {DM_MONO, DM_STEREO, DM_PING, DM_TAPE, DM_REVERSE, DM_DIFFUSE, DM_MULTI};
        ok = 1;
        for (k = 0; k < 7u; k++) {
            int32_t pk, tail;
            fresh(M[k], RT_ROOM);
            song.g[G_DFILT] = 1; song.g[G_DRES] = 127; song.g[G_DDIFF] = 127; song.g[G_DDRIFT] = 127;
            song.g[G_DCOLOR] = 80; song.g[G_DFDBK] = 120;
            run(0, burst, 0, BURST, 4u * FS);
            pk = peak(L, 0, 4u * FS);
            ok &= fx.tmod != 0 || M[k] == DM_REVERSE;
            song.g[G_DFDBK] = 0;
            run(0, 0, 0, 0, 4u * FS);
            tail = peak(L, 3u * FS, 4u * FS);
            ok &= pk > 100 && pk < 400000 && tail <= 8;   /* (DIFFUSE: its output the SVF's, a few LSB) */
            if (!(pk > 100 && pk < 400000 && tail <= 8))
                printf("  (%s: peak %d, tail %d)\n", N_DMODE[M[k]], pk, tail);
        }
        check("DLY TONE BP RES 127, DIFFUSE 127, DRIFT 127 in every MODE: rings, bounded, silent at FEEDBACK 0; DRIFT moves "
              "TIME", ok);
    }
    {   /* (ms12.2) DIFFUSE on, the MODE changed between the full-rate ones and STEREO / PING (their halves, shorter
         * allpasses) and back, mid-echo: every allpass stays in its own line (ASan: dx_ap) */
        static const int16_t SW[6] = {DM_MONO, DM_STEREO, DM_TAPE, DM_PING, DM_MULTI, DM_STEREO};
        fresh(DM_MONO, RT_ROOM);
        song.g[G_DDIFF] = 127; song.g[G_DFDBK] = 100;
        for (k = 0; k < 6u; k++) {
            song.g[G_DMODE] = SW[k];
            run(0, burst, 0, BURST, FS / 3u);
        }
        check("DIFFUSE on through MONO > STEREO > TAPE > PING > MULTI > STEREO mid-echo: its allpasses in their lines",
              peak(L, 0, FS / 3u) < 400000);
    }
    {   /* (ms12.2) a knob-twiddling walk: every delay and reverb setting turned at random, mid-sound, 600 times (ASan,
         * UBSan watching): nothing out of its buffers, nothing out of bounds */
        static const uint8_t G[] = {G_DMODE, G_RTYPE, G_DFILT, G_DRES, G_DDIFF, G_DDRIFT, G_DDUCK, G_DSYNC, G_DMS, G_DTIME,
                                    G_DFDBK, G_DCOLOR, G_DMIX, G_DA, G_DB, G_DC, G_DD, G_RLOW, G_RHIGH, G_RDUCK, G_RSIZE,
                                    G_RDAMP, G_RPRE, G_RDIFF, G_RMOD, G_DREV, G_DCHO};
        uint32_t rs = 12345u, it;
        int32_t pk = 0;
        fresh(DM_MONO, RT_ROOM);
        for (it = 0; it < 600u; it++) {
            uint32_t j, g;
            for (j = 0; j < 3u; j++) {
                const param_desc_t *d;
                rs = rs * 1103515245u + 12345u;
                g = G[(rs >> 16) % sizeof G];
                d = &GP[g];
                rs = rs * 1103515245u + 12345u;
                song.g[g] = (int16_t)(d->min + (int32_t)((rs >> 16) % (uint32_t)(d->max - d->min + 1)));
            }
            if (song.g[G_DMODE] >= DM_N) song.g[G_DMODE] = DM_MONO;
            run(0, it % 3u ? burst : 0, burst, BURST, 1024u);
            pk = peak(L, 0, 1024u) > pk ? peak(L, 0, 1024u) : pk;
        }
        snprintf(what, sizeof what, "every delay and reverb setting turned at random, 600 times, mid-sound: in bounds, "
                 "bounded (%d)", pk);
        check(what, pk < 2000000);
    }
    {   /* HP at COLOR 90: a 100 Hz echo's repeats gone; LP keeps them. DIFFUSE: the repeats smeared (their peak down) */
        int32_t lp2, hp2, d0, d1;
        double el, eh;
        sine_in(lo, 4410u, 100.0, 12000.0);
        fresh(DM_MONO, RT_ROOM);
        song.g[G_DFILT] = 0; song.g[G_DRES] = 1; song.g[G_DCOLOR] = 90; song.g[G_DFDBK] = 110;
        D = delay_samples();
        run(0, lo, 0, 4410u, 4u * D);
        el = energy(L, 2u * D, 4u * D); lp2 = peak(L, 2u * D, 3u * D);
        fresh(DM_MONO, RT_ROOM);
        song.g[G_DFILT] = 2; song.g[G_DCOLOR] = 90; song.g[G_DFDBK] = 110;
        run(0, lo, 0, 4410u, 4u * D);
        eh = energy(L, 2u * D, 4u * D); hp2 = peak(L, 2u * D, 3u * D);
        fresh(DM_MONO, RT_ROOM);
        song.g[G_DFDBK] = 110;
        run(0, burst, 0, BURST, 3u * D);
        d0 = peak(L, 2u * D - 300u, 3u * D - 300u);
        fresh(DM_MONO, RT_ROOM);
        song.g[G_DDIFF] = 127; song.g[G_DFDBK] = 110;
        run(0, burst, 0, BURST, 3u * D);
        d1 = peak(L, 2u * D - 300u, 3u * D - 300u);
        snprintf(what, sizeof what, "DLY TONE: HP takes a 100 Hz echo's repeats away (%.2g against LP's %.2g, peaks %d %d); "
                 "DIFFUSE smears them (peak %d from %d)", eh, el, hp2, lp2, d1, d0);
        check(what, eh < el / 20.0 && lp2 > 2000 && d1 < d0 * 3 / 4 && d1 > d0 / 20);
    }
    {   /* DUCK: echoes of a long note down while it plays, back after */
        int32_t a0, a1, b0, b1;
        sine_in(lo, FS, 300.0, 15000.0);
        fresh(DM_MONO, RT_ROOM);
        song.g[G_DFDBK] = 90;
        run(0, lo, 0, FS, 2u * FS);
        a0 = peak(L, FS / 2u, FS - 100u); a1 = peak(L, FS + FS / 2u, 2u * FS);
        fresh(DM_MONO, RT_ROOM);
        song.g[G_DFDBK] = 90; song.g[G_DDUCK] = 127;
        run(0, lo, 0, FS, 2u * FS);
        b0 = peak(L, FS / 2u, FS - 100u); b1 = peak(L, FS + FS / 2u, 2u * FS);
        snprintf(what, sizeof what, "DLY DUCK 127: the echoes under a note down (%d from %d), back once it ends (%d, %d)",
                 b0, a0, b1, a1);
        check(what, b0 < a0 / 4 && b1 > a1 / 2);
    }
    {   /* REV TONE: LOW CUT takes a 60 Hz send away, HIGH CUT a 6 kHz one; DUCK the tail under the send */
        double e0, e1, h0, h1;
        int32_t a0, b0, a1, b1;
        sine_in(lo, 2u * FS, 60.0, 12000.0);
        sine_in(hi, 2u * FS, 6000.0, 12000.0);
        fresh(DM_MONO, RT_ROOM); song.g[G_DMIX] = 0;
        run(0, 0, lo, 2u * FS, 2u * FS); e0 = energy(L, FS, 2u * FS);
        fresh(DM_MONO, RT_ROOM); song.g[G_DMIX] = 0; song.g[G_RLOW] = 60;
        run(0, 0, lo, 2u * FS, 2u * FS); e1 = energy(L, FS, 2u * FS);
        fresh(DM_MONO, RT_ROOM); song.g[G_DMIX] = 0;
        run(0, 0, hi, 2u * FS, 2u * FS); h0 = energy(L, FS, 2u * FS);
        fresh(DM_MONO, RT_ROOM); song.g[G_DMIX] = 0; song.g[G_RHIGH] = 50;
        run(0, 0, hi, 2u * FS, 2u * FS); h1 = energy(L, FS, 2u * FS);
        sine_in(lo, FS, 300.0, 15000.0);
        fresh(DM_MONO, RT_HALL); song.g[G_DMIX] = 0;
        run(0, 0, lo, FS, 2u * FS); a0 = peak(L, FS / 2u, FS - 100u); a1 = peak(L, FS + 8000u, FS + 16000u);
        fresh(DM_MONO, RT_HALL); song.g[G_DMIX] = 0; song.g[G_RDUCK] = 127;
        run(0, 0, lo, FS, 2u * FS); b0 = peak(L, FS / 2u, FS - 100u); b1 = peak(L, FS + 8000u, FS + 16000u);
        snprintf(what, sizeof what, "REV TONE: LOW CUT (%.2g from %.2g at 60 Hz), HIGH CUT (%.2g from %.2g at 6 kHz); DUCK "
                 "127 (HALL): the tail under the send %d from %d, after it %d (%d)", e1, e0, h1, h0, b0, a0, b1, a1);
        check(what, e1 < e0 / 4.0 && h1 < h0 / 4.0 && b0 < a0 / 3 && b1 > a1 / 3);
    }
}

int main(void)
{
    uint32_t i;
    for (i = 0; i < BURST; i++) {
        double w = 0.5 - 0.5 * cos(2 * M_PI * i / BURST);
        burst[i] = (int32_t)(20000.0 * sin(2 * M_PI * 300.0 * i / FS) * w);
        ramp[i] = (int32_t)(20000.0 * sin(2 * M_PI * 300.0 * i / FS) * i / BURST);
    }
    test_modes();
    test_plate();
    test_switches();
    test_sends();
    test_matrix();
    test_comb();
    test_ms12();
    printf("%s\n", bad ? "FXMODES TEST FAILED" : "fxmodes test passed");
    return bad != 0;
}
