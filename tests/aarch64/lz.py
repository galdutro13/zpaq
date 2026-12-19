#!/usr/bin/env python3
"""Reproduce the 171 LZ77 trials and compare the search decisions directly."""

import argparse
import csv
import json
import os
import random
import struct
import subprocess
import tempfile
from contextlib import chdir
from pathlib import Path

from campaign import check, make_data, sha

from build import BENCH, ENV, digest

HERE = Path(__file__).resolve().parent


def execute(cmd):
    r = subprocess.run(cmd, capture_output=True, timeout=180)
    if r.returncode:
        raise RuntimeError((cmd, r.returncode, r.stderr.decode(errors="replace")[-2000:]))
    return r.stdout


def build(root, v, out):
    info = json.loads((root / (v + ".json")).read_text())
    src = root / v
    lib = src / "libzpaq.a"
    check(digest(lib) == info["hashes"]["libzpaq.a"], "library changed")
    work = out / v
    work.mkdir()
    code = (src / "src/libzpaq/transforms.cpp").read_text()
    empty = "// An empty search still updates the index."
    code = code.replace(empty, "observeSearch(i,0,minMatch-1,0,lit,0);")
    skip = "// A skipped position has no candidate with a positive score."
    code = code.replace(skip, "observeSearch(i,0,minMatch-1,0,lit,0);")
    mark = "const unsigned off=i-bp;"
    check(code.count(mark) == 1, "search hook")
    (work / "trace-transforms.inc").write_text(
        code.replace(mark, "observeSearch(i,bp,blen,blit,lit,bscore);\n    " + mark)
    )
    exe = work / "steps"
    flags = ["-D" + k for k in info["defines"]]
    cmd = BENCH + flags + ["-Isrc/libzpaq", "-I" + str(work), HERE / "lz_steps.cpp", lib, "-o", exe]
    subprocess.run(cmd, cwd=src, check=True)
    return exe


def original():
    count = 0
    for size in (
        1,
        3,
        4,
        8,
        9,
        10,
        14,
        15,
        16,
        17,
        24,
        25,
        26,
        127,
        128,
        129,
        256,
        517,
        2048,
        16383,
        32769,
        65540,
        262145,
        524288,
        1044480,
        1044481,
    ):
        names = (
            ("zeros", "periodic", "random", "records", "mixed")
            if size >= 128
            else ("zeros", "random")
        )
        for kind in names:
            methods = ["x0,1,5,0,3,20", "x1,1,6,0,3,21"] if size <= 1044480 else ["x1,1,6,0,3,21"]
            for method in methods:
                yield size, kind, method, 715
                count += 1
    check(count == 171, "case inventory")


def more():
    for size in [35, 258, 8197, 65537, 131099, 262149]:
        for kind in ("ties", "match", "noise", "mixed"):
            for method in (
                "x0,1,4,0,1,15",
                "x0,1,4,0,2,16",
                "x0,1,4,0,2,20",
                "x0,1,4,0,3,20",
                "x0,1,4,0,7,21,1",
                "x0,2,12,0,7,21,1c0,0,511i2",
                "x0,1,5,10,3,19,1",
                "x0,2,6,0,3,20",
                "x0,5,5,0,3,20",
                "x0,6,12,0,7,21,1c0,0,511i2",
                "x0,3ci1",
                "x0,7ci1",
            ):
                yield size, kind, method, 1337 + size


def prefixes():
    for size in (8191, 8192, 8193, 131071, 131072, 131073, 262144, 524287, 524288, 524289):
        for kind in ("noise", "edges"):
            for method in (
                "x0,1,4,0,7,21,1",
                "x0,2,12,0,7,21,1c0,0,511i2",
                "x0,1,4,0,7,21,0",
                "x0,1,4,0,6,21,1",
                "x0,1,4,0,7,21,2",
            ):
                yield size, kind, method, size + 91285


