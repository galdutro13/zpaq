"""Paired CLI study. Requires archived B/C/D and the selective PGO build."""
import json
import os
from pathlib import Path
import random
import shutil
import tempfile

from build import ROOT, power_source, sha
from compare import timed

BASE = ROOT / "build/pgo-a64"
BINS = {key: BASE / name / "zpaq" for key, name in zip("BCDE", ("B", "C", "D", "refined"))}


def prepare(path, size):
    if size in (0, "scaled"):
        rng = random.Random(7354)
        path.write_bytes(b"".join(f"linha {i} arquivo de exemplo ".encode() * 20
                                  + rng.randbytes(90) for i in range(900 if not size else 120000)))
    else:
        rng = random.Random(81279)
        with path.open("wb") as out:
            for i in range(size * 1024):
                line = f"item {i:010d}, category {i % 113:03d}, description ".encode()
                out.write((line * 30)[:768] + rng.randbytes(256))
    os.utime(path, (1500000000, 1500000000))


def measure(folder, log, size, method, threads, operations):
    src = folder / "input"
    prepare(src, size)
    digest = sha(src)
    archive = folder / "test.zpaq"
    restored = folder / "out/input"
    reference = None
    if "u" in operations:
        timed([BINS["C"], "a", "base", "input", "-m1", "-t4", "-until", "2020-01-01"], folder)
        with src.open("ab") as out:
            out.write(random.Random(814).randbytes(1024 * 1024))
        digest = sha(src)
    for op in operations:
        case = f"{op}{method}-t{threads}-{size}"
        print(case, flush=True)
        for series in range(2):
            for i in range(9):
                # Reverse each pair of rounds; rotate the start position.
                order = "BCDE"
                shift = ((i + 1) // 2 + series) % 4
                order = order[shift:] + order[:shift]
                if i % 2:
                    order = order[::-1]
                for key in order + "K":
                    binary = BINS["C" if key == "K" else key]
                    if op == "x":
                        restored.unlink(missing_ok=True)
                        args = ["x", "test", "-to", "out"]
                    else:
                        archive.unlink(missing_ok=True)
                        args = ["a", "test", "input", "-m" + method, "-until", "2020-01-02"]
                        if op == "u":
                            shutil.copyfile(folder / "base.zpaq", archive)
                            args.append("-force")
                    r = timed([binary, *args, f"-t{threads}"], folder)
                    if op == "x":
                        if sha(restored) != digest:
                            raise ValueError(case)
                    else:
                        result = sha(archive)
                        reference = reference or result
                        if reference != result:
                            raise ValueError((case, key, result))
                    print(json.dumps([case, series, i, key, src.stat().st_size, r]),
                          file=log, flush=True)
        if op == "u":
            timed([BINS["E"], "x", "test", "-to", "out", "-t4"], folder)
            if sha(restored) != digest:
                raise ValueError(case)


if __name__ == "__main__":
    os.environ.update(TZ="UTC", LC_ALL="C")
    power = power_source()
    print(power, {k: sha(p) for k, p in BINS.items()}, flush=True)
    cases = [(0, "1", 1, "a"), (80, "1", 1, "a"), (80, "1", 4, "ax"),
             (80, "1", 8, "a"), (32, "1", 4, "u")]
    cases.extend((8, str(level) + "0", 4, "ax") for level in range(6))
    cases.extend(("scaled", "1", t, "a") for t in (1, 4))
    cases.append((8, "1", 4, "a"))
    with (BASE / "study.jsonl").open("x") as log:
        for case in cases:
            with tempfile.TemporaryDirectory() as tmp:
                measure(Path(tmp), log, *case)
            if power_source() != power:
                raise RuntimeError("Power source changed")
