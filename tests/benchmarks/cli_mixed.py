"""Single-thread CLI benchmark with a reproducible 4 MiB input."""
import csv
import hashlib
import json
import os
import random
import stat
import statistics
import tempfile
import time
from pathlib import Path

STAMP = 1577836800


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def payload():
    r = random.Random(715)
    b = bytearray()
    n = 4194304
    while len(b) < n:
        b += (f"row={len(b):08x} field={r.randrange(100000):05d} value=".encode()
              + r.randbytes(18) + b"\n")
    return bytes(b[:n])


def process(cmd):
    # Both outputs are sent to ordinary files in our isolated directory.
    with open("stdout", "wb") as out, open("stderr", "wb") as err:
        actions = [(os.POSIX_SPAWN_DUP2, out.fileno(), 1), (os.POSIX_SPAWN_DUP2, err.fileno(), 2)]
        t = time.perf_counter_ns()
        pid = os.posix_spawn(str(cmd[0]), [str(x) for x in cmd], os.environ, file_actions=actions)
        _, status, r = os.wait4(pid, 0)
        elapsed = time.perf_counter_ns() - t
    stdout, stderr = Path("stdout").read_bytes(), Path("stderr").read_bytes()
    check(status == 0, (cmd, status, stdout[-512:], stderr[-2048:]))
    return elapsed, round((r.ru_utime + r.ru_stime) * 1e9), r.ru_maxrss, stdout, stderr


def cli_args(exe, op, level, threads):
    opts = ["-t" + str(threads), "-s1"]
    if op == "c":
        return [exe, "a", "arc.zpaq", "payload", "-m" + str(level), *opts, "-until", "2020-01-02"]
    return [exe, "x", "gold.zpaq", "-to", "out", *opts]


def compare_bytes(value, expected, context):
    if value != expected:
        at = next(
            (i for i, (x, y) in enumerate(zip(value, expected, strict=False)) if x != y),
            min(len(value), len(expected)),
        )
        raise RuntimeError(
            (context, "first difference", at, value[at : at + 1], expected[at : at + 1])
        )


def observe(exe, op, level, data, golden):
    cmd = cli_args(exe, op, level, 1)
    elapsed, cpu, rss, stdout, stderr = process(cmd)
    check(b"all OK" in stdout + stderr, ("CLI status", stdout, stderr))
    if op == "c":
        z = Path("arc.zpaq")
        new = z.read_bytes()
        z.unlink()
        if golden is not None:
            compare_bytes(new, golden, cmd)
    else:
        x = Path("out/payload")
        s = x.stat()
        check(s.st_mtime == STAMP and stat.S_IMODE(s.st_mode) == 0o644, ("metadata", s))
        compare_bytes(x.read_bytes(), data, cmd)
        x.unlink()
        Path("out").rmdir()
        new = None
    return elapsed, new


def sha(data):
    return hashlib.sha256(data).hexdigest()


def run():
    root = Path.cwd()
    dest = root / "results"
    dest.mkdir(exist_ok=True)
    data = payload()
    check(sha(data) == "2ee7ebc56373c3e90ad7b661ad752906352f039939a7f93e31cbb6fbbb84ffd2", "input")
    with tempfile.TemporaryDirectory(dir=root) as tmp, (dest / "raw.csv").open("w") as out:
        os.chdir(tmp)
        p = Path("payload")
        p.write_bytes(data)
        p.chmod(0o644)
        os.utime(p, (STAMP, STAMP))
        w = csv.writer(out)
        w.writerow("level op pair slot role wall_ns".split())
        print("| Level | Operation | Median paired speedup | Wins / 8 |")
        print("|---|---|---|---|")
        for level in range(6):
            _, gold = observe(root / "nojit", "c", level, data, None)
            Path("gold.zpaq").write_bytes(gold)
            case = dict(input_sha256=sha(data), archive_sha256=sha(gold),
                        bytes=len(data), archive_bytes=len(gold))
            (dest / f"{level}.json").write_text(json.dumps(case, indent=2))
            for op in "cd":
                ratios = []
                for pair in range(9):
                    folder = Path("pair")
                    folder.mkdir()
                    for name in ("payload", "gold.zpaq"):
                        os.link(name, folder / name)
                    os.chdir(folder)
                    t = {}
                    for slot, role in enumerate("AB" if pair % 2 else "BA"):
                        exe = root / ("nojit" if role == "A" else "jit")
                        t[role], _ = observe(exe, op, level, data, gold)
                        w.writerow([level, op, pair, slot, role, t[role]])
                        out.flush()
                    if pair:
                        ratios.append(t["A"] / t["B"])
                    for name in ("payload", "gold.zpaq", "stdout", "stderr"):
                        Path(name).unlink()
                    os.chdir(tmp)
                    folder.rmdir()
                print(f"| {level} | {op} | {statistics.median(ratios):.4f}x | {sum(x>1 for x in ratios)} |", flush=True)
        os.chdir(root)


if __name__ == "__main__":
    run()
