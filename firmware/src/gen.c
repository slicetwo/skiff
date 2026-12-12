/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 slicetwo; Grids' maps and their reading: Copyright 2011 Emilie Gillet (GPL-3.0-or-later);
 * MARBLES after Marbles' X / T sections and DEJA VU (Emilie Gillet, MIT), written anew in fixed point */
/* (mutable-seq) Generators: SEQ > GENERATE (P_GEN) makes a track's steps as they play, its pattern left as it is.
 * Included by seq.c (seq_fire: gen_fire; seq_tick: gen_enter; seq_start: gen_start).
 *
 * EUCLID (a kit: DRUM, DRUM-X): each lane with HITS (1..32) plays its own ring, HITS spread as evenly as they go over
 *   STEPS (1..32), turned by ROTATE; lanes of different STEPS drift against each other (polymeters). A lane with HITS
 *   GRID (0) plays its pattern's hits as ever.
 * GRIDS (a kit): Mutable Instruments Grids' map of 25 drum patterns (32 steps, 3 parts), read between the four nodes
 *   around MAP X / MAP Y; DENSITY's KICK SNARE HAT how many of the part's steps play (a step's level against it),
 *   CHAOS how far a part's levels are pushed at random each 32 steps (Grids' RANDOMNESS). The parts play the lanes
 *   KICK, SNARE and CL HAT (the others: their pattern); a level above 192 accents the hit.
 * MARBLES (the other engines): a note each time T fires, drawn by X: SPREAD (0: always BIAS; the middle: anywhere
 *   around it; up: towards the range's ends), BIAS (where in RANGE's octaves above the root), STEPS (up to 1/3:
 *   chromatic; then the track's SCALE; then fewer and fewer of its notes, the root, fifth, third, .. first). DEJA VU:
 *   0 a new value each time; towards the middle more often one of the last LENGTH values again, at the middle a loop
 *   of LENGTH; past it the loop's values in a shuffled order. T MODE: PATTERN (the pattern's NOTE steps, each
 *   re-pitched: a chord keeps its shape, a step tying its notes on keeps them), COIN (each step plays with T BIAS's
 *   chance, DEJA VU looping the coin too), ALL (every step). T LOCK, X LOCK (SEQ TOOLS' black keys 1 and 2, as
 *   Marbles' DEJA VU buttons pressed into a locked loop): that section's loop exactly, whatever DEJA VU says; the
 *   other keeps to the knob (the rhythm locked and the notes free, or the other way round).
 * RESET (P_GRST): FREE, the rings and GRIDS' bar count from PLAY on (the pattern's LENGTH doesn't cut them); LOOP, from
 * each pass of the pattern too.
 * What plays is a step made for it (gen_make): a kit's pattern step with the generated lanes' hits in place of its own
 * (its other lanes, chance, condition, ratchet and locks stay; a step otherwise empty plays its hits always); a
 * melodic step as T MODE says. SEQ > GENERATE's PRINT writes LENGTH steps of it into the pattern (gen_print_ui). */

#include "grids_maps.h"
#define GRD_LANE_HAT 3u                                         /* GRIDS' third part: CL HAT (eng_drum.c's lane 3) */
static const uint8_t GRD_LANE[3] = {0, 1, GRD_LANE_HAT};
#define MB_LOOP 16u                                            /* DEJA VU's memory (Marbles' kDejaVuBufferSize) */

typedef struct {
    uint16_t pos;                /* steps since PLAY (or the pass: LOOP); the step playing (gen_enter) */
    uint32_t lane;               /* ((ms17) steps since PLAY, every one: LANES' clock (lanes_apply) */
    uint32_t wtick[5];           /* ((ms18) LANE DIR WALK: each lane's tick it last walked to, */
    uint8_t walk[5];             /* .. and where */
    uint8_t at[5];               /* ((ms18) where each lane last played (the LANES graph) */
    int8_t goff;                 /* ((ms20) MARBLES GATE RND: this note's GATE offset (seq.c seq_step) */
    uint8_t perturb[3];          /* GRIDS: CHAOS's push of each part, drawn at its bar's step 0 */
    uint8_t seeded;              /* MARBLES: its loops hold values (the pool starts at 0) */
    uint8_t xh, xs, th, ts;      /* MARBLES: X's and T's loop: where the next new value goes, the step it reads */
    uint8_t note, fired;         /* MARBLES: the note drawn last, T's last answer (the graph) */
    uint32_t x[MB_LOOP];         /* .. X's values (two uniform halves: a triangle) */
    uint16_t tl[MB_LOOP];        /* .. T's (16 bits: a coin's; the pool's headroom) */
    step_t last;                 /* the step played last while a generator is on: its RATCH parts, FLAM (seq_ratchet) */
} gen_rt_t;
static gen_rt_t gen_rt[NTRK] __attribute__((section(".pool")));
static const step_t GEN_STEP0;                 /* (an empty step: a made one starts from it) */

