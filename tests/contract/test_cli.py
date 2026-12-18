from support.case import ArchiveCase, DATE


class CommandLine(ArchiveCase):
    def test_usage(self):
        self.golden("help", code=1)
        self.golden("unknown", "list", "a", "-unknown", code=1)
        for args in [("add", "arc"), ("extract",), ("convert", "in"), ("a", "f", "file", "-until", "-0")]:
            self.assertIn(b"Usage: zpaq", self.call(*args, code=1).stdout)
        self.assertFalse(list(self.root.iterdir()))

    def test_missing_and_empty(self):
        self.golden("missing", "list", "missing", code=2)
        self.golden("add-missing", "a", "arc", "missing", "-t1", "-until", DATE)
        self.golden("empty", "l", "")
        self.assertFalse(list(self.root.iterdir()))

    def test_invalid_parameters(self):
        self.put("f")
        for options, error in [(("-method", "bad"), b"-method must begin"),
                               (("-m112",), b"blocksize must be"),
                               (("-ms0", "-index", "idx"), b"cannot index"),
                               (("-until", "5000-01-01"), b"Version date")]:
            code = 1 if options[0] == "-until" else 2
            self.assertIn(error, self.call("a", "arc", "f", *options, code=code).stderr)
        self.assertEqual([p.name for p in self.root.iterdir()], ["f"])

    def test_custom_method_diagnostic(self):
        self.put("f")
        result = self.call("a", "arc", "f", "-mx0,0c6000", "-t1", "-until", DATE, code=1)
        # The original conversion of a negative context size produces '/'.
        self.assertIn(b"Config line 2 at /: expected a number", result.stderr)

    def test_aliases_and_extension(self):
        self.put("f")
        self.golden("create", "add", "arc", "f", "-method", "1", "-threads", "1", "-until", DATE)
        self.golden_bytes("single", (self.root / "arc.zpaq").read_bytes())
        self.golden("list", "l", "arc.zpaq", "-summary", "-1")
        self.golden("extract", "x", "arc", "f", "-to", "restored", "-t1")
        self.assert_file("restored", b"first\n")
        before = self.snapshot()
        self.call("a", "", "f", "-m0", "-t1")
        self.assertEqual(before, self.snapshot())
