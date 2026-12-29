"""@file check_packaged_components.py
@brief Check the HydroCouple components an installed SWMMVis ships for HydroCouple Composer.
@details Usage: check_packaged_components.py INSTALL_DIR HOST COMPOSITION OUTPUT_DIR. The folder
must hold the two components, their own engine library, the two JSON files, the engine's build
stamp and the license text. On macOS none of its libraries may name a library outside the folder
(the deployment tool rewrites the libraries it finds in an application). Its engine library must
be the build the application itself uses:
the same bytes on Windows and Linux, the same build identifier on macOS, where deployment and
signing rewrite the application's copy. Then HOST, a program that does not link the engine
(tests/components/installed_host in openswmm.engine), runs COMPOSITION from the folder with an
empty environment, so that only the folder can supply a library. The run stays in OUTPUT_DIR for
review.
@copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
@license GPL-3.0-or-later
"""
import hashlib
import os
import pathlib
import shutil
import subprocess
import sys

root, host, composition, output = (pathlib.Path(p).resolve() for p in sys.argv[1:5])
apps = list(root.glob("*.app"))
folder = (apps[0] / "Contents/Resources" if apps else root / "share") / "hydrocouple/components"
if not folder.is_dir():
    sys.exit(f"::error::The installed app has no HydroCouple component folder: {folder}")
names = sorted(p.name for p in folder.iterdir())
print(f"{folder}:\n  " + "\n  ".join(names))


def one(part):
    """@brief The one library of the folder whose name holds @p part."""
    found = [n for n in names if part in n and (n.endswith((".so", ".dylib", ".dll")) or ".so." in n)]
    if len(found) != 1:
        sys.exit(f"::error::Expected one library named *{part}* in {folder}, found {found}")
    return folder / found[0]


engine_component = one("openswmm_engine_component")
model_component = one("openswmm_model_component")
engine = one("openswmm.engine")
for required in ("org.hydrocouple.openswmm.engine.hydrocouple-component.json",
                 "org.hydrocouple.openswmm.model.workflow.json", "engine-abi.json", "LICENSE", "NOTICE"):
    if required not in names:
        sys.exit(f"::error::{required} is not in {folder}")

if sys.platform == "darwin":
    for library in (folder / n for n in names if n.endswith((".so", ".dylib"))):
        loads = subprocess.run(["otool", "-L", library], capture_output=True, text=True, check=True).stdout
        foreign = [line.split()[0] for line in loads.splitlines()[1:]
                   if not line.split()[0].startswith(("@rpath/", "/usr/lib/", "/System/"))]
        if foreign:
            sys.exit(f"::error::{library.name} names a library outside the folder: {foreign}")


def identity(library):
    """@brief What names the build of @p library: its Mach-O UUIDs, or else its bytes."""
    if sys.platform == "darwin":
        listing = subprocess.run(["otool", "-l", library], capture_output=True, text=True, check=True).stdout
        return sorted(line.split()[1] for line in listing.splitlines() if line.strip().startswith("uuid "))
    return hashlib.sha256(library.read_bytes()).hexdigest()


# The application's own engine library: beside the program on Windows, in Frameworks on macOS,
# in lib on Linux.
places = [apps[0] / "Contents/Frameworks"] if apps else [root / "bin", root / "lib", root / "lib64"]
own = [place / engine.name for place in places if (place / engine.name).is_file()]
if not own:
    sys.exit(f"::error::The application's own {engine.name} was not found in {[str(p) for p in places]}")
if identity(own[0]) != identity(engine):
    sys.exit(f"::error::{engine} is not the build of the application's own engine library "
             f"({own[0]}): {identity(engine)} against {identity(own[0])}")
print(f"The folder's engine library is the application's build: {identity(engine)}")

# No search path of any kind. Windows cannot start a program without SystemRoot.
env = {"SystemRoot": os.environ["SystemRoot"]} if os.name == "nt" else {}
shutil.rmtree(output, ignore_errors=True)
output.mkdir(parents=True)
done = subprocess.run([host, engine_component, model_component, engine, composition, output / "run"],
                      env=env, cwd=output, capture_output=True, text=True, timeout=600)
text = done.stdout + done.stderr
(output / "host.log").write_text(text)
print(text)
if done.returncode != 0:
    sys.exit(f"::error::The host stopped with exit code {done.returncode}")
for result in ("network-results/model.out", "surface-results/model.2d.h5"):
    if not (output / "run" / result).is_file():
        sys.exit(f"::error::The run did not write {result}")
print(f"The shipped HydroCouple components run: {folder}")
