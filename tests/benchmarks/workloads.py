"""Deterministic inputs and result checks for the release executables."""
import hashlib
import random
import re
import shutil
import subprocess
import sys

from build import ROOT, sha

sys.path.insert(0, str(ROOT / "tests"))
from support.normalization import STAMP, stable, stamp

MIB = 1 << 20


def put(path, data, version=0):
    path.write_bytes(data)
    stamp(path, STAMP + version)


def fingerprint(directory):
    files = []
    for p in [directory, *sorted(directory.rglob("*"))]:
        stat = p.stat()
        files.append((p.relative_to(directory).as_posix(), stat.st_mode, stat.st_mtime_ns,
                      sha(p) if p.is_file() else None))
    return hashlib.sha256(repr(files).encode()).hexdigest()


def add(name, date, method="10", threads=3):
    return ["a", name, "data/", "-m" + method, "-fragment", "4",
            "-t" + str(threads), "-until", f"2020-01-0{date}", "-s1"]


def scenarios(root, control, extract_only=False):
    """Yield (name, directory, command, initial archive, expected output, input bytes)."""
    rng = random.Random(715)

    def prepare(directory, *args):
        subprocess.run([control, *args], cwd=directory, check=True,
                       stdout=subprocess.DEVNULL, timeout=90)

    large = root / "large"
    data = large / "data"
    data.mkdir(parents=True, mode=0o755)
    put(data / "binary", rng.randbytes(16 * MIB))
    text = (b"ZPAQ test of repeated text and incremental backup.\n" * 22000)[:MIB]
    put(data / "text", b"".join(str(i).zfill(4).encode() + text[4:] for i in range(16)))
    stamp(data, STAMP, 0o755)
    expected = fingerprint(data)
    for method in ("00", "10"):
        prepare(large, *add("base", 2, method, 1))
        initial = large / "base.zpaq"
        for n in (1, 3):
            yield f"create-{method}-t{n}", large, add("arc", 2, method, n), None, sha(initial), 32*MIB
            yield (f"extract-{method}-t{n}", large, ["x", "arc", "-to", "out", f"-t{n}", "-s1"],
                   initial, expected, 32*MIB)
        initial.unlink()

    if extract_only:
        return

    inc = root / "incremental"
    data = inc / "data"
    data.mkdir(parents=True)
    repeated = rng.randbytes(128 * 1024)
    for i in range(160):
        put(data / str(i), repeated if i % 5 == 0 else rng.randbytes(len(repeated)))
    stamp(data, STAMP, 0o755)
    prepare(inc, *add("previous", 2))
    for i in range(16):
        put(data / str(i), rng.randbytes(len(repeated)), 1)
    (data / "16").unlink()
    put(data / "new", repeated, 1)
    stamp(data, STAMP + 1, 0o755)
    previous, latest = inc / "previous.zpaq", inc / "latest.zpaq"
    shutil.copyfile(previous, latest)
    prepare(inc, *add("latest", 3))
    prepare(inc, "x", "latest", "-to", "check", "-t1", "-s1")
    if fingerprint(inc / "check/data") != fingerprint(data) or sha(previous) == sha(latest):
        raise ValueError("invalid incremental control")
    yield "update", inc, add("arc", 3), previous, sha(latest), 17*len(repeated)
    yield "unchanged", inc, add("arc", 4), latest, sha(latest), 0

    listing = root / "listing"
    data = listing / "data"
    data.mkdir(parents=True)
    for version in range(3):
        for i in range(0, 4000, 1 if not version else 4):
            put(data / f"item-{i:05}", rng.randbytes(64), version)
        stamp(data, STAMP + version, 0o755)
        prepare(listing, *add("history", version+2, "00", 1))
    for name, extra in (("latest", []), ("all", ["-all", "2"])):
        yield ("list-" + name, listing, ["l", "arc", "-s-1", *extra, "-t1", "-until", "2020-01-05"],
               listing / "history.zpaq", None, 0)

    # Frequent variable-length matches exercise bit width calculations in LZ77.
    structured = root / "structured"
    data = structured / "data"
    data.mkdir(parents=True)
    rows = b"".join(b"%08d   Synthetic test for a compressed record. Value %06d\n"
                    % (i, rng.randrange(10000)) for i in range(115000))
    put(data / "records", rows)
    stamp(data, STAMP, 0o755)
    prepare(structured, *add("base", 2, "10", 1))
    yield ("structured-10-t1", structured, add("arc", 2, "10", 1),
           None, sha(structured / "base.zpaq"), len(rows))


def reset(directory, initial):
    archive = directory / "arc.zpaq"
    archive.unlink(missing_ok=True)
    if initial:
        shutil.copyfile(initial, archive)
    if (directory / "out").exists():
        shutil.rmtree(directory / "out")


def validate(directory, command, output, expected):
    archive = directory / "arc.zpaq"
    if command[0] == "a":
        actual = sha(archive)
    elif command[0] == "x":
        actual = fingerprint(directory / "out/data")
    else:
        # The first line contains the compilation date.
        actual = hashlib.sha256(output.read_bytes().split(b"\n", 1)[1]).hexdigest()
    if expected is not None and actual != expected:
        raise ValueError(f"divergent {command}: {actual} != {expected}")
    return actual, archive.stat().st_size


def message_hashes(folder):
    # Progress updates may race with other blocks. Compare all other output,
    # including the header, file counts, sizes, listing order and diagnostics.
    stdout = (folder / "stdout").read_bytes().decode()
    stdout = re.sub(r" *\d+\.\d{2}% \d+:\d{2}:\d{2} \r", "", stdout)
    stderr = (folder / "stderr").read_bytes().decode()
    return {key: hashlib.sha256(stable(text).encode()).hexdigest()
            for key, text in (("stdout", stdout), ("stderr", stderr))}
