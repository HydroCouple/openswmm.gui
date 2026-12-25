#!/usr/bin/env python3
"""Sign the Mach-O files inside a folder's wheels, for notarization.

    sign_wheels.py <folder> <identity> [codesign options...]

Apple's notary service looks inside archives and rejects an app whose wheels hold unsigned
code. Each wheel with Mach-O files is rewritten in place with those files signed and their
RECORD lines updated; every other entry keeps its bytes. A wheel without any is not touched.
SPDX-License-Identifier: GPL-3.0-or-later
"""

import base64
import csv
import hashlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

MAGICS = {bytes.fromhex(m) for m in
          ("cffaedfe", "feedfacf", "cefaedfe", "feedface", "cafebabe")}


def record_with(text, signed):
    """RECORD's text with the hash and size of each signed file replaced."""
    out = io.StringIO()
    writer = csv.writer(out, lineterminator="\n")
    for row in csv.reader(io.StringIO(text)):
        if row and row[0] in signed:
            data = signed[row[0]]
            digest = base64.urlsafe_b64encode(hashlib.sha256(data).digest()).rstrip(b"=")
            row = [row[0], "sha256=" + digest.decode(), str(len(data))]
        writer.writerow(row)
    return out.getvalue()


def sign_wheel(wheel, identity, options):
    """Sign the wheel's Mach-O files; return how many there were."""
    with zipfile.ZipFile(wheel) as archive:
        entries = [(info, archive.read(info)) for info in archive.infolist()]
    signed = {}
    with tempfile.TemporaryDirectory(dir=wheel.parent) as work:
        for info, data in entries:
            if data[:4] not in MAGICS:
                continue
            # The file's own name: codesign takes the signature's identifier from it.
            file = Path(work) / Path(info.filename).name
            file.write_bytes(data)
            subprocess.run(["codesign", "--force", "--sign", identity, *options, str(file)],
                           check=True)
            signed[info.filename] = file.read_bytes()
            file.unlink()
        if not signed:
            return 0
        new = Path(work) / wheel.name
        with zipfile.ZipFile(new, "w") as archive:
            for info, data in entries:
                if info.filename in signed:
                    data = signed[info.filename]
                elif info.filename.endswith(".dist-info/RECORD"):
                    data = record_with(data.decode(), signed).encode()
                archive.writestr(info, data)
        new.replace(wheel)
    return len(signed)


def main():
    folder, identity, options = Path(sys.argv[1]), sys.argv[2], sys.argv[3:]
    for wheel in sorted(folder.rglob("*.whl")):
        count = sign_wheel(wheel, identity, options)
        if count:
            print(f"sign_wheels: signed {count} Mach-O files in {wheel.name}")


if __name__ == "__main__":
    main()
