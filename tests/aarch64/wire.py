#!/usr/bin/env python3
"""Cross-check generated single-segment blocks against section 2 and §§4–5
of ZPAQ 2.06 and the decoded bytes from the original ZPAQ 7.15 reader.
This parser is intentionally limited to the deterministic test fixtures.
"""

import argparse
import csv
import hashlib
import os
import re
import subprocess
import tempfile
from contextlib import chdir
from dataclasses import dataclass
from pathlib import Path
from struct import unpack_from

from campaign import STAMP, check, cli_args, make_data

from build import ENV, ROOT, digest

HISTORY = "9ab539f644e364f0d92e2918b90ce2534c75653f"
HERE = Path(__file__).resolve().parent
TAG = bytes.fromhex("376b5374a03183d38cb228b0d3") + b"zPQ"
WIDTH = (0, 2, 3, 2, 3, 4, 6, 6, 3, 5)


def run(cmd):
    return subprocess.run(cmd, check=True, capture_output=True, timeout=240).stdout


def historical(work):
    work.mkdir()
    for name in ("libzpaq.h", "libzpaq.cpp"):
        (work / name).write_bytes(run(["git", "-C", ROOT, "show", HISTORY + ":" + name]))
    exe = work / "segments"
    # The frozen 7.15 sources require an explicit Unix target.
    cmd = [
        "clang++",
        "-O2",
        "-std=c++14",
        "-Dunix",
        "-DNOJIT",
        "-I",
        work,
        work / "libzpaq.cpp",
        HERE / "wire.cpp",
        "-o",
        exe,
    ]
    run(cmd)
    print(HISTORY, digest(exe), flush=True)
    return exe


def little(buf):
    return int.from_bytes(buf, "little")


def sha(data):
    return hashlib.sha1(data).digest()


@dataclass
class Block:
    length: int
    kind: bytes
    name: bytes
    payload: bytes
    n: int
    frames: list
    program: int


def inspect(old, path):
    data = path.read_bytes()
    observed = run([old, path])
    pos = 0
    blocks = []
    while observed:
        end, nf, nc, no = unpack_from("<4I", observed)
        stored = observed[16:37]
        names = observed[37 : 37 + nf + nc]
        raw = observed[37 + nf + nc : 37 + nf + nc + no]
        observed = observed[37 + nf + nc + no :]
        check(stored == b"\1" + sha(raw) and len(raw) == no, "content check")
        name, comment = names[:nf], names[nf:]
        check(data[pos : pos + 16] == TAG and data[pos + 17] == 1, "tag")
        level = data[pos + 16]
        header = little(data[pos + 18 : pos + 20])
        h = data[pos + 20 : pos + 20 + header]
        n = h[4]
        check(level == 1 + (n == 0) and len(h) == header and header >= 7, "level and size")
        j = 5
        for _ in range(n):
            code = h[j]
            check(1 <= code <= 9 and j + WIDTH[code] < len(h), "component")
            j += WIDTH[code]
        check(h[j] == h[-1] == 0 and j + 1 < len(h), "section terminators")
        segment = b"\1" + name + b"\0" + comment + b"\0\0"
        start = pos + 20 + header
        check(data[start : start + len(segment)] == segment, "segment")
        start += len(segment)
        check(data[end - 25 : end + 1] == bytes(4) + b"\xfd" + stored[1:] + b"\xff", "trailer")
        check(start <= end - 25, "data span")
        check(int(comment.split()[0]) == no, "size comment")
        lengths = []
        program = -1
        if not n:
            k = start
            dd = bytearray()
            while k < end - 25:
                elen = int.from_bytes(data[k : k + 4], "big")
                check(1 <= elen <= 65536 and k + 4 + elen <= end - 25, "frame length")
                lengths.append(elen)
                dd.extend(data[k + 4 : k + 4 + elen])
                k += 4 + elen
            check(k == end - 25 and dd and dd[0] in (0, 1), "frame boundary")
            if not dd[0]:
                check(dd[1:] == raw, "pass-through bytes")
                program = 0
            else:
                program = little(dd[1:3])
                check(0 < program <= len(dd) - 3, "PCOMP length")
        else:
            check(bytes(4) not in data[start : end - 25], "arithmetic terminator")
        blocks.append(Block(end + 1 - pos, name[17:18], name, raw, n, lengths, program))
        pos = end + 1
    check(pos == len(data) and blocks, "unconsumed trailer")
    return blocks


def cut(data, log=6):
    """Recompute fragment boundaries without relying on the CLI selection."""
    i = 0
    out = []
    while i < len(data):
        o1 = bytearray(256)
        h = prev = 0
        start = i
        while i < len(data):
            byte = data[i]
            predicted = o1[prev] == byte
            h = ((h + byte + 1) * (314159265 if predicted else 271828182)) & 0xFFFFFFFF
            o1[prev] = byte
            prev = byte
            i += 1
            if i - start >= 8128 << log or (h < (1 << (22 - log)) and i - start >= 64 << log):
                break
        out.append(data[start:i])
    return out