/* the generator track t plays: GENERATE's, if its engine can (EUCLID GRIDS a kit's, MARBLES the others') */
static uint32_t gen_mode(const track_t *t)
{
    uint32_t m = (uint32_t)t->p[P_GEN];
    if (m == GEN_EUCLID || m == GEN_GRIDS)
        return drum_track(t) ? m : GEN_OFF;
    return m == GEN_MARBLES && !drum_track(t) ? m : GEN_OFF;
}

/* ---------------------------------------------------------------- EUCLID --- */
/* lane l's ring plays at step pos: HITS of STEPS, the first on the ring's step ROTATE */
static int eu_hit_at(const track_t *t, uint32_t l, uint32_t pos)
{
    uint32_t h = (uint32_t)mod_gen(t, P_EUHIT0 + l, 0, 32), n = (uint32_t)mod_gen(t, P_EUSTP0 + l, 1, 32);
    uint32_t r = (uint32_t)mod_gen(t, P_EUROT0 + l, 0, 31) % n, i = (pos % n + n - r) % n;
    if (h > n)
        h = n;
    return (i * h) % n < h;                     /* (Bresenham: hits on 0, then every n / h steps, rounded) */
}

/* ----------------------------------------------------------------- GRIDS --- */
static uint32_t u8_mix(uint32_t a, uint32_t b, uint32_t bal) { return (a * (255u - bal) + b * bal) >> 8; }
/* part i's level at step s (0..31) between the nodes around x, y (0..254: grids ReadDrumMap) */
static uint32_t gr_level(uint32_t i, uint32_t s, uint32_t x, uint32_t y)
{
    uint32_t a = x >> 6, b = y >> 6, fx = (x << 2) & 255u, fy = (y << 2) & 255u, o = i * GRD_STEPS + s;
    uint32_t p = GRD_NODE[GRD_MAP[a][b]][o], q = GRD_NODE[GRD_MAP[a + 1u][b]][o];
    uint32_t r = GRD_NODE[GRD_MAP[a][b + 1u]][o], w = GRD_NODE[GRD_MAP[a + 1u][b + 1u]][o];
    return u8_mix(u8_mix(p, q, fx), u8_mix(r, w, fx), fy);
}
/* GRIDS at step pos: the lanes that hit (bit l), *acc the accented ones; a bar's step 0 draws CHAOS's pushes */
static uint32_t gr_hits(const track_t *t, gen_rt_t *r, uint32_t pos, uint32_t *acc)
{
    uint32_t s = pos % GRD_STEPS, i, hit = 0, a = 0;
    uint32_t x = (uint32_t)mod_gen(t, P_GRX, 0, 127) * 2u, y = (uint32_t)mod_gen(t, P_GRY, 0, 127) * 2u;
    if (s == 0u)
        for (i = 0; i < 3u; i++)
            r->perturb[i] = (uint8_t)(((rng() & 255u) * ((uint32_t)mod_gen(t, P_GRCHAOS, 0, 127) >> 1)) >> 8);
    for (i = 0; i < 3u; i++) {
        uint32_t lv = gr_level(i, s, x, y), th = 255u - (uint32_t)mod_gen(t, P_GRDK + i, 0, 127) * 2u;
        lv = lv < 255u - r->perturb[i] ? lv + r->perturb[i] : 255u;
        if (lv > th) {
            hit |= 1u << GRD_LANE[i];
            if (lv > 192u)
                a |= 1u << GRD_LANE[i];
        }
    }
    *acc = a;
    return hit;
}

