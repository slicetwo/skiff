/* (mutable-seq, ms14) TABLE and WEST: their renders straight (a voice, a block at a time), as the ISR runs them:
 * sound at every preset, bounded, no DC, a TABLE sine pure at a low note, its square's aliasing low at a high one,
 * WAVE's sweep without clicks, WEST's LPG darker as the envelope falls, its FM and FOLD brighter */
#define main hostsim_main
#include "hostsim.c"
#undef main
#include <math.h>

#define FS 44100.0
#define NS 8192
static int bad;
static float buf[NS];
static void check(const char *what, int ok)
{
    printf("ms14: %-96s %s\n", what, ok ? "ok" : "FAIL");
    bad += !ok;
}
static track_t *T;
static voice_t V;
static vmod_t M;
static void setup(uint32_t eng, const int8_t *e)
{
    uint32_t i;
    T = &trk[0];
    memset(T->p, 0, sizeof T->p);
    T->engine = T->eng_req = (uint8_t)eng;
    for (i = 0; i < 8u; i++)
        T->p[P_E0 + i] = e ? e[i] : ENGINES[eng]->edit[i].def;
    memset(&V, 0, sizeof V);
}
/* n samples of note (in 1/16 semitones) at envelope env; returns the peak */
static double run(uint32_t eng, int32_t pitch16, int32_t env, uint32_t n, int first)
{
    int32_t blk[CTL];
    uint32_t i, k;
    double pk = 0;
    M.pitch16 = pitch16;
    V.pitch16 = pitch16;
    M.inc = pitch_inc(pitch16);
    M.amp0 = M.amp1 = 32767;
    M.shape = 64 << 8;
    M.cutoff = 0;
    M.envq15 = env;
    M.fine = 0;
    if (first)
        ENGINES[eng]->note_on(T, &V);
    for (i = 0; i < n; i += CTL) {
        memset(blk, 0, sizeof blk);
        ENGINES[eng]->render(T, &V, blk, CTL, &M);
        for (k = 0; k < CTL && i + k < NS; k++) {
            buf[i + k] = (float)blk[k];
            pk = fabs((double)blk[k]) > pk ? fabs((double)blk[k]) : pk;
        }
    }
    return pk;
}
static double goertzel(double f, uint32_t n)       /* the amplitude at f over buf[0..n) (Hann) */
{
    double w = 2 * M_PI * f / FS, c = 2 * cos(w), s0, s1 = 0, s2 = 0;
    uint32_t i;
    for (i = 0; i < n; i++) {
        double h = 0.5 - 0.5 * cos(2 * M_PI * i / (n - 1));
        s0 = buf[i] * h + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return sqrt(s1 * s1 + s2 * s2 - c * s1 * s2) / (n / 4.0);
}
static double rms(uint32_t a, uint32_t b)
{
    double s = 0;
    uint32_t i;
    for (i = a; i < b; i++)
        s += (double)buf[i] * buf[i];
    return sqrt(s / (b - a));
}
static double mean(uint32_t a, uint32_t b)
{
    double s = 0;
    uint32_t i;
    for (i = a; i < b; i++)
        s += buf[i];
    return s / (b - a);
}
/* the spectral centroid over the harmonics of f0 (Hz) */
static double centroid(double f0, uint32_t n)       /* (over buf[0..n)) */
{
    double w = 0, all = 0;
    uint32_t h;
    for (h = 1; h * f0 < FS / 2; h++) {
        double a = goertzel(h * f0, n);
        all += a;
        w += a * h * f0;
    }
    return all > 0 ? w / all : 0;
}
/* the energy share in the high band (above f): a brightness */
static double bright(double f0)
{
    double hi = 0, all = 0;
    uint32_t h;
    for (h = 1; h * f0 < FS / 2; h++) {
        double a = goertzel(h * f0, NS);
        all += a * a;
        if (h * f0 > 2000.0)
            hi += a * a;
    }
    return all > 0 ? hi / all : 0;
}

int main(void)
{
    uint32_t e, k, i;
    double f0;
    int ok;
    host_tracks_init();
    /* every preset of both, at three notes: sound, bounded, centred */
    for (ok = 1, e = ENGI_TABLE; e <= ENGI_WEST; e++)
        for (k = 0; k < ENGINES[e]->npresets; k++)
            for (i = 0; i < 3u; i++) {
                int32_t note = (int32_t)(36u + 24u * i) * 16;
                double pk;
                setup(e, ENGINES[e]->presets[k].e);
                pk = run(e, note, 32767, NS, 1);
                if (!(pk > 1500.0 && pk < 140000.0 && rms(0, NS) > 300.0 && fabs(mean(1024, NS)) < 0.1 * pk)) {
                    printf("  %s %s note %d: peak %.0f rms %.0f mean %.0f\n", ENGINES[e]->name,
                           ENGINES[e]->presets[k].name, note / 16, pk, rms(0, NS), mean(1024, NS));
                    ok = 0;
                }
            }
    check("TABLE, WEST: every preset at C2 C4 C6 sounds, its peak bounded, no DC to speak of", ok);

    /* TABLE HARM's first wave is a sine: at A2 its harmonics 50 dB down */
    {
        int8_t e8[8] = {0, 0, 0, 0, 127, 0, 0, 0};
        double a1, h;
        setup(ENGI_TABLE, e8);
        run(ENGI_TABLE, 45 * 16, 32767, NS, 1);
        f0 = 440.0 / 4;
        a1 = goertzel(f0, NS);
        for (h = 0, k = 2; k <= 6u; k++)
            h += goertzel(k * f0, NS);
        check("TABLE HARM WAVE 0: a sine at A2, its harmonics 2..6 50 dB under it", a1 > 8000.0 && h < a1 * 0.0032);
    }
    /* TABLE PULSE's square at A6 (1760 Hz): what is not a harmonic (aliases) 24 dB under the harmonics */
    {
        int8_t e8[8] = {1, 0, 0, 0, 127, 0, 0, 0};
        double harm = 0, alias = 0;
        setup(ENGI_TABLE, e8);
        run(ENGI_TABLE, 93 * 16, 32767, NS, 1);
        f0 = 1760.0;
        for (k = 1; k * f0 < FS / 2; k++)
            harm += pow(goertzel(k * f0, NS), 2);
        for (k = 13; k < 120u; k++) {                 /* the harmonics past FS / 2, where they fold back to */
            double f = fmod(k * f0, FS), d;
            f = f > FS / 2 ? FS - f : f;
            d = fmod(f, f0);
            if (d > 60.0 && d < f0 - 60.0)
                alias += pow(goertzel(f, NS), 2);
        }
        check("TABLE PULSE square at A6: its aliases 24 dB under the harmonics", alias < harm * 0.004);
    }
    /* WAVE swept from 0 to 127 over a note: no step bigger than a sine's at that note can make (no clicks) */
    {
        int8_t e8[8] = {2, 0, 0, 0, 127, 0, 0, 0};
        int32_t blk[CTL], last = 0, maxd = 0;
        uint32_t b;
        setup(ENGI_TABLE, e8);
        M.pitch16 = V.pitch16 = 33 * 16;
        M.inc = pitch_inc(33 * 16);
        M.amp0 = M.amp1 = 32767; M.shape = 64 << 8; M.cutoff = 0; M.envq15 = 32767;
        ENGINES[ENGI_TABLE]->note_on(T, &V);
        for (b = 0; b < 2000u; b++) {
            T->p[P_E1] = (int16_t)(b * 127u / 1999u);
            T->p[P_E0] = (int16_t)(b * 6u / 2000u);
            memset(blk, 0, sizeof blk);
            ENGINES[ENGI_TABLE]->render(T, &V, blk, CTL, &M);
            for (k = 0; k < CTL; k++) {
                int32_t d = blk[k] - last;
                if (b > 2u && (d < 0 ? -d : d) > maxd)
                    maxd = d < 0 ? -d : d;
                last = blk[k];
            }
        }
        {                                             /* what the waves make themselves, each held */
            int32_t maxs = 0;
            uint32_t w;
            for (w = 0; w < 48u; w++) {
                T->p[P_E0] = (int16_t)(w / 8u);
                T->p[P_E1] = (int16_t)((w % 8u) * 127u / 7u);
                ENGINES[ENGI_TABLE]->note_on(T, &V);
                for (b = 0; b < 40u; b++) {
                    memset(blk, 0, sizeof blk);
                    ENGINES[ENGI_TABLE]->render(T, &V, blk, CTL, &M);
                    for (k = 0; k < CTL; k++) {
                        int32_t d = blk[k] - last;
                        if (b > 2u && (d < 0 ? -d : d) > maxs)
                            maxs = d < 0 ? -d : d;
                        last = blk[k];
                    }
                }
            }
            check("TABLE: WAVE and BANK swept through a low note: no step past what the waves make held (no clicks)",
                  maxd <= maxs + maxs / 8);
        }
    }
    /* WEST: the LPG darker at a low envelope; FM and FOLD brighter */
    {
        int8_t base[8] = {1, 0, 0, 0, 64, WG_ENV, 127, 127};
        double b_open, b_closed, b_fm, b_fold, b0;
        f0 = 220.0;
        setup(ENGI_WEST, base);
        run(ENGI_WEST, 57 * 16, 32767, NS, 1);
        b_open = rms(0, NS);
        setup(ENGI_WEST, base);
        run(ENGI_WEST, 57 * 16, 3000, NS, 1);
        b_closed = rms(0, NS);
        base[3] = 20;
        setup(ENGI_WEST, base);
        run(ENGI_WEST, 57 * 16, 32767, NS, 1);
        b0 = bright(f0);
        base[1] = 90;
        setup(ENGI_WEST, base);
        run(ENGI_WEST, 57 * 16, 32767, NS, 1);
        b_fm = bright(f0);
        base[1] = 0; base[3] = 120;
        setup(ENGI_WEST, base);
        run(ENGI_WEST, 57 * 16, 32767, NS, 1);
        b_fold = bright(f0);
        check("WEST GATE ENV: DEPTH 127 nearly shut at a low envelope; FM and FOLD each make it brighter",
              b_closed < 0.35 * b_open && b_fm > b0 * 3 + 0.01 && b_fold > b0 * 3 + 0.01);
    }
    /* WEST GATE PING: struck by the note, dying by itself (the envelope held open), darker as it dies; DECAY longer
     * rings longer; a new note strikes it again. RING: the strike rings the filter (louder, longer than PING's start) */
    {
        int8_t e8[8] = {1, 0, 0, 60, 64, WG_PING, 40, 127};
        double early, late, early_b, late_b, longer, ring_start, ping_start, again;
        setup(ENGI_WEST, e8);
        run(ENGI_WEST, 57 * 16, 32767, NS, 1);
        early = rms(0, 1500);
        late = rms(NS - 1500, NS);
        {
            uint32_t j;                               /* the brightness of its start and of its tail */
            static float keep[NS];
            memcpy(keep, buf, sizeof keep);
            for (j = 0; j < 1024u; j++) buf[j] = keep[j];
            early_b = centroid(220.0, 1024);
            for (j = 0; j < 1024u; j++) buf[j] = keep[3072u + j];
            late_b = centroid(220.0, 1024);
        }
        run(ENGI_WEST, 57 * 16, 32767, 1024, 1);       /* (struck again, from where it died) */
        again = rms(0, 1024);
        e8[6] = 100;
        setup(ENGI_WEST, e8);
        run(ENGI_WEST, 57 * 16, 32767, NS, 1);
        longer = rms(NS - 1500, NS);
        e8[5] = WG_RING; e8[3] = 0; e8[6] = 60; e8[7] = 90;
        setup(ENGI_WEST, e8);
        run(ENGI_WEST, 45 * 16, 32767, NS, 1);
        ring_start = rms(0, 48);
        e8[5] = WG_PING;
        setup(ENGI_WEST, e8);
        run(ENGI_WEST, 45 * 16, 32767, NS, 1);
        ping_start = rms(0, 48);
        printf("  ping early %.0f late %.0f, bright %.3f -> %.3f, DECAY 100 late %.0f, again %.0f; ring %.0f ping %.0f\n",
               early, late, early_b, late_b, longer, again, ring_start, ping_start);
        check("WEST GATE PING: struck, dies by itself, darker as it does; DECAY longer; struck again; RING rings louder",
              late < early * 0.2 && late_b < early_b && longer > late * 3 && again > late * 5 && ring_start > ping_start * 1.5);
        /* (1.0.5) a retrigger on a voice still sounding (quick notes, a steal) goes through voice_start, which puts back
         * the slots in .keep after note_on: the strike must survive it */
        {
            double died, restruck;
            uint32_t r, okr = 1;
            e8[5] = WG_PING; e8[3] = 60; e8[6] = 40; e8[7] = 127;
            for (r = 0; r < 2u; r++) {
                setup(ENGI_WEST, e8);
                voice_start(T, &V, 57, 100, 0);
                run(ENGI_WEST, 57 * 16, 32767, NS, 0);  /* (voice_start struck it) */
                died = rms(NS - 512, NS);
                V.stage = 2;                            /* still sounding: the retrigger path */
                voice_start(T, &V, r ? 60 : 57, 100, 0);
                run(ENGI_WEST, 57 * 16, 32767, 1024, 0);
                restruck = rms(0, 1024);
                okr &= restruck > died * 5;
            }
            check("WEST GATE PING: a quick retrigger (voice still sounding, same or other note) strikes it again", okr);
        }
        check("WEST: GATE's third knob DEPTH at ENV, DECAY at PING and RING",
              str_eq(param_desc_of(ENGI_WEST, P_E6)->label, "DEPTH") && (T->p[P_E5] = WG_RING, 1) &&
              ENG_WEST.desc(T, 6) && str_eq(ENG_WEST.desc(T, 6)->label, "DECAY"));
    }
    check("TABLE, WEST: offered (ENGINE_ORDER), any track, named", eng_ok(ENGI_TABLE) && eng_ok(ENGI_WEST) &&
          eng_allowed(NTRK - 1u, ENGI_TABLE) && eng_allowed(NTRK - 1u, ENGI_WEST) && eng_rank(ENGI_TABLE) == NENG_SHOWN - 2u &&
          eng_rank(ENGI_WEST) == NENG_SHOWN - 1u && str_eq(N_ENGNAME[ENGI_TABLE], "TABLE") && str_eq(N_ENGNAME[ENGI_WEST], "WEST"));
    printf(bad ? "ms14 engines: %d failed\n" : "ms14 engines test passed\n", bad);
    return bad != 0;
}
