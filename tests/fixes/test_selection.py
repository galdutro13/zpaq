import os
import random
import unittest
from support.case import ArchiveCase


class Selection(ArchiveCase):
    @unittest.skipUnless(os.name == "posix" and os.geteuid() != 0, "requires Unix user permissions")
    def test_failed_directory_scan_preserves_history(self):
        self.put("tree/sub/doc")
        self.call("a", "arc", "tree", "-m00")
        before = (self.root / "arc.zpaq").read_bytes()
        sub = self.root / "tree/sub"
        sub.chmod(0)
        try:
            self.call("a", "arc", "tree", "-m00", code=2)
            self.assertEqual(before, (self.root / "arc.zpaq").read_bytes())
        finally:
            sub.chmod(0o755)
        self.call("x", "arc", "-to", "out")
        self.assert_file("out/tree/sub/doc", b"first\n")
        (sub / "doc").unlink()
        self.call("a", "arc", "tree", "-m00")
        self.call("x", "arc", "-to", "empty")
        self.assertTrue((self.root / "empty/tree/sub").is_dir())
        self.assertFalse((self.root / "empty/tree/sub/doc").exists())

    def test_filters_precede_rename(self):
        for name in ("item", "skip", "keep.txt"):
            self.put("src/" + name)
        self.call("a", "arc", "src", "-to", "dst", "-m00")
        result = self.call("l", "arc", "src", "-to", "dst", "-only", "src/*.txt")
        self.assertRegex(result.stdout, rb"(?m)^= .* dst/keep.txt$")
        self.call("a", "arc", "src", "-to", "dst", "-not", "src/skip")
        (self.root / "src/item").unlink()
        self.call("a", "arc", "src", "-to", "dst", "-only", "src/item")
        self.call("x", "arc", "-to", "out")
        self.assert_file("out/dst/skip", b"first\n")
        self.assert_file("out/dst/keep.txt", b"first\n")
        self.assertFalse((self.root / "out/dst/item").exists())

    def test_component_rename(self):
        for name in ("proj/a", "proj2/b", "src/file", "a", "ab"):
            self.put(name, name.encode())
        self.call("a", "arc", "proj", "proj2", "src/", "a", "ab",
                  "-to", "docs", "pics", "dir", "x", "y", "-m00")
        self.call("x", "arc", "-to", "out")
        for name, value in (("docs/a", "proj/a"), ("pics/b", "proj2/b"),
                            ("dir/file", "src/file"), ("x", "a"), ("y", "ab")):
            self.assert_file("out/" + name, value.encode())
        self.call("x", "arc", "docs", "pics/", "-to", "out2/doc/", "out2/img")
        self.assert_file("out2/doc/a", b"proj/a")
        self.assert_file("out2/img/b", b"proj2/b")

    def test_colliding_destinations(self):
        for name in ("a", "b"):
            self.put(name, random.Random(name).randbytes(1350000))
        self.call("a", "arc", "a", "b", "-m00")
        for threads in ("-t1", "-t4"):
            self.call("x", "arc", "a", "b", "-to", "same", "./same", threads, code=2)
            self.assertFalse((self.root / "same").exists())
        self.put("saved")
        os.link(self.root / "saved", self.root / "alias")
        before = self.snapshot()
        self.call("x", "arc", "a", "b", "-to", "alias", "saved", "-force", code=2)
        self.assertEqual(self.snapshot(), before)
        self.call("x", "arc", "a", "b", "-to", "one", "two", "-t4")
        for name, target in (("a", "one"), ("b", "two")):
            self.assert_file(target, (self.root / name).read_bytes())

    def test_case_sensitive_destinations(self):
        for name in ("Readme", "README"):
            self.put("input", random.Random(name).randbytes(1350000))
            self.call("a", "arc", "input", "-to", name, "-m00", "-force")
        self.put("probe")
        insensitive = (self.root / "PROBE").exists()
        self.call("x", "arc", "-to", "out", "-t4", code=2 if insensitive else 0)
        if insensitive:
            self.assertFalse((self.root / "out").exists())
        else:
            for name in ("Readme", "README"):
                self.assert_file("out/" + name, random.Random(name).randbytes(1350000))
        self.call("x", "arc", "-test", "-t4")

    def test_unicode_destinations(self):
        for i, names in enumerate((("Ação", "AÇÃO"), ("Cafe\u0301", "Café"))):
            archive = f"names{i}"
            self.put(names[0])
            equivalent = (self.root / names[1]).exists()
            for name in names:
                self.put("input", name.encode())
                self.call("a", archive, "input", "-to", name, "-m00", "-force")
            self.call("x", archive, "-to", archive, "-t4", code=2 if equivalent else 0)
            if equivalent:
                self.assertFalse((self.root / archive).exists())
            else:
                for name in names:
                    self.assert_file(archive+"/"+name, name.encode())

    def test_filter_with_stripped_prefix(self):
        self.put("src/keep")
        self.put("src/item")
        self.put("other")
        self.call("a", "arc", "other")
        self.call("a", "arc", "src/", "-to", "", "-m00")
        same = self.call("l", "arc", "src/", "-to", "", "-only", "src/item")
        self.assertIn(b"1 =same", same.stdout)
        (self.root / "src/item").unlink()
        self.call("a", "arc", "src/", "-to", "", "-only", "src/item")
        self.call("x", "arc", "-to", "out")
        self.assert_file("out/keep", b"first\n")
        self.assert_file("out/other", b"first\n")
        self.assertFalse((self.root / "out/item").exists())