/* --------------------------------------------------------------- MARBLES --- */
/* DEJA VU (Marbles' RandomSequence::NextValue): where in a loop of len values the next is read, d 0..127; *fresh: a new
 * value goes there first (the caller's: X's 32 bits, T's 16) */
static uint32_t mb_step(uint8_t *head, uint8_t *step, uint32_t len, uint32_t d, uint32_t *fresh)
{
    int32_t dd = 2 * (int32_t)d - 128;          /* -128..126: p = (2 DEJA VU - 1)^2, Q16 */
    uint32_t p = (uint32_t)(dd * dd) * 4u, mutate = (rng() & 0xFFFFu) < p, at;
    *fresh = 0;
    if (mutate && d <= 64u) {                   /* a new value, and the loop reads it */
        at = *head % MB_LOOP;
        *head = (uint8_t)((at + 1u) % MB_LOOP);
        *step = (uint8_t)(len - 1u);
        *fresh = 1;
        return at;
    }
    if (mutate)                                 /* past the middle: anywhere in the loop */
        *step = (uint8_t)(rng() % len);
    else
        *step = (uint8_t)((*step + 1u) % len);
    return (*head + MB_LOOP - len + *step % len) % MB_LOOP;
}
static uint32_t mb_x(gen_rt_t *r, uint32_t len, uint32_t d)
{
    uint32_t f, i = mb_step(&r->xh, &r->xs, len, d, &f);
    if (f)
        r->x[i] = rng();
    return r->x[i];
}
static uint32_t mb_t(gen_rt_t *r, uint32_t len, uint32_t d)
{
    uint32_t f, i = mb_step(&r->th, &r->ts, len, d, &f);
    if (f)
        r->tl[i] = (uint16_t)rng();
    return r->tl[i];
}
/* the strongest notes of a scale first: the root, the fifth, the thirds, the sevenths, .. (STEPS' top third) */
static const uint8_t MB_RANK[12] = {0, 7, 4, 3, 10, 11, 5, 2, 9, 8, 6, 1};
/* X's value u as a note of t's range, STEPS applied */
static uint32_t mb_set(const track_t *t, uint32_t st);
static uint32_t mb_note(const track_t *t, uint32_t u)
{
    int32_t sp = mod_gen(t, P_MBSPRD, 0, 127), c = mod_gen(t, P_MBBIAS, 0, 127) * 65535 / 127;
    int32_t tri = (int32_t)(((u & 0xFFFFu) + (u >> 16)) >> 1) - 32768, x, n, d, root = mod_gen(t, P_ROOT, 0, 11);
    uint32_t r = (uint32_t)mod_gen(t, P_MBRANGE, 1, 4), st = (uint32_t)mod_gen(t, P_MBSTEPS, 0, 127), set, k;
    x = clamp(c + tri * sp / 48, 0, 65535);     /* SPREAD 48: the whole range; past it the ends catch what overflows */
    n = 60 + root - 12 * (int32_t)(r / 2u) + (int32_t)(((uint32_t)x * (r * 12u + 1u)) >> 16);
    if (st < 43u)
        return (uint32_t)clamp(n, 0, 127);
    set = mb_set(t, st);
    for (d = 0; d < 12; d++)                    /* the nearest of them (down first) */
        for (k = 0; k < 2u; k++) {
            int32_t m = k ? n + d : n - d;
            if ((set >> (uint32_t)((m - root + 120) % 12)) & 1u)
                return (uint32_t)clamp(m, 0, 127);
        }
    return (uint32_t)clamp(n, 0, 127);
}
/* ((ms13, ms15) T MODE VARY) as Marbles' X fed its notes from outside: every step that plays draws its note from
 * the pattern's own, each as likely as it is common there (the root of each NOTE step within LEN; a chord keeps its
 * shape, moved to the note drawn). SPREAD how much commonness counts: 0 all the pattern's notes alike, 64 in
 * proportion to how often each plays, 127 the common ones far more (as the square). BIAS leans the draw to the low
 * notes (0) or the high (127); 64 none. RANGE: 1 the notes where they are, 2..4 a drawn note may land up to 1..3
 * octaves higher. DEJA VU loops the draws as it loops X (u: X's value). n: the step's own (an empty pattern: kept) */
