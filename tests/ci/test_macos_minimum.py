"""Check the reader of a Mach-O file's minimum macOS against `otool -l` listings."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))

import check_macos_minimum as check  # noqa: E402


# What `otool -l` prints for a file built for macOS 12 or later (the modern load command).
BUILD_VERSION = """\
Load command 10
      cmd LC_BUILD_VERSION
  cmdsize 32
 platform 1
    minos 12.0
      sdk 15.2
   ntools 1
     tool 3
  version 1115.7.3
Load command 11
      cmd LC_SOURCE_VERSION
  cmdsize 16
  version 0.0
"""

# The load command older tools wrote; its `version` line is the minimum.
VERSION_MIN = """\
Load command 8
      cmd LC_VERSION_MIN_MACOSX
  cmdsize 16
  version 10.13
      sdk 10.15
Load command 9
      cmd LC_SOURCE_VERSION
  cmdsize 16
  version 7.1
"""


class MacosMinimumTest(unittest.TestCase):
    def test_reads_the_minimum_of_either_load_command(self):
        self.assertEqual(check.minimums(BUILD_VERSION), [(12, 0)])
        self.assertEqual(check.minimums(VERSION_MIN), [(10, 13)])

    def test_reads_every_slice_and_archive_member(self):
        # A universal file or a static library lists one command per slice or member.
        newer = BUILD_VERSION.replace("minos 12.0", "minos 15.0")
        self.assertEqual(check.minimums(BUILD_VERSION + newer), [(12, 0), (15, 0)])

    def test_other_version_lines_are_not_minimums(self):
        # LC_SOURCE_VERSION and the tool's own version also print `version`.
        self.assertEqual(check.minimums("      cmd LC_SOURCE_VERSION\n  version 27.3\n"), [])

    def test_a_file_is_too_new_only_above_the_limit(self):
        self.assertEqual(check.too_new([(11, 0), (12, 0)], "12.0"), None)
        self.assertEqual(check.too_new([(12, 0), (14, 0)], "12.0"), "14.0")
        self.assertEqual(check.too_new([(12, 3)], "12.0"), "12.3")
        self.assertEqual(check.too_new([], "12.0"), None)

    def test_an_optional_folder_has_its_own_limit(self):
        optional = [("Frameworks/OpenSWMMMetal", "15.0")]
        inside = Path("dist/SWMMVis.app/Contents/Frameworks/OpenSWMMMetal/lib/libLLVM.dylib")
        self.assertEqual(check.limit_for(inside, "14.0", optional), "15.0")
        for outside in ("dist/SWMMVis.app/Contents/Frameworks/libomp.dylib",
                        "dist/SWMMVis.app/Contents/Frameworks/OpenSWMMMetalOther/lib.dylib"):
            self.assertEqual(check.limit_for(Path(outside), "14.0", optional), "14.0")


if __name__ == "__main__":
    unittest.main()
