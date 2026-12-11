/* SPDX-License-Identifier: GPL-3.0-only */
/* (Coracle) The screen reader: what the screen shows, said by a reader on the computer or phone (fm1-reader by
 * Charles Vestal, FM-1 Live's Play room). announce.c (fm1-base, MPL-2.0, synced by fm1-reader's
 * tools/sync_announce.sh: not to be edited here) keeps the protocol, F0 7D 53 52 .. ; this says what changed, once a
 * frame, from what the UI drew:
 *   - a new place (HOME or a page, the menu and its tab, a layer, a dialog, the track): its name, then the four
 *     columns as drawn (ui_draw.c draw_column: label, value, unit), when the flipping settles (200 ms);
 *   - a knob turning (the column drawn hot): "label value", when it settles (120 ms), only when its text changes;
 *   - the menu's row: its name and value;
 *   - PLAY and STOP; the header's messages as they come (ui.c ui_say), a refusal with its way out (ui_way) heard whole;
 *   - everything at once when the reader asks (WHERE) or first listens.
 * The words are the screen's own; firmware/words.tsv (published as the site's words/<id>.json, tools/gen_words.py)
 * says how to read them. Nothing is built or sent while no reader listens. */
#define ANN_NAME "Coracle " FELUCCA_VERSION
#include "ann_words.h"                           /* (build/gen: tools/gen_words.py firmware/words.tsv) */
#include "announce.c"
static int ann_wire_send(const uint8_t *p, uint32_t n) { return live_send(p, n) ? -1 : 0; }

static struct {
    char col[4][40];                              /* what each column shows: label value unit */
    char msg[64];                                 /* a header message to say (ui_say), and its way out */
    uint8_t msg_set, msg_keep, started, playing, hot;
    uint32_t ctx, menu, frame;
    char buf[ANN_MAX + 1];
} rd;

/* ui_draw.c draw_column: a column as drawn */
static void reader_col(uint32_t c, const char *label, const char *val, const char *unit)
{
    char *s = rd.col[c & 3u];
    uint32_t n = 0, k;
    const char *part[3] = {label, val, unit};
    for (k = 0; k < 3u; k++) {
        const char *q = part[k];
        if (!q || !*q)
            continue;
        if (n && n < sizeof rd.col[0] - 1u && !(k == 2u && *q == '%'))   /* ("355 Hz", "16%") */
            s[n++] = ' ';
        for (; *q && n < sizeof rd.col[0] - 1u; q++)
            if ((uint8_t)*q >= 0x20u && (uint8_t)*q < 0x7Fu)
                s[n++] = *q;
    }
    s[n] = 0;
}
/* ui.c ui_say / ui_way: a message in the header (way: a refusal's way out, or 0) */
static void reader_msg(const char *s, const char *way)
{
    uint32_t n = 0;
    if (!ann_on())
        return;
    for (; *s && n < sizeof rd.msg - 1u; s++)
        if ((uint8_t)*s >= 0x20u && (uint8_t)*s < 0x7Fu && *s != '[' && *s != ']')   /* (an icon's byte, a */
            rd.msg[n++] = *s;                                                     /* keycap's brackets: left out) */
    if (way && *way && n + 3u < sizeof rd.msg) {
        rd.msg[n++] = '.', rd.msg[n++] = ' ';
        for (; *way && n < sizeof rd.msg - 1u; way++)
            rd.msg[n++] = *way;
    }
    rd.msg[n] = 0;
    rd.msg_set = n != 0u;
    rd.msg_keep = way != 0;
}

