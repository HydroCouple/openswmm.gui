"""Check the packager of SWMMVis extensions: what it writes, and what it refuses.

Files are written to tests/output/component_package so that they can be looked at.
"""

import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "packaging/sdk/component_package.py"
OUTPUT = ROOT / "tests/output/component_package"
RELEASE = "https://github.com/example/tools/releases/download/v1.2.0"


class ComponentPackage(unittest.TestCase):
    def setUp(self):
        self.folder = OUTPUT / self._testMethodName
        shutil.rmtree(self.folder, ignore_errors=True)
        self.folder.mkdir(parents=True)
        self.metadata = {
            "id": "org.example.tools", "caption": "Tools", "version": "1.2.0", "vendor": "Example",
            "licenseType": "MIT",
            "builtAgainst": {"sdkApiVersion": "1.14", "qt": "6.9.3", "compilerAbi": "AppleClang-17-8",
                             "arch": "arm64"}}
        self.about = {"description": "Example tools."}
        (self.folder / "tools.so").write_bytes(b"library")
        (self.folder / "LICENSE").write_text("MIT\n")

    def tool(self, *arguments):
        return subprocess.run([sys.executable, str(TOOL), *map(str, arguments)],
                              capture_output=True, text=True)

    def pack(self, out="packages"):
        (self.folder / "plugin.json").write_text(json.dumps(self.metadata))
        (self.folder / "about.json").write_text(json.dumps(self.about))
        return self.tool("pack", "--metadata", self.folder / "plugin.json", "--about",
                         self.folder / "about.json", "--library", self.folder / "tools.so",
                         "--include", self.folder / "LICENSE", "--out", self.folder / out)

    def join(self, url=RELEASE):
        return self.tool("join", "--packages", self.folder / "packages", "--release-url", url,
                         "--out", self.folder / "dist")

    def test_one_manifest_for_two_processors(self):
        self.assertEqual(self.pack().returncode, 0)
        self.metadata["builtAgainst"]["arch"] = "x86_64"
        self.assertEqual(self.pack().returncode, 0)
        done = self.join()
        self.assertEqual(done.returncode, 0, done.stderr)
        manifest = json.loads(
            (self.folder / "dist/org.example.tools.hydrocouple-component.json").read_text())
        self.assertEqual((manifest["id"], manifest["version"], manifest["license"]),
                         ("org.example.tools", "1.2.0", "MIT"))
        [part] = manifest["parts"]
        self.assertEqual(part["compatibility"], {"swmmvisSdkApi": "1.14", "qt": "6.9.3"})
        self.assertEqual({a["arch"] for a in part["artifacts"]}, {"arm64", "x86_64"})
        for artifact in part["artifacts"]:
            self.assertEqual(artifact["toolchain"], "appleclang-17-8")
            name = artifact["url"].removeprefix(RELEASE + "/")
            data = (self.folder / "packages" / name).read_bytes()
            self.assertEqual((artifact["sha256"], artifact["size"]),
                             (hashlib.sha256(data).hexdigest(), len(data)))
            with zipfile.ZipFile(self.folder / "packages" / name) as archive:
                self.assertEqual(sorted(archive.namelist()),
                                 ["LICENSE", "hydrocouple-component.json", "tools.so"])
                inner = json.loads(archive.read("hydrocouple-component.json"))
                self.assertEqual(inner["parts"], [{"kind": "gui-extension"}])

    def test_the_same_input_gives_the_same_package(self):
        self.pack("one")
        self.pack("two")
        [one], [two] = ((self.folder / d).glob("*.zip") for d in ("one", "two"))
        self.assertEqual(one.read_bytes(), two.read_bytes())

    def test_refuses_a_tag_of_another_version(self):
        self.pack()
        done = self.join(RELEASE.replace("1.2.0", "1.3.0"))
        self.assertNotEqual(done.returncode, 0)
        self.assertIn("but the tag is v1.3.0", done.stderr)

    def test_refuses_platforms_that_disagree(self):
        self.pack()
        self.metadata["builtAgainst"].update(arch="x86_64", qt="6.10.0")
        self.pack()
        self.assertIn("differently", self.join().stderr)

    def test_refuses_a_build_without_a_license(self):
        del self.metadata["licenseType"]
        self.assertIn("no license", self.pack().stderr)

    def test_an_engine_extension_says_so(self):
        self.metadata["requiresEngineAbi"] = True
        self.pack()
        [piece] = (self.folder / "packages").glob("*.part.json")
        self.assertEqual(json.loads(piece.read_text())["part"]["compatibility"]["swmmvisEngineAbi"], "exact")


if __name__ == "__main__":
    unittest.main()
