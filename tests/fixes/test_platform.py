"""POSIX filenames and replacement of existing extraction targets."""
import unicodedata

from support.case import ArchiveCase, STAMP


class Platform(ArchiveCase):
    def test_literal_path_bytes(self):
        # ':' and '\' belong to the name. Only '/' separates components.
        name = r"A:100%\Doc"
        self.put(name, b"literal")
        self.call("a", "arc", name, "-m00")
        listing = self.call("l", "arc", "-all").stdout
        self.assertIn(("0001/" + name).encode(), listing)
        self.assertNotIn(name.encode(), self.call("l", "arc", name.lower()).stdout)
        self.call("x", "arc", "-to", "out")
        self.assert_file("out/" + name, b"literal")

    def test_supplementary_names(self):
        files = {"a.txt": b"plain", "a😀.txt": b"face", "aç.txt": b"accent",
                 "a𠀀.txt": b"cjk"}
        for name, data in files.items():
            self.put("tree/" + name, data)
        for method in ("00", "s0"):
            with self.subTest(method=method):
                archive = "backup😀" + method
                self.call("a", archive, "tree", "-m" + method, "-t2")
                listing = self.call("l", archive).stdout.decode("utf-8")
                for name in files:
                    self.assertIn("tree/" + name, unicodedata.normalize("NFC", listing))
                self.call("x", archive, "-to", method, "-t2")
                restored = list((self.root / method / "tree").iterdir())
                self.assertEqual(len(restored), len(files))
                self.assertEqual({unicodedata.normalize("NFC", p.name): p.read_bytes()
                                  for p in restored}, files)
                self.call("x", archive, "tree/a😀.txt", "-to", "only" + method)
                self.assertEqual((self.root / ("only" + method)).read_bytes(), b"face")

    def test_force_truncates_existing_outputs(self):
        files = {"short": b"abc", "empty": b"",
                 "holes": b"start" + bytes(2 * 1024 * 1024) + b"end"}
        for name, data in files.items():
            self.put(name, data)
        for method in ("00", "s0"):
            self.call("a", method, *files, "-m" + method, "-t2")
            for threads in ("1", "4"):
                with self.subTest(method=method, threads=threads):
                    for name, data in files.items():
                        self.put("out/" + name, b"x" * (len(data) + 17), STAMP + 10)
                    self.call("x", method, "-to", "out", "-force", "-t" + threads)
                    for name, data in files.items():
                        saved = self.root / "out" / name
                        self.assertEqual(saved.stat().st_size, len(data))
                        self.assertEqual(saved.read_bytes(), data)
                        self.assertEqual(int(saved.stat().st_mtime), STAMP)
