"""Run the production C++ dialogue loader on actual corpus without ROM or graphics."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import hashlib
import json
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class DialogueLayersTests(unittest.TestCase):
    def test_corpus_across_desktop_and_prepared_modes(self):
        compiler = shutil.which("c++") or shutil.which("clang++")
        includes = [Path(os.environ.get("SRW64_APP_JSON_INCLUDE_DIR", "build/recomp/upstream/RT64/src/contrib")),
                    ROOT / "build/dialogue-deps"]
        include = next((p for p in includes if (p / "json/json.hpp").is_file()), None)
        if not compiler or include is None:
            self.skipTest("C++ compiler and pinned RT64 json/json.hpp required")
        with tempfile.TemporaryDirectory() as folder:
            binary = Path(folder) / "dialogue-layers"
            subprocess.run([compiler, "-std=c++20", "-O1", "-Wall", "-Wextra",
                            "-I", str(ROOT / "src/native"), "-I", str(include),
                            str(ROOT / "tests/native_dialogue_layers.cpp"),
                            str(ROOT / "src/native/localization/catalog.cpp"), "-o", str(binary)], check=True)
            fixture = Path(folder) / "switch-fixture"
            subprocess.run([sys.executable, str(ROOT / "tools/recomp/debug/build_dialogue_layer_fixture.py"),
                            "--out", str(fixture), "--version", "0.5.4.1"], check=True)
            pack = fixture / "text/r900001"
            manifest = json.loads((pack / "text.json").read_text())
            for name, row in manifest["files"].items():
                data = (pack / name).read_bytes()
                self.assertEqual((len(data), hashlib.sha256(data).hexdigest()[:12]), (row["bytes"], row["hash"]))
            subprocess.run([str(binary), str(ROOT), str(Path(folder) / "fixtures"), str(fixture)], check=True)


if __name__ == "__main__":
    unittest.main()
