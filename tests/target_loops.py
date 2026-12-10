#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""(mutable-seq, ms19) where a function's loop cost is (tests/target_budget.py's count): its loops, their spans and
depth, and the calls and the source lines' labels inside them, from build/felucca.dis.
  tests/target_loops.py DIS FUNC [FUNC ..]"""
import re
import sys

LABEL = re.compile(r"^([A-Za-z_][A-Za-z_0-9.]*):$")
INSN = re.compile(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*(.*)$")
TARGET = re.compile(r"goto -?\d+ <[^>]*: ([0-9a-f]+) >")


def main():
    dis, names = sys.argv[1], set(sys.argv[2:])
    fns, cur = {}, None
    for line in open(dis, errors="replace"):
        m = LABEL.match(line.strip())
        if m:
            cur = fns.setdefault(m.group(1), []) if m.group(1) in names else None
            continue
        m = INSN.match(line)
        if cur is not None and m:
            cur.append((int(m.group(1), 16), m.group(3).strip()))
    for n in sys.argv[2:]:
        ins = fns.get(n)
        if not ins:
            print(f"loops: {n} not found")
            continue
        lo = ins[0][0]
        heads = {}
        for a, t in ins:
            m = TARGET.search(t)
            if m and lo <= int(m.group(1), 16) < a:
                h = int(m.group(1), 16)
                heads[h] = max(heads.get(h, a), a)
        print(f"loops: {n}: {len(ins)} instructions, {len(heads)} loops")
        for h, e in sorted(heads.items()):
            body = [(a, t) for a, t in ins if h <= a <= e]
            d = sum(1 for h2, e2 in heads.items() if h2 <= h and e <= e2)
            calls = sorted(set(re.sub(r"\s+", " ", t) for a, t in body if t.startswith("call")))
            print(f"loops:   {h:x}..{e:x} depth {d} {len(body)} instructions; calls: {'; '.join(calls)[:400]}")


if __name__ == "__main__":
    main()
