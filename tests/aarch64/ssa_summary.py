#!/usr/bin/env python3
"""Check the crossover and show both the baseline and difference per pass."""

import csv
import sys
from collections import defaultdict
from statistics import median


def rows(path):
    matches = defaultdict(dict)
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            key = tuple(row[k] for k in ("id", "left", "right", "series", "round"))
            role = int(row["role"])
            if (
                role in matches[key]
                or (int(row["series"]) + int(row["round"]) + int(row["slot"])) % 2 != role
            ):
                raise ValueError(("pair", key))
            matches[key][role] = row
    if len(matches) != 16 * 28 * 44:
        raise ValueError(("count", len(matches)))
    groups = defaultdict(list)
    for (name, left, right, series, step), pair in matches.items():
        if len(pair) != 2:
            raise ValueError(("incomplete", name, left, right, series, step))
        if int(step):
            groups[(name, int(left), int(right))].append((pair[0], pair[1]))
    for (name, left, right), pairs in groups.items():
        if len(pairs) != 42:
            raise ValueError("length")
        a, b = pairs[0]

        def mid(role, field, pairs=pairs):
            return round(median(float(x[role][field]) for x in pairs), 4)

        def ratio(field, series=0, a=a, b=b, pairs=pairs):
            if float(a[field]) * float(b[field]) == 0:
                return ""
            return round(
                median(
                    float(i[field]) / float(j[field])
                    for i, j in pairs
                    if not series or int(i["series"]) == series
                ),
                5,
            )

        yield dict(
            id=name,
            left=left,
            right=right,
            before=a["mask"],
            after=b["mask"],
            registers=b["registers"],
            words_a=a["words"],
            words_b=b["words"],
            loads=b["stack_loads"],
            stores=b["stack_stores"],
            build_a=mid(0, "compile_ns"),
            build_b=mid(1, "compile_ns"),
            ns_byte_a=mid(0, "ns_byte"),
            ns_byte_b=mid(1, "ns_byte"),
            vm_x=ratio("ns_byte"),
            vm1=ratio("ns_byte", 1),
            vm2=ratio("ns_byte", 2),
            ns_bit_a=mid(0, "ns_bit"),
            ns_bit_b=mid(1, "ns_bit"),
            comp_x=ratio("ns_bit"),
            comp1=ratio("ns_bit", 1),
            comp2=ratio("ns_bit", 2),
        )


if __name__ == "__main__":
    data = sorted(rows(sys.argv[1]), key=lambda r: (r["id"], r["left"], r["right"]))
    out = csv.DictWriter(sys.stdout, fieldnames=data[0].keys())
    out.writeheader()
    out.writerows(data)
