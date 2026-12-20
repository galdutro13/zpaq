"""Transaction, multipart and remote index invariants."""
import hashlib
import os
import random
import subprocess
import unittest

from support.case import ArchiveCase, FIXTURES
from support.normalization import STAMP


class Updates(ArchiveCase):
    @unittest.skipUnless(os.name == "posix", "requires Unix permissions")
    def test_noattributes_transition(self):
        # As documented for add, only saved permissions participate in
        # comparisons. -force checks the contents even with an unchanged date.
        source = self.put("doc", b"abc", mode=0o600)
        self.call("a", "arc", "doc", "-noattributes", "-m00")
        archive = self.root / "arc.zpaq"
        original = archive.read_bytes()
        source.chmod(0o700)
        for flags in ((), ("-force",)):
            self.call("a", "arc", "doc", "-m00", *flags)
            self.assertEqual(archive.read_bytes(), original)
        self.assertIn(b"1 =same, 0 #different", self.call("l", "arc", "doc").stdout)

        # A date change records the current mode and reuses the old fragment.
        os.utime(source, (STAMP + 1, STAMP + 1))
        self.call("a", "arc", "doc", "-m00")
        self.call("x", "arc", "-to", "dated")
        self.assert_file("dated/doc", b"abc", STAMP + 1, 0o700)
        listing = self.call("l", "arc", "-all", "1", "-s-1").stdout
        self.assertIn(b" 1/doc 1", listing)
        self.assertIn(b" 0700 2/doc 1", listing)

        # Once recorded, a permission-only change creates a new version.
        source.chmod(0o600)
        self.call("a", "arc", "doc", "-m00")
        self.call("x", "arc", "-to", "mode")
        self.assert_file("mode/doc", b"abc", STAMP + 1, 0o600)

    def test_multipart_until(self):
        for prefix, flags in (("local", ()), ("remote", ("-index", "idx"))):
            for i in (1, 2):
                self.put("doc", bytes([i]), STAMP+i)
                self.call("a", prefix+"??", "doc", "-m00", *flags)
            before = self.snapshot()
            for version in ("0", "1", "-1", "2020-04-02"):
                self.call("a", prefix+"??", "doc", "-until", version, *flags, code=2)
                self.assertEqual(before, self.snapshot())
            self.call("x", prefix+"??", "-test")

    def test_multipart_interruption(self):
        first = (FIXTURES / "single.zpaq").read_bytes()
        header = bytearray(first[:104])
        header[-34:-26] = b"\xff"*8
        header[-21:-1] = hashlib.sha1(header[-34:-26]).digest()
        self.put("part1.zpaq", first)
        self.put("g", b"second")
        for tail in (b"", first[104:212], first[104:]):
            self.put("part2.zpaq", header + tail)
            before = self.snapshot()
            self.call("a", "part?", "g", "-m00", code=2)
            self.assertEqual(before, self.snapshot())
        (self.root / "part2.zpaq").unlink()
        self.call("a", "part?", "g", "-m00")
        self.call("x", "part?", "-to", "out")
        self.assert_file("out/g", b"second")
        self.assert_file("out/f", b"first\n")

    def test_multipart_wrap(self):
        for prefix, flags in (("local", ()), ("remote", ("-index", "idx"))):
            for i in range(1, 10):
                self.put("doc", bytes([i]), STAMP+i)
                self.call("a", prefix+"?", "doc", "-m00", *flags)
            self.put("doc", b"new")
            before = self.snapshot()
            self.call("a", prefix+"?", "doc", "-m00", *flags, code=2)
            self.assertEqual(before, self.snapshot())
            self.call("x", prefix+"?", "-to", prefix)
            self.assert_file(prefix+"/doc", bytes([9]), STAMP+9)

    def test_standalone_index(self):
        self.put("doc")
        self.call("a", "arc", "doc", "-m00")
        self.call("x", "arc", "-index", "idx.zpaq")
        self.call("l", "idx")
        self.put("more")
        before = self.snapshot()
        self.call("a", "idx", "more", code=2)
        self.call("x", "idx", "-repack", "out", code=2)
        self.assertEqual(before, self.snapshot())
        (self.root / "empty").mkdir()
        self.call("a", "metadata", "empty")
        self.call("a", "metadata", "doc")
        self.call("x", "metadata", "-test")

    @unittest.skipUnless(os.name == "posix", "requires flock")
    def test_writer_lock(self):
        import fcntl
        self.put("old")
        self.put("next")
        for path, archive, flags in (("arc.zpaq", "arc", ()), ("part1.zpaq", "part?", ()),
                                     ("idx", "remote?", ("-index", "idx"))):
            self.call("a", archive, "old", "-m00", *flags)
            before = self.snapshot()
            with (self.root / path).open("rb") as held:
                fcntl.flock(held, fcntl.LOCK_EX)
                self.call("a", archive, "next", "-m00", *flags, code=2)
                self.assertEqual(before, self.snapshot())
            self.call("a", archive, "next", "-m00", *flags)
            self.call("x", archive, "-test")

    def test_concurrent_updates(self):
        self.put("old")
        self.call("a", "arc", "old", "-m00")
        files = {name: random.Random(name).randbytes(2200000) for name in ("left", "right")}
        for name, value in files.items():
            self.put(name, value)
        for archive in ("arc", "fresh"):
            jobs = {name: subprocess.Popen([self.binary, "a", archive, name, "-m00", "-t1"],
                                            cwd=self.root, stdout=subprocess.PIPE,
                                            stderr=subprocess.PIPE) for name in files}
            for p in jobs.values():
                output = p.communicate(timeout=45)
                self.assertIn(p.returncode, (0, 2), output)
            self.assertTrue(any(p.returncode == 0 for p in jobs.values()))
            self.call("x", archive, "-to", "out-" + archive)
            for name, p in jobs.items():
                if not p.returncode:
                    self.assert_file("out-" + archive + "/" + name, files[name])
                else:
                    self.call("a", archive, name, "-m00")
            self.call("x", archive, "-to", "final-" + archive)
            for name, value in files.items():
                self.assert_file("final-" + archive + "/" + name, value)
            if archive == "arc":
                self.assert_file("final-arc/old", b"first\n")

    def test_distinct_index_destination(self):
        self.put("doc")
        before = self.snapshot()
        for dest in ("fresh.zpaq", "./fresh.zpaq", "part1.zpaq"):
            self.call("a", "part?" if dest.startswith("part") else "fresh",
                      "doc", "-index", dest, code=2)
            self.assertEqual(before, self.snapshot())

    def test_remote_simulation_is_read_only(self):
        self.put("doc")
        before = self.snapshot()
        self.call("a", "", "doc", "-index", "idx", "-m00")
        self.assertEqual(before, self.snapshot())
        self.call("a", "part?", "doc", "-index", "idx", "-m00")
        self.put("doc", b"changed", STAMP+1)
        before = self.snapshot()
        self.call("a", "", "doc", "-index", "idx", "-m00")
        self.assertEqual(before, self.snapshot())
        self.call("a", "part?", "doc", "-index", "idx", "-m00")
        self.call("x", "part?", "-to", "out")
        self.assert_file("out/doc", b"changed", STAMP+1)

    def test_restart_stream(self):
        self.put("old1", b"1"*900)
        self.put("old2", b"2"*900)
        self.call("a", "original", "old1", "old2", "-ms0")
        original = (self.root / "original.zpaq").read_bytes()
        for n in (5, 900, 3000):
            with self.subTest(n=n):
                self.put("arc.zpaq", original)
                self.put("doc", b"a"*n)
                self.call("a", "arc", "doc", "-ms0", "-until", "0")
                self.call("a", "new"+str(n), "doc", "-ms0")
                self.assertEqual((self.root / "arc.zpaq").read_bytes(),
                                 (self.root / ("new"+str(n)+".zpaq")).read_bytes())
                self.call("x", "arc", "-to", str(n))
                self.assertEqual([p.name for p in (self.root / str(n)).iterdir()], ["doc"])
