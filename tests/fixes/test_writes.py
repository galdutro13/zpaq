"""Use a per-child file size limit to exercise real I/O failures."""
import os
import random
import signal
import subprocess
import unittest
from support.case import ArchiveCase
from support.normalization import STAMP

if os.name == "posix":
    import resource


@unittest.skipUnless(os.name == "posix", "POSIX process limits")
class Writes(ArchiveCase):
    def limited(self, *args, limit=8192, expected=2):
        def restrict():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))
        # This process also limits any profile files written at exit. Keep
        # truncated profiles out of the coverage merge for the other tests.
        env = dict(os.environ, LLVM_PROFILE_FILE=os.devnull)
        r = subprocess.run([self.binary, *args], cwd=self.root, capture_output=True,
                           timeout=30, preexec_fn=restrict, env=env)
        self.assertEqual(r.returncode, expected, (args, r.stderr[-500:]))
        self.assertNotIn(b"all OK", r.stderr)

    def test_archive_writer_failure_rolls_back(self):
        self.put("old")
        self.put("large", random.Random(5).randbytes(2300000))
        self.call("a", "local", "old", "-m00")
        saved = (self.root / "local.zpaq").read_bytes()
        for t in ("-t1", "-t4"):
            for method in ("-m00", "-ms0"):
                self.limited("a", "fresh", "large", method, t)
                self.assertFalse((self.root / "fresh.zpaq").exists())
            self.limited("a", "local", "large", "-m00", t)
            self.assertEqual(saved, (self.root / "local.zpaq").read_bytes())
            self.call("x", "local", "-test")
        self.call("a", "remote?", "old", "-index", "idx", "-m00")
        index = (self.root / "idx").read_bytes()
        self.limited("a", "remote?", "large", "-index", "idx", "-m00")
        self.assertEqual(index, (self.root / "idx").read_bytes())
        self.assertFalse((self.root / "remote2.zpaq").exists())
        self.call("a", "remote?", "large", "-index", "idx", "-m00")
        self.call("x", "remote?", "-to", "restored")
        self.assert_file("restored/large", (self.root / "large").read_bytes())

    def test_archive_index_close_failure(self):
        for i in range(4):
            self.put(f"doc{i}")
            self.call("a", "remote?", f"doc{i}", "-index", "idx", "-m00")
        previous = (self.root / "idx").read_bytes()
        self.put("extra")
        self.limited("a", "remote?", "extra", "-index", "idx", "-m00", limit=len(previous)+1)
        self.assertEqual((self.root / "idx").read_bytes(), previous)
        self.assertFalse((self.root / "remote5.zpaq").exists())
        self.call("a", "remote?", "extra", "-index", "idx", "-m00")
        self.call("x", "remote?", "-test")

    def test_extract_failure_is_incomplete(self):
        self.put("doc", b"x" * 131072, mode=0o600)
        self.put("small", b"x" * 400, mode=0o600)
        self.put("obstacle")
        for method in ("00", "s0"):
            self.call("a", method, "doc", "small", "-m" + method)
            for name, limit in (("doc", 8192), ("small", 10)):
                out = method + name
                self.limited("x", method, name, "-to", out, limit=limit, expected=1)
                self.assertLessEqual((self.root / out).stat().st_size, limit)
                self.assertNotEqual(int((self.root / out).stat().st_mtime), STAMP)
            self.call("x", method, "doc", "-to", "obstacle/child", code=1)
            self.assert_file("obstacle", b"first\n")

    def test_reader_descriptor_exhaustion(self):
        def restrict():
            resource.setrlimit(resource.RLIMIT_NOFILE, (5, 5))
        for i in range(6):
            self.put(f"file{i}", (bytes([i])+b"value")*30000)
            self.call("a", "arc", f"file{i}", "-m00", "-t1")
        for threads in ("-t1",) + ("-t6",)*6:
            r = subprocess.run([self.binary, "x", "arc", "-test", threads], cwd=self.root,
                               preexec_fn=restrict, capture_output=True, timeout=20)
            self.assertIn(r.returncode, (0, 2), r.stderr)
            if r.returncode:
                self.assertIn(b"zpaq error", r.stderr)
        self.call("x", "arc", "-test", "-t6")

    def test_failed_rewind_preserves_old_versions(self):
        self.put("old")
        self.put("more")
        self.put("large", random.Random(3).randbytes(150000))
        for label, method, key in (("journal", "-m00", ()), ("stream", "-ms0", ()),
                                   ("encrypted", "-m00", ("-key", "test-only"))):
            for name in ("old", "more"):
                self.call("a", label, name, method, *key)
            before = self.snapshot()
            for version in (("0", "1") if label != "stream" else ("0",)):
                with self.subTest(label=label, version=version):
                    self.limited("a", label, "large", method, "-until", version, *key)
                    self.assertEqual(before, self.snapshot())
            self.call("x", label, "-test", *key)
            self.call("a", label, "large", method, "-until", "0", *key)
            self.call("x", label, "-to", label, *key)
            self.assertEqual([p.name for p in (self.root / label).iterdir()], ["large"])
            self.assert_file(label + "/large", (self.root / "large").read_bytes())

    def test_failed_compression_releases_outputs(self):
        self.put("old")
        self.put("bad", random.Random(1).randbytes(1400000))
        self.call("a", "oldarc", "old", "-m00")
        before = self.snapshot()
        for name, extra in (("newarc", ()), ("oldarc", ("-until", "0"))):
            result = self.call("a", name, "bad", "-mx0,0c6000", "-t2", *extra, code=1)
            self.assertIn(b"expected a number", result.stderr)
            self.assertEqual(self.snapshot(), before)
