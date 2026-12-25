"""Check the notarization script's decisions, with stand-ins for Apple's tools."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts" / "ci_notarize_dmg.sh"
WORK = ROOT / "build" / "ci_notarize_tests"

TOOL = """#!/usr/bin/env bash
echo "$(basename "$0") $*" >> "$CALLS"
if [ "$2" = submit ]; then cat "$ANSWER"; exit "$SUBMIT_EXIT"; fi
"""


@unittest.skipIf(os.name == "nt", "a macOS step; needs bash")
class NotarizeTest(unittest.TestCase):
    def run_script(self, status, submit_exit=0):
        work = WORK / self._testMethodName
        shutil.rmtree(work, ignore_errors=True)
        (work / "bin").mkdir(parents=True)
        for name in ("codesign", "xcrun", "spctl"):
            tool = work / "bin" / name
            tool.write_text(TOOL)
            tool.chmod(0o755)
        (work / "answer.json").write_text(json.dumps({"id": "abc-1", "status": status}))
        (work / "App.dmg").write_text("image")
        env = dict(os.environ, PATH=f"{work / 'bin'}{os.pathsep}{os.environ['PATH']}",
                   CALLS=str(work / "calls.txt"), ANSWER=str(work / "answer.json"),
                   SUBMIT_EXIT=str(submit_exit), APPLE_ID="a@example.com", TEAM_ID="TEAM",
                   APP_PASSWORD="hidden", CODESIGN_IDENTITY="Developer ID Application: A B (TEAM)")
        result = subprocess.run(["bash", str(SCRIPT), str(work / "App.dmg")], env=env, check=False,
                                capture_output=True, text=True)
        calls = (work / "calls.txt").read_text()
        self.assertNotIn("hidden", result.stdout + result.stderr)
        return result.returncode, calls

    def test_accepted_is_stapled_and_checked(self):
        code, calls = self.run_script("Accepted")
        self.assertEqual(code, 0)
        self.assertIn("codesign --sign Developer ID Application: A B (TEAM) --timestamp", calls)
        self.assertLess(calls.index("notarytool submit"), calls.index("stapler staple"))
        self.assertIn("spctl --assess", calls)

    def test_rejected_fails_and_fetches_the_log(self):
        # notarytool exits 0 for a rejected file.
        code, calls = self.run_script("Invalid")
        self.assertEqual(code, 1)
        self.assertIn("notarytool log abc-1", calls)
        self.assertNotIn("staple", calls)

    def test_failed_submission_fails(self):
        code, calls = self.run_script("", submit_exit=69)
        self.assertEqual(code, 1)
        self.assertNotIn("staple", calls)


if __name__ == "__main__":
    unittest.main()
