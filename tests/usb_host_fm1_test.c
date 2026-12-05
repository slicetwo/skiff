/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 slicetwo */
/* (mutable-seq) MENU > MIDI > USB HOST with another FM-1 on the cable: the host's descriptor walk (usb_host_desc.h)
 * over this firmware's own configuration descriptors, as a second FM-1 running it answers (USB audio and MIDI, with
 * and without the console: -DT_CDC), whole and as EP0 packets of 64 bytes arrive: the MIDI streaming interface with
 * its IN and OUT bulk endpoints, so clock and notes go both ways. Built and run by tests/run_tests.sh */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifndef HALF_FRAMES
#define HALF_FRAMES 128
#endif
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
#define FELUCCA_OTA 0
#define FELUCCA_CDC T_CDC
#define FELUCCA_UAC 1
#define SKIFF_USB_HOST 1
static void fm1_delay_ms(uint32_t ms) { (void)ms; }
static void fm1_wdt_feed(void) {}
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"   /* SIE register macros (never touched here) */
#include "../firmware/src/usb.c"

static int fails;
static int check(const char *what, int ok)
{
    printf("usb host fm1: %-96s %s\n", what, ok ? "ok" : "FAIL");
    fails += !ok;
    return ok;
}

static int walk_ok(const uint8_t *d, uint32_t len, const char *name)
{
    uh_midi_t m, w;
    uh_desc_t walk;
    uint32_t at = 9;
    char what[96];
    int ok = uh_parse_midi(d, len, &m) && m.found && m.in_ep && m.out_ep && m.in_type == 2u && m.out_type == 2u &&
             m.in_mps && m.out_mps && m.in_mps <= 64u && m.out_mps <= 64u && m.cfg == d[5];
    memset(&w, 0, sizeof w);                            /* (as uh_probe reads it: past the first 9, 64 at a time) */
    uh_desc_start(&walk, &w);
    while (at < len) {
        uint32_t n = len - at < 64u ? len - at : 64u;
        if (uh_desc_feed(&walk, d + at, n))
            break;
        at += n;
    }
    ok &= w.found && w.in_ep == m.in_ep && w.out_ep == m.out_ep && w.iface == m.iface && w.alt == m.alt;
    snprintf(what, sizeof what, "%s (%u bytes): MIDI streaming IF %u, bulk IN %u / OUT %u, whole and in packets", name,
             (unsigned)len, m.iface, m.in_ep, m.out_ep);
    return check(what, ok);
}

int main(void)
{
    walk_ok(CFG_DESC_PLAIN, sizeof CFG_DESC_PLAIN, T_CDC ? "a second FM-1's descriptor, console off" :
                                                           "a second FM-1's descriptor");
#if FELUCCA_CDC
    walk_ok(CFG_DESC, sizeof CFG_DESC, "a second FM-1's descriptor with USB SERIAL on");
#endif
    {                                                   /* its clock and transport pass the host's filter, as notes */
        int ok = uh_midi_ok(0x0000F80Fu) && uh_midi_ok(0x0000FA0Fu) && uh_midi_ok(0x0000FC0Fu) &&
                 uh_midi_ok(0x643C9009u) && !uh_midi_ok(0x4F7DF004u);
        check("clock, start, stop and notes from the other FM-1 taken; its editor's SysEx not", ok);
    }
    printf(fails ? "usb host fm1: %d FAILED\n" : "usb host fm1: all ok\n", fails);
    return fails != 0;
}
