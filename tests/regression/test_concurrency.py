"""Observable behavior when blocks finish in different orders."""
import random
import re

from support.case import ArchiveCase, DATE


class Concurrency(ArchiveCase):
    def test_parallel_recovery_reports_peak(self):
        # Three transactions need different amounts of memory. The peak belongs
        # to the middle block, irrespective of the order of worker completion.
        payloads = [b"corruption-marker", b"BCD" * 4096, b"CDE" * 4096]
        for i, method in enumerate(("00", "x0,3ci1", "10")):
            self.put(str(i), payloads[i])
            self.call("a", "arc", str(i), "-m" + method, "-until", f"2020-01-0{i+2}", "-t1")
        data = (self.root / "arc.zpaq").read_bytes()
        self.assertEqual(data.count(payloads[0]), 1)
        self.put("bad.zpaq", data.replace(payloads[0], b"Corruption-marker"))
        peaks = []
        for n in (1, 3):
            dest = f"out-{n}"
            result = self.call("x", "bad", "-to", dest, f"-t{n}", code=1)
            self.assertIn(b"checksum failed", result.stderr)
            expected = rb"Extracted 2 of 3 files OK \(1 errors\) using (\d+\.\d{3}) MB x %d threads" % n
            match = re.search(expected, result.stderr)
            self.assertIsNotNone(match, result.stderr)
            peaks.append(match[1])
            self.assertFalse((self.root / dest / "0").exists())
            for i in (1, 2):
                self.assert_file(f"{dest}/{i}", payloads[i])
        # Serial reference from 519f83c. A shared, consistently wrong peak
        # must fail even when both worker counts agree.
        self.assertEqual(peaks, [b"5.447", b"5.447"])

    def test_queue_wrap_and_shutdown(self):
        # More blocks than the five slots used by -t3. Both files refer to
        # the same fragments, which must only be stored once.
        data = random.Random(715).randbytes(5 * 1048576)
        for name in ("a", "b"):
            self.put(name, data)
        archives = []
        for n in (1, 3):
            dest = f"out-{n}"
            self.call("a", dest, "a", "b", "-m00", "-fragment", "4", "-until", DATE,
                      f"-t{n}", "-s1")
            archive = (self.root / (dest + ".zpaq")).read_bytes()
            self.assertLess(len(archive), 6 * 1048576)
            archives.append(archive)
            self.call("x", dest, "-to", dest, f"-t{n}", "-s1")
            for name in ("a", "b"):
                self.assert_file(f"{dest}/{name}", data)
        self.assertEqual(*archives)
