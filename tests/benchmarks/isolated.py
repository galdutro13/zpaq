"""Compare focused operations in two already built C++23 source trees on macOS."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace

from assess import assess, write_csv
from build import FLAGS, PERF, PLATFORM, ROOT, environment, power_source, sha
from compare import measure
from results import summarize

CASES = {
    "parts": [(f"seek-{n}", ["seek", str(n)]) for n in (1, 10, 100)],
    "filters": [("literal", ["match", "literal"]), ("simple", ["match", "simple"]),
                ("stars", ["match", "stars"])],
    "crypto": [(name, [name]) for name in ("sha1", "sha1-byte", "aes")],
    "codec": [(direction + "-" + kind, [direction, method, "records"])
              for kind, method in (("pass", "x0,0"), ("out", "out"),
                                   ("lz", "x0,1,4,0,3,18"), ("bwt", "x0,3ci1"))
              for direction in ("encode", "decode")],
}


def compile_benchmarks(source, dest, index):
    dest.mkdir()
    # These targets need only the public header, the CLI modules and the
    # prebuilt static library. Do not compile anything in the timed loop.
    platform = sorted((source / "src/platform").glob("*.cpp"))
    archive = [source / "src/archive" / (s + ".cpp") for s in ("journal", "io", "selection")]
    bench = ROOT / "tests/benchmarks" / ("index.cpp" if index else "operations.cpp")
    programs = ("index-bench", "index-count") if index else ("operations",)
    result = {"library": sha(source / "libzpaq.a")}
    for program in programs:
        extra = ["-DZPAQ_COUNT_NEW"] if program == "index-count" else []
        subprocess.run(["clang++", *FLAGS.split(), "-std=c++23", *PLATFORM.split(), "-pthread",
                        "-I", source, "-I", source / "src", *extra, bench, *platform, *archive,
                        source / "libzpaq.a", "-o", dest / program], check=True)
        result[program] = sha(dest / program)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, required=True)
    parser.add_argument("--after", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--group", choices=[*CASES, "index", "references"], required=True)
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("this protocol uses macOS hardware metadata")
    os.environ.update(LC_ALL="C", TZ="UTC")
    args.output.mkdir(parents=True)
    index = args.group in ("index", "references")
    part = "index" if index else "operations"
    folders = []
    with tempfile.TemporaryDirectory(dir=args.output) as tmp:
        root = Path(tmp).resolve()
        a = compile_benchmarks(args.before.resolve(), root / "A", index)
        b = compile_benchmarks(args.after.resolve(), root / "B", index)
        for label in ("control", "1", "2"):
            folder = args.output / label
            folders.append(folder)
            folder.mkdir()
            control = label == "control"
            mode = "control" if control else "full"
            meta = dict(environment(PERF), part=part, mode=mode, isolated=args.group, cases={},
                        utc=time.time_ns(), cli_pairs=8, A=a, B=a if control else b)
            options = SimpleNamespace(part=part, mode=mode, extra_index=args.group == "index",
                                      references=args.group == "references",
                                      operations=CASES.get(args.group))
            with (folder / "samples.jsonl").open("w") as samples:
                measure(root, options, samples, meta)
            meta.update(final_load=os.getloadavg(), final_power=power_source())
            (folder / "metadata.json").write_text(json.dumps(meta, indent=2) + "\n")
            summarize(folder)
    with (args.output / "report.csv").open("w") as output:
        write_csv(assess(*folders), output)


if __name__ == "__main__":
    main()
