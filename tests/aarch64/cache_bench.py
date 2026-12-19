#!/usr/bin/env python3
"""Repeated process crossover for cache.cpp rebind."""

import csv
import itertools
import subprocess
import sys
from statistics import median


def main(a, b):
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(
        "series pair slot role workers distinct entries hits initial_ns repeated_ns code_bytes rss_bytes".split()
    )
    for n, distinct in itertools.product((1, 4, 8), (0, 1)):
        for series in ("control", "s1", "s2"):
            ratios = []
            for pair in range(22):
                times = {}
                for slot in (0, 1):
                    role = "B" if slot == pair % 2 else "A"
                    binary = b if role == "B" and series != "control" else a
                    values = (
                        subprocess.check_output(
                            [binary, "rebind", str(n), str(distinct)], text=True, timeout=20
                        )
                        .strip()
                        .split(",")
                    )
                    if len(values) != 8:
                        raise ValueError(values)
                    writer.writerow([series, pair, slot, role, *values])
                    times[role] = int(values[5])
                if pair:
                    ratios.append(times["A"] / times["B"])
            print(
                n,
                distinct,
                series,
                round(median(ratios), 2),
                sum(x > 1 for x in ratios),
                file=sys.stderr,
            )
            sys.stdout.flush()


if __name__ == "__main__":
    main(*sys.argv[1:])
