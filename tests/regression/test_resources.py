"""Observable results at the boundaries of the resource optimizations."""
import random
import re

from support.case import ArchiveCase, DATE, STAMP
from support.fragments import fragments


class Resources(ArchiveCase):
    def test_summary_prefix(self):
        for i in range(96):
            self.put(f"tree/{i:03}", bytes([i % 7]) * (10 + i % 4))
        self.call("a", "arc", "tree/", "-until", DATE, "-m00", "-t1")
        self.put("tree/001", b"changed", STAMP + 1)
        (self.root / "tree/003").unlink()
        self.call("a", "arc", "tree/", "-until", "2020-01-03", "-m00", "-t1")
        self.put("tree/external", b"extra" * 10)

        def rows(k, *opts):
            text = self.call("l", "arc", *opts, f"-s{k}").stdout
            return [line for line in text.splitlines() if re.match(rb"^[-+^=#] ", line)]

        for opts in ((), ("tree/",), ("-all", "2"), ("-not", "tree/*5")):
            complete = rows(1000, *opts)
            self.assertGreater(len(complete), 80)
            self.assertTrue(any(line.startswith(b"^ ") for line in complete))
            for k in (1, 10, len(complete) // 8, len(complete) // 8 + 1,
                      len(complete) - 1, len(complete), len(complete) + 1):
                with self.subTest(opts=opts, k=k):
                    self.assertEqual(rows(k, *opts), complete[:k])
        self.assertEqual(rows(10, "-not", "=^"),
                         [line for line in rows(10) if not line.startswith(b"^ ")])
        self.assertEqual(len(rows(0)), len(rows(-1)))
        self.assertTrue(any(b"tree/000 " in line for line in rows(-1)))

    def test_selected_block_readers(self):
        self.put("one", b"1")
        self.put("two", b"2")
        self.call("a", "arc", "one", "-m00", "-t1", "-until", DATE)
        self.call("a", "arc", "two", "-m00", "-t1", "-until", "2020-01-03")
        for label, selected in (("none", ("missing",)), ("some", ("one",)), ("both", ("*",))):
            result = self.call("x", "arc", "-only", *selected, "-to", label, "-t8")
            self.assertIn(b"-threads 8", result.stdout)
        self.assertFalse((self.root / "none").exists())
        self.assert_file("some/one", b"1")
        self.assertFalse((self.root / "some/two").exists())
        self.assert_file("both/one", b"1")
        self.assert_file("both/two", b"2")

        # A streaming block can follow a journaling archive even though the
        # CLI refuses to append these two formats in a single update.
        self.put("three", b"stream")
        self.call("a", "stream", "three", "-ms0", "-t1")
        self.put("mixed.zpaq", (self.root / "arc.zpaq").read_bytes()
                 + (self.root / "stream.zpaq").read_bytes())
        for threads in (1, 8):
            dest = f"mix{threads}"
            result = self.call("x", "mixed", "-to", dest, f"-t{threads}")
            self.assertIn(b"1 streaming segments extracted", result.stdout)
            self.assert_file(f"{dest}/one", b"1")
            self.assert_file(f"{dest}/two", b"2")
            self.assertEqual((self.root / dest / "three").read_bytes(), b"stream")

    def test_reader_key_scope(self):
        contents = random.Random(715).randbytes(2 * 1048576 + 3)
        self.put("payload", contents)
        for name, key in (("first", "abc"), ("second", "def")):
            self.call("a", name, "payload", "-m00", "-key", key, "-t1", "-until", DATE)
            self.call("x", name, "-key", key, "-to", name, "-t8")
            self.assert_file(f"{name}/payload", contents)
            error = self.call("x", name, "-key", "wrong", "-to", "bad", "-t8", code=2)
            self.assertIn(b"password incorrect", error.stderr)
            self.assertFalse((self.root / "bad").exists())
        self.put("short.zpaq", (self.root / "first.zpaq").read_bytes()[:31])
        error = self.call("x", "short", "-key", "abc", "-t8", code=2)
        self.assertIn(b"cannot read salt", error.stderr)

    def test_fragment_order_and_holes(self):
        parts = fragments(512)
        self.put("seed", b"".join(parts))
        self.call("a", "arc", "seed", "-m00", "-fragment", "0", "-until", DATE)
        files = {"back": b"".join(reversed(parts)), "repeat": parts[-1] * 512,
                 "shuffle": b"".join(random.Random(715).sample(parts, 512)),
                 "sparse": bytes(8128 * 8) + parts[-1] + bytes(8128 * 4)}
        for name, data in files.items():
            self.put(name, data, STAMP + 1, 0o600)
        self.call("a", "arc", *files, "-fragment", "0", "-m00", "-until", "2020-01-03")
        text = self.call("l", "arc", "-s-1").stdout
        self.assertIn(b" seed 1-513", text)
        self.assertIn(b" back 512 511 510 ", text)
        self.assertIn(b" repeat 512 512 512 ", text)
        before = self.snapshot()
        for threads in (1, 8):
            report = self.call("x", "arc", "-to", "dst", "-test", f"-t{threads}")
            for name in ("seed", *files):
                self.assertEqual(report.stdout.count(f"> dst/{name}\n".encode()), 1)
            self.assertEqual(before, self.snapshot())
        self.put("dst/sparse", b"x" * 200000)
        self.call("x", "arc", "-to", "dst", "-force", "-not", "seed", "-t3")
        for name, data in files.items():
            self.assert_file("dst/" + name, data, STAMP + 1, 0o600)

    def test_write_collisions_and_failed_open(self):
        self.put("a", b"first")
        self.put("b", b"second")
        self.call("a", "arc", "a", "b", "-m00", "-until", DATE, "-t1")
        self.call("x", "arc", "a", "b", "-to", "same", "same", "-t1",
                  code=0 if self.historical else 2)
        if self.historical:
            self.assert_file("same", b"second")
        else:
            self.assertFalse((self.root / "same").exists())
        (self.root / "dst/a").mkdir(parents=True)
        result = self.call("x", "arc", "-to", "dst", "-t8", "-force", code=1)
        self.assertIn(b"dst/a", result.stderr)
        self.assertIn(b"Extracted 1 of 2 files OK", result.stderr)
        self.assertTrue((self.root / "dst/a").is_dir())
        self.assert_file("dst/b", b"second")

    def test_queue_without_new_data(self):
        self.put("data/file", b"same")
        self.put("data/remove", b"remove")
        self.call("a", "arc", "data/", "-m00", "-t8", "-until", DATE)
        initial = (self.root / "arc.zpaq").read_bytes()
        self.call("a", "arc", "data/", "-m00", "-t8", "-until", "2020-01-03")
        self.assertEqual((self.root / "arc.zpaq").read_bytes(), initial)
        (self.root / "data/remove").unlink()
        (self.root / "data/newdir").mkdir()
        (self.root / "data/file").chmod(0o600)
        self.call("a", "arc", "data/", "-m00", "-t8", "-until", "2020-01-04")
        self.call("x", "arc", "-to", "after", "-t8")
        self.assert_file("after/data/file", b"same", STAMP, 0o600)
        self.assertTrue((self.root / "after/data/newdir").is_dir())
        self.assertFalse((self.root / "after/data/remove").exists())
        self.call("x", "arc", "-to", "before", "-until", "1", "-t8")
        self.assert_file("before/data/remove", b"remove")
        self.assert_file("before/data/file", b"same")
        # A candidate whose data is already known must still update the index.
        self.put("data/copy", b"same")
        self.call("a", "arc", "data/", "-m00", "-t8", "-until", "2020-01-05")
        self.call("x", "arc", "-to", "last", "-t8")
        self.assert_file("last/data/copy", b"same")

    def test_multipart_boundaries(self):
        data = random.Random(715).randbytes(2 * 1048576)
        self.put("data", data)
        for kind, key in (("plain", ()), ("encrypted", ("-key", "test-only"))):
            self.call("a", kind, "data", "-m00", "-t1", "-until", DATE, *key)
            payload = (self.root / f"{kind}.zpaq").read_bytes()
            ends = (0, 32, 32, 33, 104, 65536, 65536, 65537, len(payload) - 1,
                    len(payload), len(payload))
            for i, (start, end) in enumerate(zip(ends, ends[1:]), 1):
                self.put(f"{kind}-{i:02}.zpaq", payload[start:end])
            pattern = f"{kind}-??"
            if key and self.historical:
                # 7.15 checks four bytes in one read after the salt. A
                # one-byte part here produces the wrong-password diagnostic.
                result = self.call("x", pattern, "-test", "-t1", *key, code=2)
                self.assertIn(b"password incorrect", result.stderr)
                self.put(f"{kind}-03.zpaq", payload[32:36])
                self.put(f"{kind}-04.zpaq", payload[36:104])
            self.call("x", pattern, "-test", "-t1", *key)
            self.call("x", pattern, "-to", kind, "-t4", *key)
            self.assert_file(f"{kind}/data", data)

    def test_wildcard_selection(self):
        for name in ("árvore/café.txt", "árvore/sub/café.txt", "árvore/cafe.txt", "árvore/sub/other"):
            self.put(name, name.encode())
        self.call("a", "arc", "árvore/", "-m00", "-until", DATE)
        self.call("x", "arc", "árvore/", "-to", "dest/", "-only", "*caf??.txt",
                  "-not", "*sub/*")
        self.assert_file("dest/café.txt", "árvore/café.txt".encode())
        self.assertFalse((self.root / "dest/sub/café.txt").exists())
        self.assertFalse((self.root / "dest/cafe.txt").exists())
        result = self.call("l", "arc", "-only", "árvore/**/ca*é.*")
        self.assertIn("árvore/sub/café.txt".encode(), result.stdout)
        self.assertNotIn("árvore/café.txt".encode(), result.stdout)

    def test_nested_sizes(self):
        parent = "prefix-with-a-long-directory-name"
        for suffix, n in (("a/a", 100), ("a/sub/b", 20), ("ab/c", 70), ("other", 40)):
            self.put(f"{parent}/{suffix}", b"z" * n)
        self.call("a", "arc", parent + "/", "-until", DATE, "-m00", "-t1")

        def summary(*args):
            text = self.call("l", "arc", *args, "-s100").stdout.decode()
            return {fields[-1]: int(fields[3]) for fields in map(str.split, text.splitlines())
                    if len(fields) == 6 and fields[0] in ("-", "^", "+")}

        entries = summary()
        self.assertEqual(entries[parent + "/"], 230)
        self.assertEqual(entries[parent + "/a/"], 120)
        self.assertEqual(entries[parent + "/a/sub/"], 20)
        self.assertEqual(entries[parent + "/ab/"], 70)
        self.assertNotIn(parent + "/", summary("-only", parent + "/a/*"))
        self.assertEqual(summary("-not", "*/a/sub/")[parent + "/"], 210)
        (self.root / parent / "a/a").unlink()
        self.call("a", "arc", parent + "/", "-until", "2020-01-03", "-m00", "-t1")
        self.assertEqual(summary()[parent + "/"], 130)
        self.assertEqual(summary("-all", "2")["01/" + parent + "/"], 230)
