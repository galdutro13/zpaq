"""Recompute the performance reports directly from the archived measurements."""
import argparse
import csv
import hashlib
from io import StringIO
import json
from pathlib import Path
from zipfile import Path as ZipPath, ZipFile

from assess import assess, write_csv
from build import PERF, ROOT
from results import metrics, read_series


def regressions(rows):
    """List confirmed time increases outside the agreed trade-off."""
    by_case = {(row["case"], row["metric"]): row for row in rows}
    for row in rows:
        if row["metric"] != "ms" or row["confirmed_cost"] != "higher":
            continue
        case = row["case"]
        resources = [by_case.get((case, metric)) for metric in ("cpu_ms", "rss_MiB")]
        compensated = any(r and r["confirmed_cost"] == "lower" and
                          max(r["delta_pct_1"], r["delta_pct_2"]) <= -10 for r in resources)
        if max(row["delta_pct_1"], row["delta_pct_2"]) > 3 or not compensated:
            yield case


def verify_stages(directory, manifest):
    with ZipFile(directory / "stages.zip") as archive:
        order = json.loads(archive.read("order.json"))
        expected = {}
        for label, info in manifest.items():
            if info["decision"] not in ("kept", "discarded", "control"):
                raise ValueError(f"unknown decision in {label}")
            if label.startswith("review/") and info["after"] not in order:
                raise ValueError(f"unrecorded intermediate comparison in {label}")
            if label.startswith("final/"):
                if (info["before"] != "base" or info["decision"] != "kept" or
                        order.get(info["after"], {}).get("decision") != "kept"):
                    raise ValueError(f"invalid cumulative comparison in {label}")
            if not label.startswith("stage/") or info["decision"] == "control":
                continue
            before, after = info["before"], info["after"]
            if before != "base" and expected[before]["decision"] != "kept":
                raise ValueError(f"invalid parent for {label}")
            digest = hashlib.sha256(archive.read(after + ".patch")).hexdigest()
            record = dict(parent=before, decision=info["decision"], sha256=digest)
            if expected.setdefault(after, record) != record:
                raise ValueError(f"inconsistent stage: {after}")
        if order != expected:
            raise ValueError("the archived changes differ from the recorded stages")


def verify_builds(metadata, validation):
    """Require the same production binaries in every final comparison."""
    for side in ("A", "B"):
        identity = "base" if side == "A" or metadata["mode"] == "control" else "candidate"
        expected = validation[identity]
        actual = metadata[side]
        if isinstance(actual, str):
            match = actual == expected["executable_sha256"]
        elif "isolated" in metadata:
            # A clean rebuild can change ar timestamps even with identical
            # object files. Only archives checked member by member qualify.
            match = actual["library"] in expected["archive_sha256"]
        else:
            match = (actual["cli_sha256"] == expected["executable_sha256"] and
                     actual["source_sha256"] == expected["source_sha256"])
        if not match:
            raise ValueError(f"unexpected {identity} build for {metadata['part']}")


def verify(directory):
    manifest = json.loads((directory / "evidence.json").read_text())
    verify_stages(directory, manifest)
    validation = json.loads((directory / "validation.json").read_text())
    final = {v["after"] for k, v in manifest.items() if k.startswith("final/")}
    if final != {validation["stage"]}:
        raise ValueError("the final reports must describe a single validated stage")
    reports = {str(path.relative_to(directory).with_suffix(""))
               for folder in ("stage", "review", "final") for path in (directory / folder).glob("*.csv")}
    if not reports or reports != set(manifest):
        raise ValueError("report inventory does not match evidence.json")
    with ZipFile(directory / "samples.zip") as samples:
        for label, info in manifest.items():
            folder = ZipPath(samples) / label
            runs = [folder / s for s in ("control", "1", "2")]
            for run in runs:
                metadata, groups, _ = read_series(run)
                if label.startswith("final/"):
                    verify_builds(metadata, validation)
                if metadata["reference"] != PERF:
                    raise ValueError(f"unexpected performance reference in {label}")
                with (run / "summary.csv").open() as stream:
                    recorded = list(csv.DictReader(stream))
                calculated = list(metrics(metadata, groups))
                if len(calculated) != len(recorded):
                    raise ValueError(f"incomplete summary in {label}")
                for row, saved in zip(calculated, recorded):
                    if {k: str(row.get(k, "")) for k in saved} != saved:
                        raise ValueError(f"summary differs in {label}: {row['case']}")
            rows = list(assess(*runs))
            result = StringIO()
            write_csv(rows, result)
            if result.getvalue() != (directory / (label + ".csv")).read_text():
                raise ValueError(f"report differs in {label}")
            times = [row for row in rows if row["metric"] == "ms"]
            if len(times) != info["cases"] or any(
                    r["pairs"] != (8 if "input_bytes" in metadata["cases"][r["case"]] else 21)
                    for r in times):
                raise ValueError(f"unexpected case count in {label}")
            losses = list(regressions(rows))
            if losses and info["decision"] != "discarded":
                raise ValueError(f"performance regression in {label}: {losses}")
            print(f"{label}: {len(times)} cases, "
                  f"{sum(row['confirmed_cost']=='lower' for row in times)} faster, "
                  f"{len(losses)} outside tolerance, {info['decision']}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, nargs="?", default=ROOT / "docs/testing/performance")
    verify(parser.parse_args().directory)