static uint32_t mb_vary(const track_t *t, uint32_t n, uint32_t u)
{
    uint8_t nt[NSTEP];
    uint16_t ct[NSTEP];
    uint32_t len = (uint32_t)clamp(t->p[P_SLEN], 1, NSTEP), nn = 0, i, j, tot = 0, w[NSTEP], pick;
    int32_t spr = mod_gen(t, P_MBSPRD, 0, 127), bias = mod_gen(t, P_MBBIAS, 0, 127) - 64;
    uint32_t oct = (((u >> 8) & 0xFFu) * (uint32_t)mod_gen(t, P_MBRANGE, 1, 4)) >> 8;
    for (i = 0; i < len; i++) {                 /* the pattern's notes, low to high, how often each */
        const step_t *s = &t->step[i];
        uint32_t x;
        if (s->time != ST_NOTE || !s->n)
            continue;
        x = s->note[0];
        for (j = 0; j < nn && nt[j] < x; j++)
            ;
        if (j < nn && nt[j] == x) {
            ct[j]++;
            continue;
        }
        for (uint32_t k = nn; k > j; k--) {
            nt[k] = nt[k - 1];
            ct[k] = ct[k - 1];
        }
        nt[j] = (uint8_t)x;
        ct[j] = 1;
        nn++;
    }
    if (!nn)
        return n;
    for (i = 0; i < nn; i++) {                  /* its weight, x64 */
        uint32_t c = ct[i], x = spr <= 64 ? (uint32_t)(64 - spr) + c * (uint32_t)spr :
                                            c * 64u + (c * c - c) * (uint32_t)(spr - 64) * 64u / 63u;
        int32_t tilt = nn > 1u ? 64 + bias * (2 * (int32_t)i - (int32_t)(nn - 1u)) / (int32_t)(nn - 1u) : 64;
        w[i] = x * (uint32_t)(tilt < 1 ? 1 : tilt);
        tot += w[i];
    }
    pick = (uint32_t)(((uint64_t)(u >> 16) * tot) >> 16);
    for (i = 0; i + 1u < nn && pick >= w[i]; i++)
        pick -= w[i];
    return (uint32_t)clamp((int32_t)nt[i] + 12 * (int32_t)oct, 0, 127);
}
static uint32_t mb_set(const track_t *t, uint32_t st)
{
    uint32_t set = (uint32_t)scale_mask(t) & 0xFFFu, i;   /* (pitch classes above the root) */
    if (!set)
        set = 1u;
    if (st >= 85u) {                            /* fewer: K of the scale's notes, the strongest */
        uint32_t cnt = (uint32_t)__builtin_popcount(set), keep = cnt - (st - 85u) * cnt / 43u, out = 0;
        if (keep < 1u)
            keep = 1u;
        for (i = 0; i < 12u && keep; i++)
            if ((set >> MB_RANK[i]) & 1u) {
                out |= 1u << MB_RANK[i];
                keep--;
            }
        set = out;
    }
    return set;
}
/* (Coracle 1.1) NOTES: X's value u gives the step's other notes too (Marbles' X2, X3: each its own, from u, so DEJA VU
 * loops the chords whole), each placed as the first (mb_note; VARY: mb_vary), one the step has already left out; at
 * most 4 in all. g's notes (n of them: the drawn one, a pattern step's chord) gain them up to NOTES */
static void mb_chord(const track_t *t, step_t *g, uint32_t u, uint32_t vary)
{
    uint32_t want = (uint32_t)mod_gen(t, P_MBPOLY, 1, 4), j, x, k, nn;
    for (j = 1; j < 8u && g->n < want && g->n < 4u; j++) {
        x = (u ^ j * 0x9E3779B9u) * 2654435761u;     /* (u's j-th own value) */
        x ^= x >> 15;
        x *= 0x2C1B3C6Du;
        x ^= x >> 12;
        nn = vary ? mb_vary(t, g->note[0], x) : mb_note(t, x);
        for (k = 0; k < g->n && g->note[k] != nn; k++)
            ;
        if (k == g->n)
            g->note[g->n++] = (uint8_t)nn;
    }
}
static void mb_seed(gen_rt_t *r)
{
    uint32_t i;
    for (i = 0; i < MB_LOOP; i++) {
        r->x[i] = rng();
        r->tl[i] = (uint16_t)rng();
    }
    r->seeded = 1;
}

