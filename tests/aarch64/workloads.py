#!/usr/bin/env python3
"""CLI equivalence under updates, duplicates, short files and multiple blocks."""

import argparse
import csv
import os
import random
import shutil
import subprocess
import sys
import tempfile
from contextlib import chdir
from pathlib import Path

from campaign import STAMP, check, make_data, sha

from build import ENV, ROOT

sys.path.insert(0, str(ROOT / "tests"))
from support.normalization import stable, stamp  # noqa: E402


def run(exe, *cmd):
    r = subprocess.run([exe, *cmd], capture_output=True, timeout=240)
    check(r.returncode == 0, (exe, cmd, r.returncode, r.stderr[-2048:]))
    return (stable(r.stdout.decode()), stable(r.stderr.decode()))


def generate(kind, ref):
    if kind == "small":
        rng = random.Random(421)
        return {
            f"item-{i:04d}.txt": (f"entry {i % 17} ".encode() * (i % 4) + rng.randbytes(i % 31))
            if i % 3
            else b"repeated"
            for i in range(768)
        }
    if kind == "mixed":
        body = make_data("mixed", 1348571, ref, 1129)[0]
        return {
            "a": body,
            "same": body,
            "tail": body[-157286:],
            "null": b"",
            "repeat": bytes(2**20),
        }
    if kind == "periodic":
        body = make_data("periodic", 2**22 + 19, ref, 1773)[0]
        return {"first": body, "repeat": body[: 2**20], "part": body[: 2**16]}
    if kind == "noise":
        return {"data": make_data("random", 2**21 + 23, ref, 4871)[0]}
    if kind == "dense":
        return {"shifted": (b"\xe8\x02\x03\x04\xff\x21\xeb\xe9\x01\x02\x00\xff" * 51000)}
    if kind == "sparse":
        return {"empty": bytes(200000), "zeros": bytes(524288) + b"a\r\n"}
    raise ValueError(kind)


def snapshot(place):
    return {
        str(p.relative_to(place)): (
            sha(p.read_bytes()),
            p.stat().st_mode & 0o777,
            int(p.stat().st_mtime),
        )
        for p in sorted(Path(place).rglob("*"))
        if p.is_file()
    }


def save(path, data, when, mode):
    path.write_bytes(data)
    stamp(path, when, mode)


def sequence(exe, kind, files, level, frag, threads, writer, ref, tag, other):
    opts = (f"-t{threads}", "-s1", "-fragment", str(frag), "-m" + level)
    root = Path("tree")
    root.mkdir()
    for i, (name, data) in enumerate(files.items()):
        save(root / name, data, STAMP + i % 17, (0o600, 0o644, 0o751)[i % 3])
    stamp(root, STAMP, 0o755)
    results = []
    path = Path("arc.zpaq")
    original = None
    for rev in range(3):
        if rev == 2:
            names = list(files)
            if len(names) > 1:
                (root / names[-1]).unlink()
            save(root / names[0], b"an update\0" + files[names[0]][:17777], STAMP + 42, 0o664)
            save(root / "new.bin", files[names[0]][:65536], STAMP + 400, 0o600)
            stamp(root, STAMP + 100, 0o755)
        before = snapshot(root)
        added = run(exe, "a", "arc.zpaq", "tree/", *opts, "-until", f"2020-01-0{rev + 2}")
        listing = run(exe, "l", "arc.zpaq", "-all", "-s-1")
        data = path.read_bytes()
        record = (data, added, listing)
        if rev == 0:
            original = data
        if rev == 1:
            check(data == original, (kind, level, frag, "change to clean archive"))
        if ref is not None:
            check(
                record == ref[rev],
                (
                    tag,
                    kind,
                    level,
                    frag,
                    threads,
                    rev,
                    "stream or normalized CLI output",
                    sha(data),
                    sha(ref[rev][0]),
                    str(added)[:360],
                    str(ref[rev][1])[:360],
                ),
            )
        results.append(record)
        check(snapshot(root) == before, "source mutation")
        if rev != 1:
            # Each version reads the same bytes. The original reader also
            # receives the file produced by every candidate.
            for reader in [exe, other] if exe != other else [exe]:
                run(reader, "x", "arc.zpaq", f"-t{threads}", "-s1", "-to", "out")
                check(snapshot(Path("out/tree")) == before, (tag, kind, rev, "metadata"))
                shutil.rmtree("out")
        writer.writerow(
            [
                tag,
                kind,
                level,
                frag,
                threads,
                rev,
                len(files),
                len(data),
                sha(data),
                sha("".join(listing).encode()),
            ]
        )
    path.unlink()
    shutil.rmtree(root)
    return results


def main():
    os.environ.update(ENV)
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("work", type=Path)
    ap.add_argument("out", type=Path)
    ap.add_argument("variants", nargs="+")
    ap.add_argument("--short", action="store_true")
    a = ap.parse_args()
    work = a.work.resolve()
    allcases = [
        ("small", "00", 6),
        ("small", "10", 0),
        ("mixed", "00", 6),
        ("periodic", "10", 0),
        ("noise", "00", 22),
        ("dense", "10", 19),
        ("sparse", "00", 23),
    ]
    if not a.short:
        allcases.extend(
            [
                ("mixed", "10", 1),
                ("noise", "10", 4),
                ("periodic", "20", 6),
                ("sparse", "30", 1),
                ("dense", "30", 3),
                ("small", "30", 22),
                ("mixed", "00", 29),
            ]
        )
    ref = work / "A"
    with a.out.open("x", newline="") as out, tempfile.TemporaryDirectory() as tmp, chdir(tmp):
        w = csv.writer(out, lineterminator="\n")
        w.writerow(
            [
                "side",
                "kind",
                "level",
                "frag",
                "threads",
                "revision",
                "files",
                "archive_bytes",
                "archive_sha256",
                "listing_sha256",
            ]
        )
        for kind, level, frag in allcases:
            files = generate(kind, ref)
            single = None
            for t in (1, 4, 8):
                orig = sequence(
                    ref / "zpaq", kind, files, level, frag, t, w, None, "A", ref / "zpaq"
                )
                streams = [r[0] for r in orig]
                if single is None:
                    single = streams
                check(single == streams, (kind, level, frag, t, "reference determinism"))
                for v in a.variants:
                    sequence(
                        work / v / "zpaq", kind, files, level, frag, t, w, orig, v, ref / "zpaq"
                    )
            out.flush()
            print(
                kind,
                level,
                frag,
                "1,4,8 threads; all revisions, files and outputs identical",
                flush=True,
            )


if __name__ == "__main__":
    main()
