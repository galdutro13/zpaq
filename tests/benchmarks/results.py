"""Pair the runs before computing changes. Positive numbers mean higher costs."""
import csv
import json
from pathlib import Path
from statistics import median, quantiles
import sys


def read_series(folder):
    """Reject incomplete or reordered pairs, failed runs and inconsistent outputs."""
    metadata = json.loads((folder / "metadata.json").read_text())
    with (folder / "samples.jsonl").open() as stream:
        groups = {}
        outputs = {}
        for name, case in metadata["cases"].items():
            cli = "input_bytes" in case
            count = 3 if metadata["mode"] == "quick" else (metadata["cli_pairs"] if cli else 21)
            pairs = []
            for i in range(count + 1):
                pair = {}
                for side in ("AB" if i % 2 else "BA"):
                    row = json.loads(stream.readline())
                    if ("error" in row or row["elapsed_ns"] <= 0 or
                            (row["case"], row["pair"], row["side"], row["warmup"])
                            != (name, i, side, i == 0)):
                        raise ValueError(f"invalid sample in {folder}: {row}")
                    if cli:
                        output = row["result_sha256"], row["archive_bytes"], row["messages"]
                        if outputs.setdefault(name, output) != output:
                            raise ValueError(f"inconsistent output in {folder}: {name}")
                    elif metadata["part"] == "operations":
                        output = row["fingerprint"]
                        if not output or outputs.setdefault(name, output) != output:
                            raise ValueError(f"inconsistent operation in {folder}: {name}")
                    pair[side] = row
                if i:
                    pairs.append(pair)
            groups[name] = pairs
        if stream.read().strip() or not groups:
            raise ValueError(f"unexpected sample count in {folder}")
    return metadata, groups, outputs


def metrics(metadata, groups):
    for name, pairs in groups.items():
        inputs = metadata["cases"][name].get("input_bytes", 0)
        first = pairs[0]["A"]
        kinds = {"ms": lambda r: r["elapsed_ns"]/1e6}
        if "rss_bytes" in first:
            kinds["cpu_ms"] = lambda r: (r["user_s"] + r["system_s"])*1000
            kinds["rss_MiB"] = lambda r: r["rss_bytes"]/2**20
        for kind, value in kinds.items():
            row = dict(case=name, metric=kind, pairs=len(pairs),
                       archive_bytes=first.get("archive_bytes", ""))
            for side in "AB":
                costs = [value(pair[side]) for pair in pairs]
                quartiles = quantiles(costs, method="inclusive")
                row[side] = round(median(costs), 6)
                row[side+"_iqr"] = round(quartiles[2] - quartiles[0], 6)
                if inputs and kind == "ms":
                    row[side+"_MiBs"] = round(inputs/2**20*1000/median(costs), 2)
            differences = [100*(value(p["B"])/value(p["A"])-1) for p in pairs]
            row.update(delta_pct=round(median(differences), 3),
                       abs_delta_pct=round(median(map(abs, differences)), 3),
                       B_lower=sum(d < 0 for d in differences),
                       B_higher=sum(d > 0 for d in differences))
            yield row


def summarize(folder):
    metadata, groups, _ = read_series(folder)
    fields = ["case", "metric", "pairs", "A", "B", "A_iqr", "B_iqr", "delta_pct",
              "abs_delta_pct", "B_lower", "B_higher", "A_MiBs", "B_MiBs", "archive_bytes"]
    with (folder / "summary.csv").open("w") as file:
        writer = csv.DictWriter(file, fieldnames=fields, lineterminator="\n")
        writer.writeheader()
        for row in metrics(metadata, groups):
            writer.writerow(row)
            if row["metric"] == "ms":
                print(f"{row['case']:23} {row['A']:8.3f} -> {row['B']:8.3f} ms {row['delta_pct']:+.2f}%")


if __name__ == "__main__":
    for path in sys.argv[1:]:
        summarize(Path(path))
