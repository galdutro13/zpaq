#!/usr/bin/env python3
"""Negative controls for the paired benchmark and the fixed case manifest."""

import copy
import csv
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

from campaign import (
    FROZEN,
    check_builds,
    check_case,
    compare_bytes,
    make_data,
    matches_power,
)
from summarize import read

from build import BASE, ENV


class Protocol(unittest.TestCase):
    def test_competing_driver(self):
        from campaign import other_campaign

        own = "132 /Library/Python tests/aarch64/campaign.py --scope cli"
        parent = "131 python3 record.py run 15 timer python3 tests/aarch64/campaign.py"
        self.assertFalse(other_campaign(own + "\n" + parent, 132))
        for cmd in (
            "python3 campaign.py",
            "/usr/bin/python3.13 /dir/campaign.py --scope lib",
            "/opt/Python -u tests/aarch64/campaign.py",
        ):
            self.assertTrue(other_campaign(own + "\n165 " + cmd, 132))
        self.assertFalse(other_campaign("165 python3 mycampaign.py", 132))

    def test_seed(self):
        for kind in ("records", "random", "periodic", "mixed"):
            first = make_data(kind, 65535, None)
            self.assertEqual(first, make_data(kind, 65535, None, 715))
            self.assertNotEqual(first, make_data(kind, 65535, None, 2213))

    def test_bytes(self):
        compare_bytes(b"abc", b"abc", "same")
        with self.assertRaisesRegex(RuntimeError, "first difference', 2"):
            compare_bytes(b"abd", b"abc", "mutated")
        with self.assertRaisesRegex(RuntimeError, "first difference', 3"):
            compare_bytes(b"abc", b"abcd", "truncated")

    def test_case(self):
        name = "cli-records-1"
        case = dict(FROZEN["cases"][name], name=name, sources=[])
        check_case(case)
        case["archive_sha256"] = "0" * 64
        with self.assertRaisesRegex(RuntimeError, "different frozen data"):
            check_case(case)

    def test_binary(self):
        args = SimpleNamespace(scope=["cli", "lib"], series=["s1"], reference="A", candidate="B")
        a = dict(
            variant="A",
            revision=BASE,
            reference=BASE,
            compiler="c++",
            flags=[],
            defines=[],
            macos="system",
            cpu="cpu",
            env=ENV,
            driver="driver",
            hashes=dict(zpaq="1", bench="2"),
        )
        b = copy.deepcopy(a)
        b.update(variant="B", defines=["ZPAQ_JIT_A64"])
        with self.assertRaisesRegex(RuntimeError, "same binary"):
            check_builds(dict(A=a, B=b), args)
        b["hashes"]["zpaq"] = "3"
        with self.assertRaisesRegex(RuntimeError, "same binary"):
            check_builds(dict(A=a, B=b), args)
        b["hashes"]["bench"] = "4"
        check_builds(dict(A=a, B=b), args)
        for flag in ("ZPAQ_A64_TRACE", "ZPAQ_A64_TRACE=1"):
            with self.assertRaisesRegex(RuntimeError, "diagnostic binary"):
                check_builds(dict(A=a, B=dict(b, defines=[flag])), args)
        with self.assertRaisesRegex(RuntimeError, "diagnostic binary"):
            check_builds(dict(A=a, B=dict(b, diagnostic={})), args)
        b["flags"] = ["-O0"]
        with self.assertRaisesRegex(RuntimeError, "unmatched build"):
            check_builds(dict(A=a, B=b), args)

    def test_declared_source(self):
        for source, probe in [
            ("ac", "Now drawing from 'AC Power'"),
            ("battery", "Now drawing from 'Battery Power'"),
        ]:
            self.assertTrue(matches_power(probe, source))
            self.assertFalse(matches_power(probe + " other", source))
            self.assertFalse(matches_power(probe, "unknown"))
            self.assertFalse(matches_power(probe, "battery" if source == "ac" else "ac"))

    def test_power_and_coverage(self):
        import json

        from summarize import verify

        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "run-control.json"
            cfg = dict(
                series=["control"],
                env=ENV,
                seed=715,
                start=dict(power="Now drawing from 'AC Power'"),
                end=dict(power="battery"),
            )
            log.write_text(json.dumps(cfg))
            with self.assertRaisesRegex(ValueError, "power"):
                verify(Path(tmp), ["control"])
            cfg["required_power"] = "battery"
            cfg["start"] = cfg["end"] = dict(power="Now drawing from 'Battery Power'")
            log.write_text(json.dumps(cfg))
            with self.assertRaisesRegex(ValueError, "requires AC power"):
                verify(Path(tmp), ["control"], main=True)
            cfg["env"] = dict(ENV, TZ="changed")
            log.write_text(json.dumps(cfg))
            with self.assertRaisesRegex(ValueError, "environment"):
                verify(Path(tmp), ["control"])

    def test_interrupted_series(self):
        import json
        from unittest.mock import patch

        from isolation import measure_cell

        names = ["control", "s1", "s2"]
        calls = []

        def record(name, append, check):
            calls.append(name)
            append([name, len(calls)])
            check()

        def probe():
            busy = len(calls) == 2 and not seen
            if busy:
                seen.append(True)
            return dict(power="ac", other=["bench"] if busy else [])

        seen = []
        with tempfile.TemporaryDirectory() as tmp, patch("isolation.time.sleep"):
            folder = Path(tmp)
            rows, _, _, retries = measure_cell(folder, "sample", names, "ac", probe, record)
            self.assertEqual(retries, 1)
            self.assertEqual(calls, ["control", "s1", *names])
            self.assertEqual(rows["control"], [["control", 3]])
            old = json.loads((folder / "interrupted/sample-0.json").read_text())
            self.assertEqual(old["rows"]["control"], [["control", 1]])
            self.assertEqual(old["rows"]["s1"], [["s1", 2]])
            with self.assertRaisesRegex(RuntimeError, "power source changed"):
                measure_cell(folder, "power", names, "battery", probe, record)

    def test_series(self):
        head = (
            "series scope corpus level op threads input_bytes output_bytes pair slot role "
            "binary loops wall_ns cpu_ns rss_bytes proc_ns utc"
        ).split()
        rows = []
        for pair, order in enumerate(("BA", "AB", "BA")):
            for slot, role in enumerate(order):
                rows.append(
                    [
                        "s1",
                        "cli",
                        "records",
                        1,
                        "c",
                        1,
                        10,
                        9,
                        pair,
                        slot,
                        role,
                        role,
                        1,
                        5,
                        4,
                        512,
                        5,
                        "t",
                    ]
                )
        with tempfile.TemporaryDirectory() as tmp:

            def parse(data):
                with (Path(tmp) / "s1.csv").open("w", newline="") as f:
                    csv.writer(f).writerows([head, *data])
                return read(Path(tmp), ["s1"])

            self.assertEqual(len(next(iter(parse(rows).values()))["s1"]), 2)
            with self.assertRaisesRegex(ValueError, "missing observation"):
                parse(rows[:-1])
            with self.assertRaisesRegex(ValueError, "missing or duplicated"):
                parse(rows[:2] + rows[4:])
            for field, value, error in [
                ("role", "A", "pair order"),
                ("binary", "A", "same binary"),
                ("loops", 2, "mismatched pair"),
                ("wall_ns", "nan", "non-finite"),
            ]:
                mutated = copy.deepcopy(rows)
                mutated[3][head.index(field)] = value
                with self.assertRaisesRegex(ValueError, error):
                    parse(mutated)


if __name__ == "__main__":
    unittest.main()