static uint32_t sp_add(uint32_t n, const char *s)
{
    for (; s && *s && n < ANN_MAX; s++)
        rd.buf[n++] = *s;
    rd.buf[n] = 0;
    return n;
}
static uint32_t sp_cols(uint32_t n)               /* the four columns, ", " between */
{
    uint32_t c;
    for (c = 0; c < 4u; c++)
        if (rd.col[c][0])
            n = sp_add(sp_add(n, ". "), rd.col[c]);
    return n;
}
static uint32_t sp_place(uint32_t n)              /* where we are: the page or HOME, the track */
{
    char t[4] = {'T', (char)('1' + song.sel % 9u), 0, 0}, pn[16];
    if (ui.menu)
        return sp_add(sp_add(n, "MENU "), MTAB_NAME[menu_tab()]);
    project_cur_name(pn);
    if (ui.home)
        n = sp_add(n, "HOME");
    else
        n = sp_add(n, head_title(pn));
    n = sp_add(sp_add(n, ". TRACK "), t + 1);
    return sp_add(sp_add(n, " "), ENGINES[TSEL->eng_req % NENGINES]->name);
}
static uint32_t sp_row(uint32_t n)                /* the menu's row: its name and value, its place in the tab */
{
    uint32_t r = ui.menu_sel, t = menu_tab();
    char a[8], b[8];
    n = sp_add(n, MI_NAME[r]);
    if (r < MI_VALUES)
        n = sp_add(sp_add(n, " "), menu_vname(r, menu_get(r)));
    fmt_int(a, (int32_t)(r - mtab_first(t) + 1u));
    fmt_int(b, (int32_t)mtab_rows(t));
    return sp_add(sp_add(sp_add(sp_add(n, ", "), a), " OF "), b);
}
static uint32_t sp_ask(uint32_t n)                /* the OCT- / OCT+ dialog: the question and how to answer */
{
    char a[24], b[40];
    confirm_text(a, b);
    n = sp_add(sp_add(sp_add(n, a), " "), b);
    return sp_add(n, "? OCT+: YES. OCT-: NO");
}

/* once a frame (live.c live_service, after the frame's drawing) */
static void reader_tick(void)
{
    uint32_t ctx, n, c, hot = ui.hot_t ? ui.hot_col & 3u : 4u;
    int where;
    if (!ann_on()) {
        rd.started = rd.msg_set = 0;
        ann_tick(fm1_ms);
        return;
    }
    if (rd.frame == ui.frame) {                   /* (between frames: only the protocol's timing) */
        ann_tick(fm1_ms);
        return;
    }
    rd.frame = ui.frame;
    where = ann_where();
    ctx = (uint32_t)ui.home * 3u + (uint32_t)ui.page * 131u + (uint32_t)ui.menu * 7919u +
          (ui.menu ? menu_tab() * 17u : 0u) + (uint32_t)ui.layer * 65537u + song.sel * 104729u +
          (uint32_t)ui.confirm * 1299709u + (uint32_t)(page_over != 0) * 15485863u + (uint32_t)ui.shift * 7u;
    if (!rd.started || where || ctx != rd.ctx) {
        n = ui.confirm ? sp_ask(0) : sp_place(0);
        if (ui.menu)
            n = sp_row(sp_add(n, ". "));
        else if (!ui.confirm)
            n = sp_cols(n);
        if (!rd.started || where)
            ann_say(rd.buf, 0, ANN_NOW);
        else
            ann_later(rd.buf, ANN_NOW, 200u, fm1_ms);
        rd.started = 1;
        rd.ctx = ctx;
        rd.menu = ui.menu_sel;
        rd.playing = song.playing;
    } else if (ui.menu && ui.menu_sel != rd.menu) {
        rd.menu = ui.menu_sel;
        ann_later((sp_row(0), rd.buf), ANN_NOW, 120u, fm1_ms);
    } else if (ui.menu) {
        static uint32_t was;
        uint32_t r = ui.menu_sel, v = r < MI_VALUES ? (uint32_t)menu_get(r) : 0u;
        if (v != was) {                           /* (the row's value turned) */
            was = v;
            ann_later((sp_row(0), rd.buf), ANN_NOW, 120u, fm1_ms);
        }
    } else if (hot < 4u) {                        /* a knob turning: its column, when its text changed */
        static char said[40];
        for (c = 0; c < sizeof said && said[c] == rd.col[hot][c] && said[c]; c++) {}
        if (said[c] != rd.col[hot][c]) {
            for (c = 0; c < sizeof said - 1u && rd.col[hot][c]; c++)
                said[c] = rd.col[hot][c];
            said[c] = 0;
            ann_later(said, ANN_NOW, 120u, fm1_ms);
        }
    }
    if (song.playing != rd.playing) {
        rd.playing = song.playing;
        ann_say(song.playing ? "PLAY" : "STOP", 0, ANN_NOW);
    }
    if (rd.msg_set) {
        rd.msg_set = 0;
        ann_say(rd.msg, 0, ANN_NOW | (rd.msg_keep ? ANN_KEEP : 0u));
    }
    ann_tick(fm1_ms);
}
