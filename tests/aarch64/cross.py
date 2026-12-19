#!/usr/bin/env python3
"""Out-of-band compatibility checks over fixed, trusted data and synthetic models."""

import argparse
import os
import subprocess
import tempfile
from pathlib import Path

from campaign import STAMP, check, cli_args, make_data

from build import ENV


def execute(args, cwd=None):
    cmd = list(map(str, args))
    r = subprocess.run(
        cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False, timeout=180
    )
    if r.returncode:
        raise RuntimeError((cmd, r.returncode, r.stdout.decode(errors="replace")[-1800:]))
    return r.stdout


def integration(build, variants):
    base = build / "A"
    inputs = Path("payload")
    data, _ = make_data("mixed", 131085, base)
    inputs.write_bytes(data)
    inputs.chmod(0o644)
    os.utime(inputs, (STAMP, STAMP))
    checksum5 = None
    for level in range(10):
        execute(cli_args(base / "zpaq", "c", level, 1))
        Path("arc.zpaq").rename("gold.zpaq")
        golden = Path("gold.zpaq").read_bytes()
        if level == 5:
            checksum5 = golden
        if level > 5:
            check(checksum5 == golden, "alias changed")
        for v in variants:
            exe = build / v / "zpaq"
            for t in (1, 4):
                execute(cli_args(exe, "c", level, t))
                arc = Path("arc.zpaq")
                check(arc.read_bytes() == golden, ("cross-compress", v, t, level))
                for reader, name in [(base / "zpaq", "arc.zpaq"), (exe, "gold.zpaq")]:
                    args = cli_args(reader, "d", level, t)
                    args[2] = name
                    execute(args)
                    out = Path("out/payload")
                    check(
                        out.read_bytes() == data
                        and out.stat().st_mtime == STAMP
                        and out.stat().st_mode & 0o777 == 0o644,
                        ("cross-decompress", v, t, level),
                    )
                    out.unlink()
                    Path("out").rmdir()
                arc.unlink()
        Path("gold.zpaq").unlink()
        print(
            "CLI",
            level,
            "1 and 4 requested threads; cross decode + identical archive",
            len(golden),
            "OK",
            flush=True,
        )
    print("Aliases 6..9 equal to 5 on 131085 mixed bytes OK", flush=True)


def vectors(build, variants, short):
    base = build / "A"
    payload = Path("payload")
    tests = []
    for n in (
        0,
        1,
        2,
        31,
        255,
        4095,
        16383,
        16384,
        16385,
        65535,
        65536,
        65537,
        131073,
        1044480,
        1044481,
    ):
        for m in ("0", "1", "2"):
            tests.append((n, m))
    for m in (
        "3",
        "4",
        "5",
        "6",
        "7",
        "8",
        "9",
        "s0,0ci1",
        "s0,1,4,0,3,20",
        "x0,0ci1",
        "x0,3ci1",
        "x0,1,5,0,3,20",
        "x0,2,12,0,7,21,1c0,0,511i2",
        "x0,4ci1",
        "x0,5,4,0,3,20",
        "x0,6,12,0,7,21,1c0,0,511i2",
        "x0,7ci1",
        "30,2,0",
        "30,7,0",
        "30,60,1",
        "40,25,1",
        "40,248,0",
        "50,130,1",
        "50,130,2",
    ):
        tests.append((32773, m))
    if short:
        tests = [x for x in tests if x[0] in (31, 16385, 65537, 32773)]
    rows = 0
    level5 = None
    for n, method in tests:
        data, _ = make_data("mixed" if n % 2 else "records", n, base)
        payload.write_bytes(data)
        execute([base / "bench", "make", method, payload, "gold", 1])
        if method == "5":
            level5 = Path("gold").read_bytes()
        if method in ("6", "7", "8", "9"):
            check(level5 == Path("gold").read_bytes(), "library alias changed")
        for v in variants:
            test = build / v / "bench"
            execute([test, "c", method, payload, "gold", 1])
            execute([test, "make", method, payload, "candidate", 1])
            check(
                Path("candidate").read_bytes() == Path("gold").read_bytes(),
                ("deterministic encoding", v, n, method),
            )
            execute([base / "bench", "d", method, payload, "candidate", 1])
            for chunk in (0, 1, 7, 16383, 16384, 65536) if not short else (0, 7):
                execute([test, "d", method, payload, "gold", 1, chunk])
                rows += 1
    print(
        "Library",
        len(tests),
        "cases x",
        len(variants),
        "variants;",
        rows,
        "full and partial reads verified byte-for-byte",
        flush=True,
    )


def main():
    p = argparse.ArgumentParser()
    p.add_argument("build", type=Path)
    p.add_argument("variants", nargs="+")
    p.add_argument("--cli", action="store_true")
    p.add_argument("--lib", action="store_true")
    p.add_argument("--short", action="store_true")
    args = p.parse_args()
    build = args.build.resolve()
    if not (args.lib or args.cli):
        p.error("select --cli and/or --lib")
    os.environ.update(ENV)
    cwd = Path.cwd()
    with tempfile.TemporaryDirectory() as tmp:
        try:
            os.chdir(tmp)
            if args.lib:
                vectors(build, args.variants, args.short)
            if args.cli:
                integration(build, args.variants)
        finally:
            os.chdir(cwd)


if __name__ == "__main__":
    main()
