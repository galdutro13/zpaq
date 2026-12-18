"""Shared CLI harness. No shell expansion or inherited paths to user data."""
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from support.reference import REVISION, TARGET

FIXTURES = Path(__file__).resolve().parents[1] / "fixtures"
REFERENCE = TARGET / "zpaq"
STAMP = 1577836800
DATE = "2020-01-02"
CAPTURE = os.environ["ZPAQ_CAPTURE"] == "1"


def stable(text):
    text = re.sub(r"(?m)(^zpaq v7\.15 journaling archiver, compiled )[^\n]+", r"\1<date>", text)
    text = re.sub(r"(\d+\.\d{2}% )\d+:\d{2}:\d{2} ", r"\1<eta> ", text)
    text = re.sub(r"(?m)^\d+\.\d{3} seconds ", "<time> seconds ", text)
    text = re.sub(r"\(default: 0 = \d+ cores\)", "(default: 0 = <cpu> cores)", text)
    return re.sub(r"(?m)^(  -until )\d{4}-\d\d-\d\d \d\d:\d\d:\d\d ", r"\1<now> ", text)


def stamp(path, when=STAMP, mode=0o644):
    path.chmod(mode)
    os.utime(path, (when, when))
    return path


class ArchiveCase(unittest.TestCase):
    binary = Path(os.environ["ZPAQ_TEST_BINARY"])

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="zpaq-test-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def put(self, name, content=b"first\n", when=STAMP, mode=0o644):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
        return stamp(path, when, mode)

    def call(self, *argv, code=0, binary=None):
        result = subprocess.run([binary or self.binary, *argv], cwd=self.root,
                                capture_output=True, timeout=90, env=dict(os.environ, LC_ALL="C", TZ="UTC"))
        self.assertEqual(result.returncode, code, (argv, result.stdout[-1500:], result.stderr[-1500:]))
        return result

    def golden(self, name, *argv, code=0):
        result = self.call(*argv, code=code)
        record = dict(revision=REVISION, args=list(argv), exit=result.returncode,
                      stdout=stable(result.stdout.decode()), stderr=stable(result.stderr.decode()))
        path = FIXTURES / (name + ".json")
        if CAPTURE:
            with path.open("x") as out:
                json.dump(record, out, indent=2, ensure_ascii=False)
                out.write("\n")
        self.assertEqual(json.loads(path.read_text()), record)
        return result

    def golden_bytes(self, name, data):
        path = FIXTURES / (name + ".zpaq")
        if CAPTURE:
            with path.open("xb") as out:
                out.write(data)
        self.assertEqual(path.read_bytes(), data)

    def assert_file(self, name, data, when=STAMP, mode=0o644):
        path = self.root / name
        self.assertEqual(path.read_bytes(), data)
        self.assertEqual(int(path.stat().st_mtime), when)
        self.assertEqual(path.stat().st_mode & 0o777, mode)

    def snapshot(self):
        return {p.relative_to(self.root): (p.stat().st_mode, p.stat().st_mtime_ns,
                                          p.read_bytes() if p.is_file() else None)
                for p in self.root.rglob("*")}
