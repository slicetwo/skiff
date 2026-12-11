/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* (Coracle) The backup without the editor (editor_bkonly.c), as the unit builds it: whole SysEx frames in through the
 * OTA frame queue, replies out through ota_wire_send. LIST, GET and PUT answered; an editor's other frames dropped
 * unanswered; a frame of another kind left for ota_service; the user sample slots listed empty; a transfer while
 * playing stops the music first. (editor_backup.c itself: backup_test.c.) */
static unsigned char host_samples[3][0x14000];
#define SMP_USER_XIP(k) host_samples[k]
#define main hostsim_main
#include "hostsim.c"
#undef main

static int32_t fm1_enc_take(uint32_t e) { (void)e; return 0; }
static void fm1_irq_off(void) {}
static void fm1_irq_on(void) {}
static void lcd_sync(void) {}
static void lcd_power(uint32_t s) { (void)s; }   /* (MENU > SCREEN OFF: lcd.c) */
static void lcd_wake_now(void) {}
static void lcd_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *p)
{ (void)x; (void)y; (void)w; (void)h; (void)p; }
#define FELUCCA_FLASH 1
#include "../firmware/src/gfx.c"
#include "../firmware/src/panel.c"
#include "../firmware/src/ui.c"
static void panel_setup(void) {}

static uint8_t nor[0x100000], flash_ok = 1;
static int erase_error;
static uint32_t erases;
static int st_read(uint32_t off, void *dst, uint32_t n) { memcpy(dst, nor + off, n); return 0; }
static int st_erase(uint32_t off) { if (erase_error) return -8; memset(nor + off, 0xFF, 4096); erases++; return 0; }
static int st_prog(uint32_t off, const void *src, uint32_t n) { memcpy(nor + off, src, n); return 0; }
static uint32_t irq_save(void) { return 0; }
static void irq_restore(uint32_t f) { (void)f; }
static uint32_t fl_jedec_ram(void) { return 0; }
static void fl_plain_window_init(void) {}
#define FL_FAR(fn) (fn)
#include "../firmware/src/storage.c"
#include "../firmware/src/upreset.c"
#include "../firmware/src/project.c"
#include "../firmware/src/bank.c"
static void fm1_wdt_feed(void) { fm1_ms++; }            /* (time passes while ed_flash_stop waits) */

/* the frame in (usb.c's sx_frame, the bytes between F0 and F7), the reply out (its SysEx packets, drained) */
static uint8_t rep[1024];
static uint32_t rep_n;
static void drain(void)
{
    while (so_r != so_w) {
        uint32_t p = sx_out_q[so_r++ % SXQ], cin = p & 15u, i;
        uint32_t n = cin == 4u || cin == 7u ? 3u : cin == 6u ? 2u : 1u;
        for (i = 0; i < n && rep_n < sizeof rep; i++)
            rep[rep_n++] = (uint8_t)(p >> (8u * (i + 1u)));
    }
}
static uint32_t ota_now_ms(void) { return fm1_ms; }
static void ota_idle(void) { drain(); fm1_ms++; }
#include "../firmware/src/editor_bkonly.c"

static int check(const char *what, int ok)
{
    printf("bkonly: %-72s %s\n", what, ok ? "ok" : "FAIL");
    return !ok;
}
/* a request: the reply's arguments (after F0 7D 46 4C cmd) in rep + 5, their count returned (0: no reply) */
static uint32_t ask(uint32_t cmd, const uint8_t *a, uint32_t n)
{
    sx_frame[0] = 0x7D; sx_frame[1] = 0x46; sx_frame[2] = 0x4C; sx_frame[3] = (uint8_t)cmd;
    if (n) memcpy(sx_frame + 4, a, n);
    sx_frame_len = n + 4u; sx_ready = 1; rep_n = 0;
    ed_service();
    drain();
    if (!rep_n) return 0;
    if (rep[0] != 0xF0 || rep[1] != 0x7D || rep[2] != 0x46 || rep[3] != 0x4C || rep[4] != cmd || rep[rep_n - 1u] != 0xF7)
        return 0;
    return rep_n - 6u;
}
static void put32(uint8_t *a, uint32_t v) { for (uint32_t i = 0; i < 5u; i++) a[i] = (uint8_t)((v >> (7u * i)) & 127u); }
static uint32_t r32(const uint8_t *p) { return ed_bk_r32(p); }
static uint32_t put_obj(uint32_t id, const uint8_t *v, uint32_t len)   /* begin, 256-byte chunks, commit: the rc */
{
    uint8_t a[400];
    uint32_t off, k, rc;
    a[0] = 0; a[1] = (uint8_t)id; put32(a + 2, len); put32(a + 7, st_crc32(v, len));
    ask(ED_BACKUP_PUT, a, 12);
    if ((rc = rep[7])) return rc;
    for (off = 0; off < len; off += 256u) {
        uint32_t n = len - off > 256u ? 256u : len - off, i;
        const uint8_t *p = v + off;
        a[0] = 1; a[1] = (uint8_t)id; put32(a + 2, off); k = 7;
        while (n) {
            uint32_t g = n > 7u ? 7u : n, m = 0;
            for (i = 0; i < g; i++) m |= (uint32_t)(p[i] >> 7) << i;
            a[k++] = (uint8_t)m;
            for (i = 0; i < g; i++) a[k++] = p[i] & 127u;
            p += g; n -= g;
        }
        ask(ED_BACKUP_PUT, a, k);
        if ((rc = rep[7])) return rc;
    }
    a[0] = 2; a[1] = (uint8_t)id;
    ask(ED_BACKUP_PUT, a, 2);
    return rep[7];
}

