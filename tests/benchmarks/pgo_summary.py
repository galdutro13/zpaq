"""Summarize complete paired rounds from pgo_a64.py."""
import csv
import json
from statistics import median
import sys
from pathlib import Path


def summarize(path):
    cases = {}
    for line in path.read_text().splitlines():
        name, series, i, key, size, r = json.loads(line)
        if not i:
            continue
        t = r["elapsed_ns"] / 1e9
        cpu = r["user_s"] + r["system_s"]
        cases.setdefault(name, {})[series, i, key] = (
            t * 1000, size / 1048576 / t, cpu, cpu / t, r["rss_bytes"] / 1048576)
    with path.with_suffix(".csv").open("w") as f:
        writer = csv.writer(f)
        writer.writerow(["case", "pair", "metric", "base", "target", "change_pct",
                         "series1_pct", "series2_pct", "noise_pct", "direction"])
        for case, rows in cases.items():
            if len(rows) != 80:
                raise ValueError(f"Incomplete case {case}")
            for a, b in ("BC", "BD", "CD", "CE", "DE", "BE"):
                for j, metric in enumerate(("ms", "MiB/s", "CPU_s", "CPU/wall", "RSS_MiB")):
                    def values(k):
                        return [rows[s, i, k][j] for s in range(2) for i in range(1, 9)]

                    def delta(x, y):
                        return [100 * (v / u - 1) for u, v in zip(values(x), values(y))]

                    diff = delta(a, b)
                    noise = median(map(abs, delta("C", "K")))
                    halves = diff[:8], diff[8:]
                    result = "inconclusivo"
                    for sign, label in ((1, "aumento"), (-1, "redução")):
                        if all(sign * median(h) > noise and sum(sign * v > 0 for v in h) >= 7
                               for h in halves):
                            result = label
                    writer.writerow([case, a + b, metric, median(values(a)), median(values(b)),
                                     median(diff), *map(median, halves), noise, result])


if __name__ == "__main__":
    summarize(Path(sys.argv[1]))