/* ------------------------------------------------------------------ steps --- */
/* the step track t plays for its pattern step s at the generator's step pos (r: its state): s itself, or g made */
static __attribute__((noinline)) const step_t *gen_make(const track_t *t, gen_rt_t *r, const step_t *s, uint32_t pos,
                                                        step_t *g)
{
    uint32_t m = gen_mode(t), l, gm = 0, gh = 0, ga = 0, len, d;
    if (m == GEN_OFF)
        return s;
    gen_adopt((track_t *)t);                    /* (GENERATE set from the editor or MIDI: its values) */
    if (m == GEN_MARBLES) {
        uint32_t mode = (uint32_t)mod_gen(t, P_MBT, 0, MBT_VARY), fire, note, k;
        if (!r->seeded)
            mb_seed(r);
        len = (uint32_t)mod_gen(t, P_MBLEN, 1, 16);
        d = (uint32_t)mod_gen(t, P_MBDEJA, 0, 127);
        if (mode == MBT_PATTERN || mode == MBT_VARY)
            fire = s->time == ST_NOTE && s->n && !step_ties(s);
        else if (mode == MBT_COIN)
            fire = mb_t(r, len, t->p[P_MBTLOCK] ? 64u : d) * 127u <
                   (uint32_t)mod_gen(t, P_MBTBIAS, 0, 127) * 65536u;
        else
            fire = 1;
        r->fired = (uint8_t)fire;
        if (!fire)
            return mode == MBT_PATTERN || mode == MBT_VARY ? s : (*g = GEN_STEP0, g->time = ST_REST, g);
        k = mb_x(r, len, t->p[P_MBXLOCK] ? 64u : d);
        note = mode == MBT_VARY ? mb_vary(t, s->note[0], k) : mb_note(t, k);
        r->note = (uint8_t)note;
        if (mode == MBT_PATTERN || mode == MBT_VARY) {              /* the step re-pitched: its chord's shape kept */
            int32_t sh = (int32_t)note - s->note[0];
            uint32_t u = k;
            *g = *s;
            for (k = 0; k < g->n && k < 4u; k++)
                g->note[k] = (uint8_t)clamp((int32_t)g->note[k] + sh, 0, 127);
            mb_chord(t, g, u, mode == MBT_VARY);   /* ((Coracle 1.1) NOTES: more, up to that many */
            return g;
        }
        *g = GEN_STEP0;
        g->time = ST_NOTE;
        g->n = 1;
        g->note[0] = (uint8_t)note;
        mb_chord(t, g, k, 0);                   /* ((Coracle 1.1) NOTES) */
        return g;
    }
    if (m == GEN_EUCLID) {
        for (l = 0; l < NLANE; l++)
            if (mod_gen(t, P_EUHIT0 + l, 0, 32) > 0) {
                gm |= 1u << l;
                gh |= (uint32_t)eu_hit_at(t, l, pos) << l;
            }
    } else {
        gm = (1u << GRD_LANE[0]) | (1u << GRD_LANE[1]) | (1u << GRD_LANE[2]);
        gh = gr_hits(t, r, pos, &ga);
    }
    if (!gm)
        return s;
    if (s->time == ST_NOTE && (s->n || (s->hit & ~gm))) {   /* the pattern's own: kept, its lanes' hits swapped */
        *g = *s;
        g->hit = (uint8_t)((s->hit & ~gm) | gh);
        g->acc = (uint8_t)((s->acc & ~gm) | (ga & gh));
        return g;
    }
    *g = GEN_STEP0;                           /* nothing else: the generated hits, always */
    g->time = gh ? ST_NOTE : ST_REST;
    g->hit = (uint8_t)gh;
    g->acc = (uint8_t)(ga & gh);
    return g;
}