int main(void)
{
    int bad = 0, ok;
    uint32_t n, i, len0 = 0, crc0 = 0, smp = 0, off;
    static uint8_t obj[4096];
    sks_t ps;

    memset(nor, 0xFF, sizeof nor);
    usb.config = 1;
    sel_set(0);
    panel = PANEL_DEFAULT;
    settings_init();
    host_tracks_init();
    bank_boot();
    lists_clear();
    trk[0].step[0] = (step_t){{60}, 1, ST_NOTE, 0, 96, 0, 0};

    n = ask(ED_BACKUP_LIST, 0, 0);
    ok = n == 3u + 29u * 11u && rep[5] == 1u && rep[6] == 0u && rep[7] == 29u;
    for (i = 0; ok && i < 29u; i++) {
        const uint8_t *o = rep + 8 + i * 11u;
        if (o[0] == 0u) len0 = r32(o + 1), crc0 = r32(o + 6);
        if (o[0] >= 32u) smp += r32(o + 1);
    }
    bad += check("LIST through the frame queue: 29 objects, the runtime 2816 B, the frame freed",
                 ok && len0 == 2816u && !sx_ready);
    bad += check("the user sample slots (ids 32..34) list empty: no USR on the unit", ok && smp == 0u);
    for (off = 0, ok = 1; ok && off < len0; off += 256u) {
        uint8_t a[8] = {0};
        uint32_t c = len0 - off > 256u ? 256u : len0 - off;
        put32(a + 1, off); a[6] = (uint8_t)(c & 127u); a[7] = (uint8_t)(c >> 7);
        ok = ask(ED_BACKUP_GET, a, 8) && rep[5] == 0u && rep[6] == 0u && r32(rep + 7) == off &&
             ed_unpack7(rep + 14, rep_n - 15u, obj + off, c) == c;
    }
    bad += check("GET the runtime in 256-byte pieces: its CRC the LIST's", ok && st_crc32(obj, len0) == crc0);

    memset(&ps, 0, sizeof ps);
    settings_export(&ps);
    ps.lowcut = 2;
    bad += check("PUT settings (begin, chunks, commit): restored", put_obj(1, (const uint8_t *)&ps, sizeof ps) == 0u &&
                 settings.lowcut == 2u);

    n = ask(1, 0, 0);                                    /* the editor's INFO */
    bad += check("an editor's other frame (INFO): no reply, the frame freed", n == 0u && rep_n == 0u && !sx_ready);
    sx_frame[0] = 0x00; sx_frame[1] = 0x32; sx_frame[2] = 0x45; sx_frame[3] = 0; sx_frame_len = 4; sx_ready = 1;
    rep_n = 0;
    ed_service();
    drain();
    bad += check("a frame of another kind (M-UPGRADE's): left for ota_service", sx_ready == 1u && rep_n == 0u);
    sx_ready = 0;

    song.playing = 1;
    transport_req = 0;
    {
        uint8_t a[12] = {0, 1};
        put32(a + 2, sizeof ps); put32(a + 7, st_crc32(&ps, sizeof ps));
        ask(ED_BACKUP_PUT, a, 12);
    }
    bad += check("a PUT while playing asks the music to stop (rc 3 until it has)", rep[7] == 3u && transport_req == 2);
    song.playing = 0;

    printf(bad ? "bkonly test FAILED\n" : "bkonly test passed\n");
    return bad != 0;
}
