#!/usr/bin/env python3
"""Print the stack of tests that crashed in a ctest run.

ctest reports a crash as "***Exception: SegFault" and nothing more. This takes the crashed
tests from the run's log, asks ctest for each one's command, folder and environment, and runs
it again under gdb, which prints the stack and the loaded libraries at the fault.
"""
import argparse
import json
import os
import re
import subprocess
import sys

CRASHED = re.compile(r'Test +#\d+: (\S+) \.*\*\*\*Exception: SegFault')


def crashed(log, limit):
    """The first limit tests the ctest log reports as a segmentation fault, in order."""
    names = []
    for name in CRASHED.findall(log):
        if name not in names:
            names.append(name)
    return names[:limit]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', help='the build folder ctest ran in')
    parser.add_argument('log', help="the ctest run's output")
    parser.add_argument('--limit', type=int, default=6, help='how many tests to run again')
    arguments = parser.parse_args()
    with open(arguments.log, errors='replace') as stream:
        names = crashed(stream.read(), arguments.limit)
    for name in names:
        listing = json.loads(subprocess.check_output(
            ['ctest', '--test-dir', arguments.build, '-C', 'Release', '--show-only=json-v1',
             '-R', f'^{name}$'], text=True))
        test = listing['tests'][0]
        properties = {item['name']: item['value'] for item in test.get('properties', [])}
        environment = dict(os.environ)
        for pair in properties.get('ENVIRONMENT', []):
            key, _, value = pair.partition('=')
            environment[key] = value
        print(f'::group::{name}', flush=True)
        subprocess.run(['gdb', '-q', '-batch', '-ex', 'run', '-ex', 'bt 40',
                        '-ex', 'info sharedlibrary', '--args', *test['command']],
                       cwd=properties.get('WORKING_DIRECTORY'), env=environment,
                       timeout=300, check=False)
        print('::endgroup::', flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
