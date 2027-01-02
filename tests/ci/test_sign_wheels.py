"""Check that signing inside a wheel leaves a consistent wheel, with a stand-in for codesign."""

import os
from pathlib import Path
import shutil
import sys
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "cmake"))

import sign_wheels  # noqa: E402

WORK = ROOT / "build" / "ci_sign_wheels_tests"
CODE = bytes.fromhex("cffaedfe") + b"code"


def fake_codesign(command, check):
    with open(command[-1], "ab") as file:
        file.write(b"+signed")


class SignWheelsTest(unittest.TestCase):
    def make(self, name, files):
        WORK.mkdir(parents=True, exist_ok=True)
        wheel = WORK / name
        with zipfile.ZipFile(wheel, "w", zipfile.ZIP_DEFLATED) as archive:
            for path, data in files.items():
                archive.writestr(path, data)
        return wheel

    def setUp(self):
        shutil.rmtree(WORK, ignore_errors=True)

    def test_signs_code_and_updates_record(self):
        record = "a/_x.so,sha256=old,8\na/b.py,sha256=keep,1\na-1.dist-info/RECORD,,\n"
        wheel = self.make("a-1-py3-none-any.whl",
                          {"a/_x.so": CODE, "a/b.py": "1", "a-1.dist-info/RECORD": record})
        with mock.patch("subprocess.run", fake_codesign):
            self.assertEqual(sign_wheels.sign_wheel(wheel, "ID", ["--timestamp"]), 1)
        with zipfile.ZipFile(wheel) as archive:
            self.assertEqual(archive.read("a/_x.so"), CODE + b"+signed")
            lines = archive.read("a-1.dist-info/RECORD").decode().splitlines()
        self.assertRegex(lines[0], r"^a/_x\.so,sha256=[\w-]{43},15$")
        self.assertEqual(lines[1:], record.splitlines()[1:])
        self.assertEqual(os.listdir(WORK), [wheel.name])

    def test_leaves_a_pure_wheel_untouched(self):
        wheel = self.make("b-1-py3-none-any.whl", {"b.py": "1"})
        before = wheel.read_bytes()
        self.assertEqual(sign_wheels.sign_wheel(wheel, "ID", []), 0)
        self.assertEqual(wheel.read_bytes(), before)


if __name__ == "__main__":
    unittest.main()
