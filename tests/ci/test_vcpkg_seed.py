"""Exercise the vcpkg seed helper with real CMake and a stand-in for vcpkg's toolchain."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


HELPER = Path(__file__).resolve().parents[2] / "scripts/ci_vcpkg_seed.sh"

# Stands in for vcpkg's toolchain, which runs the manifest install while CMake reads it
# and stops the configure itself when the install fails. CMake may read a toolchain file
# more than once per configure; the global property makes each configure one attempt.
TOOLCHAIN = r'''
get_property(done GLOBAL PROPERTY FAKE_VCPKG_DONE)
if(done)
  return()
endif()
set_property(GLOBAL PROPERTY FAKE_VCPKG_DONE 1)
set(state "$ENV{EVIDENCE}/attempts")
set(attempt 0)
if(EXISTS "${state}")
  file(READ "${state}" attempt)
endif()
math(EXPR next "${attempt} + 1")
file(WRITE "${state}" "${next}")
string(REPLACE "," ";" outcomes "$ENV{OUTCOMES}")
list(GET outcomes ${attempt} outcome)
if(outcome STREQUAL "fail")
  message(FATAL_ERROR "vcpkg install failed. See logs for more information")
elseif(outcome STREQUAL "timeout")
  message("error: curl: (28) Operation timed out")
  message(FATAL_ERROR "vcpkg install failed. See logs for more information")
elseif(outcome MATCHES "^recovered:")
  message("curl: (22) The requested URL returned error: 503")
  string(REPLACE "recovered:" "" outcome "${outcome}")
endif()
set(VCPKG_TARGET_TRIPLET "${outcome}" CACHE STRING "" FORCE)
message(STATUS "Running vcpkg install - done")
'''

PROJECT = '''cmake_minimum_required(VERSION 3.24)
project(seed_fixture LANGUAGES NONE)
file(WRITE "${CMAKE_BINARY_DIR}/project-body-ran" "")
'''


class VcpkgSeedTest(unittest.TestCase):
    def run_seed(self, outcomes, expected="x64-linux"):
        # Keep local evidence under the ignored build tree, as test_configure_retry does.
        base = HELPER.parent.parent / "build/ci_vcpkg_seed_tests"
        base.mkdir(parents=True, exist_ok=True)
        root = Path(tempfile.mkdtemp(dir=base))
        bin_dir = root / "bin"
        bin_dir.mkdir()
        sleep = bin_dir / "sleep"
        sleep.write_text('#!/usr/bin/env bash\nprintf "%s\\n" "$1" >> "$EVIDENCE/delays"\n')
        sleep.chmod(0o755)
        source = root / "source"
        source.mkdir()
        (source / "CMakeLists.txt").write_text(PROJECT)
        (root / "toolchain.cmake").write_text(TOOLCHAIN)
        build = root / "build"
        env = dict(os.environ, EVIDENCE=str(root), OUTCOMES=",".join(outcomes),
                   RUNNER_TEMP=str(root), PATH=str(bin_dir) + os.pathsep + os.environ["PATH"])
        command = ["cmake", "-S", str(source), "-B", str(build),
                   f"-DCMAKE_TOOLCHAIN_FILE={root / 'toolchain.cmake'}"]
        result = subprocess.run(["bash", str(HELPER), expected, *command],
                                text=True, capture_output=True, env=env)
        (root / "output.log").write_text(result.stdout + result.stderr)
        self.assertFalse((build / "project-body-ran").exists(), "the configure went past the install")
        self.assertEqual(list(root.glob("vcpkg-seed.*")), [], "the helper left its stop file behind")
        delays = (root / "delays").read_text().splitlines() if (root / "delays").exists() else []
        return result, int((root / "attempts").read_text()), delays

    def test_install_stops_before_the_project_configures(self):
        result, attempts, delays = self.run_seed(["x64-linux"])
        self.assertEqual((result.returncode, attempts, delays), (0, 1, []))
        self.assertIn("vcpkg installed the manifest for x64-linux", result.stdout)

    def test_failed_install_fails(self):
        result, attempts, delays = self.run_seed(["fail"])
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual((attempts, delays), (1, []))
        self.assertIn("::error::", result.stdout)

    def test_install_for_another_triplet_fails(self):
        result, attempts, _ = self.run_seed(["arm64-osx"])
        self.assertEqual((result.returncode, attempts), (1, 1))
        self.assertIn("x64-linux", result.stdout)
        self.assertIn("arm64-osx", result.stdout)

    def test_transient_download_failure_retries(self):
        result, attempts, delays = self.run_seed(["timeout", "x64-linux"])
        self.assertEqual((result.returncode, attempts, delays), (0, 2, ["20"]))

    def test_recovered_download_in_a_finished_install_is_not_retried(self):
        result, attempts, delays = self.run_seed(["recovered:x64-linux"])
        self.assertEqual((result.returncode, attempts, delays), (0, 1, []))


if __name__ == "__main__":
    unittest.main()
