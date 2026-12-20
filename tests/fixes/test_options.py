from support.case import ArchiveCase, FIXTURES


class Options(ArchiveCase):
    def test_malformed_options_do_not_extract(self):
        self.put("arc.zpaq", (FIXTURES / "single.zpaq").read_bytes())
        before = self.snapshot()
        for flags in (("-testt",), ("-testing",), ("-t",), ("-s",), ("-m",),
                      ("-threads",), ("-summary",), ("-method",), ("-method", ""),
                      ("-index", "-test"), ("-repack", "-test"),
                      ("-index", ""), ("-repack", ""),
                      ("-threads", "-test"), ("-t1x",), ("-summary", "2x"),
                      ("-threads", "99999999999999999999"), ("-sfoo",), ("-mxwrong",),
                      ("-fragment", "2xx"), ("-all", "3oops")):
            with self.subTest(flags=flags):
                self.call("x", "arc", *flags, code=1)
                self.assertEqual(before, self.snapshot())
        for flags in (("-m12345678901234567",), ("-mx12",)):
            self.call("x", "arc", *flags, code=2)
            self.assertEqual(before, self.snapshot())
        for flags in (("-test", "-t0", "-s-1"), ("-test", "-threads", "1", "-summary", "0")):
            self.call("x", "arc", *flags)
            self.assertEqual(before, self.snapshot())

    def test_incompatible_options(self):
        self.put("arc.zpaq", (FIXTURES / "history.zpaq").read_bytes())
        self.put("saved", b"preserved")
        before = self.snapshot()
        for switches in (("-not", "f"), ("-not", "=+"), ("-only", "f")):
            self.call("x", "arc", "-repack", "saved", "-all", "-force", *switches, code=2)
            self.assertEqual(before, self.snapshot())
        for version in ("1", "2020-01-02", "-1"):
            self.call("x", "arc", "-index", "saved", "-force", "-until", version, code=2)
            self.assertEqual(before, self.snapshot())
        self.call("x", "arc", "-repack", "copy.zpaq", "-all")
        self.assertEqual((self.root / "copy.zpaq").read_bytes(), (self.root / "arc.zpaq").read_bytes())

    def test_large_fragment_exponent(self):
        self.put("doc", b"hello"*500)
        outputs = []
        for exponent in (22, 53, 54, 64, 2147483647):
            archive = "a" + str(exponent)
            self.call("a", archive, "doc", "-m00", "-fragment", str(exponent),
                      "-until", "2020-01-02", "-t1")
            self.call("x", archive, "-test")
            outputs.append((self.root / (archive+".zpaq")).read_bytes())
        self.assertEqual(len(set(outputs)), 1)

    def test_version_width_is_minimum(self):
        for i in range(1, 12):
            self.put("doc", bytes([i])*i)
            self.call("a", "arc", "doc", "-m00", "-t1")
        for width in (1, 2, 4):
            rows = self.call("l", "arc", "-all", str(width)).stdout.splitlines()
            summaries = [line for line in rows if b" +1 -0 -> " in line]
            self.assertEqual(len(summaries), 11, summaries)
            for i in range(1, 12):
                self.assertTrue(any(f" {i:0{width}}/ +1 -0 -> ".encode() in row for row in summaries))