def generate(root, size, kind, seed):
    if kind == "edges":
        r = random.Random(seed)
        result = bytearray(r.randbytes(size))
        for offset in (1, 2, 3, 14, 15, 16, 17, 4094, 4095, 4096, 4097, 65535, 131071, 262145):
            for length in (2, 3, 4, 5, 12, 21):
                if offset + length >= size:
                    continue
                i = r.randrange(offset, size - length)
                for j in range(length):
                    result[i + j] = result[i + j - offset]
        for boundary in range(131072, size, 131072):
            base = boundary - 1
            length = min(13, size - base)
            result[base : base + length] = result[137 : 137 + length]
        result[-9:] = result[5:14]
        return result
    if kind == "zeros":
        return bytes(size)
    if kind == "noise":
        return random.Random(seed).randbytes(size)
    if kind in ("ties", "match"):
        r = random.Random(seed)
        data = bytearray()
        while len(data) < size:
            if kind == "ties":
                data += (
                    b"abXYZabXYZabXYZabXZ" + r.randbytes(r.randrange(1, 5)) + b"abXYZabXYZabXYZabXY"
                )
            else:
                data += r.randbytes(17) + (b"A" + bytes([r.randrange(3)])) * r.choice(
                    [7, 8, 9, 16, 64, 128, 172, 24576, 24577]
                )
        return bytes(data[:size])
    return make_data(kind, size, root / "A", seed)[0]


def compare(expected, test, tag):
    if expected == test:
        return
    n, e = struct.unpack_from("<I", expected)[0], struct.unpack_from("<I", test)[0]
    for i in range(min(n, e)):
        a = struct.unpack_from("<5Ii", expected, 4 + 24 * i)
        b = struct.unpack_from("<5Ii", test, 4 + 24 * i)
        if a != b:
            raise ValueError((tag, "first divergent step", i, a, b))
    raise ValueError((tag, "length or transformed bytes differ", n, e))


def main():
    os.environ.update(ENV)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("dest", type=Path)
    parser.add_argument("variants", nargs="+")
    parser.add_argument("--steps", action="store_true")
    parser.add_argument("--extended", action="store_true")
    parser.add_argument("--prefixes", action="store_true")
    args = parser.parse_args()
    root = args.root.resolve()
    dest = args.dest.resolve()
    dest.mkdir()
    tests = list(original())
    if args.extended:
        tests.extend(more())
    if args.prefixes:
        tests.extend(prefixes())
    count = 0
    with (
        tempfile.TemporaryDirectory(dir=dest) as tmp,
        chdir(tmp),
        (dest / "lz.csv").open("x", newline="") as out,
    ):
        exe = {v: build(root, v, Path(tmp)) for v in ["A", *args.variants]} if args.steps else {}
        w = csv.writer(out, lineterminator="\n")
        w.writerow(
            [
                "case",
                "size",
                "kind",
                "method",
                "seed",
                "input_sha256",
                "archive_sha256",
                "steps",
                "decisions_sha256",
                "chunk",
                "candidates",
            ]
        )
        for i, (size, kind, method, seed) in enumerate(tests):
            tag = (i, size, kind, method, seed)
            data = generate(root, size, kind, seed)
            Path("payload").write_bytes(data)
            chunk = (1, 3, 7, 127, 4096, 16384, 65535)[i % 7]
            steps = ""
            number = 0
            for v in ["A", *args.variants]:
                execute(
                    [
                        root / v / "bench",
                        "make" if v == "A" else "c",
                        method,
                        "payload",
                        "gold",
                        "1",
                    ]
                )
                if args.steps:
                    value = execute([exe[v], method, "payload", str(16384 if v == "A" else chunk)])
                    if v == "A":
                        expected = value
                        number = struct.unpack_from("<I", value)[0]
                        steps = sha(value)
                        count += number
                    else:
                        compare(expected, value, (tag, v))
            w.writerow(
                [
                    *tag,
                    sha(data),
                    digest(Path("gold")),
                    number,
                    steps,
                    chunk,
                    " ".join(args.variants),
                ]
            )
            if (i + 1) % 50 == 0 or i == 170:
                print(i + 1, "checked", count, "searches", flush=True)
    print(
        len(tests),
        "cases per candidate,",
        count,
        "searches checked per candidate,",
        len(args.variants),
        "variants",
    )


if __name__ == "__main__":
    main()
