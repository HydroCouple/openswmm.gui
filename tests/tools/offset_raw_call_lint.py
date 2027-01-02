#!/usr/bin/env python3
"""D4 raw-call lint: every node-invert and link-end write goes through the ELEVATION-mode writers.

In ELEVATION mode a link keeps its elevation when its node's invert changes or its end moves to
another node (decision D4, plan section 3.7). linkoffsetdisplay::writeNodeInvert() and
linkoffsetdisplay::writeLinkNodes() (include/ui/linkoffsetdisplay.h) do that. A raw
swmm_node_set_invert_elev() or swmm_link_set_nodes() anywhere else bypasses it.

Scans src/ and include/. The writers themselves and the raw calls that need no shift are listed
in tests/gui/data/units_audit/offset_raw_call_allowlist.tsv (file<TAB>line text):
  - include/ui/linkoffsetdisplay.h   the writers
  - a link being created             no elevation to keep yet
  - a link being flipped             swaps its ends and its depths together

Every finding is written to tests/gui/data/out/units_audit/offset_raw_calls.tsv.
Exit status: 1 when a raw call is not in the allowlist, else 0.

Run from anywhere:  python3 -I tests/tools/offset_raw_call_lint.py
"""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
SCAN_DIRS = [ROOT / "src", ROOT / "include"]
OUT = ROOT / "tests" / "gui" / "data" / "out" / "units_audit" / "offset_raw_calls.tsv"
ALLOWLIST = ROOT / "tests" / "gui" / "data" / "units_audit" / "offset_raw_call_allowlist.tsv"

RAW = re.compile(r"\b(?:swmm_node_set_invert_elev|swmm_link_set_nodes)\s*\(")


def findings() -> list[tuple[str, int, str]]:
    out: list[tuple[str, int, str]] = []
    for base in SCAN_DIRS:
        for path in sorted(base.rglob("*")):
            if path.suffix not in {".cpp", ".h", ".hpp"} or not path.is_file():
                continue
            rel = str(path.relative_to(ROOT))
            for n, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
                s = line.strip()
                if s.startswith("//") or s.startswith("*") or s.startswith("/*"):
                    continue
                code = s.split("//", 1)[0]
                if RAW.search(code):
                    out.append((rel, n, s))
    return out


def main() -> int:
    allowed: set[tuple[str, str]] = set()
    if ALLOWLIST.exists():
        for row in ALLOWLIST.read_text(encoding="utf-8").splitlines():
            if not row.strip() or row.startswith("#"):
                continue
            file, _, text = row.partition("\t")
            allowed.add((file, text.strip()))
    found = findings()
    OUT.parent.mkdir(parents=True, exist_ok=True)
    with OUT.open("w", encoding="utf-8") as f:
        f.write("# file\tline\ttext\tstatus\n")
        bad = 0
        for rel, n, text in found:
            ok = (rel, text) in allowed
            bad += not ok
            f.write(f"{rel}\t{n}\t{text}\t{'allowed' if ok else 'RAW'}\n")
    print(f"{len(found)} raw invert/end writes, {len(found) - bad} allowed, {bad} outside the "
          f"D4 writers -> {OUT.relative_to(ROOT)}")
    for rel, n, text in found:
        if (rel, text) not in allowed:
            print(f"  {rel}:{n}: {text}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
