#!/usr/bin/env python3
"""Audit model choice, native execution and interpreters separately from the timing build."""

import argparse
import csv
import itertools
import json
from pathlib import Path
from trace import write

from campaign import check

from build import BASE, VARIANTS


def rows(path):
    with path.open(newline="") as f:
        return list(csv.DictReader(f))


def index(row):
    return row["scope"], row["corpus"], int(row["level"]), row["op"]


def collect(root, levels):
    reference = {}
    details = []
    totals = []
    keys = set(
        itertools.product(("cli", "lib"), ("records", "source", "random"), levels, ("c", "d"))
    )
    for variant in VARIANTS:
        folder = root / variant
        meta = json.loads((folder / "build.json").read_text())
        check(
            meta["variant"] == variant
            and meta["defines"] == VARIANTS[variant] + ["ZPAQ_A64_TRACE"],
            ("variant", variant),
        )
        if variant == "A":
            check(meta["revision"] == BASE, "wrong reference")
        elif variant == "B":
            revision = meta["revision"]
        else:
            check(revision == meta["revision"], "unmatched revisions")
        data = rows(folder / "routes.csv")
        check(
            len(data) == len(keys) and {index(r) for r in data} == keys,
            ("missing scenarios", variant),
        )
        more = set(levels) & set(range(6, 10))
        if more:
            check(5 in levels, "compare aliases with level 5")
            aliases = rows(folder / "aliases.csv")
            expected = set(
                itertools.product(("cli", "lib"), ("records", "source", "random"), more)
            )
            check(
                len(aliases) == len(expected)
                and {(r["scope"], r["corpus"], int(r["level"])) for r in aliases} == expected
                and all(int(r["same_order_and_methods"]) == 1 for r in aliases),
                ("aliases", variant),
            )
        for r in data:
            kind, corpus, level, operation = index(r)
            raw = (
                (folder / "traces" / f"{kind}-{corpus}-{level}-{operation}.txt")
                .read_text()
                .splitlines()
            )
            blocks = [line for line in raw if line.startswith("@@block ")]
            counters = [line.split()[1:] for line in raw if line.startswith("@@counts ")]
            check(
                len(counters) == 1
                and counters[0]
                == [
                    r[k]
                    for k in (
                        "H_calls",
                        "P_calls",
                        "bits",
                        "batch_bytes",
                        "fallback_calls",
                        "fused_bits",
                    )
                ],
                ("raw counters", variant, index(r)),
            )
            exact = (
                blocks,
                tuple(
                    r[k]
                    for k in (
                        "main_bytes",
                        "requested",
                        "type_code",
                        "expanded",
                        "H_calls",
                        "P_calls",
                        "bits",
                    )
                ),
            )
            if variant == "A":
                reference[index(r)] = exact
            check(
                exact == reference[index(r)],
                ("different model or work", variant, index(r), reference[index(r)], exact),
            )
            check(
                int(r["jit_enabled"]) == int(variant in "BD")
                and int(r["native_enabled"]) == int(variant in "CD"),
                "feature selection",
            )
            total = {"H": int(r["H_calls"]), "P": int(r["P_calls"]), "COMP": int(r["bits"])}
            native_steps = int(r["P_native_steps"])

            def values(tag, raw=raw):
                return [s.split()[1:] for s in raw if s.startswith("@@" + tag + " ")]

            check(
                0 <= native_steps == sum(int(x[0]) for x in values("coupled"))
                and (
                    not native_steps
                    or (variant == "D" and operation == "d" and int(r["P_models"]) > 0)
                ),
                ("modeled PCOMP steps", variant, index(r)),
            )
            check(
                int(r["implicit_contexts"])
                == int(r["H_implicit"])
                == sum(int(x[0]) for x in values("one")),
                ("implicit context counter", variant, index(r)),
            )
            check(
                int(r["advanced_symbols"]) == sum(int(x[1]) for x in values("ahead")),
                ("advanced contexts", variant, index(r)),
            )
            literals = int(r["P_literals"])
            check(
                0 <= literals == sum(int(x[0]) for x in values("literals"))
                and (not literals or (variant == "D" and operation == "d")),
                ("literal runs", variant, index(r)),
            )
            native_steps += literals
            streamed = int(r["streamed_bytes"])
            check(
                0 <= streamed == sum(int(x[0]) for x in values("stream"))
                and streamed <= int(r["direct_write_bytes"])
                and (
                    not streamed
                    or (variant in ("C", "D") and operation == "d" and streamed >= 384 * 1024)
                ),
                ("streaming copy", variant, index(r)),
            )
            offsets = int(r["P_offsets"])
            check(
                0 <= offsets == sum(int(x[0]) for x in values("offsets"))
                and (not offsets or (variant == "D" and operation == "d")),
                ("offset symbols", variant, index(r)),
            )
            native_steps += offsets
            jit = {}
            for step, n in total.items():
                plain = int(r[step + "_plain"])
                fallback = int(r[step + "_fallback"])
                deferred = int(r[step + "_deferred"])
                jit[step] = (
                    n - plain - fallback - deferred - (native_steps if step == "P" else 0)
                )
                check(
                    min(plain, fallback, deferred, jit[step]) >= 0,
                    ("route partition", variant, index(r)),
                )
                if variant in "AC":
                    check(plain == n and not jit[step], ("unexpected JIT", variant, index(r)))
                else:
                    check(plain == 0, ("plain interpreter counted in JIT", variant, index(r)))
                implicit = int(r["implicit_contexts"]) if step == "H" else 0
                check(
                    implicit >= 0 and implicit <= jit[step],
                    ("implicit context", variant, index(r)),
                )
                check(
                    jit[step] == implicit or int(r[step + "_models"]) > 0,
                    ("no code image", variant, step, index(r)),
                )
            check(
                int(r["batch_bytes"]) <= jit["P"] and int(r["fused_bits"]) <= jit["COMP"],
                "batch accounting",
            )
            check(
                int(r["lazy2_images"]) + int(r["inverse_images"]) <= int(r["P_models"]),
                "postprocessor accounting",
            )
            check(
                int(r["implicit_contexts"]) * 8 <= int(r["fused_bits"]), "implicit HCOMP count"
            )
            check(int(r["advanced_symbols"]) <= jit["H"], "advance count")
            expected_vm = jit["H"] - int(r["implicit_contexts"]) + int(r["P_entries"])
            check(int(r["vm_entries"]) == expected_vm, ("direct entries", r, expected_vm))
            details.append(
                dict(variant=variant, **r, **{s + "_jit": v for s, v in jit.items()})
            )
        main = [d for d in details if d["variant"] == variant and int(d["level"]) <= 5]
        total = {"variant": variant, "cells": len(main)}
        for step in ("H", "P", "COMP"):
            for suffix in ("jit", "plain", "fallback", "deferred"):
                name = step + "_" + suffix
                total[name] = sum(int(d[name]) for d in main)
        for key in (
            "batch_bytes",
            "fused_bits",
            "fallback_calls",
            "P_entries",
            "P_native_steps",
            "P_literals",
            "P_offsets",
            "streamed_bytes",
            "lazy2_images",
            "inverse_images",
            "implicit_contexts",
            "advanced_symbols",
            "vm_entries",
            "unique_code_bytes",
        ):
            total[key] = sum(int(d[key]) for d in main)
        if variant in "BD" and set(range(6)).issubset(levels):
            check(
                min(
                    total["H_jit"],
                    total["P_jit"],
                    total["COMP_jit"],
                    total["batch_bytes"],
                    total["fused_bits"],
                )
                > 0,
                ("inactive JIT", variant),
            )
        totals.append(total)
    write(root / "all-routes.csv", details)
    write(root / "main-counts.csv", totals)
    for total in totals:
        print(total)
    print("route records", len(details), "matched all expanded blocks and transition counts")
    return details, totals


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("root", type=Path)
    p.add_argument("--levels", nargs="+", type=int, choices=range(10), default=list(range(10)))
    args = p.parse_args()
    collect(args.root, args.levels)


if __name__ == "__main__":
    main()
