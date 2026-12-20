import os
import unittest

from support.case import ArchiveCase, FIXTURES
from support.normalization import STAMP


class Restore(ArchiveCase):
    def test_stream_metadata(self):
        data = {"short": (b"abc", 0o600), "large": (b"1234567"*180000, 0o750),
                "empty": (b"", 0o600)}
        for name, (content, mode) in data.items():
            self.put(name, content, STAMP, mode)
        self.call("a", "stream", *data, "-ms0", "-t3")
        report = self.call("l", "stream", *data, "-force")
        self.assertIn(b"3 =same, 0 #different", report.stdout)
        self.assertIn(b"1260000", report.stdout)
        self.assertNotIn(b"unknown size", report.stdout)
        self.call("x", "stream", "-to", "copy")
        for name, (content, mode) in data.items():
            self.assert_file("copy/"+name, content, STAMP, mode)
        self.call("x", "stream", "-to", "plain", "-noattributes")
        self.assertEqual(int((self.root / "plain/short").stat().st_mtime), STAMP)
        self.assertEqual((self.root / "plain/short").stat().st_mode & 0o777,
                         (self.root / "plain/large").stat().st_mode & 0o777)
        self.put("legacy.zpaq", (FIXTURES / "unnamed.zpaq").read_bytes())
        self.call("x", "legacy", "-t1")
        self.assertEqual((self.root / "legacy").read_bytes(), b"unnamed stream")

    def test_directory_errors(self):
        (self.root / "empty").mkdir()
        self.call("a", "arc", "empty")
        self.put("file", b"abc", mode=0o600)
        before = self.snapshot()
        for force in ((), ("-force",)):
            self.call("x", "arc", "empty", "-to", "file/child", *force, code=1)
            self.assertEqual(before, self.snapshot())
            self.call("x", "arc", "empty", "-to", "file", *force, code=1)
            self.assertEqual(before, self.snapshot())
        self.call("x", "arc", "empty", "-to", "a/b/c")
        self.assertTrue((self.root / "a/b/c").is_dir())
        self.call("x", "arc", "empty", "-to", "a/b/c")

    @unittest.skipUnless(os.name == "posix" and os.geteuid() != 0, "requires Unix permissions")
    def test_directory_denied(self):
        (self.root / "empty").mkdir()
        self.call("a", "arc", "empty")
        parent = self.root / "locked"
        parent.mkdir(mode=0o500)
        try:
            self.call("x", "arc", "-to", "locked", code=1)
            self.assertFalse((parent / "empty").exists())
        finally:
            parent.chmod(0o755)

    def test_split_header(self):
        self.put("doc")
        for label, key, cuts in (("plain", (), (1, 3, 4, 32, 100, 104, 105)),
                                 ("encrypted", ("-key", "test-only"), (1, 31, 32, 33, 35, 110))):
            self.call("a", label, "doc", "-m00", *key)
            self.call("x", label, "-index", "idx-" + label, *key)
            content = (self.root / (label + ".zpaq")).read_bytes()
            expected = (self.root / ("idx-" + label)).read_bytes()
            for cut in cuts:
                with self.subTest(cut=cut, label=label):
                    self.put("part1.zpaq", content[:cut])
                    self.put("part2.zpaq", b"")
                    self.put("part3.zpaq", content[cut:])
                    self.call("l", "part?", *key)
                    self.call("x", "part?", "-test", *key)
                    self.call("x", "part?", "-index", "result", "-force", *key)
                    self.assertEqual((self.root / "result").read_bytes(), expected)
