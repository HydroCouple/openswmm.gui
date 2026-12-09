"""@file test_automation_dependency.py
@brief Configure the actual SWMMVis Automation dependency helper without Qt, downloads or GUI builds.
@details SWMMVIS_BUNDLE_PYTHON_PLUGIN is AUTO (bundle when SWMMVIS_OPENSWMM_WHEEL is set or the
wheel can be built from the engine checkout), ON (require the plugin) or OFF. The wheel builds use
a fake engine checkout and a fake Python that log every call. Each case retains its fake SDK,
engine, Python, plugin source, Git history and configure log under build/ci-automation for review.
@copyright Copyright (c) 2026 Caleb Buahin. All rights reserved.
@license GPL-3.0-or-later
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys
import unittest
import uuid


ROOT = pathlib.Path(__file__).resolve().parents[2]
HELPER = ROOT / "cmake/FetchSwmmvisAutomation.cmake"
# The plugin's cmake/RuntimePins.cmake: one PySide6 version, as at 403ae67, or a list of them.
PINS_QT_693 = 'set(SWMMVIS_BASE_PYTHON_VERSION "3.13")\nset(SWMMVIS_PYSIDE6_VERSION "6.9.3")\n'
PINS_QT_LIST = 'set(SWMMVIS_BASE_PYTHON_VERSION "3.13")\nset(SWMMVIS_PYSIDE6_VERSIONS 6.9.3 6.11.1)\n'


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

    def command(self, arguments, cwd=None, env=None):
        """@brief Run a bounded command and retain its combined output."""
        result = subprocess.run(arguments, cwd=cwd, env=env, text=True, encoding="utf-8",
                                errors="replace", stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=90)
        with (self.case / "commands.log").open("a", encoding="utf-8") as log:
            log.write(repr(arguments) + "\n" + result.stdout + "\n")
        return result

    def configure(self, *options, sdk=True, env=None):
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
        result = self.command(["cmake", "-S", str(self.source), "-B", str(self.build), *options],
                              env=env)
        with (self.case / "configure.log").open("a", encoding="utf-8") as log:
            log.write(result.stdout)
        return result

    def fake_engine(self, script=True):
        """@brief Create an engine checkout with an install and, optionally, the wheel script.

        The script writes a stamped wheel into its output folder and logs its folder and the
        environment the helper gave it; a file named fail beside it makes it exit with 3.
        """
        checkout = self.case / "engine"
        install = checkout / "install/Fixture"
        (install / "share/openswmm").mkdir(parents=True)
        (install / "share/openswmm/engine-abi.json").write_text('{"abiTag": "fixture-1"}',
                                                                encoding="utf-8")
        if script:
            scripts = checkout / "python/scripts"
            scripts.mkdir(parents=True)
            (scripts / "build_external_engine_wheel.py").write_text(
                "import json, os, pathlib, sys\n"
                f"CALLS = {str(self.case / 'script-calls.jsonl')!r}\n"
                "out = pathlib.Path(sys.argv[1])\n"
                "with open(CALLS, 'a', encoding='utf-8') as log:\n"
                "    log.write(json.dumps({'out': str(out),\n"
                "        'prefix': os.environ.get('OPENSWMM_ENGINE_INSTALL_PREFIX'),\n"
                "        'vcpkg': os.environ.get('VCPKG_ROOT')}) + '\\n')\n"
                "if (pathlib.Path(__file__).parent / 'fail').exists():\n"
                "    sys.exit(3)\n"
                "out.mkdir(parents=True, exist_ok=True)\n"
                "wheel = out / 'openswmm-6.0.0a4+abi.fixture-cp313-cp313-fixture.whl'\n"
                "wheel.write_bytes(b'wheel')\n"
                "print(wheel)\n", encoding="utf-8")
        return install

    def fake_python(self, version="3.13"):
        """@brief Create a Python that reports version, makes venvs of itself and logs each call.

        pip installs nothing; any other call runs the named script with the real interpreter.
        """
        folder = self.case / "python"
        folder.mkdir()
        python = folder / "python"
        python.write_text(
            f"#!{sys.executable}\n"
            "import json, pathlib, runpy, shutil, sys\n"
            f"CALLS = {str(self.case / 'python-calls.jsonl')!r}\n"
            "args = sys.argv[1:]\n"
            "with open(CALLS, 'a', encoding='utf-8') as log:\n"
            "    log.write(json.dumps({'python': sys.argv[0], 'args': args}) + '\\n')\n"
            "if args[:1] == ['-c']:\n"
            f"    print({version!r})\n"
            "elif args[:2] == ['-m', 'venv']:\n"
            "    bin_dir = pathlib.Path(args[-1]) / 'bin'\n"
            "    bin_dir.mkdir(parents=True, exist_ok=True)\n"
            "    shutil.copy2(__file__, bin_dir / 'python')\n"
            "elif args[:2] != ['-m', 'pip']:\n"
            "    sys.argv = args\n"
            "    runpy.run_path(args[0], run_name='__main__')\n", encoding="utf-8")
        python.chmod(0o755)
        return python

    def calls(self, name):
        """@brief The JSON lines a fake wrote, or none."""
        path = self.case / name
        if not path.exists():
            return []
        return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines()]

    def plugin_source(self, name, marker="local", pins=None):
        """@brief Create a fake plugin project with the required loadable module target.

        pins, when given, is the text of the plugin's cmake/RuntimePins.cmake.
        """
        source = self.case / name
        source.mkdir()
        if pins is not None:
            (source / "cmake").mkdir()
            (source / "cmake/RuntimePins.cmake").write_text(pins, encoding="utf-8")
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

    def wheel_build_options(self, install, python, source, qt="6.9.3"):
        """@brief The options of a configure that builds the wheel from the fake engine."""
        return [f"-DOPENSWMMENGINE_INSTALL_DIR={install}",
                f"-DSWMMVIS_OPENSWMM_WHEEL_PYTHON={python}",
                f"-DSWMMVIS_AUTOMATION_SOURCE_DIR={source}", f"-DQt6_VERSION={qt}"]

    @unittest.skipIf(os.name == "nt", "the fake Python is a POSIX script")
    def test_auto_builds_the_wheel_from_the_engine_checkout(self):
        """@brief AUTO without a wheel builds one with the engine's script, in a venv, without vcpkg."""
        install = self.fake_engine()
        python = self.fake_python()
        source = self.plugin_source("p", pins=PINS_QT_693)
        env = dict(os.environ, VCPKG_ROOT=str(self.case / "vcpkg"))
        result = self.configure(*self.wheel_build_options(install, python, source), env=env)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual((self.build / "target-kind.txt").read_text(), "MODULE_LIBRARY")
        wheel = pathlib.Path((self.build / "selected-wheel.txt").read_text())
        self.assertEqual(wheel.parent, self.build / "openswmm-wheel/wheelhouse")
        self.assertTrue(wheel.is_file(), wheel)
        self.assertIn("+abi.", wheel.name)

        script = self.calls("script-calls.jsonl")
        self.assertEqual(len(script), 1)
        self.assertEqual(pathlib.Path(script[0]["prefix"]), install)
        self.assertIsNone(script[0]["vcpkg"], "the bindings must not load the vcpkg toolchain")
        calls = self.calls("python-calls.jsonl")
        pip = [c["args"] for c in calls if c["args"][:2] == ["-m", "pip"]]
        self.assertEqual(len(pip), 1)
        for requirement in ("scikit-build-core>=0.11", "cython>=3.0.12", "numpy==2.5.5",
                            "cmake>=4.3"):
            self.assertIn(requirement, pip[0])
        runs = [c for c in calls if c["args"] and c["args"][0].endswith("build_external_engine_wheel.py")]
        self.assertEqual(len(runs), 1)
        self.assertEqual(pathlib.Path(runs[0]["python"]), self.build / "openswmm-wheel/venv/bin/python")

    @unittest.skipIf(os.name == "nt", "the fake Python is a POSIX script")
    def test_built_wheel_is_reused_until_the_engine_changes(self):
        """@brief Reconfiguring reuses the wheel; a reinstalled engine builds it again."""
        install = self.fake_engine()
        options = self.wheel_build_options(install, self.fake_python(),
                                           self.plugin_source("p", pins=PINS_QT_693))
        for _ in range(2):
            result = self.configure(*options)
            self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(len(self.calls("script-calls.jsonl")), 1)
        (install / "share/openswmm/engine-abi.json").write_text('{"abiTag": "fixture-2"}',
                                                                encoding="utf-8")
        result = self.configure(*options)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(len(self.calls("script-calls.jsonl")), 2)
        self.assertTrue(pathlib.Path((self.build / "selected-wheel.txt").read_text()).is_file())

    def test_auto_skips_without_the_engine_bindings(self):
        """@brief An engine checkout without the wheel script bundles nothing and says why."""
        install = self.fake_engine(script=False)
        result = self.configure(f"-DOPENSWMMENGINE_INSTALL_DIR={install}",
                                f"-DSWMMVIS_AUTOMATION_SOURCE_DIR={self.case / 'missing'}",
                                sdk=False)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("SWMMVis Automation: not bundled", result.stdout)
        self.assertIn("build_external_engine_wheel.py", result.stdout)
        self.assertEqual((self.build / "target-kind.txt").read_text(), "absent")
        self.assertFalse((self.build / "_deps").exists())

    @unittest.skipIf(os.name == "nt", "the fake Python is a POSIX script")
    def test_auto_skips_on_a_qt_its_pyside6_is_not_pinned_for(self):
        """@brief A Qt the plugin has no PySide6 for bundles nothing, before any wheel build."""
        python = self.fake_python()
        result = self.configure(*self.wheel_build_options(
            self.fake_engine(), python, self.plugin_source("p", pins=PINS_QT_693), qt="6.11.1"))
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("SWMMVis Automation: not bundled", result.stdout)
        self.assertIn("Qt 6.11.1", result.stdout)
        self.assertEqual((self.build / "target-kind.txt").read_text(), "absent")
        self.assertEqual(self.calls("python-calls.jsonl"), [])

    @unittest.skipIf(os.name == "nt", "the fake Python is a POSIX script")
    def test_pyside6_pins_for_several_qt_versions(self):
        """@brief A plugin that pins PySide6 for several Qt versions bundles on any of them."""
        result = self.configure(*self.wheel_build_options(
            self.fake_engine(), self.fake_python(), self.plugin_source("p", pins=PINS_QT_LIST),
            qt="6.11.1"))
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual((self.build / "target-kind.txt").read_text(), "MODULE_LIBRARY")

    @unittest.skipIf(os.name == "nt", "the fake Python is a POSIX script")
    def test_auto_skips_without_the_runtime_python(self):
        """@brief A Python other than the runtime's version bundles nothing and says why."""
        result = self.configure(*self.wheel_build_options(
            self.fake_engine(), self.fake_python("3.12"), self.plugin_source("p", pins=PINS_QT_693)))
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("SWMMVis Automation: not bundled", result.stdout)
        self.assertIn("Python 3.13", result.stdout)
        self.assertEqual((self.build / "target-kind.txt").read_text(), "absent")
        self.assertEqual(self.calls("script-calls.jsonl"), [])

    @unittest.skipIf(os.name == "nt", "the fake Python is a POSIX script")
    def test_failed_wheel_build_stops_the_configure(self):
        """@brief A wheel build that fails stops the configure and names its log, under AUTO too."""
        install = self.fake_engine()
        (install.parents[1] / "python/scripts/fail").touch()
        result = self.configure(*self.wheel_build_options(
            install, self.fake_python(), self.plugin_source("p", pins=PINS_QT_693)))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("openswmm-wheel/wheel.log", result.stdout.replace("\\", "/"))
        self.assertFalse((self.build / "openswmm-wheel/key.txt").exists())

    def test_on_fails_when_the_wheel_cannot_be_built(self):
        """@brief ON without a wheel or an engine to build it from fails, so no installer lacks it."""
        result = self.configure("-DSWMMVIS_BUNDLE_PYTHON_PLUGIN=ON",
                                f"-DSWMMVIS_AUTOMATION_SOURCE_DIR={self.plugin_source('p')}")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("openswmm wheel cannot be built", result.stdout)
        self.assertFalse((self.build / "_deps").exists())

    @unittest.skipIf(os.name == "nt", "the fake Python is a POSIX script")
    def test_on_fails_on_a_qt_its_pyside6_is_not_pinned_for(self):
        """@brief ON on a Qt the plugin has no PySide6 for fails and names the two versions."""
        result = self.configure("-DSWMMVIS_BUNDLE_PYTHON_PLUGIN=ON", *self.wheel_build_options(
            self.fake_engine(), self.fake_python(), self.plugin_source("p", pins=PINS_QT_693),
            qt="6.11.1"))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Qt 6.9.3", result.stdout)
        self.assertIn("Qt 6.11.1", result.stdout)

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
