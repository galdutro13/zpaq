"""Run the migration comparisons serially, or check their archived evidence."""
import argparse
import io
from pathlib import Path
import subprocess
import sys
import time

from assess import assess, comparable, write_csv
from build import ROOT
from results import read_series


# Reverse the order of comparisons in the second half. The standard and
# total comparisons have the same left-hand side and share the A/A control.
SERIES = ("total-control", "code-control", "standard-1", "total-1", "code-1",
          "code-2", "total-2", "standard-2")


def measure(folder):
    folder.mkdir(parents=True)
    for name in SERIES:
        comparison, run = name.split("-")
        mode = "control" if run == "control" else "full"
        subprocess.run([sys.executable, Path(__file__).with_name("compare.py"),
                        "--comparison", comparison, "--mode", mode, "--output", folder / name],
                       cwd=ROOT, check=True)


def reports(folder):
    # The per-comparison checks in assess() also have to hold across all
    # three comparisons, including both builds of the historical source.
    builds = {}
    timestamps = set()
    reference = None
    for name in SERIES:
        m, groups, outputs = read_series(folder / name)
        if m["part"] != "all" or m["comparison"] != name.split("-")[0] or m["utc"] in timestamps:
            raise ValueError(f"wrong series or repeated timestamp: {name}")
        timestamps.add(m["utc"])
        common = comparable(m)
        del common["A"]  # A/A and B/B deliberately use different binaries.
        case_data = common, tuple(groups), outputs
        if reference is None:
            reference = case_data
        elif reference != case_data:
            raise ValueError(f"changed environment, workload or output: {name}")
        for side in ("A", "B"):
            info = m[side]
            if builds.setdefault(info["variant"], info) != info:
                raise ValueError(f"changed binary or source: {name}/{side}")

    for comparison in ("standard", "code", "total"):
        control = "code-control" if comparison == "code" else "total-control"
        rows = assess(folder / control, folder / (comparison + "-1"), folder / (comparison + "-2"))
        output = io.StringIO()
        write_csv(rows, output)
        yield folder / (comparison + ".csv"), output.getvalue()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify", type=Path, help="verify a saved campaign without running binaries")
    args = parser.parse_args()
    folder = args.verify or ROOT / "build/bench" / time.strftime("campaign-%Y%m%d-%H%M%S", time.gmtime())
    if not args.verify:
        measure(folder)
    for path, content in reports(folder):
        if not args.verify:
            path.write_text(content)
        elif path.read_text() != content:
            raise ValueError(f"report differs from the raw measurements: {path}")
        print(path)
