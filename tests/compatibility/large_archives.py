"""Opt-in multiblock matrix for release binaries. See docs/testing/cpp23."""
import hashlib
import random

from support.case import ArchiveCase, DATE, REFERENCE


class LargeArchives(ArchiveCase):
    def test_parallel_cross_reads(self):
        payload = random.Random(715).randbytes(1100000) + b"0123456789 abcdefghijklmnopqrstuvwxyz\n" * 6144
        files = {"binary": payload, "shared": payload[65536:131072],
                 "text": b"ZPAQ\n" * 1500, "empty": b""}
        for name, data in files.items():
            self.put(name, data, mode=0o640)

        plain = ("00", "10", "20", "30", "40", "50", "s0")
        cases = [(method, ()) for method in plain] + [("10", ("-key", "test-only"))]
        writers = ((REFERENCE, 1), (self.binary, 2), (self.binary, 4))
        readers = ((REFERENCE, 4), (self.binary, 2))
        for case, (method, key) in enumerate(cases):
            hashes = set()
            for writer, threads in writers:
                with self.subTest(method=method, encrypted=bool(key), threads=threads):
                    archive = self.root / "sample.zpaq"
                    archive.unlink(missing_ok=True)
                    self.call("a", "sample", *files, "-m"+method, "-until", DATE,
                              "-fragment", "4", "-s1", f"-t{threads}", *key, binary=writer)
                    hashes.add(hashlib.sha256(archive.read_bytes()).digest())
                    for reader, workers in readers:
                        dest = f"out-{case}-{threads}-{workers}"
                        self.call("x", "sample", "-to", dest, "-s1", f"-t{workers}", *key,
                                  binary=reader)
                        for name, data in files.items():
                            if method == "s0":
                                self.assertEqual((self.root / dest / name).read_bytes(), data)
                            else:
                                self.assert_file(f"{dest}/{name}", data, mode=0o640)
            if not key:
                self.assertEqual(len(hashes), 1, method)
