"""@file check_packaged_cli.py
@brief Run the openswmm command-line tool of an installed SWMMVis.
@details Usage: check_packaged_cli.py INSTALL_DIR PROJECT.gpkg OUTPUT_DIR. The tool must answer
"scenario --help", then commit a revision to a copy of the project and list it, with the libraries
the package ships. The copy stays in OUTPUT_DIR for review.
@copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
@license GPL-3.0-or-later
"""
import os
import pathlib
import shutil
import subprocess
import sys

root, project, output = (pathlib.Path(p).resolve() for p in sys.argv[1:4])
apps = list(root.glob("*.app"))
folder = apps[0] / "Contents/MacOS" if apps else root / "bin"
tool = folder / ("openswmm.exe" if os.name == "nt" else "openswmm")
if not tool.is_file():
    sys.exit(f"::error::openswmm is not in the installed app: {tool}")

# Only what the package ships may satisfy the tool's libraries.
env = {k: v for k, v in os.environ.items() if k not in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH")}
if os.name == "nt":
    env["PATH"] = os.pathsep.join(os.environ["SystemRoot"] + p for p in (r"\System32", ""))


def run(*args, expect):
    """@brief Run the tool; stop unless it exits 0 and prints @p expect."""
    done = subprocess.run([tool, *args], env=env, capture_output=True, text=True, timeout=120)
    text = done.stdout + done.stderr
    print(f"$ openswmm {' '.join(map(str, args))}  -> {done.returncode}\n{text[:400]}")
    if done.returncode != 0 or expect not in text:
        sys.exit(f"::error::openswmm {args[0]} {args[1]} exited {done.returncode}, "
                 f"or did not print '{expect}'")


output.mkdir(parents=True, exist_ok=True)
copy = output / "packaged_cli.gpkg"
shutil.copyfile(project, copy)
run("scenario", "--help", expect="openswmm scenario status")
run("scenario", "commit", copy, "-m", "Packaged tool", "--author", "CI",
    expect="to Baseline")
run("scenario", "log", copy, expect="Packaged tool")
run("scenario", "list", copy, expect="Baseline")
print(f"The packaged tool works: {tool}")
