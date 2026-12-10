"""@file test_automation_dependency.py
@brief Configure the actual SWMMVis Automation dependency helper without Qt, downloads or GUI builds.
@details SWMMVIS_BUNDLE_PYTHON_PLUGIN is AUTO (bundle when SWMMVIS_OPENSWMM_WHEEL is set), ON
(require the wheel) or OFF. Each case retains its fake SDK, plugin source, Git history and
configure log under build/ci-automation for review.
@copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
@license GPL-3.0-or-later
"""
import pathlib
import shutil
import subprocess
import unittest
import uuid


ROOT = pathlib.Path(__file__).resolve().parents[2]
HELPER = ROOT / "cmake/FetchSwmmvisAutomation.cmake"


@unittest.skipUnless(shutil.which("cmake") and shutil.which("git"), "CMake and Git are required")
class AutomationDependencyTest(unittest.TestCase):
    """@brief Exercise the bundling option and checkout selection using real CMake/FetchContent."""

    def setUp(self):
        """@brief Create a unique retained case directory, never a temporary folder."""
        # Keep MSBuild TryCompile tracking paths below MAX_PATH on CI.
        self.case = ROOT / "build/ci-automation" / uuid.uuid4().hex[:12]
        self.source = self.case / "s"
        self.build = self.case / "b"
        self.source.mkdir(parents=True)
        (self.case / "case.txt").write_text(self._testMethodName + "\n", encoding="utf-8")
        self.wheel = self.case / "openswmm-6.0.0-cp313-cp313-fixture.whl"
        self.wheel.write_bytes(b"fixture")

    def command(self, arguments, cwd=None):
        """@brief Run a bounded command and retain its combined output."""
        result = subprocess.run(arguments, cwd=cwd, text=True, encoding="utf-8",
                                errors="replace", stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=90)
        with (self.case / "commands.log").open("a", encoding="utf-8") as log:
            log.write(repr(arguments) + "\n" + result.stdout + "\n")
        return result

    def configure(self, *options, sdk=True):
        """@brief Include the production helper in a minimal, otherwise independent project."""
        sdk_setup = """
add_library(fake_sdk INTERFACE)
add_library(OpenSWMMVis::Sdk ALIAS fake_sdk)
function(openswmmvis_add_extension target)
endfunction()
set(OpenSWMMVisSdk_MANIFEST "${CMAKE_BINARY_DIR}/manifest.json")
file(WRITE "${OpenSWMMVisSdk_MANIFEST}" "{}")
""" if sdk else ""
        (self.source / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.21)\nproject(AutomationFetchContract LANGUAGES CXX)\n'
            + sdk_setup + f'include("{HELPER.as_posix()}")\n'
            + 'if(TARGET swmmvis_python)\n'
              '  get_target_property(kind swmmvis_python TYPE)\n'
              '  file(WRITE "${CMAKE_BINARY_DIR}/target-kind.txt" "${kind}")\n'
              'else()\n  file(WRITE "${CMAKE_BINARY_DIR}/target-kind.txt" "absent")\nendif()\n',
            encoding="utf-8")
        result = self.command(["cmake", "-S", str(self.source), "-B", str(self.build), *options])
        (self.case / "configure.log").write_text(result.stdout, encoding="utf-8")
        return result

    def plugin_source(self, name, marker="local"):
        """@brief Create a fake plugin project with the required loadable module target."""
        source = self.case / name
        source.mkdir()
        (source / "plugin.cpp").write_text('extern "C" int fixture_python() { return 1; }\n',
                                           encoding="utf-8")
        (source / "marker.txt").write_text(marker, encoding="utf-8")
        (source / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.21)\nproject(FakeAutomation LANGUAGES CXX)\n'
            'add_library(swmmvis_python MODULE plugin.cpp)\n'
            'file(READ "${CMAKE_CURRENT_SOURCE_DIR}/marker.txt" marker)\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/selected-marker.txt" "${marker}")\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/selected-source.txt" "${CMAKE_CURRENT_SOURCE_DIR}")\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/selected-wheel.txt" "${SWMMVIS_OPENSWMM_WHEEL}")\n',
            encoding="utf-8")
        return source

    def test_auto_without_wheel_skips(self):
        """@brief The default, AUTO, bundles nothing without a wheel, and needs no SDK or checkout."""
        result = self.configure(f"-DSWMMVIS_AUTOMATION_SOURCE_DIR={self.case / 'missing'}",
                                sdk=False)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("SWMMVis Automation: not bundled", result.stdout)
        self.assertEqual((self.build / "target-kind.txt").read_text(), "absent")
        self.assertFalse((self.build / "_deps").exists())
        cache = (self.build / "CMakeCache.txt").read_text()
        self.assertIn("SWMMVIS_BUNDLE_PYTHON_PLUGIN:STRING=AUTO", cache)

    def test_auto_with_wheel_bundles(self):
        """@brief AUTO with a wheel builds the plugin from the explicit checkout, which sees it."""
        source = self.plugin_source("local-automation")
        result = self.configure(f"-DSWMMVIS_OPENSWMM_WHEEL={self.wheel}",
                                f"-DSWMMVIS_AUTOMATION_SOURCE_DIR={source}")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual((self.build / "target-kind.txt").read_text(), "MODULE_LIBRARY")
        self.assertEqual(pathlib.Path((self.build / "selected-source.txt").read_text()), source)
        self.assertEqual(pathlib.Path((self.build / "selected-wheel.txt").read_text()), self.wheel)

    def test_on_requires_the_wheel(self):
        """@brief ON without a wheel fails instead of shipping an installer without the plugin."""
        result = self.configure("-DSWMMVIS_BUNDLE_PYTHON_PLUGIN=ON",
                                f"-DSWMMVIS_AUTOMATION_SOURCE_DIR={self.plugin_source('p')}")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("SWMMVIS_OPENSWMM_WHEEL names no file", result.stdout)
        self.assertFalse((self.build / "_deps").exists())

    def test_missing_wheel_file_fails(self):
        """@brief A mistyped wheel path fails, under AUTO as well."""
        result = self.configure(f"-DSWMMVIS_OPENSWMM_WHEEL={self.case / 'missing.whl'}",
                                f"-DSWMMVIS_AUTOMATION_SOURCE_DIR={self.plugin_source('p')}")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("SWMMVIS_OPENSWMM_WHEEL names no file", result.stdout)

    def test_off_ignores_the_wheel(self):
        """@brief OFF bundles nothing even with a wheel, and validates no SDK or checkout."""
        result = self.configure("-DSWMMVIS_BUNDLE_PYTHON_PLUGIN=OFF",
                                f"-DSWMMVIS_OPENSWMM_WHEEL={self.wheel}",
                                f"-DSWMMVIS_AUTOMATION_SOURCE_DIR={self.case / 'missing'}",
                                sdk=False)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual((self.build / "target-kind.txt").read_text(), "absent")
        self.assertFalse((self.build / "_deps").exists())

    def test_bad_explicit_checkout_fails(self):
        """@brief A mistyped explicit checkout fails instead of silently fetching another source."""
        result = self.configure(f"-DSWMMVIS_OPENSWMM_WHEEL={self.wheel}",
                                f"-DSWMMVIS_AUTOMATION_SOURCE_DIR={self.case / 'missing'}")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("checkout has no CMakeLists.txt", result.stdout)
        self.assertFalse((self.build / "_deps").exists())

    def test_git_fallback_uses_pinned_commit(self):
        """@brief With no sibling, a local Git URL checks out the pin rather than its newer tip."""
        source = self.plugin_source("upstream-automation", "pinned")
        git = ["git", "-c", "user.name=Automation build test", "-c",
               "user.email=test@example.invalid", "-c", "commit.gpgsign=false",
               "-c", "core.hooksPath=" + str(self.case / "empty-hooks")]
        for args in (["init", "-q"], ["add", "CMakeLists.txt", "plugin.cpp", "marker.txt"],
                     ["commit", "-qm", "Pinned fixture"]):
            result = self.command(git + args, cwd=source)
            self.assertEqual(result.returncode, 0, result.stdout)
        revision = self.command(git + ["rev-parse", "HEAD"], cwd=source).stdout.strip()
        (source / "marker.txt").write_text("newer-tip", encoding="utf-8")
        result = self.command(git + ["commit", "-qam", "Newer fixture"], cwd=source)
        self.assertEqual(result.returncode, 0, result.stdout)
        result = self.configure(f"-DSWMMVIS_OPENSWMM_WHEEL={self.wheel}",
                                f"-DSWMMVIS_AUTOMATION_GIT_REPOSITORY={source.as_uri()}",
                                f"-DSWMMVIS_AUTOMATION_GIT_TAG={revision}")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual((self.build / "selected-marker.txt").read_text(), "pinned")
        self.assertEqual((self.build / "target-kind.txt").read_text(), "MODULE_LIBRARY")


if __name__ == "__main__":
    unittest.main()
