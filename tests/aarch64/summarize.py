#!/usr/bin/env python3
"""Recompute all estimates from complete pairs, without trimming outliers."""

import collections
import csv
import json
import math
import statistics
from pathlib import Path
from types import SimpleNamespace

from campaign import (
    ENV,
    FROZEN,
    check_builds,
    check_case,
    make_data,
    matches_power,
    sha,
)

med = statistics.median


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def intervals(r):
    # Unadjusted, nominal >=95% distribution-free order-statistic interval for
    # the population median IF pairs were iid. We report this as a sensitivity
    # diagnostic; clock drift and dependent loads make it non-causal.
    xs = sorted(r)
    n = len(xs)
    k = -1
    for j in range((n + 1) // 2):
        prob = sum(math.comb(n, i) for i in range(j + 1)) / 2**n
        if prob <= 0.025:
            k = j
    return (xs[k], xs[-k - 1]) if k >= 0 else (None, None)


def quantile(v, frac):
    v = sorted(v)
    t = (len(v) - 1) * frac
    k = int(t)
    return v[k] + (v[min(k + 1, len(v) - 1)] - v[k]) * (t - k)


def writer(dest, rows):
    with dest.open("w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]), lineterminator="\n")
        w.writeheader()
        for row in rows:
            w.writerow({k: round(v, 7) if isinstance(v, float) else v for k, v in row.items()})


def read(dest, series):
    cases = collections.defaultdict(dict)
    for name in series:
        with (dest / (name + ".csv")).open() as raw:
            rows = list(csv.DictReader(raw))
        require(rows and len(rows) % 2 == 0, ("missing observation", name))
        for a, b in zip(rows[0::2], rows[1::2], strict=True):
            fields = (
                "series scope corpus level op threads input_bytes output_bytes pair loops".split()
            )
            require(all(a[k] == b[k] for k in fields), "mismatched pair")
            require(a["series"] == name and a["slot"] == "0" and b["slot"] == "1", "slot")
            p = int(a["pair"])
            require(a["role"] + b["role"] == ("AB" if p % 2 else "BA"), "pair order")
            if a["role"] == "B":
                a, b = b, a
            if name == "control":
                require(a["binary"] == b["binary"], "control")
            else:
                require(a["binary"] != b["binary"], "same binary")
            for row in [a, b]:
                for key in ("wall_ns", "proc_ns", "rss_bytes", "cpu_ns"):
                    require(math.isfinite(float(row[key])), "non-finite timing")
                require(
                    int(row["loops"]) >= 1
                    and float(row["proc_ns"]) >= float(row["wall_ns"]) * int(row["loops"]),
                    "invalid process interval",
                )
                require(
                    float(row["wall_ns"]) > 0
                    and float(row["rss_bytes"]) > 0
                    and float(row["cpu_ns"]) >= 0,
                    "timing",
                )
            group = tuple(a[k] for k in fields[1:8])
            collection = cases[group].setdefault(name, [])
            require(len(collection) == p, "missing or duplicated pair")
            collection.append((a, b))
    for g, m in cases.items():
        require(set(m) == set(series), ("series missing", g))
        require(len({len(v) for v in m.values()}) == 1, "different counts")
        for v in m.values():
            require(len(v) > 1 and int(v[0][0]["pair"]) == 0, "warmup")
            for left, right in v:
                for k in ("loops", "binary"):
                    require(left[k] == v[0][0][k] and right[k] == v[0][1][k], "different warmup")
            v.pop(0)
    return cases


def ratio(pair, key="wall_ns"):
    a, b = pair
    return float(a[key]) / float(b[key])


def delta(pair):
    return 100 * (1 / ratio(pair) - 1)


def verify(dest, series, main=False):
    """Reject missing scenarios, changed conditions, mixed builds and misordered pairs."""
    configs = list(dest.glob("run-*.json"))
    require(len(configs) == 1, "need exactly one complete campaign record")
    cfg = json.loads(configs[0].read_text())
    require(cfg["series"] == series, "series configuration")
    require(cfg["env"] == ENV, "environment")
    # The frozen release benchmark is always seed 715. Validation on other
    # seeds requires separate sizes and regenerating each synthetic input.
    extra_seed = cfg["seed"] != 715
    if extra_seed:
        require(
            not main and cfg["bytes_override"] > 0 and "source" not in cfg["kinds"],
            "nonstandard seed",
        )
        validation = {
            k: sha(make_data(k, cfg["bytes_override"], None, cfg["seed"])[0]) for k in cfg["kinds"]
        }
    power = cfg["start"]["power"]
    source = cfg.get("required_power", "ac")
    require(matches_power(power, source) and cfg["end"]["power"] == power, "power changed")
    require(not main or source == "ac", "release matrix requires AC power")
    a, b = cfg["reference"], cfg["candidate"]
    infos = {
        x: json.loads((dest / (x + ".json")).read_text())
        for x in {"A", a, b}
        if x in {"A", a} or series != ["control"]
    }
    for name, info in infos.items():
        require(name == info["name"], "wrong binary manifest")
    check_builds(infos, SimpleNamespace(**cfg))
    cases = read(dest, series)
    # Check even discarded warm-up pairs against the configured executable and clock.
    for series_name in series:
        with (dest / (series_name + ".csv")).open() as raw:
            for item in csv.DictReader(raw):
                label = (
                    f"{series_name}-{item['scope']}-{item['corpus']}-{item['level']}-{item['op']}"
                )
                limits = cfg["records"][label]
                require(
                    len(limits) == 2 and limits[0]["time"] <= item["utc"] <= limits[1]["time"],
                    "telemetry",
                )
    keys = {
        (s, k, str(level), op)
        for s in cfg["scope"]
        for k in cfg["kinds"]
        for level in cfg["levels"]
        for op in cfg["operations"]
    }
    require(len(cases) == len(keys) and {g[:4] for g in cases} == keys, "incomplete scenarios")
    if main:
        require(
            len(keys) == 72
            and len({g[:3] for g in keys}) == 36
            and {f"{s}-{k}-{level}" for s, k, level, _ in keys} == set(FROZEN["cases"])
            and set(cfg["operations"]) == {"c", "d"}
            and cfg["threads"] == 1
            and not cfg["bytes_override"]
            and not cfg["repeat"]
            and "methods" not in cfg
            and "operations_per_process" not in cfg,
            "main matrix configuration",
        )
    require(len(cfg["records"]) == len(series) * len(cases), "missing telemetry")
    guards = cfg.get("intermediate", {})
    if cfg.get("isolation"):
        require(cfg["isolation"] == "complete-cell-1", "unknown isolation")
        require(set(guards) == set(cfg["records"]), "missing isolation probes")
        expected = {f"{scope}-{kind}-{level}-{op}" for scope, kind, level, op in keys}
        require(set(cfg["retries"]) == expected, "retry count")
        for label, count in cfg["retries"].items():
            require(type(count) is int and count >= 0, "retry count")
            for attempt in range(count):
                old = dest / "interrupted" / f"{label}-{attempt}.json"
                require(old.is_file(), "missing interrupted attempt")
                obj = json.loads(old.read_text())
                require(
                    obj["series"] == series
                    and any(r["other"] for group in obj["samples"].values() for r in group),
                    "retry without interference",
                )
    for (scope, kind, level, op, threads, n, z), m in cases.items():
        ident = f"{scope}-{kind}-{level}"
        data = json.loads((dest / "cases" / (ident + ".json")).read_text())
        require(
            data["name"] == ident and int(n) == data["bytes"] and int(z) == data["archive_bytes"],
            "case mismatch",
        )
        if extra_seed:
            require(data["input_sha256"] == validation[kind], "validation input differs")
        if main or (
            ident in FROZEN["cases"] and not cfg["bytes_override"] and not cfg.get("methods")
        ):
            check_case(data)
        require(int(threads) == cfg["threads"], "thread mismatch")
        loops = cfg.get("operations_per_process", 16 if scope == "lib" and level == "0" else 1)
        for s, rows in m.items():
            probes = cfg["records"][f"{s}-{ident}-{op}"]
            interior = guards.get(f"{s}-{ident}-{op}", [])
            all_probes = [probes[0], *interior, probes[-1]]
            require(len(probes) == 2 and all(p["power"] == power for p in all_probes), "power")
            require(not any(p["other"] for p in all_probes), "other measurement during series")
            require(
                all(
                    x["time"] <= y["time"] for x, y in zip(all_probes, all_probes[1:], strict=False)
                ),
                "probe order",
            )
            require(len(rows) == (cfg["repeat"] or (8 if scope == "cli" else 21)), "sample count")
            for left, r in rows:
                require(
                    left["binary"] == a and r["binary"] == (a if s == "control" else b),
                    "role mismatch",
                )
                for item in (left, r):
                    require(int(item["loops"]) == loops, "loops")
                    require(probes[0]["time"] <= item["utc"] <= probes[1]["time"], "clock")
    if main:
        require(sum(len(next(iter(m.values()))) for m in cases.values()) == 1044, "pair count")
    return cases


def calibration(dest):
    cases = verify(dest, ["control"], True)
    stats = []
    for (scope, kind, level, op, _threads, n, z), m in cases.items():
        rows = m["control"]
        values = [float(q["wall_ns"]) / 1e6 for pair in rows for q in pair]
        stats.append(
            dict(
                scope=scope,
                corpus=kind,
                level=level,
                op=op,
                pairs=len(rows),
                ms=med(values),
                noise_pct=med(abs(delta(p)) for p in rows),
                speedup=med(ratio(p) for p in rows),
                input_bytes=n,
                archive_bytes=z,
            )
        )
    writer(dest / "control-summary.csv", stats)
    print(len(cases), "verified control cells, 1044 useful pairs, 72 warm-ups")
    print("AA median absolute noise", med(row["noise_pct"] for row in stats))
    run = json.loads(next(dest.glob("run-*.json")).read_text())
    from datetime import datetime

    elapsed = (
        datetime.fromisoformat(run["end"]["time"]) - datetime.fromisoformat(run["start"]["time"])
    ).total_seconds()
    with (dest / "control.csv").open() as raw:
        total = sum(float(v["proc_ns"]) for v in csv.DictReader(raw)) / 1e9
    print(
        "AA elapsed s",
        elapsed,
        "measured processes s",
        total,
        "setup and checks s",
        elapsed - total,
        "estimated three-series matrix s before speedups",
        elapsed * 3,
    )
    for row in stats:
        if row["corpus"] == "records" and row["level"] in ("0", "1", "5"):
            print(row)


def summarize(dest, main=False):
    control, s1, s2 = "control", "s1", "s2"
    cases = verify(dest, [control, s1, s2], main)
    final = []
    pairs = []
    for g, m in cases.items():
        scope, kind, level, op, threads, n, z = g
        attrs = dict(
            scope=scope,
            corpus=kind,
            level=int(level),
            op=op,
            threads=int(threads),
            input_bytes=int(n),
            archive_bytes=int(z),
        )
        meta = json.loads((dest / "cases" / f"{scope}-{kind}-{level}.json").read_text())
        require(int(n) == meta["bytes"] and int(z) == meta["archive_bytes"], "size mismatch")
        for series, rows in m.items():
            for a, b in rows:
                pairs.append(
                    {
                        **attrs,
                        "series": series,
                        "pair": int(a["pair"]),
                        "order": ("AB" if a["slot"] == "0" else "BA"),
                        "A_ms": float(a["wall_ns"]) / 1e6,
                        "B_ms": float(b["wall_ns"]) / 1e6,
                        "x": ratio((a, b)),
                        "delta_pct": delta((a, b)),
                    }
                )
        sz = len(m[s1])
        need = {8: 7, 21: 19}.get(sz)
        require(need is not None, "formal series require 8 or 21 pairs")
        noise = med(abs(delta(p)) for p in m[control])
        speeds = [[ratio(p) for p in m[x]] for x in [s1, s2]]
        deltas = [med(delta(p) for p in m[x]) for x in [s1, s2]]
        up = all(
            d < -noise and sum(x > 1 for x in rs) >= need
            for d, rs in zip(deltas, speeds, strict=True)
        )
        down = all(
            d > noise and sum(x < 1 for x in rs) >= need
            for d, rs in zip(deltas, speeds, strict=True)
        )
        target = up and all(med(rs) >= 5 and sum(x >= 5 for x in rs) >= need for rs in speeds)
        combined = m[s1] + m[s2]
        values = [ratio(p) for p in combined]
        lo, hi = intervals(values)

        def center(which, k, unit, pairs=combined):
            return med(float(p[which][k]) for p in pairs) / unit

        aa = center(0, "wall_ns", 1e6)
        bb = center(1, "wall_ns", 1e6)
        acpu = center(0, "cpu_ns", 1e6)
        bcpu = center(1, "cpu_ns", 1e6)
        orders = [med(ratio((a, b)) for a, b in combined if a["slot"] == str(i)) for i in (0, 1)]
        cpu = [ratio(p, "cpu_ns") for p in combined if float(p[1]["cpu_ns"]) > 0]
        final.append(
            {
                **attrs,
                "AB_x": orders[0],
                "BA_x": orders[1],
                "order_spread_pct": 100 * (max(orders) / min(orders) - 1),
                "cpu_x": med(cpu) if cpu else None,
                "pairs_series": sz,
                "min_wins": need,
                "AA_noise_pct": noise,
                "A_ms": aa,
                "B_ms": bb,
                "A_MiBs": int(n) * 1000 / 2**20 / aa,
                "B_MiBs": int(n) * 1000 / 2**20 / bb,
                "A_cpu_ms": acpu,
                "B_cpu_ms": bcpu,
                "A_RSS_MiB": center(0, "rss_bytes", 2**20),
                "B_RSS_MiB": center(1, "rss_bytes", 2**20),
                "speedup": med(values),
                "s1_x": med(speeds[0]),
                "s2_x": med(speeds[1]),
                "s1_pct": deltas[0],
                "s2_pct": deltas[1],
                "wins1": sum(x > 1 for x in speeds[0]),
                "wins2": sum(x > 1 for x in speeds[1]),
                "five1": sum(x >= 5 for x in speeds[0]),
                "five2": sum(x >= 5 for x in speeds[1]),
                "p10_x": quantile(values, 0.1),
                "p90_x": quantile(values, 0.9),
                "nominal_lo": lo,
                "nominal_hi": hi,
                "ms_at_5x": aa / 5,
                "additional_x": 5 / med(values),
                "status": "5x" if target else "faster" if up else "slower" if down else "open",
            }
        )
    writer(dest / "summary.csv", final)
    writer(dest / "pairs.csv", pairs)
    print(
        len(final),
        "cells;",
        len(pairs),
        "measured pairs;",
        collections.Counter(x["status"] for x in final),
    )
    for scope in dict.fromkeys(row["scope"] for row in final):
        for kind in dict.fromkeys(row["corpus"] for row in final):
            print(
                scope,
                kind,
                " ".join(
                    f"{r['level']}{r['op']} {r['speedup']:.2f}{dict(open='?', faster='+', slower='!').get(r['status'], '*')}"
                    for r in final
                    if r["scope"] == scope and r["corpus"] == kind
                ),
            )
    return final


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser()
    parser.add_argument("result", type=Path)
    parser.add_argument("--main", action="store_true", help="require the complete frozen matrix")
    parser.add_argument("--calibrate", action="store_true", help="A/A control only")
    args = parser.parse_args()
    if args.calibrate:
        calibration(args.result)
    else:
        summarize(args.result, args.main)
