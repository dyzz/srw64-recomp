"""The place, size and scale of the ships' supersampled tiles (src/host/ship_tile.hpp)."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ShipTileTests(unittest.TestCase):
    def test_tile_arithmetic(self):
        compiler = shutil.which("clang++") or shutil.which("c++") or shutil.which("g++")
        if not compiler:
            self.skipTest("C++ compiler required")
        with tempfile.TemporaryDirectory() as folder:
            binary = Path(folder) / "ship-tile"
            subprocess.run([compiler, "-std=c++20", "-O1", "-UNDEBUG", "-Wall", "-Wextra", "-I", str(ROOT / "src/host"),
                            str(ROOT / "tests/native_ship_tile.cpp"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
