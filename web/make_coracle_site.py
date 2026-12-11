#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""(Coracle) Make Coracle's site (GitHub Pages, deployed by .github/workflows/build.yml on a release run):

  index.html                  web/coracle.html, self-contained (fm1pkg.js, fm1ota.js, fm1backup.js and the
                              package's metadata inlined): Connect, Back up, Restore, Install or update
  firmware/coracle-X.Y.Z.fwsc the release package (+ LICENSE, LICENSING.md, LICENSES/: the package holds JieLi SDK
                              files under Apache-2.0, see LICENSING.md)
  words/<id>.json             the screen reader's words files (web/words, made by tools/gen_words.py): the link a
                              device sends with its HELLO

  web/make_coracle_site.py build/coracle-X.Y.Z.fwsc X.Y.Z OUT_DIR

The package must be one made by tools/fm1pkg_make.py (Felucca's own loader, no vendor files), identity FM-1_5xx.
"""
import json
import re
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BLOCKS, BLK, KEEP = 20, 0x30, 0x2F


def strip_module(src):
    src = re.sub(r"^export\s+", "", src, flags=re.M)
    return re.sub(r"^import .*?;\n", "", src, flags=re.M)


def product_of(raw):
    """the package identity: one marker byte after each of the first 20 blocks (fm1pkg.js productOf)"""
    return "".join(chr((m - i - 1) & 0xFF) for i in range(BLOCKS) if (m := raw[i * BLK + KEEP]) != 0x7D)


def main(pkg, version, out):
    out = Path(out)
    raw = Path(pkg).read_bytes()
    product = product_of(raw)
    if not re.fullmatch(r"FM-1_5\d\d", product):
        raise SystemExit(f"{pkg}: identity {product!r} is not a Coracle release package (FM-1_5xx)")
    if b"FELUCCA-LOADER-1" not in raw:              # never publish a package with vendor files
        raise SystemExit(f"{pkg}: no Felucca loader in it; the site ships only fm1pkg_make.py packages")
    if not re.fullmatch(r"\d+\.\d+(\.\d+)?", version):
        raise SystemExit(f"version {version!r}: X.Y or X.Y.Z")
    name = f"coracle-{version}.fwsc"
    html = (HERE / "coracle.html").read_text(encoding="utf-8")
    lib = "\n".join(strip_module((HERE / f).read_text(encoding="utf-8"))
                    for f in ("fm1pkg.js", "fm1ota.js", "fm1backup.js"))
    meta = json.dumps({"version": version, "product": product, "pkg": "firmware/" + name})
    for mark in ("/*LIB*/", "/*META*/"):
        if html.count(mark) != 1:
            raise SystemExit(f"coracle.html must contain {mark} once; update make_coracle_site.py")
    html = html.replace("/*LIB*/", lib).replace("/*META*/", meta)
    fw = out / "firmware"
    shutil.rmtree(out, ignore_errors=True)
    (fw / "LICENSES").mkdir(parents=True)
    (out / "index.html").write_text(html, encoding="utf-8")
    (out / ".nojekyll").write_text("", encoding="utf-8")
    (fw / name).write_bytes(raw)
    lic = HERE.parent / "LICENSES"
    names = sorted(f.name for f in lic.glob("*.txt"))
    for n in names:
        shutil.copy(lic / n, fw / "LICENSES" / n)
    (fw / "LICENSES" / "index.html").write_text(    # Pages lists no folders
        '<!doctype html><meta charset="utf-8"><title>Coracle licences</title><h1>Licence texts</h1><ul>'
        + "".join(f'<li><a href="{n}">{n}</a></li>' for n in names)
        + '</ul><p><a href="../LICENSING.md">LICENSING.md</a> · <a href="../LICENSE">LICENSE (GPL-3.0)</a></p>\n',
        encoding="utf-8")
    for doc in ("LICENSE", "LICENSING.md"):
        shutil.copy(HERE.parent / doc, fw / doc)
    words = HERE / "words"                          # the screen reader's words files (tools/gen_words.py): all of them,
    if words.is_dir():                              # never changed, as devices in the wild point at their own
        shutil.copytree(words, out / "words")
    print(f"site: {out}: index.html ({len(html)} B), firmware/{name} ({len(raw)} B, {product}), "
          f"{len(names)} licence texts")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
