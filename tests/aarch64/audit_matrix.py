#!/usr/bin/env python3
"""Recompute the complete matrix using exact arithmetic, independently of summarize.py."""

import argparse
import csv
import hashlib
import itertools
import json
import math
from collections import Counter, defaultdict
from fractions import Fraction as Q
from pathlib import Path

BASE = "291bc0c6ca21e20724a1f00fb15e98d14c4bee7a"
FLAGS = {
    "A": [],
    "B": ["ZPAQ_JIT_A64"],
    "C": ["ZPAQ_NATIVE_A64"],
    "D": ["ZPAQ_JIT_A64", "ZPAQ_NATIVE_A64"],
}
CODE = Path(__file__).resolve().parent


def expect(condition, item):
    if not condition:
        raise ValueError(item)


def load(path):
    return json.loads(path.read_text())


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def table(path):
    with path.open(newline="") as f:
        return list(csv.DictReader(f))


def scenario(row):
    return tuple(row[k] for k in ("scope", "corpus", "level", "op"))


def quantile(values, t=Q(1, 2)):
    ordered = sorted(values)
    i, a = divmod(t * (len(ordered) - 1), 1)
    return ordered[i] if not a else ordered[i] * (1 - a) + ordered[i + 1] * a


def compare(row, field, value):
    if value is None:
        expect(row[field] == "", (field, row[field]))
    else:
        expect(
            math.isclose(float(row[field]), float(value), abs_tol=5.1e-8, rel_tol=2e-12),
            (scenario(row), field, row[field], float(value)),
        )


