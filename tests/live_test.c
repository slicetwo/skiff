/* SPDX-License-Identifier: GPL-3.0-only */
/* (Coracle) FM-1 Live (live.c) on the host, with the UI as tests/ui_test.c builds it and usb.c's real SysEx ring:
 *   - silent until asked: frames drawn with no hello send nothing;
 *   - a hello asks for the whole screen: the rows sent, decoded, are the screen pixel for pixel; then only what's
 *     redrawn; the sound's name (02) and Key Lights (05, 18 bytes) go out too;
 *   - the remote panel: 07 presses and lets go of a button (by label) and a key, 04 turns a knob (by role);
 *   - three seconds without a hello: nothing more is sent, and what the app held is let go;
 *   - a host that stops reading: a draw gives up within its bound (rows dropped), and the whole screen is sent again
 *     once it reads;
 *   - PANEL OUT: HELLO answered with the firmware's name and STATE, a knob's turn reported, BYE stops it;
 *   - the screen reader (reader.c): HELLO answered with the name and the words link, the screen said first, a page's
 *     name and columns, a knob's label and value, the menu's row with its place, PLAY, a message; LIVE_SAID_LOG=FILE
 *     writes every SAY as KIND<TAB>text for fm1-reader's audit.
 * Built and run by tests/run_tests.sh (with -DFELUCCA_OTA=1 -DSKIFF_LIVE=1). */
#include <stdint.h>
static void live_lcd(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px, uint16_t c);
#define HOST_LCD_TAP(x, y, w, h, p, c) do {                                                         \
        uint32_t tx = (x), ty = (y), tw = (w), th = (h);                                             \
        if (tw && th && tx < 240u && ty < 240u)                                                      \
            live_lcd(tx, ty, tx + tw > 240u ? 240u - tx : tw, ty + th > 240u ? 240u - ty : th, (p), (uint16_t)(c)); \
    } while (0)
#define UI_TEST_MAIN ui_test_main
#include "ui_test.c"

static uint32_t host_halt;                        /* 1: the host doesn't read USB (the ring fills) */
static uint8_t wire[1 << 20];
static uint32_t wire_n;
static void drain(void)
{
    while (so_r != so_w) {
        uint32_t p = sx_out_q[so_r++ % SXQ], cin = p & 15u, i;
        uint32_t n = cin == 4u || cin == 7u ? 3u : cin == 6u ? 2u : 1u;
        for (i = 0; i < n && wire_n < sizeof wire; i++)
            wire[wire_n++] = (uint8_t)(p >> (8u * (i + 1u)));
    }
}
static uint32_t ota_now_ms(void) { return fm1_ms; }
static void ota_idle(void) { if (!host_halt) drain(); fm1_ms++; }
static int32_t master_knob = 800 * 16;
static void host_wait(void) { if (!host_halt) drain(); fm1_ms++; }   /* (time passes in a bounded wait: the ISR's clock) */
#include "../firmware/src/live.c"
#if SKIFF_READER
#include "../firmware/src/reader.c"
#endif

