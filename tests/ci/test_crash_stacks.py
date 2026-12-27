"""Check which tests the crash-stack helper takes from a ctest log."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))

import ci_crash_stacks as stacks  # noqa: E402


LOG = """\
        Start 285: test_extensionviewevents
283/591 Test #285: test_extensionviewevents ................***Exception: SegFault  0.52 sec
284/591 Test #284: test_extensionlifecycle .................   Passed    0.73 sec
110/591 Test #111: test_profileplot_axis_edges .............***Failed    0.57 sec
317/591 Test #288: test_extensionmodelruns .................Subprocess aborted***Exception:  34.48 sec
285/591 Test #286: test_timeserieslayer ....................***Exception: SegFault  0.75 sec
The following tests FAILED:
\t285 - test_extensionviewevents (SEGFAULT)               gui
"""


class CrashStacksTest(unittest.TestCase):
    def test_takes_the_crashed_tests_in_order_once(self):
        # A failed assertion or a timeout has no stack worth printing; a crash has.
        self.assertEqual(stacks.crashed(LOG, 8),
                         ["test_extensionviewevents", "test_timeserieslayer"])

    def test_stops_at_the_limit(self):
        self.assertEqual(stacks.crashed(LOG, 1), ["test_extensionviewevents"])


if __name__ == "__main__":
    unittest.main()
