"""Report coverage using individual LCOV records, including unexecuted branches."""
from collections import defaultdict
from pathlib import Path
import json
import shutil
import subprocess
import sys

from reference import ROOT, TARGET

mode = sys.argv[1] if len(sys.argv) > 1 else "coverage"
build = ROOT / "build" / mode
binaries = ["zpaq"]
if mode != "coverage-smoke":
    binaries.append("library-contract")
if mode == "coverage":
    binaries.append("archive-contract")
source_root = ROOT if mode == "coverage" else TARGET
arm = mode == "coverage" and "--a64" in sys.argv[2:]
if arm:
    observers = sorted({p.name.rsplit("-", 1)[0] for p in build.glob("a64-*.profraw")})
    if not {"a64-reference", "a64-bytes", "a64-assembler"}.issubset(observers):
        sys.exit("missing arm64 instrumentation")
    binaries.extend(observers)


def llvm(tool, *args, **kwargs):
    launch = [tool] if shutil.which(tool) else ["xcrun", tool]
    return subprocess.run(launch + list(args), check=True, **kwargs)


# Each executable instantiates different inline methods from the public header.
# Merge profiles per executable, then take the union by source location.
lcov = build / "coverage.info"
with lcov.open("w") as file:
    for name in binaries:
        profile = build / (name + ".profdata")
        llvm("llvm-profdata", "merge", "-sparse", *build.glob(name + "-*.profraw"), "-o", profile)
        objects = [build / name, f"-instr-profile={profile}",
                   "-ignore-filename-regex=/tests/|^/Library/|^/usr/|^/Applications/"]
        llvm("llvm-cov", "export", *objects, "-format=lcov", stdout=file)
        llvm("llvm-cov", "show", *objects, "-format=html", "-show-branches=count",
             "-show-line-counts-or-regions", "-output-dir=" + str(build / "html" / name))


def area(filename, line):
    # Only the pinned monolith embeds the third-party source in the same file.
    if filename == "libzpaq.cpp" and 4658 <= line <= 6435:
        return "divsufsort"
    if filename.startswith("third_party/"):
        return "divsufsort"
    if filename.startswith("src/common/"):
        return "common"
    if filename in ("libzpaq.h", "libzpaq.cpp") or filename.startswith("src/libzpaq/"):
        return "library"
    return "cli"


samples = defaultdict(lambda: defaultdict(dict))
for record in lcov.read_text().splitlines():
    tag, _, data = record.partition(":")
    if tag == "SF":
        filename = str(Path(data).resolve().relative_to(source_root))
        functions = {}
    elif tag == "FN":
        line, name = data.split(",", 1)
        functions[name] = int(line)
    elif tag in ("DA", "BRDA", "FNDA"):
        if tag == "FNDA":
            count, name = data.split(",", 1)
            line = functions[name]
            kind, key = "functions", (filename, name)
        else:
            number, *branch, count = data.split(",")
            line = int(number)
            kind = "lines" if tag == "DA" else "branches"
            key = (filename, line, *branch)
        groups = [area(filename, line)]
        if arm and filename.startswith("src/libzpaq/aarch64/"):
            # Preserve the project's library floor and enforce it on this
            # subset as well. Do not change the denominator of any area.
            groups.append("aarch64")
        for group in groups:
            rows = samples[group][kind]
            rows[key] = rows.get(key, False) or count not in ("-", "0")
# Keep a single combined inventory of missed locations alongside per-binary HTML.
uncovered = build / "uncovered.txt"
with uncovered.open("w") as out:
    for group, kinds in sorted(samples.items()):
        for metric, rows in sorted(kinds.items()):
            for location, hit in sorted(rows.items()):
                if not hit:
                    print(group, metric, *location, file=out)

summary = {}
failed = []
# Shared headers are compiled into both layers. Count them once and enforce
# the same floors on them. The historical monolith has no shared directory.
groups = ["cli", "library", "divsufsort"]
if mode == "coverage":
    groups.insert(2, "common")
    if arm:
        groups.append("aarch64")
for group in groups:
    summary[group] = {}
    for kind, floor in (("lines", 80), ("branches", 65), ("functions", 0)):
        values = samples[group][kind]
        total = len(values)
        covered = sum(values.values())
        if not total:
            sys.exit(f"No data for {group}/{kind}")
        percent = 100 * covered / total
        summary[group][kind] = dict(covered=covered, total=total, percent=round(percent, 2))
        print(f"{group:12} {kind:12} {covered:5}/{total:<5} {percent:.2f}%")
        if group != "divsufsort" and percent < floor:
            failed.append(f"{group}/{kind} below {floor}%")
(build / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
if failed and mode != "coverage-smoke":
    sys.exit(", ".join(failed))
