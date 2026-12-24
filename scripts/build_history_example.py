#!/usr/bin/env python3
"""@file build_history_example.py
@brief Build examples/site_drainage_scenarios: the site drainage model as a project with history.
@details Needs the openswmm package with its GeoPackage bindings. Run from anywhere:

    python scripts/build_history_example.py [WORK_DIR]

The work files and logs go to WORK_DIR (default tests/output/history_example); the finished
project is copied into the example folder. Rebuild it when the project schema changes.

    R1 Baseline  Imported site_drainage_model.inp
    R2 Baseline  Fixed outfall invert
    R3 Baseline  Calibrated roughness          milestone "Permit submittal", a run
    R4 Alt A     Upsize C4 and C5 to 3.5 ft    from R2
    R5 Alt A     Relief storage at J8          a run
    R6 Alt B     Bioretention on S3 and S5     from R3, a run

@copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
@license GPL-3.0-or-later
"""
import os
import pathlib
import re
import shutil
import sqlite3
import sys
import time

from openswmm.engine import GeoPackage, History, Solver

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = ROOT / "examples/site_drainage/site_drainage_model.inp"
TARGET = ROOT / "examples/site_drainage_scenarios/site_drainage_scenarios.gpkg"
PLUGIN = "org.hydrocouple.openswmm.plugins.geopackage"
AUTHOR = "Ada Modeler"

# A storm of two hours: six hours show it drain, and keep the runs small.
SHORTER = [(r"^END_DATE .*", "END_DATE             01/01/1998"),
           (r"^END_TIME .*", "END_TIME             06:00:00")]
OUTFALL = [(r"^(O1\s+)4962(\s)", r"\g<1>4961.5\2")]
ROUGHNESS = [(r"^(C1\s+J1\s+J5\s+185\.00\s+)0\.05(\s)", r"\g<1>0.045\2")]
TRUNK = [(r"^(C4\s+TRAPEZOIDAL\s+)3(\s)", r"\g<1>3.5\2"),
         (r"^(C5\s+TRAPEZOIDAL\s+)3(\s)", r"\g<1>3.5\2")]
RELIEF = [(r"^(J8\s+4966\.5\s+0\s+0\s+0\s+)0(\s)", r"\g<1>2000\2"),
          (r"^ALLOW_PONDING .*", "ALLOW_PONDING        YES")]
GREEN = [(r"^(S3\s+RainGage\s+J3\s+3\.74\s+)39\.5(\s)", r"\g<1>30\2"),
         (r"^(S5\s+RainGage\s+J10\s+4\.79\s+)87\.7(\s)", r"\g<1>75\2")]


def edited(text, edits):
    """@brief @p text with every edit applied once; an edit that does not match is an error."""
    for pattern, replacement in edits:
        text, count = re.subn(pattern, replacement, text, flags=re.MULTILINE)
        if count != 1:
            sys.exit(f"{count} matches for {pattern}")
    return text


class Project:
    """@brief The project being built, edited by saving a model over it as SWMMVis does."""

    def __init__(self, work):
        """@brief Start an empty project in @p work."""
        shutil.rmtree(work, ignore_errors=True)
        work.mkdir(parents=True)
        self.work = work
        self.path = work / TARGET.name

    def history(self, call):
        """@brief Return @p call(History) on the project; history is stamped to the second."""
        time.sleep(1.1)
        gpkg = GeoPackage(str(self.path))
        try:
            return call(History(gpkg))
        finally:
            gpkg.close()

    def commit(self, text, message):
        """@brief Save @p text as the working copy and commit it; return the revision ID."""
        inp = self.work / "work.inp"
        inp.write_text(text, encoding="utf-8")
        solver = Solver(str(inp), str(self.work / "save.rpt"), str(self.work / "save.out"))
        solver.open()
        solver.write_geopackage(str(self.path))
        solver.close()
        return self.history(lambda h: h.commit(message, author=AUTHOR, app="build_history_example"))

    def branch(self, name, start, description):
        """@brief Create a scenario from revision @p start and switch to it."""
        self.history(lambda h: h.create(name, start, description))
        self.history(lambda h: h.switch(name))

    def run(self):
        """@brief Run the working copy into the project."""
        solver = Solver(self.path.name, "run.rpt", "run.out", plugin_lib=PLUGIN)
        solver.open()
        solver.set_run_writers(PLUGIN, PLUGIN, self.path.name)
        solver.initialize()
        solver.start()
        for _ in solver.steps():
            pass
        solver.end()
        solver.report()
        solver.close()


def private_text(path):
    """@brief The cells of a project that name a folder of this machine."""
    found = []
    marks = {str(pathlib.Path.home()), str(ROOT)}
    con = sqlite3.connect(path)
    for (table,) in con.execute("SELECT name FROM sqlite_master WHERE type = 'table'").fetchall():
        for (_, column, *_) in con.execute(f'PRAGMA table_info("{table}")').fetchall():
            for mark in marks:
                n = con.execute(f'SELECT count(*) FROM "{table}" WHERE '
                                f'instr(CAST("{column}" AS TEXT), ?) > 0', (mark,)).fetchone()[0]
                if n:
                    found.append(f"{table}.{column}: {n} rows")
    con.close()
    return found


def main():
    """@brief Build the project, check it and copy it into the example folder."""
    work = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "tests/output/history_example")
    project = Project(work.resolve())
    os.chdir(project.work)  # runs name their files relative to the project

    r1 = edited(SOURCE.read_text(encoding="utf-8"), SHORTER)
    r2 = edited(r1, OUTFALL)
    r3 = edited(r2, ROUGHNESS)
    project.commit(r1, "Imported site_drainage_model.inp")
    second = project.commit(r2, "Fixed outfall invert")
    third = project.commit(r3, "Calibrated roughness")
    project.history(lambda h: h.tag("Permit submittal", third, "Sent to the city for review"))
    project.run()

    project.branch("Alt A", second, "Upsized trunk")
    r4 = edited(r2, TRUNK)
    project.commit(r4, "Upsize C4 and C5 to 3.5 ft")
    project.commit(edited(r4, RELIEF), "Relief storage at J8")
    project.run()

    project.branch("Alt B", third, "Green infrastructure")
    project.commit(edited(r3, GREEN), "Bioretention on S3 and S5")
    project.run()
    project.history(lambda h: h.switch("Baseline"))

    con = sqlite3.connect(project.path)
    con.execute("PRAGMA journal_mode = DELETE")
    con.execute("VACUUM")
    con.close()
    found = private_text(project.path)
    if found:
        sys.exit("The project names folders of this machine:\n  " + "\n  ".join(found))
    TARGET.parent.mkdir(exist_ok=True)
    shutil.copyfile(project.path, TARGET)
    print(f"{TARGET}: {TARGET.stat().st_size / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
