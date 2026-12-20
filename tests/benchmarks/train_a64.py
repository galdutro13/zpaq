"""Collect independent CLI profiles and weight workload groups, not functions."""
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile


def train(root):
    binary = root / "instrumented/zpaq"
    prof = ["xcrun", "llvm-profdata", "merge"]
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        work = Path(tmp)
        groups = {}

        def run(group, *args, threads=1):
            files = groups.setdefault(group, [])
            raw = work / f"{group}-{len(files)}.profraw"
            subprocess.run([binary, *args, f"-t{threads}"], cwd=work, check=True,
                           env=dict(os.environ, LLVM_PROFILE_FILE=str(raw)),
                           stdout=subprocess.DEVNULL)
            files.append(raw)

        rng = random.Random(715)
        data = work / "data"
        data.mkdir()
        for i in range(64):
            (data / str(i)).write_bytes(
                rng.randbytes(8192) + (f"record {i} zpaq training\n".encode() * 900)
                + rng.randbytes(256) * 32)
        run("setup", "a", "base", "data", "-m0")
        (data / "extra").write_bytes((data / "0").read_bytes() * 4)
        run("dedup", "a", "base", "data", "-m0", "-force")
        run("model", "a", "adaptive", "data", "-m3")
        for level, group in enumerate(("lz", "lz", "bwt", "model", "model"), 1):
            method = "x4,3ci1" if group == "bwt" else str(level)
            run(group, "a", f"a{level}", "data", f"-m{method}")
            run("extract", "x", f"a{level}", "-to", f"out{level}")
        # Vary match lengths, entropy and block boundaries independently of
        # the validation corpus. Exercise both default and smaller blocks.
        stream = work / "events"
        with stream.open("wb") as out:
            for day in range(32):
                dictionary = [rng.randbytes(48) for _ in range(128)]
                for event in range(4096):
                    out.write(f"day={day} event={event} sensor=".encode())
                    out.write(rng.choice(dictionary) * (1 + day % 4))
                    out.write(rng.randbytes(8 + day % 5 * 12))
        run("lz", "a", "large", "events", "-m1", threads=2)
        run("lz", "a", "blocks", "events", "-m12", threads=4)
        run("extract", "x", "blocks", "-to", "decoded", threads=4)
        run("index", "l", "base", "-all")

        inputs = []
        for group, weight in dict(dedup=30, lz=25, bwt=15, model=15,
                                  extract=10, index=5).items():
            # Equal share per invocation within each group.
            for raw in groups[group]:
                inputs.append(f"-weighted-input={60 * weight // len(groups[group])},{raw}")
        profile = work / "training.profdata"
        subprocess.run([*prof, *inputs, "-o", profile], check=True)
        profile.replace(root / profile.name)


if __name__ == "__main__":
    train(Path(sys.argv[1]).resolve())