/* the sequencer's side: PLAY (every count from the top), a step entered (pass: its pattern's first), a step fired */
static void gen_start(void)
{
    uint32_t i;
    for (i = 0; i < NTRK; i++) {
        gen_rt[i].pos = 0xFFFFu;                /* (gen_enter: the first step is 0) */
        gen_rt[i].lane = 0xFFFFFFFFu;
    }
}
static void gen_enter(const track_t *t, uint32_t pass)
{
    gen_rt_t *r = &gen_rt[trk_index(t)];
    r->pos = pass && t->p[P_GRST] == GRST_LOOP ? 0u : (uint16_t)(r->pos + 1u);
    r->lane++;
}
/* ((mutable-seq, ms17, ms18) LANES, after monome's Kria: the pattern's steps give the rhythm (which play: LENGTH,
 * DIR); NOTE, VEL, CHANCE and RATCH each loop on their own through the pattern's first LENGTH steps (0: OFF, the
 * playing step's own), moving on every DIV steps, in their own direction (LANE DIR: FWD .. SHUF, as DIR), so they
 * drift against the rhythm and each other. A lane at step k plays what was written there: the notes (a chord, its
 * shape), the velocity and ACCENT, the chance and the trig condition, RATCH FLAM and SLIDE; where k holds nothing, the
 * last written step before it in the lane (as Kria's rows always hold a value). TRANSP: a row of its own, eight
 * values in the scale's steps (-14..14: two octaves of a seven-note scale), looping its LENGTH (1..8) by its DIV and
 * DIR, moving every note it reaches along the SCALE (each note of a chord its own steps: it stays in the key). Not on
 * a TIE or a REST, nor the notes of a drum step (its hits). ahead: the next step, played early */
