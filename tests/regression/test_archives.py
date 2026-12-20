import hashlib
import random
import shutil

from support.case import ArchiveCase, DATE, FIXTURES, STAMP


class Regression(ArchiveCase):
    def test_original_smoke(self):
        shutil.copyfile(self.binary, self.root / "zpaq")
        self.call("add", "archive.zpaq", "zpaq")
        self.call("extract", "archive.zpaq", "zpaq", "-to", "zpaq.new")
        self.assertEqual((self.root / "zpaq.new").read_bytes(), self.binary.read_bytes())

    def test_unnamed_first_segment(self):
        self.put("unnamed.zpaq", (FIXTURES / "unnamed.zpaq").read_bytes())
        self.call("x", "unnamed", "-t1")
        self.assertEqual((self.root / "unnamed").read_bytes(), b"unnamed stream")

    def test_streaming(self):
        payload = bytes(range(256)) * 4300
        self.put("big", payload)
        self.call("a", "stream", "big", "-ms0", "-t2")
        self.call("a", "stream", "big", "-m0", code=2)
        self.call("x", "stream", "-to", "dst", "-t2")
        self.assertEqual((self.root / "dst/big").read_bytes(), payload)
        self.assertIn(b"2 streaming segments", self.call("x", "stream", "-test").stdout)
        self.call("a", "regular", "big", "-m0")
        self.call("a", "regular", "big", "-ms0", code=2)

    def test_encrypted_remote_parts(self):
        key = ("-key", "test-only")
        for i in (1, 2):
            self.put("f", bytes([i]), STAMP + i)
            self.call("a", "remote*", "f", "-index", "idx.zpaq", *key)
        part = (self.root / "remote1.zpaq").read_bytes()
        idx = (self.root / "idx.zpaq").read_bytes()
        self.assertEqual(part[0] ^ idx[0], ord("7") ^ ord("z"))
        self.assertEqual(part[1:32], idx[1:32])
        self.call("x", "remote*", "-to", "out", *key)
        self.assert_file("out/f", b"\2", STAMP + 2)
        self.call("x", "remote*", "-index", "rebuilt", *key)
        self.assertEqual((self.root / "rebuilt").read_bytes(), idx)
        self.assertIn(b"2 versions", self.call("l", "idx", *key).stdout)

    def test_existing_output_and_test_only(self):
        self.put("arc.zpaq", (FIXTURES / "single.zpaq").read_bytes())
        self.put("f", b"local", mode=0o600)
        before = self.snapshot()
        self.call("x", "arc", "-test", "-to", "absent")
        self.assertIn(b"? f", self.call("x", "arc").stdout)
        self.assertEqual(before, self.snapshot())
        self.call("x", "arc", "-f")
        self.assert_file("f", b"first\n")
        self.assertIn(b"= f", self.call("x", "arc", "-force").stdout)

    def test_interrupted_transaction(self):
        first = (FIXTURES / "single.zpaq").read_bytes()
        # An uncommitted C block has a signed length of -1 and its own checksum.
        header = bytearray(first[:104])
        header[-34:-26] = b"\xff" * 8
        header[-21:-1] = hashlib.sha1(header[-34:-26]).digest()
        archive = self.put("arc.zpaq", first + header + first[104:212])
        report = self.call("l", "arc")
        self.assertIn(b"Incomplete transaction ignored", report.stdout)
        self.assertIn(b"1 versions", report.stdout)
        self.put("g", b"second")
        self.call("a", "arc", "g", "-until", DATE, "-t1")
        self.assertTrue(archive.read_bytes().startswith(first))
        self.call("x", "arc", "-to", "out")
        self.assert_file("out/f", b"first\n")
        self.assert_file("out/g", b"second")

    def test_corrupt_and_partial_recovery(self):
        self.put("bad.zpaq", b"7kStbroken")
        self.assertIn(b"archive contains no data", self.call("x", "bad", code=2).stderr)
        self.call("l", "bad", "-key", "red", code=2)
        self.put("a", b"first-block-payload")
        self.call("a", "data", "a", "-m0", "-t1", "-until", DATE)
        arc = self.root / "data.zpaq"
        prefix = arc.read_bytes()
        self.put("b", b"second-block-payload")
        self.call("a", "data", "b", "-m0", "-t1", "-until", "2020-01-03")
        whole = arc.read_bytes()
        self.put("truncated.zpaq", whole[:len(prefix)+40])
        self.call("x", "truncated", "-to", "partial", code=0 if self.historical else 1)
        self.assert_file("partial/a", b"first-block-payload")
        self.assertFalse((self.root / "partial/b").exists())
        self.assertIn(b"first-block-payload", whole)
        arc.write_bytes(whole.replace(b"first-block-payload", b"FIRST-block-payload"))
        result = self.golden("recovery", "x", "data", "-t1", "-to", "recovered", code=1)
        self.assertIn(b"Extracted 1 of 2 files OK", result.stderr)
        self.assert_file("recovered/b", b"second-block-payload")
        self.assertFalse((self.root / "recovered/a").exists())

    def test_blocks_and_threads(self):
        data = random.Random(715).randbytes(2 * (1048576 - 4096) + 1)
        self.put("large", data)
        for threads in (1, 3):
            name = f"file{threads}"
            self.call("a", name, "large", "-m00", "-fragment", "4", "-until", DATE,
                      "-threads", str(threads), "-s1")
            self.call("x", name, "-to", name, f"-t{threads}", "-s1")
            self.assert_file(f"{name}/large", data)
        self.assertEqual((self.root / "file1.zpaq").read_bytes(), (self.root / "file3.zpaq").read_bytes())

    def test_fragment_limits(self):
        for n in (0, 1, 63, 64, 65, 4095, 4096, 4097, 8128, 16384, 65535, 65536, 65537):
            self.put(str(n), b"z" * n)
        names = sorted(p.name for p in self.root.iterdir())
        self.call("a", "limits", *names, "-fragment", "0", "-t2", "-m10")
        self.call("x", "limits", "-to", "out", "-t2")
        for name in names:
            self.assert_file("out/" + name, b"z" * int(name))

    def test_verify_with_index(self):
        self.put("arc.zpaq", (FIXTURES / "single.zpaq").read_bytes())
        if self.historical:
            self.golden("test-index", "x", "arc", "-test", "-index", "idx.zpaq")
            self.golden_bytes("index", (self.root / "idx.zpaq").read_bytes())
        else:
            self.call("x", "arc", "-test", "-index", "idx.zpaq")
            self.assertFalse((self.root / "idx.zpaq").exists())
        self.assertFalse((self.root / "f").exists())
