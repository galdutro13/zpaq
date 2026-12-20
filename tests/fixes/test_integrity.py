"""Functional guarantees beyond the historical 7.15 characterization."""
import os
from support.case import ArchiveCase, FIXTURES


class Integrity(ArchiveCase):
    def test_output_must_not_alias_any_input_part(self):
        source = (FIXTURES / "single.zpaq").read_bytes()
        self.put("arc.zpaq", source)
        os.link(self.root / "arc.zpaq", self.root / "alias")
        for name in ("arc.zpaq", "./arc.zpaq", "alias"):
            for options in (("-index", name), ("-index", name, "-test"),
                            ("-repack", name), ("-repack", name, "-all")):
                with self.subTest(options=options):
                    before = self.snapshot()
                    self.call("x", "arc", *options, "-force", code=2)
                    self.assertEqual(before, self.snapshot())
        self.put("part1.zpaq", source[:104])
        self.put("part2.zpaq", source[104:])
        before = self.snapshot()
        self.call("x", "part?", "-index", "part2.zpaq", "-force", code=2)
        self.assertEqual(before, self.snapshot())

    def test_invalid_until_preserves_history(self):
        original = (FIXTURES / "history.zpaq").read_bytes()
        self.put("new")
        for value in ("", "tomorrow", " ", "0oops", "-1x", "0" * 30 + "tomorrow"):
            with self.subTest(value=value):
                self.put("arc.zpaq", original)
                before = self.snapshot()
                self.call("a", "arc", "new", "-until", value, code=1)
                self.assertEqual(before, self.snapshot())
        self.call("a", "arc", "new", "-until", "0")
        self.call("x", "arc", "-to", "out")
        self.assert_file("out/new", b"first\n")
        self.assertEqual([p.name for p in (self.root / "out").iterdir()], ["new"])

    def test_verify_never_generates_outputs(self):
        self.put("doc", b"abcdef")
        self.call("a", "arc", "doc", "-m00")
        original = (self.root / "arc.zpaq").read_bytes()
        self.assertEqual(original.count(b"abcdef"), 1)
        self.put("broken.zpaq", original.replace(b"abcdef", b"abcdeF"))
        for flags in (("-index", "idx"), ("-repack", "target"), ("-repack", "target", "-all")):
            for existing in (False, True):
                dest = self.root / flags[1]
                dest.unlink(missing_ok=True)
                if existing:
                    self.put(flags[1], b"keep")
                before = self.snapshot()
                self.call("x", "arc", "-test", "-force", *flags)
                self.assertEqual(before, self.snapshot())
                failure = self.call("x", "broken", "-test", "-force", *flags, code=1)
                self.assertIn(b"checksum", failure.stderr)
                self.assertEqual(before, self.snapshot())

    def test_recoverable_index_errors_are_reported(self):
        self.put("old")
        self.put("latest", b"changed")
        self.call("a", "arc", "old", "-m00")
        self.call("a", "arc", "latest", "-m00")
        original = (self.root / "arc.zpaq").read_bytes()
        for missing in (1, 5, 15, 23, 40, 100):
            self.put("cut.zpaq", original[:-missing])
            for args in (("l", "cut"), ("x", "cut", "-test")):
                r = self.call(*args, code=1)
                self.assertIn(b"Skipping block", r.stderr)
        self.call("x", "cut", "-to", "recovered", code=1)
        self.assert_file("recovered/old", b"first\n")
        self.assertFalse((self.root / "recovered/latest").exists())
        self.call("x", "cut", "-index", "partial.idx", code=2)
        self.assertFalse((self.root / "partial.idx").exists())
        before = self.snapshot()
        self.call("a", "cut", "latest", code=2)
        self.call("a", "cut", "latest", "-until", "-1", code=2)
        self.assertEqual(before, self.snapshot())