def collect(folder, build=None, release=True):
    paths = list(folder.glob("run-*.json"))
    expect(len(paths) == 1, "campaign identity")
    cfg = load(paths[0])
    std = load(CODE / "frozen.json")
    a, b = cfg["reference"], cfg["candidate"]
    label = a + "/" + b
    expect(a != b and cfg["series"] == ["control", "s1", "s2"], (label, "series"))
    expect(
        cfg["required_power"] == "ac" and cfg["seed"] == 715 and cfg["threads"] == 1,
        (label, "power, seed or threads"),
    )
    expect(
        cfg.get("isolation") == "complete-cell-1"
        and cfg["repeat"] == cfg["bytes_override"] == 0
        and "methods" not in cfg
        and "operations_per_process" not in cfg,
        (label, "configuration"),
    )
    expect(
        cfg["env"] == {"LC_ALL": "C", "TZ": "UTC", "SOURCE_DATE_EPOCH": "1797595200"},
        "environment",
    )
    expect(
        cfg["scope"] == ["cli", "lib"]
        and cfg["levels"] == list(range(6))
        and cfg["kinds"] == ["records", "source", "random"]
        and cfg["operations"] == ["c", "d"],
        (label, "declared grid"),
    )
    required = {
        "campaign.py",
        "build.py",
        "bench.cpp",
        "summarize.py",
        "isolation.py",
        "frozen.json",
    }
    expect(required <= cfg["scripts"].keys(), (label, "source inventory"))
    expect(
        cfg["hardware"]["machdep.cpu.brand_string"] == "Apple M5"
        and cfg["system"].startswith("macOS-")
        and "arm64" in cfg["system"],
        (label, "target"),
    )
    variants = {key: load(folder / (key + ".json")) for key in sorted({"A", a, b})}
    for name, meta in variants.items():
        expect(
            meta["name"] == name and meta["reference"] == BASE, (name, "build name/reference")
        )
        for field in ("compiler", "flags", "macos", "cpu", "env", "driver"):
            expect(meta[field] == variants["A"][field], (name, "build", field))
        if name == "A":
            expect(meta["revision"] == BASE and not meta["defines"], "interpreter")
        if release:
            expect(
                name in FLAGS and meta["variant"] == name and meta["defines"] == FLAGS[name],
                (name, "flags"),
            )
        if build:
            expect(meta == load(build / (name + ".json")), (name, "frozen metadata"))
            for binary, sig in meta["hashes"].items():
                expect(sig == digest(build / name / binary), (name, binary))
    expect(variants["A"]["driver"] == cfg["scripts"]["bench.cpp"], (label, "driver mismatch"))
    if release:
        expect(
            set(cfg["scripts"])
            == {
                p.name
                for p in CODE.iterdir()
                if p.suffix in {".cpp", ".py", ".json", ".h", ".hpp"}
            },
            (label, "missing script"),
        )
        for script, sig in cfg["scripts"].items():
            expect(digest(CODE / script) == sig, ("changed script", script))
        expect(
            len({v["revision"] for k, v in variants.items() if k != "A"}) == 1,
            "mixed candidates",
        )
    keys = set(
        itertools.product(("cli", "lib"), ("records", "source", "random"), "012345", "cd")
    )
    expect(len(keys) == 72 and len(std["cases"]) == 36, "matrix size")
    for key, meta in std["cases"].items():
        record = load(folder / "cases" / (key + ".json"))
        expect(
            record == dict(meta, name=key, sources=std["sources"] if "-source-" in key else []),
            key,
        )
    expect(
        len(cfg["records"]) == 216 and set(cfg["intermediate"]) == set(cfg["records"]),
        "telemetry",
    )
    ac = "Now drawing from 'AC Power'"
    expect(cfg["start"]["power"] == cfg["end"]["power"] == ac, "AC")
    busy = []
    groups = defaultdict(dict)
    for series in ("control", "s1", "s2"):
        chunks = defaultdict(list)
        for row in table(folder / (series + ".csv")):
            chunks[scenario(row)].append(row)
        expect(chunks.keys() == keys, "incomplete matrix")
        for k, items in chunks.items():
            scope, _corpus, level, _op = k
            ident = "-".join(k[:-1])
            size = std["cases"][ident]
            probe = "-".join((series, *k))
            start, finish = cfg["records"][probe]
            probes = [start, *cfg["intermediate"][probe], finish]
            expect(
                all(not x["other"] and x["power"] == ac for x in probes),
                (probe, "interference"),
            )
            expect(
                cfg["start"]["time"] <= start["time"] <= finish["time"] <= cfg["end"]["time"],
                (probe, "outside campaign"),
            )
            expect(
                [x["time"] for x in probes] == sorted(x["time"] for x in probes),
                (probe, "telemetry order"),
            )
            expect(
                [row["utc"] for row in items] == sorted(row["utc"] for row in items),
                (probe, "observation order"),
            )
            busy.append((start["time"], finish["time"], probe))
            count = 8 if scope == "cli" else 21
            per = 16 if scope == "lib" and not int(level) else 1
            expect(len(items) == 2 * (count + 1), (k, "pair count"))
            pairs = []
            for ix in range(count + 1):
                left, right = items[2 * ix : 2 * ix + 2]
                expect(left["slot"] == "0" and right["slot"] == "1", ("order", probe, ix))
                if not ix % 2:
                    left, right = right, left
                for role, row in (("A", left), ("B", right)):
                    expect(
                        (row["series"], row["pair"], row["role"], row["binary"])
                        == (
                            series,
                            str(ix),
                            role,
                            b if role == "B" and series != "control" else a,
                        ),
                        (probe, ix, role),
                    )
                    expect(
                        (
                            row["threads"],
                            int(row["loops"]),
                            int(row["input_bytes"]),
                            int(row["output_bytes"]),
                        )
                        == ("1", per, size["bytes"], size["archive_bytes"]),
                        (probe, ix, "size"),
                    )
                    expect(start["time"] <= row["utc"] <= finish["time"], (probe, ix, "time"))
                    wall, cpu, rss, proc = (
                        Q(row[key]) for key in ("wall_ns", "cpu_ns", "rss_bytes", "proc_ns")
                    )
                    expect(
                        wall > 0 and rss > 0 and cpu >= 0 and proc >= per * wall,
                        (probe, "resources"),
                    )
                if ix:
                    pairs.append((left, right))
            groups[k][series] = pairs
    busy.sort()
    expect(all(x[1] <= y[0] for x, y in itertools.pairwise(busy)), "overlapping series")
    totals = Counter()
    published = table(folder / "summary.csv")
    expect(len(published) == 72 and {scenario(row) for row in published} == keys, "summary")
    recorded = table(folder / "pairs.csv")
    pairs = {(scenario(row), row["series"], int(row["pair"])): row for row in recorded}
    expect(len(pairs) == len(recorded) == 3132, "pairs.csv")
    for result in published:
        key = scenario(result)
        spec = std["cases"]["-".join(key[:3])]
        meta = ("1", str(spec["bytes"]), str(spec["archive_bytes"]))

        def dimensions(row):
            return tuple(row[k] for k in ("threads", "input_bytes", "archive_bytes"))

        expect(dimensions(result) == meta, (key, "summary dimensions"))
        measured = groups[key]
        required = 7 if key[0] == "cli" else 19
        ratios = {}
        deltas = {}
        for series, items in measured.items():
            r = []
            d = []
            for p, (left, right) in enumerate(items, 1):
                row = pairs[key, series, p]
                expect(dimensions(row) == meta, (key, series, p, "pair dimensions"))
                expect(row["order"] == ("AB" if p % 2 else "BA"), "slot")
                x, y = Q(left["wall_ns"]), Q(right["wall_ns"])
                r.append(x / y)
                d.append((y - x) * 100 / x)
                for field, v in zip(
                    ("A_ms", "B_ms", "x", "delta_pct"),
                    (x / 10**6, y / 10**6, r[-1], d[-1]),
                    strict=True,
                ):
                    compare(row, field, v)
            ratios[series] = r
            deltas[series] = d
        noise = quantile(map(abs, deltas["control"]))
        metrics = {
            "AA_noise_pct": noise,
            "min_wins": required,
            "pairs_series": len(ratios["control"]),
        }
        fast = slow = target = True
        for n in (1, 2):
            s = "s" + str(n)
            r = ratios[s]
            delta = quantile(deltas[s])
            wins = sum(v > 1 for v in r)
            hits = sum(v >= 5 for v in r)
            fast &= delta < -noise and wins >= required
            slow &= delta > noise and sum(v < 1 for v in r) >= required
            target &= hits >= required and quantile(r) >= 5
            metrics[s + "_x"] = quantile(r)
            metrics[s + "_pct"] = delta
            metrics["wins" + str(n)] = wins
            metrics["five" + str(n)] = hits
        verdict = (
            "5x" if fast and target else "faster" if fast else "slower" if slow else "open"
        )
        expect(verdict == result["status"], (key, verdict, result["status"]))
        totals[verdict] += 1
        pool = measured["s1"] + measured["s2"]
        values = ratios["s1"] + ratios["s2"]
        for j, role in enumerate("AB"):
            for src, col, den in (
                ("wall_ns", "ms", 10**6),
                ("cpu_ns", "cpu_ms", 10**6),
                ("rss_bytes", "RSS_MiB", 2**20),
            ):
                metrics[role + "_" + col] = quantile(Q(pair[j][src]) for pair in pool) / den
            metrics[role + "_MiBs"] = (
                int(result["input_bytes"]) * 1000 / metrics[role + "_ms"] / 2**20
            )
            metrics[role + ("A" if j else "B") + "_x"] = quantile(
                ratios["s1"][j::2] + ratios["s2"][j::2]
            )
        cpu = [Q(x["cpu_ns"]) / Q(y["cpu_ns"]) for x, y in pool if Q(y["cpu_ns"])]
        order = metrics["AB_x"] / metrics["BA_x"]
        metrics.update(
            speedup=quantile(values),
            p10_x=quantile(values, Q(1, 10)),
            p90_x=quantile(values, Q(9, 10)),
            ms_at_5x=metrics["A_ms"] / 5,
            additional_x=5 / quantile(values),
            order_spread_pct=(max(order, 1 / order) - 1) * 100,
            cpu_x=quantile(cpu) if cpu else None,
        )
        size = len(values)
        rank = 0
        while sum(math.comb(size, i) for i in range(rank + 1)) * 40 <= 2**size:
            rank += 1
        metrics.update(nominal_lo=sorted(values)[rank - 1], nominal_hi=sorted(values)[-rank])
        for field, v in metrics.items():
            compare(result, field, v)
    return {
        "pair": label,
        "start": cfg["start"]["time"],
        "end": cfg["end"]["time"],
        "manifest": digest(paths[0]),
        "config": {
            k: cfg[k] for k in ("system", "hardware", "power_profile", "python", "scripts")
        },
        "counts": dict(totals),
        "warmups": 216,
        "control": 1044,
        "measured": 2088,
        "summaries": digest(folder / "summary.csv"),
        "raw": {s: digest(folder / (s + ".csv")) for s in cfg["series"]},
        "binaries": {k: meta["hashes"] for k, meta in variants.items()},
        "retries": sum(cfg["retries"].values()),
    }


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("folders", type=Path, nargs="+")
    ap.add_argument("--build", type=Path)
    ap.add_argument("--diagnostic", action="store_true")
    ap.add_argument("--out", type=Path)
    args = ap.parse_args()
    checks = []
    for folder in args.folders:
        info = collect(folder, args.build, not args.diagnostic)
        checks.append(info)
        print(info["pair"], info["counts"], "OK", flush=True)
    if args.out:
        args.out.write_text(json.dumps(checks, indent=2, sort_keys=True) + "\n")