def journal(blocks, data):
    """One file and one non-empty revision, with any number of data blocks."""
    check(re.fullmatch(b"cd+h+i", b"".join(b.kind for b in blocks)), "JIDAC order")
    check([b.name for b in blocks] == sorted({b.name for b in blocks}), "block names")
    for b in blocks:
        check(re.fullmatch(b"jDC20200102235959[cdhi][0-9]{10}", b.name), "revision")
    ds = [b for b in blocks if b.kind == b"d"]
    hs = [b for b in blocks if b.kind == b"h"]
    check(len(ds) == len(hs), "fragment tables")
    check(
        len(blocks[0].payload) == 8 and little(blocks[0].payload) == sum(b.length for b in ds),
        "cdata",
    )
    fragments = []
    for d, h in zip(ds, hs, strict=True):
        fid = 1 + len(fragments)
        check(int(d.name[18:]) == int(h.name[18:]) == fid, "block fragment id")
        check(little(h.payload[:4]) == d.length, "block size")
        count = little(d.payload[-4:])
        check(0 < count and len(h.payload) == 4 + 24 * count, "fragment count")
        check(little(d.payload[-8:-4]) in [0, fid], "optional id")
        pos = 0
        for i in range(count):
            n = unpack_from("<I", d.payload, len(d.payload) - 8 - 4 * (count - i))[0]
            sub = d.payload[pos : pos + n]
            check(
                len(sub) == n
                and h.payload[4 + 24 * i : 28 + 24 * i] == sha(sub) + n.to_bytes(4, "little"),
                "fragment check",
            )
            fragments.append(sub)
            pos += n
        check(pos + 8 + 4 * count == len(d.payload), "fragment layout")
    index = blocks[-1].payload
    head = (
        (20200101000000).to_bytes(8, "little")
        + b"payload\0"
        + (3).to_bytes(4, "little")
        + b"u"
        + (0o100644).to_bytes(2, "little")
    )
    check(index.startswith(head), "index date, path, attributes")
    pos = len(head)
    length = little(index[pos : pos + 4])
    check(len(index) == pos + 4 + 4 * length, "index length")
    ptrs = unpack_from("<" + str(length) + "I", index, pos + 4)
    check(all(1 <= i <= len(fragments) for i in ptrs), "pointer out of range")
    restored = [fragments[i - 1] for i in ptrs]
    check(b"".join(restored) == data, "reconstruction")
    check(restored == cut(data), "fragmentation")
    check(len(set(fragments)) == len(fragments), "deduplication")
    return len(fragments), len(restored)


def matrix(case, old, build, variants, levels, writer):
    data, kind, scope = case
    Path("payload").write_bytes(data)
    Path("payload").chmod(0o644)
    os.utime("payload", (STAMP, STAMP))
    for level in levels:
        for variant in ["A", *variants]:
            path = Path("arc.zpaq")
            if scope == "cli":
                run(cli_args(build / variant / "zpaq", "c", level, 1))
            else:
                run([build / variant / "bench", "make", str(level), "payload", path, "1"])
            if variant == "A":
                original = path.read_bytes()
                blocks = inspect(old, path)
                if scope == "cli":
                    distinct, links = journal(blocks, data)
                    block = next(b for b in blocks if b.kind == b"d")
                else:
                    check(
                        len(blocks) == 1
                        and blocks[0].name == b"payload"
                        and blocks[0].payload == data,
                        "single segment",
                    )
                    block = blocks[0]
                    distinct = links = 0
                    if level == 0:
                        check(
                            sum(block.frames) == len(data) + 1
                            and not block.n
                            and block.program == 0,
                            "stored length",
                        )
            else:
                check(
                    path.read_bytes() == original,
                    (variant, kind, scope, level, "historical comparison"),
                )
            writer.writerow(
                [
                    variant,
                    scope,
                    kind,
                    level,
                    len(data),
                    len(original),
                    len(blocks),
                    distinct,
                    links,
                    block.n,
                    block.program,
                    " ".join(map(str, block.frames)),
                    digest(path),
                ]
            )
            path.unlink()
    print(scope, kind, len(data), levels, len(variants) + 1, "ok", flush=True)


def main():
    os.environ.update(ENV)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("dest", type=Path)
    parser.add_argument("variants", nargs="+")
    parser.add_argument("--levels", type=int, nargs="+", default=list(range(6)))
    args = parser.parse_args()
    build = args.build.resolve()
    dest = args.dest.resolve()
    dest.mkdir()
    with tempfile.TemporaryDirectory(dir=dest) as tmp, chdir(tmp):
        old = historical(Path(tmp) / "original")
        with (dest / "wire.csv").open("x", newline="") as f:
            w = csv.writer(f, lineterminator="\n")
            w.writerow(
                [
                    "variant",
                    "scope",
                    "corpus",
                    "level",
                    "bytes",
                    "archive",
                    "blocks",
                    "fragments",
                    "links",
                    "components",
                    "pcomp",
                    "stored_frames",
                    "sha256",
                ]
            )
            for n in [
                0,
                1,
                254,
                255,
                257,
                0x1020,
                0x1234,
                65534,
                65535,
                65536,
                65537,
                0x010203,
                0x23456,
                524288,
            ]:
                matrix(
                    (make_data("random", n, build / "A")[0], "asymmetric", "lib"),
                    old,
                    build,
                    args.variants,
                    [0],
                    w,
                )
            for kind in ["records", "source", "random", "mixed", "periodic"]:
                n = 131085 if kind != "periodic" else 1572864
                data = make_data(kind, n, build / "A")[0]
                for scope in ["lib", "cli"]:
                    matrix((data, kind, scope), old, build, args.variants, args.levels, w)
                    f.flush()


if __name__ == "__main__":
    main()
