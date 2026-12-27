#!/usr/bin/env python3
# Copyright (c) 2026 Caleb Buahin. All rights reserved.
# SPDX-License-Identifier: GPL-3.0-or-later
"""Package a SWMMVis extension for the HydroCouple Registry.

pack   One built extension -> <id>-<version>-<platform>-<arch>.zip, and beside it
       <same name>.part.json with what the release manifest needs from this build.
join   The packages of every platform -> one <id>.hydrocouple-component.json for each id.
       Attach the packages and the manifests to the release whose address is given.

Identity and compatibility come from the plugin.json that openswmmvis_add_extension() wrote for
the build. What that file lacks comes from the author's --about file, a JSON object with
"description" and, if wanted, "url", "citation" and "capabilities".
"""
import argparse
import hashlib
import json
import platform
import re
import sys
import zipfile
from pathlib import Path

INNER = "hydrocouple-component.json"
KIND = "gui-extension"
PLATFORMS = {"Darwin": "macos", "Linux": "linux", "Windows": "windows"}
ARCHES = {"arm64": "arm64", "aarch64": "arm64", "x86_64": "x86_64", "amd64": "x86_64"}
VERSION = re.compile(r"^[0-9][A-Za-z0-9.+-]*$")
IDENT = re.compile(r"^[A-Za-z][A-Za-z0-9_.-]*$")


def fail(message: str):
    sys.exit(f"component_package: {message}")


def read_json(path: Path) -> dict:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        fail(f"{path}: {error}")
    if not isinstance(value, dict):
        fail(f"{path} does not hold a JSON object")
    return value


def dump(value: dict) -> str:
    return json.dumps(value, indent=2, ensure_ascii=False) + "\n"


def pack(args) -> None:
    built = read_json(args.metadata)
    about = read_json(args.about)
    unknown = set(about) - {"description", "url", "citation", "capabilities"}
    if unknown:
        fail(f"{args.about}: unknown entries {', '.join(sorted(unknown))}")
    header = {"schema": "hydrocouple.component/1", "id": built.get("id"),
              "caption": built.get("caption"), "description": about.get("description"),
              "version": built.get("version"), "vendor": built.get("vendor"),
              "license": built.get("licenseType")}
    missing = [name for name, value in header.items() if not value]
    if missing:
        fail(f"no {', '.join(missing)} in {args.metadata} or {args.about}")
    if not IDENT.match(header["id"]) or not VERSION.match(header["version"]):
        fail(f"{header['id']} {header['version']} is not an id and version the registry accepts")
    header.update({name: about[name] for name in ("url", "citation") if about.get(name)})

    sdk = built["builtAgainst"]
    system = PLATFORMS.get(platform.system()) or fail(f"unknown system {platform.system()}")
    arch = ARCHES.get(sdk["arch"].lower()) or fail(f"unknown architecture {sdk['arch']}")
    compatibility = {"swmmvisSdkApi": sdk["sdkApiVersion"], "qt": sdk["qt"]}
    if built.get("requiresEngineAbi"):
        # The exact engine is compared at installation; until then SWMMVis says "checked further".
        compatibility["swmmvisEngineAbi"] = "exact"
    part = {"kind": KIND}
    if about.get("capabilities"):
        part["capabilities"] = about["capabilities"]
    part["compatibility"] = compatibility

    files = {args.library.name: args.library}
    for extra in args.include:
        found = [extra] if extra.is_file() else sorted(p for p in extra.rglob("*") if p.is_file())
        if not found:
            fail(f"{extra} is not a file or a folder with files")
        for path in found:
            name = path.relative_to(extra.parent).as_posix()
            if name in files or name == INNER:
                fail(f"two files would be {name} in the package")
            files[name] = path
    if not args.library.is_file():
        fail(f"{args.library} is not a file")

    stem = f"{header['id']}-{header['version']}-{system}-{arch}"
    args.out.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.out / f"{stem}.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        def add(name: str, data: bytes, mode: int) -> None:
            entry = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))  # The same input gives the same bytes.
            entry.create_system = 3
            entry.external_attr = (0o100000 | mode) << 16
            entry.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(entry, data)
        add(INNER, dump({**header, "parts": [{"kind": KIND}]}).encode(), 0o644)
        for name, path in files.items():
            add(name, path.read_bytes(), 0o755 if path == args.library else 0o644)
    (args.out / f"{stem}.part.json").write_text(dump({
        "header": header, "part": part, "file": f"{stem}.zip",
        "artifact": {"platform": system, "arch": arch, "toolchain": sdk["compilerAbi"].lower()},
    }), encoding="utf-8")
    print(args.out / f"{stem}.zip")


def join(args) -> None:
    match = re.match(r"^(https://github\.com/[\w.-]+/[\w.-]+)/releases/download/([^/\s]+)$",
                     args.release_url)
    if not match:
        fail("--release-url must be https://github.com/<owner>/<name>/releases/download/<tag>")
    version = match[2].removeprefix("v")
    components: dict[str, dict] = {}
    for path in sorted(args.packages.rglob("*.part.json")):
        piece = read_json(path)
        header, part = piece["header"], piece["part"]
        if header["version"] != version:
            fail(f"{piece['file']} is version {header['version']}, but the tag is {match[2]}")
        manifest = components.setdefault(
            header["id"], {**header, "parts": [{**part, "artifacts": []}]})
        known = manifest["parts"][0]
        if ({k: v for k, v in manifest.items() if k != "parts"} != header
                or {k: v for k, v in known.items() if k != "artifacts"} != part):
            fail(f"{piece['file']} describes {header['id']} differently from another platform's")
        data = path.with_name(piece["file"]).read_bytes()
        artifact = {**piece["artifact"], "url": f"{args.release_url}/{piece['file']}",
                    "sha256": hashlib.sha256(data).hexdigest(), "size": len(data)}
        if any((a["platform"], a["arch"], a["toolchain"]) ==
               (artifact["platform"], artifact["arch"], artifact["toolchain"])
               for a in known["artifacts"]):
            fail(f"{header['id']} has two packages for {artifact['platform']} {artifact['arch']}")
        known["artifacts"].append(artifact)
    if not components:
        fail(f"no *.part.json under {args.packages}")
    args.out.mkdir(parents=True, exist_ok=True)
    for ident, manifest in components.items():
        target = args.out / f"{ident}.hydrocouple-component.json"
        target.write_text(dump(manifest), encoding="utf-8")
        print(target)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(required=True)
    one = commands.add_parser("pack", help="package one built extension")
    one.add_argument("--metadata", type=Path, required=True, help="<build>/<target>-metadata/plugin.json")
    one.add_argument("--about", type=Path, required=True, help="the author's JSON file")
    one.add_argument("--library", type=Path, required=True, help="the built extension")
    one.add_argument("--include", type=Path, action="append", default=[],
                     help="a file or folder to carry along: licence, notices, privacy statement")
    one.add_argument("--out", type=Path, required=True)
    one.set_defaults(run=pack)
    every = commands.add_parser("join", help="write the release manifest from all packages")
    every.add_argument("--packages", type=Path, required=True)
    every.add_argument("--release-url", required=True)
    every.add_argument("--out", type=Path, required=True)
    every.set_defaults(run=join)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
