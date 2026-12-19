#!/usr/bin/env python3
"""Build isolated arm64 variants from Git. Never patch the measured reference."""

import argparse
import hashlib
import json
import os
import platform
import subprocess
import tarfile
from io import BytesIO
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BASE = "291bc0c6ca21e20724a1f00fb15e98d14c4bee7a"
VARIANTS = {
    "A": [],
    "B": ["ZPAQ_JIT_A64"],
    "C": ["ZPAQ_NATIVE_A64"],
    "D": ["ZPAQ_JIT_A64", "ZPAQ_NATIVE_A64"],
}
ENV = dict(LC_ALL="C", TZ="UTC", SOURCE_DATE_EPOCH="1797595200")
FLAGS = ["-O3", "-march=native"]
BENCH = ["clang++", "-I.", "-Isrc", "-Dunix", "-DNOJIT", *FLAGS, "-std=c++23", "-pthread"]


def output(*args):
    return subprocess.check_output(args, cwd=ROOT, text=True).strip()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def manifest(work, name, variant, revision, defines):
    src = work / name
    info = dict(
        variant=variant,
        name=name,
        revision=revision,
        reference=BASE,
        tree=output("git", "rev-parse", revision + "^{tree}"),
        compiler=output("clang++", "--version"),
        flags=BENCH,
        macos=platform.mac_ver()[0],
        cpu=output("sysctl", "-n", "machdep.cpu.brand_string"),
        env=ENV,
        defines=defines,
        driver=digest(HERE / "bench.cpp"),
        hashes={p: digest(src / p) for p in ("bench", "zpaq", "libzpaq.a")},
    )
    with (work / (name + ".json")).open("x") as stream:
        json.dump(info, stream, indent=2)
        print(file=stream)
    print(name, revision[:12], info["hashes"]["zpaq"], flush=True)


def build(work, name, variant, revision, extra):
    if not name.replace("-", "").replace("_", "").isalnum():
        raise ValueError("invalid variant label")
    if variant == "A" and extra:
        raise ValueError("the A build must be unmodified")
    src = work / name
    src.mkdir()
    rev = output(
        "git", "rev-parse", "--verify", (BASE if variant == "A" else revision) + "^{commit}"
    )
    tree = subprocess.check_output(["git", "archive", rev], cwd=ROOT)
    with tarfile.open(fileobj=BytesIO(tree)) as archive:
        archive.extractall(src, filter="data")
    defines = VARIANTS[variant] + extra
    flags = ["-D" + d for d in defines]
    commands = [
        [
            "make",
            "-j4",
            "CXX=clang++",
            "CXXFLAGS=" + " ".join(FLAGS),
            "CPPFLAGS=" + " ".join(flags),
            "zpaq",
        ],
        [*BENCH, *flags, str(HERE / "bench.cpp"), "libzpaq.a", "-o", "bench"],
    ]
    with (work / (name + ".log")).open("x") as log:
        for command in commands:
            print(command, file=log, flush=True)
            subprocess.run(command, cwd=src, stdout=log, stderr=subprocess.STDOUT, check=True)
    manifest(work, name, variant, rev, defines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    parser.add_argument("variants", nargs="+", choices=VARIANTS)
    parser.add_argument("--revision", default="HEAD")
    parser.add_argument("--name", help="unique label for one experimental variant")
    parser.add_argument("-D", dest="extra", action="append", default=[])
    args = parser.parse_args()
    if (args.name or args.extra) and len(args.variants) != 1:
        parser.error("use one variant per named experiment")
    if platform.system() != "Darwin" or platform.machine() != "arm64":
        parser.error("native macOS arm64 required")
    os.environ.update(ENV)
    for k in ("MAKEFLAGS", "MFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS"):
        os.environ.pop(k, None)
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    for variant in args.variants:
        build(work, args.name or variant, variant, args.revision, args.extra)


if __name__ == "__main__":
    main()
