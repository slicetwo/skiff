#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""(Coracle) The site's page (web/coracle.html as web/make_coracle_site.py builds it) in headless Chrome, against a
simulated FM-1 on Web MIDI: Connect finds it by the update handshake, Back up reads every object with LIST and GET
and saves the archive, Restore validates the file and writes ids 0..31 only (begin, chunks, commit; the live music
last), a device on other firmware gets Install only. Also: the builder refuses a package that is not Coracle's.

  tests/coracle_site_test.py            (needs Python's playwright and a Chrome; skips without them)
"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BLOCKS, BLK, KEEP = 20, 0x30, 0x2F


def fake_package(identity):
    raw = bytearray(b"\xff" * (BLOCKS * BLK + 8192))
    for i in range(BLOCKS):
        raw[i * BLK + KEEP] = (ord(identity[i]) + i + 1) & 0xFF if i < len(identity) else 0x7D
    raw[-64:-48] = b"FELUCCA-LOADER-1"
    return bytes(raw)


# the simulated FM-1: the update handshake's identity reply, and the backup protocol (29 objects) over SysEx
MOCK = r"""
(() => {
  const IDENT = window.__ident;
  const pack7 = (data) => { const out = []; let acc = 0, nb = 0;
    for (const b of data) { acc |= b << nb; nb += 8; while (nb >= 7) { out.push(acc & 0x7F); acc >>>= 7; nb -= 7; } }
    if (nb) out.push(acc & 0x7F); return out; };
  const identReply = () => { const d = [0, 0x59, 0x11, 0, 0, 0, ...Array.from(IDENT, (c) => c.charCodeAt(0))];
    while (d.length < 34) d.push(0); return [0xF0, ...pack7(d), 0xF7]; };
  const IDS = [0,1,2,3,4,5,6,7,8,9, ...Array.from({length:16},(_,i)=>16+i), 32,33,34];
  const crc = (b) => { let c = 0xffffffff; for (const x of b) { c ^= x; for (let k = 0; k < 8; k++) c = c >>> 1 ^ (c & 1 ? 0xedb88320 : 0); } return (~c) >>> 0; };
  const objs = new Map(IDS.map((id) => [id, new Uint8Array(id === 0 ? 2816 : id === 1 ? 120 : id === 6 ? 700 : 0)
                                                 .map((_, i) => (i * 7 + id) & 255)]));
  const u32 = (n) => Array.from({ length: 5 }, (_, i) => (n >>> (i * 7)) & (i === 4 ? 15 : 127));
  const r32 = (a, o) => (a[o] | a[o+1] << 7 | a[o+2] << 14 | a[o+3] << 21 | a[o+4] << 28) >>> 0;
  const bk = (bytes) => { const a = []; for (let off = 0; off < bytes.length; off += 7) { const c = bytes.subarray(off, off + 7);
    a.push(c.reduce((m, b, i) => m | (b >>> 7) << i, 0), ...Array.from(c, (b) => b & 127)); } return a; };
  const unbk = (a) => { const out = []; let i = 0; while (i < a.length) { const m = a[i++];
    for (let k = 0; k < 7 && i < a.length; k++) out.push(a[i++] | (m >>> k & 1) << 7); } return out; };
  window.__puts = []; window.__staged = null;
  const input = { name: "FM-1", state: "connected", onmidimessage: null, open: async () => {} };
  const reply = (bytes) => setTimeout(() => input.onmidimessage && input.onmidimessage({ data: Uint8Array.from(bytes) }), 2);
  const output = { name: "FM-1", state: "connected", open: async () => {}, send(d) {
    d = Array.from(d);
    if (d[1] === 0x00 && d[2] === 0x32 && d[3] === 0x45) return reply(identReply());       // HS_QUERY
    if (d[1] !== 0x7D || d[2] !== 0x46 || d[3] !== 0x4C) return;
    if (!window.__ident.startsWith("FM-1_5")) return;                                     // other firmware: no backup
    const cmd = d[4], a = d.slice(5, -1);
    const out = (args) => reply([0xF0, 0x7D, 0x46, 0x4C, cmd, ...args, 0xF7]);
    if (cmd === 65) { const m = [1, 0, IDS.length];
      for (const id of IDS) { const o = objs.get(id); m.push(id, ...u32(o.length), ...u32(crc(o))); } return out(m); }
    if (cmd === 66) { const o = objs.get(a[0]), off = r32(a, 1), n = a[6] | a[7] << 7;
      return out([a[0], 0, ...u32(off), n & 127, n >> 7, ...bk(o.subarray(off, off + n))]); }
    if (cmd === 67) { window.__puts.push([a[0], a[1]]);
      if (a[0] === 0) window.__staged = { id: a[1], len: r32(a, 2), crc: r32(a, 7), data: [] };
      if (a[0] === 1) window.__staged.data.push(...unbk(a.slice(7)));
      if (a[0] === 2) { const s = window.__staged; const ok = s.data.length === s.len && crc(s.data) === s.crc;
        if (ok) objs.set(s.id, Uint8Array.from(s.data)); return out([a[0], a[1], ok ? 0 : 2]); }
      return out([a[0], a[1], 0]); }
  } };
  const access = { inputs: new Map([["i", input]]), outputs: new Map([["o", output]]) };
  navigator.requestMIDIAccess = async () => access;
})();
"""


def main():
    try:
        from playwright.sync_api import sync_playwright
    except ImportError:
        print("coracle site: no playwright, skipped")
        return 0
    bad = 0

    def check(what, ok):
        nonlocal bad
        print(f"coracle site: {what:<74} {'ok' if ok else 'FAIL'}")
        bad += not ok

    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / "skiff.fwsc").write_bytes(fake_package("FM-1_700"))
        r = subprocess.run([sys.executable, str(ROOT / "web/make_coracle_site.py"), str(tmp / "skiff.fwsc"), "1.0.3",
                            str(tmp / "no")], capture_output=True, text=True)
        check("the builder refuses a package that is not Coracle's (FM-1_700)", r.returncode != 0)
        (tmp / "c.fwsc").write_bytes(fake_package("FM-1_510"))
        site = tmp / "site"
        r = subprocess.run([sys.executable, str(ROOT / "web/make_coracle_site.py"), str(tmp / "c.fwsc"), "1.0.3",
                            str(site)], capture_output=True, text=True)
        check("the builder makes index.html, the package and the licences",
              r.returncode == 0 and (site / "index.html").exists() and (site / "firmware/coracle-1.0.3.fwsc").exists()
              and (site / "firmware/LICENSES/Apache-2.0.txt").exists() and (site / "firmware/LICENSING.md").exists())
        try:
            pw = sync_playwright().start()
            browser = pw.chromium.launch(executable_path="/usr/bin/google-chrome", args=["--no-sandbox"])
        except Exception as e:                       # (no usable Chrome here)
            print(f"coracle site: no headless Chrome ({e.__class__.__name__}), the page skipped")
            return bad != 0
        try:
            def page_for(ident):
                ctx = browser.new_context(accept_downloads=True)
                page = ctx.new_page()
                errors = []
                page.on("pageerror", lambda e: errors.append(str(e)))
                page.on("dialog", lambda d: d.accept())
                page.add_init_script(f"window.__ident = {json.dumps(ident)};" + MOCK)
                page.goto((site / "index.html").as_uri())
                return page, errors

            page, errors = page_for("FM-1_510")
            check("the page loads with no script error, shows the version", not errors and
                  "v1.0.3" in page.text_content("#ver"))
            page.click("#connect")
            page.wait_for_function("document.getElementById('device').textContent.includes('Coracle')", timeout=5000)
            check("Connect finds the FM-1 running Coracle; Back up and Install enabled",
                  page.is_enabled("#backup") and page.is_enabled("#install") and page.is_disabled("#restore"))
            with page.expect_download(timeout=20000) as dl:
                page.click("#backup")
            path = dl.value.path()
            archive = json.loads(Path(path).read_text())
            check("Back up saves Coracle-backup-DATE.json: 29 objects, the runtime 2816 B, from FM-1_510",
                  dl.value.suggested_filename.startswith("Coracle-backup-") and len(archive["objects"]) == 29 and
                  archive["objects"][0]["size"] == 2816 and archive["firmware"] == "FM-1_510")
            page.wait_for_function("!document.getElementById('backup').disabled", timeout=5000)
            page.set_input_files("#file", path)
            page.wait_for_function("!document.getElementById('restore').disabled", timeout=5000)
            page.click("#restore")
            page.wait_for_function("document.getElementById('status').textContent === 'Restored.'", timeout=20000)
            puts = page.evaluate("window.__puts")
            ids = [p[1] for p in puts if p[0] == 0]
            check("Restore writes ids 0..31 only (no user samples), the live music (id 0) last, each committed",
                  ids and max(ids) < 32 and ids[-1] == 0 and ids[-2] == 1 and 6 in ids and
                  sum(1 for p in puts if p[0] == 2) == len(ids) and not errors)
            page.set_input_files("#file", {"name": "bad.json", "mimeType": "application/json", "buffer": b'{"x":1}'})
            page.wait_for_function("document.getElementById('status').textContent.startsWith('Not a usable')",
                                   timeout=5000)
            check("a file that is not a backup is refused before anything is written", page.is_disabled("#restore"))

            page, errors = page_for("FM-1_700")
            page.click("#connect")
            page.wait_for_function("document.getElementById('device').textContent.includes('other firmware')",
                                   timeout=5000)
            check("an FM-1 on other firmware (Skiff's FM-1_700): Install only, no Back up or Restore",
                  page.is_enabled("#install") and page.is_disabled("#backup") and not errors)
        finally:
            browser.close()
            pw.stop()
    print("coracle site test FAILED" if bad else "coracle site test passed")
    return bad != 0


if __name__ == "__main__":
    sys.exit(main())
