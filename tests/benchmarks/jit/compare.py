"""Paired timings for libzpaq on a single native x86-64 runner."""
import csv
import hashlib
import random
import statistics
import subprocess
from pathlib import Path

cases = [(str(i) + "0", kind) for i in range(6) for kind in ("records", "random")]
rng = random.Random(715)
golden = {}
with open("results/raw.csv", "w") as f:
    writer = csv.writer(f)
    writer.writerow("method input pair order variant encode_ns decode_ns bytes sha256".split())
    for rep in range(11):  # pair 0 warms up, alternate order for the next ten
        rng.shuffle(cases)
        for method, kind in cases:
            variants = ["nojit", "jit"]
            if (rep + int(method[0]) + (kind == "random")) % 2:
                variants.reverse()
            for order, variant in enumerate(variants):
                cmd = ["./" + variant, method, kind, "131072"]
                enc, dec = map(int, subprocess.check_output(cmd).split())
                data = Path("archive.zpaq").read_bytes()
                if not data or data != golden.setdefault((method, kind), data):
                    raise ValueError((method, kind, rep, variant))
                writer.writerow([method, kind, rep, order, variant, enc, dec,
                                 len(data), hashlib.sha256(data).hexdigest()])
                f.flush()
        print("Finished pair", rep, flush=True)

with open("results/raw.csv") as f:
    rows = [r for r in csv.DictReader(f) if int(r["pair"])]
with open("results/summary.csv", "w") as f:
    w = csv.writer(f)
    w.writerow("level corpus operation nojit_ms jit_ms speedup pair_median wins".split())
    print("| Level | Input | Operation | NOJIT ms | JIT ms | Speedup | Wins / 10 |")
    print("|---|---|---|---:|---:|---:|---:|")
    for m, k in sorted(cases):
        for op in ("encode", "decode"):
            times = [[int(r[op+"_ns"])/1e6 for r in rows if
                      (r["method"], r["input"], r["variant"]) == (m, k, v)]
                     for v in ("nojit", "jit")]
            a, b = map(statistics.median, times)
            ratios = [u/v for u, v in zip(*times, strict=True)]
            if len(ratios) != 10:
                raise ValueError("missing pairs")
            wins = sum(v > 1 for v in ratios)
            w.writerow([m[0], k, op, a, b, a/b, statistics.median(ratios), wins])
            print(f"| {m[0]} | {k} | {op} | {a:.4f} | {b:.4f} | {a/b:.3f}x | {wins} |")
