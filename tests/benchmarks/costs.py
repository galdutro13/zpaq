"""Measure clean builds, incremental builds and external consumer compilation on macOS."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from build import CPP23, FLAGS, ROOT, environment, power_source, sha, source_hash, stage


def timed(command, cwd, units=None):
    start = time.perf_counter_ns()
    log = subprocess.check_output(command, cwd=cwd)
    elapsed = (time.perf_counter_ns() - start) / 1e6
    if units is not None and sorted(re.findall(r" -c (\S+\.cpp) -o ", log.decode())) != units:
        raise ValueError("unexpected translation units in build")
    return elapsed


def text_bytes(path):
    report = subprocess.check_output(["size", "-m", path], text=True)
    return int(re.search(r"Section (?:\(__TEXT, __text\)|__text): (\d+)", report)[1])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--control", action="store_true", help="build the reference on both sides")
    args = parser.parse_args()
    if sys.platform != "darwin":
        sys.exit("This protocol uses macOS hardware metadata and Mach-O sections.")
    os.environ.update(LC_ALL="C", TZ="UTC")
    for key in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL"):
        os.environ.pop(key, None)
    make = ["make", "-j4", "CXX=clang++", "CXXSTD=-std=c++23", f"CXXFLAGS={FLAGS}",
            "CPPFLAGS=", "LDFLAGS=", "zpaq"]
    consumer = ["clang++", "-I.", "-std=c++23", *FLAGS.split(),
                "-pthread", "-c", ROOT / "tests/contract/library.cpp", "-o", "consumer.o"]
    report = dict(environment(CPP23), samples=[], standard="c++23", jobs=4, control=args.control,
                  consumer_sha256=sha(ROOT / "tests/contract/library.cpp"),
                  utc=time.strftime("%Y%m%d-%H%M%S", time.gmtime()))
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        a, b = root / "A", root / "B"
        left = stage(a, "B", CPP23)
        candidate = stage(root / "candidate" if args.control else b, "C", CPP23)
        right = stage(b, "B", CPP23) if args.control else candidate
        # Each tree has its own source list. Only shared units can be forced on both sides.
        files = sorted(p for p in left.keys() & candidate.keys()
                       if p.endswith(".cpp") and left[p] != candidate[p])
        report["changed_units"] = files
        # Force the same units on both sides even on coarse timestamp filesystems.
        rebuild = make[:-1] + ["-W" + p for p in files] + ["zpaq"]
        # Warm cache and compiler once, then alternate order for six pairs.
        for i in range(7):
            for folder in ((a, b) if i % 2 else (b, a)):
                subprocess.run(["make", "clean"], cwd=folder, check=True, stdout=subprocess.DEVNULL)
                units = sorted(p for p in (left if folder == a else right) if p.endswith(".cpp"))
                clean = timed(make, folder, units)
                incremental = timed(rebuild, folder, files)
                external = timed(consumer, folder)
                if power_source() != report["power"]:
                    raise RuntimeError("power changed during build measurements")
                report["samples"].append(dict(pair=i, side=folder.name, warmup=(i == 0),
                                              clean_ms=clean, incremental_ms=incremental,
                                              consumer_ms=external))
        for folder, sources in ((a, left), (b, right)):
            sections = {p: text_bytes(folder / "build/release" / Path(p).with_suffix(".o"))
                        for p in files}
            report[folder.name] = dict(
                source_sha256=source_hash(sources), text=sections, cli_text=text_bytes(folder / "zpaq"),
                sizes={p: (folder / p).stat().st_size for p in ("zpaq", "libzpaq.a", "consumer.o")})
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
