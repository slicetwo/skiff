/* SPDX-License-Identifier: GPL-3.0-only */
/* (Coracle) FM-1 Live and the other FM-1 viewer apps (github.com/PolarPatch/fm1-live-firmware-guide). Each part stays
 * silent until an app asks, so a DAW on the same USB port never sees a byte of it:
 *   - the screen mirror, "Big Screen" (Patrick F. Kellogg, MIT: screen_mirror.c; F0 7D 'F' 'S' ..): while an app sends
 *     its hello (about once a second), each rectangle drawn to the LCD (lcd.c lcd_fill / lcd_blit: live_lcd) goes out
 *     as run-length coded rows, a new viewer gets the whole screen (ui.force), and the sound playing as its name (02);
 *   - Key Lights (05, out): the lit and glowing keys and buttons, on a change (at most every 20 ms) and once a second;
 *   - the remote panel (04 a knob's clicks, 07 a button or key pressed or let go, in): taken as the panel's own
 *     contacts (hal/fm1_input.h vbtn, vkey; a tap shorter than a scan still lands: vtap, vktap) and REMOTE's turns
 *     (panel.c rmt_steps); all let go when the hellos stop. 06 (MASTER) is not taken: the volume stays on the knob;
 *   - PANEL OUT (PolarPatch, protocol CC0, panel_out.c MIT; F0 7D 'P' 'O' ..): the buttons and keys held, the octave
 *     and each knob's turns, reported only;
 *   - the screen reader (Charles Vestal, announce.c MPL-2.0; F0 7D 'S' 'R' ..): reader.c.
 * Everything leaves through usb.c's SysEx ring without waiting on it (live_send: -2 when it has no room); the mirror
 * waits for room at most 60 ms a row and 0.4 s a draw, then drops rows and asks for the whole screen again later.
 * FM-1 only (SKIFF_LIVE): the SMK-37's panel and screen differ. */
#define SM_BUFFER 6144u                          /* queued row messages (Big Screen's default: 16 KB) */
#include "screen_mirror.c"

#define PO_NAME "Coracle " FELUCCA_VERSION
#include "panel_out.c"

/* one SysEx message (F0 .. F7) into usb.c's ring, or -2 (busy) when it has no room for all of it: never waits */
static int live_send(const uint8_t *m, unsigned n)
{
    if (!usb.config)
        return -1;
    if (SXQ - (so_w - so_r) < (n + 2u) / 3u + 1u)
        return -2;
    return ota_wire_send(m, n) ? -1 : 0;
}
static int po_wire_send(const uint8_t *p, uint32_t n) { return live_send(p, n) ? -1 : 0; }
/* the mirror's rows: the same, but they leave the ring LIVE_KEEP packets for the rest (a screen reader's SAY: 83 at
 * most; Key Lights, PANEL OUT, the name), so a page's redraw never crowds out what is said about it */
#define LIVE_KEEP 96u
static int live_send_row(const uint8_t *m, unsigned n)
{
    if (SXQ - (so_w - so_r) < (n + 2u) / 3u + 1u + LIVE_KEEP)
        return -2;
    return live_send(m, n);
}

/* the apps' ids: buttons by label (OCT- OCT+ FX SEL ENV LFO EDIT GLO HOME SAVE ARP SEQ PLAY REC), encoders (Big Screen:
 * SELECT ALGORITHM KNOB 1..4 PRESETS; PANEL OUT: KNOB 1..4 SELECT ALGORITHM PRESETS) */
static const uint8_t LIVE_BTN[14] = {B_OCTDN, B_OCTUP, B_FX, B_SCL, B_ENV, B_LFO, B_EDIT, B_GLO, B_HOME, B_SAVE,
                                     B_ARP, B_SEQ, B_PLAY, B_REC};
static const uint8_t LIVE_ENC[7] = {EN_SELECT, EN_ALGO, EN_K1, EN_K2, EN_K3, EN_K4, EN_PRESET};
static const uint8_t PO_OF_ROLE[NE] = {4, 5, 6, 0, 1, 2, 3};   /* panel.c EN_* -> PANEL OUT's knob id */

static struct {
    uint16_t row[240];                           /* one row, back in RGB565 order (the LCD's are byte-swapped) */
    uint8_t lost, held, lit_due;                 /* rows dropped (the whole screen later); presses held from the app */
    uint32_t full_at, lit_at, lit[4];            /* the last whole-screen ask; Key Lights as last sent */
    uint32_t vbtn, vkey;                         /* what the app holds (the contacts it set) */
} live;