static uint16_t mirror[240 * 240];
static uint32_t rows_seen, names, lights, po_hello, po_state, po_knobs, sr_hello, sr_says;
static char sr_link[160], sr_last[256], sr_all[8192];
static FILE *said_log;
static char name_seen[64];
static uint8_t light_msg[32];
static void parse(void)                           /* the SysEx out: rows into mirror[], the rest counted */
{
    uint32_t i = 0;
    while (i < wire_n) {
        uint32_t s = i, e;
        if (wire[i] != 0xF0) { i++; continue; }
        for (e = s; e < wire_n && wire[e] != 0xF7; e++) {}
        if (e >= wire_n) break;
        if (wire[s + 1] == 0x7D && wire[s + 2] == 'F' && wire[s + 3] == 'S') {
            if (wire[s + 4] == 1u) {
                uint32_t y = wire[s + 5] | wire[s + 6] << 7, x = wire[s + 7] | wire[s + 8] << 7, k;
                for (k = s + 9; k + 4u <= e; k += 4) {
                    uint32_t n = wire[k], c = wire[k + 1] | wire[k + 2] << 7 | wire[k + 3] << 14;
                    while (n-- && x < 240u && y < 240u) mirror[y * 240u + x++] = (uint16_t)c;
                }
                rows_seen++;
            } else if (wire[s + 4] == 2u) {
                uint32_t k, n = 0;
                for (k = s + 5; k < e && n < sizeof name_seen - 1u; k++) name_seen[n++] = (char)wire[k];
                name_seen[n] = 0;
                names++;
            } else if (wire[s + 4] == 5u) {
                if (e - s + 1u <= sizeof light_msg) memcpy(light_msg, wire + s, e - s + 1u);
                lights++;
            }
        } else if (wire[s + 1] == 0x7D && wire[s + 2] == 'S' && wire[s + 3] == 'R') {
            uint32_t k, n = 0;
            if (wire[s + 4] == 1u) {                  /* HELLO: ver, name, 0, link */
                for (k = s + 6; k < e && wire[k]; k++) {}
                for (k++; k < e && n < sizeof sr_link - 1u; k++) sr_link[n++] = (char)wire[k];
                sr_link[n] = 0;
                sr_hello++;
            } else if (wire[s + 4] == 16u) {          /* SAY: flags, text */
                for (k = s + 6; k < e && n < sizeof sr_last - 1u; k++) sr_last[n++] = (char)wire[k];
                sr_last[n] = 0;
                sr_says++;
                if (strlen(sr_all) + n + 2u < sizeof sr_all) { strcat(sr_all, sr_last); strcat(sr_all, "|"); }
                if (said_log) fprintf(said_log, "%s\t%s\n", wire[s + 5] & 2u ? "WARN" : "MSG", sr_last);
            }
        } else if (wire[s + 1] == 0x7D && wire[s + 2] == 'P' && wire[s + 3] == 'O') {
            if (wire[s + 4] == 1u) po_hello++;
            if (wire[s + 4] == 16u) po_state++;
            if (wire[s + 4] == 17u) po_knobs++;
        }
        i = e + 1;
    }
    wire_n = 0;
}
static void frame_in(const uint8_t *m, uint32_t n)   /* a SysEx from the app: into usb.c's frame, then the loop */
{
    drain();                                      /* (the host reads what was sent before) */
    memcpy(sx_frame, m, n);
    sx_frame_len = n;
    sx_ready = 1;
    live_service();
    if (sx_ready) sx_ready = 0;                   /* (not ours: the editor or ota_service would take it) */
}
static void hello(uint32_t k) { uint8_t m[4] = {0x7D, 'F', 'S', (uint8_t)k}; frame_in(m, 4); }
static void tick(uint32_t ms)                     /* the main loop for ms: frames drawn, the host reading */
{
    uint32_t end = fm1_ms + ms;
    while ((int32_t)(fm1_ms - end) < 0) {
        uint32_t k;
        live_service();
        frame();
        for (k = 0; k < 40u; k++) {               /* (main.c: the loop runs many passes a frame, the host reading) */
            live_service();
            if (!host_halt) drain();
        }
        fm1_ms += 1;
    }
}
static int screen_same(void)
{
    uint32_t i, bad = 0, x0 = 240, y0 = 240, x1 = 0, y1 = 0, zero = 0;
    for (i = 0; i < 240u * 240u; i++)
        if (mirror[i] != (uint16_t)((host_screen[i] >> 8) | (host_screen[i] << 8))) {
            uint32_t x = i % 240u, y = i / 240u;
            bad++; zero += mirror[i] == 0u;
            if (x < x0) x0 = x; if (y < y0) y0 = y; if (x > x1) x1 = x; if (y > y1) y1 = y;
        }
    if (bad) printf("live: %u pixels differ (%u never sent) in x %u..%u, y %u..%u\n", bad, zero, x0, x1, y0, y1);
    return !bad;
}

