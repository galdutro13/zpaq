"""Compare one A/A control and two independent A/B series. Write CSV to stdout."""
import argparse
import csv
from pathlib import Path
import sys

from build import COMPARISONS, STANDARDS, reference_for
from results import metrics, read_series


def comparable(metadata):
    common = {key: metadata[key] for key in
              ("system", "cpu", "model", "cores", "ram", "compiler", "flags", "power", "python",
               "locale", "timezone",
               "reference", "seed", "part", "cli_pairs", "A")}
    common["inputs"] = {
        name: {key: value for key, value in case.items() if key != "allocations"}
        for name, case in metadata["cases"].items()
    }
    if "comparison" in metadata or metadata["part"] == "resources" or "isolated" in metadata:
        if (metadata["final_power"] != metadata["power"] or
                any(case["power_after"] != metadata["power"] for case in metadata["cases"].values())):
            raise ValueError("power source changed within the series")
        common["harness"] = metadata["harness"]
        common["source_date_epoch"] = metadata.get("source_date_epoch")
    if "comparison" in metadata:
        if metadata["reference"] != reference_for(metadata["comparison"]):
            raise ValueError("wrong reference revision")
        if metadata["A"].get("libcxx") != metadata["B"].get("libcxx"):
            raise ValueError("different C++ standard library versions")
        left, right = COMPARISONS[metadata["comparison"]]
        if metadata["mode"] == "control":
            right = left
        for side, variant in zip("AB", (left, right)):
            info = metadata[side]
            if (info["variant"], info["standard"]) != (variant, STANDARDS[variant]):
                raise ValueError("wrong source variant or language standard")
        if right == "B" and metadata["A"]["source_sha256"] != metadata["B"]["source_sha256"]:
            raise ValueError("the standard comparison requires identical sources")
    return common


def assess(control, first, second):
    data = [read_series(folder) for folder in (control, first, second)]
    base, one, two = [m for m, _, _ in data]
    if [m["mode"] for m in (base, one, two)] != ["control", "full", "full"]:
        raise ValueError("expected one control and two full runs")
    if len({base["utc"], one["utc"], two["utc"]}) != 3 or base["A"] != base["B"] or one["B"] != two["B"]:
        raise ValueError("not independent runs with matching builds")
    for metadata, _, output in data[1:]:
        if comparable(base) != comparable(metadata) or output != data[0][2]:
            raise ValueError("different environments, inputs, builds or outputs")
    for name, case in base["cases"].items():
        if "allocations" in case:
            aa, ab, repeat = [m["cases"][name]["allocations"] for m in (base, one, two)]
            if aa["A"] != aa["B"] or aa["A"] != ab["A"] or ab != repeat:
                raise ValueError(f"inconsistent allocation counts: {name}")
    tables = [{(r["case"], r["metric"]): r for r in metrics(m, g)} for m, g, _ in data]
    for key, reference in tables[0].items():
        rows = [table[key] for table in tables[1:]]
        noise = reference["abs_delta_pct"]
        count = reference["pairs"]
        required = (7*count + 7)//8  # At least 7/8, or 19/21 for the parser.
        result = "inconclusive"
        for direction in ("lower", "higher"):
            if all(r["B_"+direction] >= required and abs(r["delta_pct"]) > noise for r in rows):
                result = direction
        record = dict(case=key[0], metric=key[1], pairs=count, control_noise_pct=noise)
        for index, row in enumerate(rows, 1):
            for field in ("A", "B", "delta_pct", "B_lower", "B_higher"):
                record[field+"_"+str(index)] = row[field]
        record["confirmed_cost"] = result
        yield record


def write_csv(rows, output):
    rows = list(rows)
    writer = csv.DictWriter(output, fieldnames=rows[0].keys(), lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ("control", "first", "second"):
        parser.add_argument(argument, type=Path)
    write_csv(assess(**vars(parser.parse_args())), sys.stdout)