/* lcd.c: a rectangle going to the LCD; px (byte-swapped, w x h) or, for a fill, 0 and its colour c */
static void live_lcd(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px, uint16_t c)
{
    uint32_t r, i, start = fm1_ms;
    if (!sm_on() || live.lost || w > 240u)
        return;
    for (r = 0; r < h; r++) {
        uint32_t t0 = fm1_ms;
        if (fm1_ms - start > 400u) {             /* the app isn't keeping up: never hold the screen longer */
            live.lost = 1;
            return;
        }
        for (i = 0; i < w; i++)
            live.row[i] = px ? (uint16_t)((px[r * w + i] >> 8) | (px[r * w + i] << 8)) : c;
        while (!sm_rows(live.row, x, y + r, w, 1)) {   /* full: send some, briefly; else the whole screen later */
            sm_poll(fm1_ms, live_send_row);
            fm1_wdt_feed();                          /* (the wait is bounded, but the watchdog needn't know) */
            if (fm1_ms - t0 > 60u) {
                live.lost = 1;
                return;
            }
        }
    }
}

/* the app's button or key: pressed or let go, as a finger on the contact (07 id down) */
static void live_press(uint32_t id, uint32_t down)
{
    uint32_t key = id >= 14u, bit;
    if (id >= 14u + 27u)
        return;
    bit = key ? 1u << (id - 14u) : 1u << panel.btn[LIVE_BTN[id]];
    fm1_irq_off();
    if (key) {
        if (down) fm1_in.vktap ^= bit & ~fm1_in.vkey;   /* (a tap shorter than a scan still lands) */
        live.vkey = down ? live.vkey | bit : live.vkey & ~bit;
        fm1_in.vkey = live.vkey;
    } else {
        if (down) fm1_in.vtap ^= bit & ~fm1_in.vbtn;
        live.vbtn = down ? live.vbtn | bit : live.vbtn & ~bit;
        fm1_in.vbtn = live.vbtn;
    }
    fm1_irq_on();
    live.held = (live.vbtn | live.vkey) != 0u;
}
static void live_let_go(void)
{
    fm1_irq_off();
    fm1_in.vbtn = fm1_in.vkey = 0;
    fm1_irq_on();
    live.vbtn = live.vkey = 0;
    live.held = 0;
}

/* a Big Screen frame (between F0 and F7: 7D 'F' 'S' cmd ..) */
static void live_fs(const uint8_t *p, uint32_t n)
{
    if (n == 4u && p[3] <= 2u) {                 /* a hello: 00, 01 (and the whole screen), 02 (the name only) */
        uint8_t m[6] = {0xF0, 0x7D, 'F', 'S', p[3], 0xF7};
        (void)sm_sysex(m, 6u);
        if (p[3] != 2u)
            live.lit_due = 1;
    } else if (p[3] == 4u && n == 6u && p[4] < 7u && sm_on()) {   /* a knob's clicks (7-bit signed) */
        int32_t s = p[5] < 64u ? (int32_t)p[5] : (int32_t)p[5] - 128;
        fm1_irq_off();
        rmt_steps[LIVE_ENC[p[4]]] = (int16_t)(rmt_steps[LIVE_ENC[p[4]]] + s);
        fm1_irq_on();
    } else if (p[3] == 7u && n == 6u && sm_on())
        live_press(p[4], p[5] != 0u);
}

