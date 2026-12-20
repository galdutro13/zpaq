"""Check the clean target in a disposable build tree."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class Build(unittest.TestCase):
    def test_clean_removes_local_arm_objects(self):
        source = Path(__file__).resolve().parents[2]
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            for name in ("Makefile", "tests/aarch64/targets.mk"):
                (work / name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source / name, work / name)
            local = work / "build/jit-a64/local"
            for variant in ("j1-n1", "j0-n1", "j1-n0"):
                obj = local / variant / "src/archive/add.o"
                obj.parent.mkdir(parents=True)
                obj.touch()
                (local / variant / "zpaq").touch()
            report = work / "build/jit-a64/results.csv"
            report.write_text("keep")
            env = {k: v for k, v in os.environ.items() if k not in
                   ("MAKEFLAGS", "MFLAGS", "MAKELEVEL", "MAKEOVERRIDES")}
            subprocess.run(["make", "clean"], cwd=work, env=env, check=True, capture_output=True)
            self.assertFalse(local.exists())
            self.assertEqual(report.read_text(), "keep")
