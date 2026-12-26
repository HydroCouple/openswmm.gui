#!/usr/bin/env python3
"""Fail when a Mach-O file needs a newer macOS than the release supports.

Every executable, library and static library is stamped with the lowest macOS it runs on. A
file built without a deployment target takes the build machine's version, and macOS refuses
to load it on anything older: the package then opens only on the newest systems. This reads
the stamp of every Mach-O file and static library under the given paths and lists the ones
above the limit.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys

MACH_MAGIC = {b'\xfe\xed\xfa\xce', b'\xce\xfa\xed\xfe', b'\xfe\xed\xfa\xcf',
              b'\xcf\xfa\xed\xfe', b'\xca\xfe\xba\xbe', b'\xbe\xba\xfe\xca',
              b'\xca\xfe\xba\xbf', b'\xbf\xba\xfe\xca'}
ARCHIVE_MAGIC = b'!<arch>\n'
# The load command and the line of it that holds the minimum.
MINIMUM_LINE = {'LC_BUILD_VERSION': 'minos', 'LC_VERSION_MIN_MACOSX': 'version'}


def parse(version):
    return tuple(int(part) for part in version.split('.'))


def minimums(listing):
    """The minimum macOS of each slice or archive member in an `otool -l` listing."""
    found, command = [], ''
    for line in listing.splitlines():
        words = line.split()
        if len(words) != 2:
            continue
        if words[0] == 'cmd':
            command = words[1]
        elif words[0] == MINIMUM_LINE.get(command):
            found.append(parse(words[1]))
    return found


def too_new(found, limit):
    """The highest minimum in found when it is above limit, as text; else None."""
    highest = max(found, default=None)
    if highest is None or highest <= parse(limit):
        return None
    return '.'.join(str(part) for part in highest)


def limit_for(file, limit, optional):
    """The limit for file: that of the optional folder it is in, else the package's."""
    for folder, folder_limit in optional:
        if f'/{folder}/' in f'/{file.as_posix()}':
            return folder_limit
    return limit


def binaries(paths):
    for path in paths:
        for file in ([path] if path.is_file() else sorted(path.rglob('*'))):
            if not file.is_file() or file.is_symlink():
                continue
            with file.open('rb') as stream:
                magic = stream.read(8)
            if magic[:4] in MACH_MAGIC or magic == ARCHIVE_MAGIC:
                yield file


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('paths', type=Path, nargs='+', help='files or folders to read')
    parser.add_argument('--max', required=True, help='the highest minimum allowed, e.g. 12.0')
    parser.add_argument('--optional', nargs=2, action='append', default=[],
                        metavar=('FOLDER', 'MAX'),
                        help='a folder the app runs without, and its own highest minimum')
    parser.add_argument('--output', type=Path, help='write every file and its minimum as JSON')
    arguments = parser.parse_args()
    report, failures = {}, {}
    for binary in binaries(arguments.paths):
        listing = subprocess.run(['otool', '-l', str(binary)], capture_output=True, text=True,
                                 check=False).stdout
        found = minimums(listing)
        report[str(binary)] = '.'.join(str(part) for part in max(found)) if found else None
        newer = too_new(found, limit_for(binary, arguments.max, arguments.optional))
        if newer:
            failures[str(binary)] = newer
    if arguments.output:
        arguments.output.write_text(json.dumps(report, indent=1) + '\n')
    print(f'{len(report)} Mach-O files and static libraries read; '
          f'{len(failures)} need a macOS newer than allowed ({arguments.max})')
    for binary, newer in failures.items():
        print(f'  macOS {newer}: {binary}')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