static const step_t *lanes_src(const track_t *t, uint32_t k, uint32_t len)
{
    uint32_t i;
    for (i = 0; i < len; i++) {
        const step_t *s = &t->step[(k + len - i) % len];
        if (s->time == ST_NOTE && (s->n || s->hit))
            return s;
    }
    return 0;
}
/* lane j's place (0..len-1) at its tick L, in direction d (P_DIR's); WALK keeps its own (gen_rt_t walk) */
static uint32_t lane_at(gen_rt_t *r, uint32_t j, uint32_t L, uint32_t len, uint32_t d)
{
    uint32_t i = L % len, per;
    switch (d) {
    case DIR_FWD:
        return i;
    case DIR_REV:
        return len - 1u - i;
    case DIR_PING:
        if (len < 2u)
            return 0;
        per = 2u * len - 2u;
        i = L % per;
        return i < len ? i : per - i;
    case DIR_RAND:
        return rng() % len;
    case DIR_WALK:                              /* (a step at a time either way, on twice as often: from its last) */
        if (r->wtick[j] > L || L - r->wtick[j] > 64u)
            r->wtick[j] = L, r->walk[j] = 0;
        for (; r->wtick[j] < L; r->wtick[j]++) {
            uint32_t q = rng() & 3u, w = r->walk[j] % len;
            r->walk[j] = (uint8_t)(q < 2u ? (w + 1u) % len : q == 2u ? (w + len - 1u) % len : w);
        }
        return r->walk[j] % len;
    default:
        return dir_order(d, i, len, L / len + 1u);
    }
}
/* note n moved d steps along the track's SCALE (CHROMATIC: semitones), kept on the keyboard */
static int32_t lane_scale(const track_t *t, int32_t n, int32_t d)
{
    uint32_t mask = scale_mask(t);
    int32_t u = d > 0 ? 1 : -1, m = n;
    for (; d; d -= u)
        do
            m += u;
        while (m > 0 && m < 127 && !((mask >> (uint32_t)((m - t->p[P_ROOT] + 120) % 12)) & 1u));
    return clamp(m, 0, 127);
}
static const step_t *lanes_apply(const track_t *t, gen_rt_t *r, const step_t *s, uint32_t ahead, step_t *g)
{
    uint32_t k, on = (uint32_t)t->p[P_LNTRN];
    for (k = 0; k < 4u; k++)
        on |= (uint32_t)t->p[P_LNNOTE + k];
    if (!on || s->time != ST_NOTE || (!s->n && !s->hit))
        return s;
    if (s != g)
        *g = *s;
    for (k = 0; k < 4u; k++) {
        uint32_t len = (uint32_t)clamp(t->p[P_LNNOTE + k], 0, NSTEP), div = (uint32_t)clamp(t->p[P_LDNOTE + k], 1, 16);
        const step_t *l;
        if (!len)
            continue;
        r->at[k] = (uint8_t)lane_at(r, k, (r->lane + ahead) / div, len, (uint32_t)t->p[P_LRNOTE + k]);
        l = lanes_src(t, r->at[k], len);
        if (!l)
            continue;
        switch (k) {
        case 0:                                 /* NOTE: a melodic step's notes */
            if (g->n && l->n) {
                memcpy(g->note, l->note, sizeof g->note);
                g->n = l->n;
            }
            break;
        case 1:                                 /* VEL: its velocity, ACCENT */
            g->vel = l->vel;
            g->flags = (uint8_t)((g->flags & ~SF_ACCENT) | (l->flags & SF_ACCENT));
            break;
        case 2:                                 /* CHANCE: the chance, the trig condition */
            g->probability = l->probability;
            g->cond = l->cond;
            break;
        default:                                /* RATCH: RATCH, FLAM, SLIDE ((Coracle 1.1) and the RATCHET page's) */
            g->flags = (uint8_t)((g->flags & ~(SF_RATCH | SF_FLAM | SF_SLIDE)) | (l->flags & (SF_RATCH | SF_FLAM | SF_SLIDE)));
            g->rshape = l->rshape;
            g->rramp = l->rramp;
            break;
        }
    }
    if (t->p[P_LNTRN] && g->n) {                /* ((ms18) TRANSP: along the scale */
        uint32_t len = (uint32_t)clamp(t->p[P_LNTRN], 1, 8), div = (uint32_t)clamp(t->p[P_LDTRN], 1, 16);
        int32_t d;
        r->at[4] = (uint8_t)lane_at(r, 4, (r->lane + ahead) / div, len, (uint32_t)t->p[P_LRTRN]);
        d = t->p[P_TRS0 + r->at[4]];
        for (k = 0; d && k < g->n && k < NELEM(g->note); k++)
            g->note[k] = (uint8_t)lane_scale(t, g->note[k], d);
    }
    return g;
}
/* the step to play for pattern step idx (early: the next one, played in this one by its NUDGE) */
static const step_t *gen_fire(const track_t *t, uint32_t idx, step_t *g)
{
    gen_rt_t *r = &gen_rt[trk_index(t)];
    const step_t *s = gen_make(t, r, &t->step[idx], (uint32_t)r->pos + (idx != t->seq_idx), g);
    s = lanes_apply(t, r, s, idx != t->seq_idx, g);   /* ((ms17) LANES) */
    r->goff = 0;
    if (gen_mode(t) == GEN_MARBLES && s->time == ST_NOTE && (s->n || s->hit)) {
        /* ((ms20) MARBLES 3: RATCH, its chance of 2 .. 4 hits (a ratchet written stays); GATE RND, the note's GATE moved
         * at random up to GATE RND steps either way (of 127) */
        int32_t rc = t->p[P_MBRAT], gr = t->p[P_MBGRND];
        if (rc > 0 && step_ratchet(s) == 1u && (int32_t)(rng() % 127u) < rc) {
            if (s != g)
                *g = *s;
            step_set_ratchet(g, 2u + rng() % 3u);
            s = g;
        }
        if (gr > 0)
            r->goff = (int8_t)((int32_t)(rng() % (uint32_t)(2 * gr + 1)) - gr);
    }
    r->last = *s;
    return s;
}
/* the step a RATCH part or a FLAM's full hit plays again: the one generated, if the step played was */
static const step_t *gen_again(const track_t *t)
{
    uint32_t k, lanes = (uint32_t)t->p[P_LNTRN];          /* ((ms20) LANES too: their notes and hits again) */
    for (k = 0; k < 4u; k++)
        lanes |= (uint32_t)t->p[P_LNNOTE + k];
    return gen_mode(t) != GEN_OFF || lanes ? &gen_rt[trk_index(t)].last : &t->step[t->fire_idx];
}
