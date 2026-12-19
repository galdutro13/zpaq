#!/usr/bin/env python3
"""Compare the interpreter state of selected libraries with the untouched baseline."""

import argparse
import hashlib
import json
import os
import subprocess
import tempfile
from pathlib import Path

from build import BASE, BENCH, ENV, HERE, digest


def state(root, variant):
    if not variant.replace("-", "").replace("_", "").isalnum():
        raise ValueError(variant)
    meta = json.loads((root / (variant + ".json")).read_text())
    src = root / variant
    if meta["name"] != variant or meta["hashes"]["libzpaq.a"] != digest(src / "libzpaq.a"):
        raise ValueError("library identity: " + variant)
    if variant == "A" and (meta["revision"] != BASE or meta["defines"]):
        raise ValueError("reference")
    with tempfile.TemporaryDirectory() as folder:
        exe = Path(folder) / "compare"
        cmd = [
            *BENCH,
            "-fno-access-control",
            *["-D" + s for s in meta["defines"]],
            HERE / "interpreter.cpp",
            "libzpaq.a",
            "-o",
            exe,
        ]
        subprocess.run(cmd, cwd=src, check=True)
        data = subprocess.check_output([exe, "--dump"], cwd=src, timeout=90)
        if not data:
            raise ValueError("empty state dump")
        print(variant, len(data), hashlib.sha256(data).hexdigest(), flush=True)
        return data


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("build", type=Path)
    p.add_argument("variants", nargs="+")
    a = p.parse_args()
    os.environ.update(ENV)
    expected = state(a.build, "A")
    for v in a.variants:
        got = state(a.build, v)
        if got != expected:
            pos = next(
                (n for n in range(min(len(expected), len(got))) if expected[n] != got[n]),
                min(len(expected), len(got)),
            )
            raise ValueError(
                (v, "first difference", pos, expected[pos : pos + 8], got[pos : pos + 8])
            )
    print("All VM state dumps identical")


if __name__ == "__main__":
    main()