/* Key Lights: lit and glowing, keys (27 bits) and buttons (14), by the apps' ids */
static uint32_t live_led(const uint8_t *a, uint32_t id)
{
    uint8_t q = led_pos[id];
    return q != 0xFF && ((a[q >> 3] >> (q & 7u)) & 1u);
}
static void live_lights(uint32_t *v)
{
    uint8_t glow[FM1_NCOL];
    uint32_t k, c, g;
    for (c = 0; c < FM1_NCOL; c++)
        glow[c] = (uint8_t)((fm1_led_dim[c] | fm1_led_breath[c] | fm1_led_mid[c]) & ~fm1_led[c]);
    v[0] = v[1] = v[2] = v[3] = 0;
    for (k = 0; k < 27u; k++) {
        v[0] |= live_led(fm1_led, LED_KEY0 + k) << k;
        v[2] |= live_led(glow, LED_KEY0 + k) << k;
    }
    for (k = 0; k < 14u; k++) {
        uint32_t m = panel.btn[LIVE_BTN[k]];
        g = live_led(fm1_led, m) || (LIVE_BTN[k] == B_PLAY &&
                                     ((fm1_led[LED_PLAY_GREEN >> 3] >> (LED_PLAY_GREEN & 7u)) & 1u));
        v[1] |= g << k;
        v[3] |= (!g && live_led(glow, m)) << k;
    }
}
static void live_send_lights(void)
{
    uint32_t v[4], k, j;
    uint8_t m[19];
    live_lights(v);
    if (!live.lit_due && fm1_ms - live.lit_at < 1000u &&
        (fm1_ms - live.lit_at < 20u || (v[0] == live.lit[0] && v[1] == live.lit[1] && v[2] == live.lit[2] &&
                                        v[3] == live.lit[3])))
        return;
    m[0] = 0xF0, m[1] = 0x7D, m[2] = 'F', m[3] = 'S', m[4] = 5;
    for (k = 0, j = 5; k < 4u; k++)
        m[j++] = (uint8_t)(v[0] >> (7u * k) & 127u);
    m[j++] = (uint8_t)(v[1] & 127u), m[j++] = (uint8_t)(v[1] >> 7 & 127u);
    for (k = 0; k < 4u; k++)
        m[j++] = (uint8_t)(v[2] >> (7u * k) & 127u);
    m[j++] = (uint8_t)(v[3] & 127u), m[j++] = (uint8_t)(v[3] >> 7 & 127u);
    m[j++] = 0xF7;
    if (live_send(m, j) == 0) {
        live.lit_due = 0, live.lit_at = fm1_ms;
        for (k = 0; k < 4u; k++)
            live.lit[k] = v[k];
    }
}

/* the sound playing, for the app's title: "T1 FM6 ICE BELL" */
static void live_name(char *s, uint32_t max)
{
    uint32_t e = TSEL->eng_req % NENGINES, n = 0;
    const char *q;
    s[n++] = 'T';
    s[n++] = (char)('1' + song.sel % 9u);
    s[n++] = ' ';
    for (q = ENGINES[e]->name; *q && n < max - 1u; q++)
        s[n++] = *q;
    if (TSEL->preset < ENGINES[e]->npresets && n < max - 2u) {
        s[n++] = ' ';
        for (q = ENGINES[e]->presets[TSEL->preset].name; *q && n < max - 1u; q++)
            s[n++] = *q;
    }
    s[n] = 0;
}

/* PANEL OUT's knob: panel.c panel_enc, the knob's own detents */
static void live_knob(uint32_t role, int32_t s)
{
    if (role < NE)
        po_knob(PO_OF_ROLE[role], s);
}

#if SKIFF_READER
static int ann_frame(const uint8_t *p, uint32_t n, uint32_t now);   /* (reader.c's announce.c) */
static void reader_tick(void);
#endif
/* a received SysEx (between F0 and F7) of one of these protocols: taken (1), the frame done */
static int live_frame(const uint8_t *p, uint32_t n)
{
    if (n < 4u || p[0] != 0x7D)
        return 0;
    if (p[1] == 'F' && p[2] == 'S') {
        live_fs(p, n);
        return 1;
    }
#if SKIFF_READER
    if (ann_frame(p, n, fm1_ms))
        return 1;
#endif
    return po_frame(p, n, fm1_ms);
}

/* main loop (beside the editor's): the frames in; the mirror, the lights, the name and PANEL OUT out */
static void live_service(void)
{
    const uint8_t *p;
    uint32_t n;
    if (ota_frame_get(&p, &n) && live_frame(p, n))
        ota_frame_done();
    sm_poll(fm1_ms, live_send_row);
    if (sm_on()) {
        char nm[48];
        if (sm_take_full_request() || (live.lost && fm1_ms - live.full_at >= 500u)) {
            live.lost = 0;
            live.full_at = fm1_ms;
            ui.force = 1;                        /* the whole screen again: the page, and the parts kept by */
            ui.head_sig = ui.foot_sig = ui.graph_sig = ui.layer_sig = ui.menu_sig = ~0u;   /* their own signatures */
        }
        live_send_lights();
        live_name(nm, sizeof nm);
        sm_name(nm, fm1_ms, live_send);
    } else if (live.held)
        live_let_go();                           /* the app stopped asking: everything it held let go */
#if SKIFF_READER
    reader_tick();                               /* the screen reader (reader.c): what changed, once a frame */
#endif
    if (po_on()) {
        uint32_t b = 0, k;
        for (k = 0; k < 14u; k++)
            b |= ((fm1_in.buttons >> panel.btn[LIVE_BTN[k]]) & 1u) << k;
        po_tick(fm1_ms, b, fm1_in.notes, song.octave, (uint32_t)(53 + 12 * song.octave), master_knob / 16 >> 3);
    }
}
