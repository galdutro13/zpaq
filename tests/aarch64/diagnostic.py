#!/usr/bin/env python3
"""Build separate counters for route attribution. Never use these binaries for timing."""

import argparse
import difflib
import json
import os
import platform
import subprocess
import tarfile
from io import BytesIO
from pathlib import Path

from build import (
    BASE,
    BENCH,
    ENV,
    FLAGS,
    HERE,
    ROOT,
    VARIANTS,
    build,
    digest,
    manifest,
    output,
)


def splice(path, before, after, patch):
    text = path.read_text()
    if text.count(before) != 1:
        raise ValueError((path, before[:40]))
    updated = text.replace(before, after)
    patch.extend(
        difflib.unified_diff(
            text.splitlines(keepends=True),
            updated.splitlines(keepends=True),
            str(path),
            str(path),
        )
    )
    path.write_text(updated)


def interpreted(work, revision, name, variant):
    """Keep the original implementation, adding explicit interpreter counters to a copy."""
    source = work / name
    source.mkdir()
    rev = output(
        "git", "rev-parse", "--verify", (BASE if variant == "A" else revision) + "^{commit}"
    )
    tree = subprocess.check_output(["git", "archive", rev], cwd=ROOT)
    with tarfile.open(fileobj=BytesIO(tree)) as archive:
        archive.extractall(source, filter="data")
    lib = source / "src/libzpaq"
    patch = []
    header = lib / "aarch64/trace.hpp"
    if variant == "A":
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_bytes(
            subprocess.check_output(
                ["git", "show", revision + ":src/libzpaq/aarch64/trace.hpp"], cwd=ROOT
            )
        )
        marker = "  config=makeConfig(method.c_str(), args);"
        splice(
            lib / "compression.cpp",
            marker,
            '  std::fprintf(stderr,"@@block %zu %s %u %s\\n",size_t(n),method_,type,method.c_str());\n'
            + marker,
            patch,
        )
    prologue = '#include "aarch64/trace.hpp"\n'
    for file in ("zpaql.cpp", "predictor.cpp", "compression.cpp"):
        splice(lib / file, "namespace libzpaq {", prologue + "namespace libzpaq {", patch)
    m = "void ZPAQL::run0(U32 input) {"
    splice(
        lib / "zpaql.cpp",
        m,
        m + "\n  ++(header[6] ? a64::trace::counts.h : a64::trace::counts.p);",
        patch,
    )
    m = "int Predictor::predict0() {"
    splice(lib / "predictor.cpp", m, m + "\n  ++a64::trace::counts.bits;", patch)
    m = "void Predictor::init() {"
    splice(
        lib / "predictor.cpp",
        m,
        m + '\n  std::fprintf(stderr,"@@interpreted %u\\n",unsigned(z.header[6]));',
        patch,
    )
    diff = work / (name + ".diff")
    diff.write_text("".join(patch).replace(str(source) + "/", ""))
    defines = VARIANTS[variant] + ["ZPAQ_A64_TRACE"]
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
        for cmd in commands:
            print(cmd, file=log, flush=True)
            subprocess.run(cmd, cwd=source, check=True, stdout=log, stderr=subprocess.STDOUT)
    manifest(work, name, variant, rev, defines)
    path = work / (name + ".json")
    meta = json.loads(path.read_text())
    meta["diagnostic"] = {"header": digest(header), "instrumentation": digest(diff)}
    path.write_text(json.dumps(meta, indent=2) + "\n")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("work", type=Path)
    p.add_argument("variants", nargs="+", choices=VARIANTS)
    p.add_argument("--revision", default="HEAD")
    p.add_argument("--prefix", default="Trace")
    a = p.parse_args()
    if not a.prefix.isalnum():
        p.error("use a separate diagnostic label")
    if platform.system() != "Darwin" or platform.machine() != "arm64":
        p.error("native macOS arm64 required")
    revision = output("git", "rev-parse", "--verify", a.revision + "^{commit}")
    os.environ.update(ENV)
    for k in ("MAKEFLAGS", "MFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS"):
        os.environ.pop(k, None)
    work = a.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    for v in a.variants:
        name = a.prefix + v
        if v in ("A", "C"):
            interpreted(work, revision, name, v)
        else:
            build(work, name, v, revision, ["ZPAQ_A64_TRACE"])


if __name__ == "__main__":
    main()
