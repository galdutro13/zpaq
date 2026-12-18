from support.case import ArchiveCase, DATE, STAMP, stamp


class Workflows(ArchiveCase):
    def test_tree_and_selection(self):
        files = {"tree/plain": b"", "tree/sub/a b": bytes(range(256)),
                 "tree/sub/猫.txt": "texto ç\n".encode(), "tree/omit.txt": b"hidden"}
        for name, data in files.items():
            self.put(name, data, mode=0o640)
        (self.root / "tree/empty").mkdir()
        (self.root / "tree/symlink").symlink_to("plain")
        for name in ("tree", "tree/sub", "tree/empty"):
            stamp(self.root / name, mode=0o750)
        self.call("a", "all", "tree/", "-t1", "-until", DATE)
        self.call("extract", "all", "-to", "out", "-t1")
        for name, data in files.items():
            self.assert_file("out/" + name, data, mode=0o640)
        self.assertEqual(sorted(p.relative_to(self.root / "out").as_posix()
                                for p in (self.root / "out").rglob("*")),
                         sorted([*files, "tree", "tree/sub", "tree/empty"]))
        empty = self.root / "out/tree/empty"
        self.assertEqual(empty.stat().st_mode & 0o777, 0o750)
        self.assertEqual(int(empty.stat().st_mtime), STAMP)
        self.call("x", "all", "tree", "-to", "sel", "-only", "tree/*.txt", "-not", "tree/omit.?xt")
        self.assert_file("sel/sub/猫.txt", files["tree/sub/猫.txt"], mode=0o640)
        self.assertFalse((self.root / "sel/omit.txt").exists())
        self.assertFalse((self.root / "sel/plain").exists())
        self.call("a", "renamed", "tree/plain", "tree/sub", "-to", "zero", "other", "-noattributes")
        self.assertIn(b"other/a b", self.call("l", "renamed", "-only", "other").stdout)
        self.call("x", "renamed", "-to", "restored", "-noattributes")
        self.assertTrue((self.root / "restored/zero").is_file())
        self.assertEqual((self.root / "restored/other/a b").read_bytes(), bytes(range(256)))

    def test_history(self):
        self.put("a")
        self.put("b")
        self.call("a", "arc", "a", "b", "-t1", "-until", DATE)
        arc = self.root / "arc.zpaq"
        first = arc.read_bytes()
        self.golden("unchanged", "a", "arc", "a", "b", "-t1", "-until", "2020-01-03")
        self.assertEqual(first, arc.read_bytes())
        self.put("a", b"second", STAMP + 5)
        (self.root / "b").unlink()
        self.put("c", b"new")
        self.call("a", "arc", "a", "b", "c", "-until", "2020/1/4", "1:2:3", "-t1")
        self.golden("history", "list", "arc", "-all", "2", "-s-1")
        self.golden_bytes("history", arc.read_bytes())
        self.call("x", "arc", "-all", "-to", "versions")
        self.assert_file("versions/0001/b", b"first\n")
        self.assert_file("versions/0002/a", b"second", STAMP + 5)
        for i, ver in enumerate(("1", "-1", "2020-01-03")):
            self.call("x", "arc", "-until", ver, "-to", f"old{i}")
            self.assert_file(f"old{i}/a", b"first\n")
        self.call("x", "arc", "-to", "latest")
        self.assertFalse((self.root / "latest/b").exists())
        self.assert_file("latest/c", b"new")
        self.call("a", "arc", "a", "-until", "1", "-t1")
        self.assertTrue(arc.read_bytes().startswith(first))
        self.assertNotIn(b" c\n", self.call("l", "arc").stdout)
        self.call("a", "arc", "c", "-until", "0")
        self.assertIn(b"1 versions, 1 files", self.call("l", "arc").stdout)

    def test_dedup_comparison_and_force(self):
        self.put("a")
        self.put("b")
        self.call("add", "data", "a", "b", "-until", DATE, "-fragment", "0")
        self.golden("duplicates", "list", "data", "-s10")
        self.assertIn(b"2 refs to 1 of 1 frags", self.call("l", "data", "-s-1").stdout)
        self.put("a", b"other\n")
        self.put("extra")
        self.assertIn(b"= ", self.call("l", "data", "a").stdout)
        self.golden("compare", "l", "data", "a", "b", "extra", "-force", "-not", "=")
        self.call("add", "data", "a", "b", "-force")
        self.call("x", "data", "-to", "copy")
        self.assert_file("copy/a", b"other\n")
        self.put("b", mode=0o600)
        self.call("a", "data", "b")
        self.call("x", "data", "-to", "modes")
        self.assert_file("modes/b", b"first\n", mode=0o600)

    def test_repack_and_index(self):
        self.put("f", b"hello world" * 500)
        self.put("g")
        self.call("a", "a", "f", "g")
        self.call("x", "a", "-index", "index.zpaq")
        self.assertIn(b"2 files", self.call("l", "index").stdout)
        self.call("x", "a", "-index", "index.zpaq", code=2)
        self.call("x", "a", "-index", "index.zpaq", "-f")
        self.call("a", "part", "f", "-index", "a.zpaq", code=2)
        self.call("a", "part", "f", "-index", "index.zpaq", "-until", "0", code=2)
        self.call("x", "a", "g", "-repack", "small.zpaq")
        self.call("x", "small", "-to", "check")
        self.assert_file("check/g", b"first\n")
        self.assertFalse((self.root / "check/f").exists())
        self.call("x", "a", "-repack", "small.zpaq", code=2)
        self.call("x", "a", "-repack", "small.zpaq", "-force", "-m0")
        self.call("x", "small", "-test")
        self.call("x", "a", "f", "-repack", "copy", "-all", code=2)

    def test_keys(self):
        self.put("f")
        self.call("a", "source", "f", "-key", "red")
        self.call("l", "source", "-key", "blue", code=2)
        self.call("x", "source", code=2)
        self.call("x", "source", "-key", "red", "-all", "-repack", "plain.zpaq")
        self.call("x", "plain", "-all", "-repack", "other.zpaq", "blue")
        self.call("x", "other", "-key", "blue", "-repack", "clear.zpaq", "-all")
        self.assertEqual((self.root / "plain.zpaq").read_bytes(), (self.root / "clear.zpaq").read_bytes())
        self.call("x", "other", "-key", "blue", "-repack", "new.zpaq", "green")
        self.call("x", "new", "-key", "green", "-to", "out")
        self.assert_file("out/f", b"first\n")

    def test_multipart(self):
        self.put("first")
        self.call("a", "part??", "first")
        self.put("second", b"two")
        self.call("a", "part??", "second")
        self.call("x", "part??", "-to", "out")
        self.assert_file("out/first", b"first\n")
        self.assert_file("out/second", b"two")
        self.put("joined.zpaq", b"".join((self.root / f"part0{i}.zpaq").read_bytes() for i in (1, 2)))
        self.call("x", "joined", "-test")
        self.assertIn(b"2 versions", self.call("l", "joined").stdout)
