import random

from support.case import ArchiveCase, REFERENCE, STAMP, DATE, stable


class Interoperability(ArchiveCase):
    def test_renamed_history(self):
        # Renaming sorted inputs can emit a descending or unordered index.
        sources = ["src-A", "src-B", "src-C", "src-D", "src-E"]
        layouts = [("z", "d", "c", "b", "a"), ("b", "z", "d", "a", "c")]
        binaries = (REFERENCE, self.binary)
        for version, targets in enumerate(layouts, 1):
            for name in sources:
                self.put(name, f"{name}/{version}".encode(), STAMP + version, 0o640)
            archives = []
            for i in range(2):
                writer = binaries[(i + version - 1) % 2]
                self.call("a", f"arc{i}", *sources, "-to", *targets, "-m10", "-t2",
                          "-until", f"2020-01-0{version + 1}", binary=writer)
                archives.append((self.root / f"arc{i}.zpaq").read_bytes())
            self.assertEqual(archives[0], archives[1])
        for i, reader in enumerate(binaries):
            self.call("x", f"arc{i}", "-all", "2", "-to", f"out{i}", binary=reader)
            for version, targets in enumerate(layouts, 1):
                for name, target in zip(sources, targets):
                    self.assert_file(f"out{i}/{version:02}/{target}", f"{name}/{version}".encode(),
                                     STAMP + version, 0o640)

    def test_summary_output(self):
        for i in range(96):
            self.put(f"tree/sub{i % 3}/{i:03}", bytes([i % 5]) * (8 + i % 4))
        self.call("a", "arc", "tree/", "-m00", "-until", DATE, binary=REFERENCE)
        self.put("tree/sub1/001", b"new version", STAMP + 1)
        (self.root / "tree/sub0/003").unlink()
        self.call("a", "arc", "tree/", "-m00", "-until", "2020-01-03")
        self.put("tree/external", b"external")
        # Compare all rows, totals and diagnostics, including display filters.
        for opts in ((), ("tree/",), ("-all", "2"), ("-not", "tree/sub?/*5"), ("-not", "=^")):
            for k in (-1, 0, 1, 10, 99, 100, 101, 1000):
                with self.subTest(opts=opts, k=k):
                    args = ("l", "arc", *opts, f"-s{k}")
                    expected = self.call(*args, binary=REFERENCE)
                    actual = self.call(*args)
                    for channel in ("stdout", "stderr"):
                        self.assertEqual(stable(getattr(actual, channel).decode()),
                                         stable(getattr(expected, channel).decode()))

    def test_fragment_and_digest_boundaries(self):
        # SHA-1 padding, input buffer, minimum and maximum fragment sizes.
        rng = random.Random(715)
        limit = (1 << 20) - 4096 - 12  # Method 10 also caps fragments at the block limit.
        sizes = (0, 1, 55, 56, 63, 64, 65, 127, 128, 129, 1023, 1024, 1025,
                 4095, 4096, 4097, 8127, 8128, 8129, 130047, 130048, 130049,
                 limit - 1, limit, limit + 1)
        data = {f"file-{n}": rng.randbytes(n) for n in sizes}
        data["duplicate"] = data["file-130049"]
        for name, content in data.items():
            self.put(name, content)
        for fragment in ("0", "4", "22", "23"):
            with self.subTest(fragment=fragment):
                args = [*data, "-m10", "-fragment", fragment, "-until", DATE, "-s1"]
                old, new = "old-" + fragment, "new-" + fragment
                self.call("a", old, *args, "-t1", binary=REFERENCE)
                self.call("a", new, *args, "-t3")
                self.assertEqual((self.root / (new + ".zpaq")).read_bytes(),
                                 (self.root / (old + ".zpaq")).read_bytes())
                self.call("x", new, "-to", new, "-t1", binary=REFERENCE)
                for name, content in data.items():
                    self.assert_file(new + "/" + name, content)

    def test_cross_read_and_encoding(self):
        data = (b"zpaq archive\n" + bytes(range(256))) * 25
        self.put("f", data)
        for method in ("0", "1", "2", "3", "4", "5", "x0,3ci1", "s0"):
            streams = []
            listings = []
            additions = []
            extractions = []
            for i, writer in enumerate((REFERENCE, self.binary)):
                name = f"case{i}"
                added = self.call("a", name, "f", "-method", method, "-t1", "-until", DATE, binary=writer)
                additions.append((stable(added.stdout.decode()).replace(name, "arc"), stable(added.stderr.decode())))
                archive = self.root / (name + ".zpaq")
                streams.append(archive.read_bytes())
                for j, reader in enumerate((REFERENCE, self.binary)):
                    destination = f"out-{method}-{i}-{j}"
                    # 7.15 used the command date instead of the stored stream metadata.
                    report = self.call("l", name, "-s-1", "-until", DATE, binary=reader)
                    legacy = reader == REFERENCE or self.historical
                    if method == "s0":
                        self.assertIn(b"2020-01-02 23:59:59" if legacy else b"2020-01-01 00:00:00",
                                      report.stdout)
                    listings.append((stable(report.stdout.decode()).replace(name, "arc"), stable(report.stderr.decode())))
                    extracted = self.call("x", name, "-to", destination, "-t1", "-until", DATE, binary=reader)
                    extractions.append((stable(extracted.stdout.decode()).replace(name, "arc").replace(destination, "out"),
                                        stable(extracted.stderr.decode())))
                    target = self.root / destination / "f"
                    self.assertEqual(target.read_bytes(), data)
                    if method != "s0" or not legacy:
                        self.assert_file(destination + "/f", data)
                archive.unlink()
            self.assertEqual(streams[0], streams[1], method)
            for observations in (additions, listings, extractions):
                if method == "s0" and observations is not additions:
                    # Each reader must produce the same report for both writers.
                    self.assertEqual(observations[:2], observations[2:])
                    continue
                for current in observations[1:]:
                    self.assertEqual(observations[0], current, method)

    def test_alternating_updates(self):
        for direction, (first, second) in enumerate(((REFERENCE, self.binary), (self.binary, REFERENCE))):
            for key in ((), ("-key", "fake-key")):
                name = f"series{direction}-{len(key)}"
                for i, writer in enumerate((first, second, first), 1):
                    self.put("f", bytes([i]), STAMP + i)
                    self.call("a", name, "f", "-until", f"2020-01-0{i}", *key, binary=writer)
                for j, reader in enumerate((REFERENCE, self.binary)):
                    dest = f"{name}-dest-{j}"
                    self.call("x", name, "-all", "-to", dest, *key, binary=reader)
                    for i in range(1, 4):
                        self.assert_file(f"{dest}/{i:04}/f", bytes([i]), STAMP + i)

    def test_progress(self):
        # One worker makes the reporting order stable, including carriage returns.
        data = random.Random(715).randbytes(2 * (1048576 - 4096) + 1)
        self.put("f", data)
        observations = []
        for binary in (REFERENCE, self.binary):
            added = self.call("a", "large", "f", "-s1", "-m00", "-t1", "-fragment", "4",
                              "-until", DATE, binary=binary)
            extracted = self.call("x", "large", "-s1", "-to", "out", "-t1", binary=binary)
            self.assert_file("out/f", data)
            for result in (added, extracted):
                progress = stable(result.stdout.decode())
                self.assertIn("% <eta> \r", progress)
                observations.append((progress, stable(result.stderr.decode())))
            (self.root / "out/f").unlink()
            (self.root / "large.zpaq").unlink()
        self.assertEqual(observations[:2], observations[2:])
