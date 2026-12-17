#!/usr/bin/env python3
"""I4 label lint: find every unit label the GUI hard-codes instead of resolving it.

Scans src/ and include/ for
  paren-unit      a string literal carrying "(ft)", "(m)", "(in/hr)", "(ac)", "(CFS)" ...
  suffix-unit     setSuffix(...) with a unit-system-dependent unit
  adhoc-pair      one line that picks between a US and an SI unit literal itself
  dual-label      "in or mm", "ft or m", "deg F or C" style labels
  plot-system     a hard-coded plot::UnitSystem::US / ::SI
  engine-read     swmm_options_get(..., "FLOW_UNITS") outside core/unitsystem.cpp

Every finding is written to tests/gui/data/out/units_audit/labels.tsv.  Findings
listed in tests/gui/data/units_audit/labels_baseline.tsv are the known ones from
the 2026-12-16 audit; findings listed in tests/gui/data/units_audit/labels_allowlist.tsv
are correct by definition (a field that is SI whatever the project's units).

Exit status: 1 when a finding is in neither list (a new hard-coded label), else 0.
--strict also fails while any baseline finding remains.  --write-baseline rewrites
the baseline from the current findings (review the diff before committing it).

Run from anywhere:  python3 -I tests/tools/units_label_lint.py [--strict] [--write-baseline]
"""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
SCAN_DIRS = [ROOT / "src", ROOT / "include"]
OUT = ROOT / "tests" / "gui" / "data" / "out" / "units_audit" / "labels.tsv"
BASELINE = ROOT / "tests" / "gui" / "data" / "units_audit" / "labels_baseline.tsv"
ALLOWLIST = ROOT / "tests" / "gui" / "data" / "units_audit" / "labels_allowlist.tsv"

# Units whose name depends on the project's unit system. Unit-invariant ones (mg/L, %, s, px)
# are deliberately absent.
US_UNITS = r"ft|ft²|ft2|ft³|ft3|ft/s|ft/sec|in|in/hr|in/day|ac|acres?|cfs|CFS|GPM|MGD|°F|deg F|mph|lb|lbs"
SI_UNITS = r"m|m²|m2|m³|m3|m/s|m/sec|mm|mm/hr|mm/day|ha|cms|CMS|LPS|MLD|°C|deg C|km/hr|km/h|kg"
UNIT = f"(?:{US_UNITS}|{SI_UNITS})"

STRING = r'"((?:[^"\\]|\\.)*)"'
PAREN_UNIT = re.compile(rf'"(?:[^"\\]|\\.)*\({UNIT}\)(?:[^"\\]|\\.)*"')
SUFFIX_UNIT = re.compile(rf'setSuffix\(\s*(?:tr\()?\s*"\s*{UNIT}\s*"')
US_LIT = re.compile(rf'"(?:{US_UNITS})"')
SI_LIT = re.compile(rf'"(?:{SI_UNITS})"')
DUAL = re.compile(r'"[^"]*\b(?:in or mm|mm or in|ft or m|m or ft|deg F or C|°F or °C|F or C|ac or ha|cfs or cms)\b[^"]*"', re.I)
PLOT_SYSTEM = re.compile(r"plot::UnitSystem::(?:US|SI)\b")
ENGINE_READ = re.compile(r'swmm_options_get\([^;]*"FLOW_UNITS"')

# Files that define the resolvers themselves.
RESOLVER_FILES = {"src/core/unitsystem.cpp", "include/core/unitsystem.h",
                  "src/plot/plotattribute.cpp", "include/plot/plotattribute.h",
                  "src/ui/panels/swmmattributetablemodel.cpp"}


def findings() -> list[tuple[str, str, int, str]]:
    out: list[tuple[str, str, int, str]] = []
    for base in SCAN_DIRS:
        for path in sorted(base.rglob("*")):
            if path.suffix not in {".cpp", ".h", ".hpp", ".ui"} or not path.is_file():
                continue
            rel = str(path.relative_to(ROOT))
            is_resolver = rel in RESOLVER_FILES
            for n, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
                s = line.strip()
                if s.startswith("//") or s.startswith("*") or s.startswith("/*"):
                    continue
                if PAREN_UNIT.search(line):
                    out.append(("paren-unit", rel, n, s))
                if SUFFIX_UNIT.search(line):
                    out.append(("suffix-unit", rel, n, s))
                if not is_resolver and US_LIT.search(line) and SI_LIT.search(line):
                    out.append(("adhoc-pair", rel, n, s))
                if DUAL.search(line):
                    out.append(("dual-label", rel, n, s))
                if not is_resolver and PLOT_SYSTEM.search(line):
                    out.append(("plot-system", rel, n, s))
                if rel != "src/core/unitsystem.cpp" and ENGINE_READ.search(line):
                    out.append(("engine-read", rel, n, s))
    return out


def key(f: tuple[str, str, int, str]) -> str:
    # Line numbers move; a finding is identified by kind, file and the line's text.
    return f"{f[0]}\t{f[1]}\t{f[3]}"


def load(path: pathlib.Path) -> set[str]:
    if not path.exists():
        return set()
    return {l.rstrip("\n") for l in path.read_text(encoding="utf-8").splitlines()
            if l.strip() and not l.startswith("#")}


def main(argv: list[str]) -> int:
    strict = "--strict" in argv
    write_baseline = "--write-baseline" in argv
    found = findings()
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text("# kind\tfile\tline\ttext\n" + "".join(f"{k}\t{f}\t{n}\t{t}\n" for k, f, n, t in found),
                   encoding="utf-8")
    if write_baseline:
        BASELINE.parent.mkdir(parents=True, exist_ok=True)
        BASELINE.write_text("# kind\tfile\ttext  (units_label_lint.py --write-baseline; review before committing)\n"
                            + "".join(key(f) + "\n" for f in sorted(found, key=key)), encoding="utf-8")
    baseline, allow = load(BASELINE), load(ALLOWLIST)
    new = [f for f in found if key(f) not in baseline and key(f) not in allow]
    known = [f for f in found if key(f) in baseline and key(f) not in allow]
    by_kind: dict[str, int] = {}
    for f in found:
        by_kind[f[0]] = by_kind.get(f[0], 0) + 1
    print(f"{len(found)} hard-coded unit labels: " + ", ".join(f"{k} {v}" for k, v in sorted(by_kind.items())))
    print(f"{len(known)} known (baseline), {len(new)} new, {len(found) - len(known) - len(new)} allowed -> {OUT.relative_to(ROOT)}")
    for k, f, n, t in new:
        print(f"NEW {k} {f}:{n}: {t}")
    if new or (strict and known):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
