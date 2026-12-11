/* SPDX-License-Identifier: GPL-3.0-only */
/* (Coracle) The complete backup without the editor: the unit build has no browser editor (SKIFF_EDITOR 0), but its
 * BACKUP_LIST / GET / PUT (editor_backup.c, web/fm1backup.js) stay, so a page (web/coracle.html) can save the
 * user presets, projects, the pattern pool and the settings to a computer, and put them back. Only those three
 * commands are answered; every other editor frame is dropped unanswered. The user sample slots (ids 32..34) list
 * empty (no SKIFF_USMP); their restore commands (SMP_*) are not here, so the page restores ids 0..31 only.
 *   F0 7D 46 4C cmd args.. F7     (the editor's framing, web/EDITOR_PROTOCOL.md "Backup")
 * Frames arrive through ota_frame_get (ota.c); replies leave through ota_wire_send(). */
#define ED_HDR0 0x7D
#define ED_HDR1 0x46
#define ED_HDR2 0x4C
enum { ED_BACKUP_LIST = 65, ED_BACKUP_GET, ED_BACKUP_PUT };

static uint8_t ed_out[384];   /* a LIST: 3 + 29 x 11 bytes; a GET: 9 + 256 bytes packed 7 in 8 (293) */
static uint32_t ed_n;
static uint8_t ed_smp_buf[256] __attribute__((aligned(4)));   /* a PUT's chunk, unpacked (editor_backup.c) */

static void ed_begin(uint32_t cmd)
{
    ed_out[0] = 0xF0;
    ed_out[1] = ED_HDR0;
    ed_out[2] = ED_HDR1;
    ed_out[3] = ED_HDR2;
    ed_out[4] = (uint8_t)cmd;
    ed_n = 5;
}
static __attribute__((noinline)) void ed_b(uint32_t v)
{
    if (ed_n < sizeof ed_out - 1u)
        ed_out[ed_n++] = (uint8_t)(v & 0x7Fu);
}
static void ed_send(void)
{
    ed_out[ed_n++] = 0xF7;
    ota_wire_send(ed_out, ed_n);
}
static uint32_t ed_unpack7(const uint8_t *a, uint32_t na, uint8_t *out, uint32_t max)
{
    uint32_t n = 0;                                 /* groups: msb byte, then up to 7 bytes */
    while (na && n < max) {
        uint32_t m = *a++, j;
        na--;
        uint32_t k = na > 7u ? 7u : na;
        if (!k || n + k > max || (m >> k))
            return 0;                              /* incomplete group, overflow, or unused mask bits */
        for (j = 0; j < k; j++, na--)
            out[n++] = (uint8_t)(*a++ | ((m >> j) & 1u) << 7);
    }
    return na ? 0u : n;
}
static int ed_flash_stop(void)                      /* a transfer stops the music first (as the editor's) */
{
    uint32_t t0 = fm1_ms;
    if (!transport_busy())
        return 0;
    transport_req = 2;
    while (song.playing && fm1_ms - t0 < 100u)       /* the audio ISR stops it at its next block */
        fm1_wdt_feed();
    return song.playing;
}

#include "editor_backup.c"

/* main loop: a backup frame answered; anything else stays for ota_service() (an editor's frame: dropped) */
static void ed_service(void)
{
    const uint8_t *p;
    uint32_t n;
    if (!ota_frame_get(&p, &n) || n < 4u || p[0] != ED_HDR0 || p[1] != ED_HDR1 || p[2] != ED_HDR2)
        return;
    if (p[3] >= ED_BACKUP_LIST && p[3] <= ED_BACKUP_PUT) {   /* handled in place (a PUT's chunk is large), then freed */
        autosave_hold();                                    /* (a transfer: no autosave meanwhile, project.c) */
        ed_begin(p[3]);
        if (ed_backup_handle(p[3], p + 4, n - 4u))
            ed_send();
    }
    ota_frame_done();
}