int main(void)
{
    int bad = 0;
    setvbuf(stdout, 0, _IONBF, 0);
    usb.config = 1;
    ui_power_on();
    host_wdt_hook = host_wait;
    memset(mirror, 0, sizeof mirror);
    tick(500);
    parse();
    bad += check("(Coracle) live: nobody asking: frames drawn, nothing sent", rows_seen == 0u && names == 0u && lights == 0u);

    hello(0);
    tick(300);
    parse();
    bad += check("live: a hello: the whole screen sent, the rows decoded are the screen pixel for pixel",
                 rows_seen > 240u && screen_same());
    bad += check("live: the sound's name sent (T1 and its engine) and Key Lights (05, 18 bytes)",
                 names >= 1u && name_seen[0] == 'T' && name_seen[1] == '1' && lights >= 1u &&
                 light_msg[4] == 5u && light_msg[17] == 0xF7);
    {   /* a knob turned on the unit's own panel: the page redraws what changed, the mirror follows */
        uint32_t before = rows_seen;
        host_enc[panel.enc[EN_K1]] = 3;
        hello(0);
        tick(200);
        parse();
        bad += check("live: a change on the screen: only what's redrawn goes, the mirror still the screen",
                     rows_seen > before && rows_seen - before < 240u && screen_same());
    }
    {   /* the remote panel */
        uint8_t press[6] = {0x7D, 'F', 'S', 7, 8, 1}, knob[6] = {0x7D, 'F', 'S', 4, 2, 3};
        uint32_t hb = 1u << panel.btn[B_HOME];
        frame_in(press, 6);
        int ok = (fm1_in.vbtn & hb) && (fm1_in.vtap & hb);
        press[5] = 0;
        frame_in(press, 6);
        ok &= !(fm1_in.vbtn & hb);
        press[4] = 14; press[5] = 1;
        frame_in(press, 6);
        ok &= (fm1_in.vkey & 1u) != 0u;
        rmt_steps[EN_K1] = 0;
        frame_in(knob, 6);
        ok &= rmt_steps[EN_K1] == 3;
        rmt_steps[EN_K1] = 0;
        bad += check("live: 07 presses and lets go of HOME (by label) and holds key F3; 04 turns KNOB 1 three clicks", ok);
        tick(3200);
        parse();
        rows_seen = names = lights = 0;
        tick(500);
        parse();
        bad += check("live: 3 s without a hello: nothing more sent, the key the app held let go",
                     rows_seen == 0u && names == 0u && lights == 0u && fm1_in.vkey == 0u && !live.held);
    }
    {   /* a host that stops reading */
        uint32_t t0;
        hello(1);
        host_halt = 1;
        ui.force = 1;
        t0 = fm1_ms;
        live_service();
        frame();
        bad += check("live: a host not reading: the draw gives up within its bound (rows dropped)",
                     live.lost && fm1_ms - t0 < 2000u);
        host_halt = 0;
        drain();
        wire_n = 0;
        memset(mirror, 0, sizeof mirror);
        hello(0);
        tick(1200);
        parse();
        bad += check("live: reading again: the whole screen comes again, the mirror the screen", screen_same());
    }
    {   /* PANEL OUT */
        uint8_t h[5] = {0x7D, 'P', 'O', 1, 1}, bye[4] = {0x7D, 'P', 'O', 2};
        po_hello = po_state = po_knobs = 0;
        frame_in(h, 5);
        tick(100);
        live_knob(EN_K2, 2);
        tick(100);
        parse();
        bad += check("live: PANEL OUT: HELLO answered, STATE sent, a knob's turn reported", po_hello == 1u &&
                     po_state >= 1u && po_knobs >= 2u);
        frame_in(bye, 4);
        po_hello = po_state = po_knobs = 0;
        live_knob(EN_K2, 2);
        tick(200);
        parse();
        bad += check("live: PANEL OUT: BYE: nothing more", po_hello == 0u && po_state == 0u && po_knobs == 0u);
    }
    {   /* the screen reader */
        uint8_t h[5] = {0x7D, 'S', 'R', 1, 1};
        const char *log = getenv("LIVE_SAID_LOG");
        said_log = log ? fopen(log, "a") : 0;
        ui_power_on();
        sr_hello = sr_says = 0; sr_all[0] = 0;
        frame_in(h, 5);
        tick(300);
        parse();
        bad += check("reader: HELLO answered with the words link; the screen said first (HOME, the track)",
                     sr_hello == 1u && !strncmp(sr_link, "https://slicetwo.github.io/Coracle/words/", 41) &&
                     strstr(sr_all, "HOME") && strstr(sr_all, "TRACK 1"));
        sr_all[0] = 0;
        press(B_ENV);
        frame_in(h, 5);
        tick(500);
        parse();
        bad += check("reader: a page: its name and its columns", strstr(sr_all, "ENV") != 0 && strstr(sr_all, ". ") != 0);
        sr_all[0] = 0;
        host_enc[panel.enc[EN_K2]] = 2;
        tick(400);
        parse();
        bad += check("reader: a knob turned: its label and value, once settled", sr_says && sr_all[0] && !strstr(sr_all, "TRACK"));
        sr_all[0] = 0;
        song.playing = 1;                          /* (the audio ISR starts it: transport_req) */
        frame_in(h, 5);
        tick(200);
        parse();
        bad += check("reader: PLAY said", strstr(sr_all, "PLAY") != 0);
        song.playing = 0;
        tick(200);
        sr_all[0] = 0;
        ui_message("PATTERNS FULL");
        frame_in(h, 5);
        tick(100);
        parse();
        bad += check("reader: a message said", strstr(sr_all, "PATTERNS FULL") != 0);
        if (said_log) fclose(said_log);
    }
    printf(bad ? "live test FAILED\n" : "live test passed\n");
    return bad != 0;
}
