"""Run calibrated A/A or paired A/B measurements on macOS with Python 3.9+."""
import argparse
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time

from build import ROOT, build, environment, sha
from workloads import scenarios, reset, validate, fingerprint, message_hashes
from results import summarize


def timed(command, cwd):
    def timeout(*_):
        raise TimeoutError(command)

    path = cwd / "stdout"
    with path.open("wb") as out, (cwd / "stderr").open("wb") as err:
        old_handler = signal.signal(signal.SIGALRM, timeout)
        start = time.perf_counter_ns()
        with subprocess.Popen(command, cwd=cwd, stdout=out, stderr=err) as p:
            try:
                signal.alarm(90)
                _, status, usage = os.wait4(p.pid, 0)
                elapsed = time.perf_counter_ns() - start
                p.returncode = os.waitstatus_to_exitcode(status)
            except TimeoutError:
                p.kill()
                raise
            finally:
                signal.alarm(0)
                signal.signal(signal.SIGALRM, old_handler)
        if p.returncode:
            raise RuntimeError((command, p.returncode, (cwd / "stderr").read_text()[-1000:]))
    # Darwin reports ru_maxrss in bytes. For the isolated parser, the process
    # includes fixture setup. Only its internal timer describes the operation.
    return dict(elapsed_ns=elapsed, user_s=usage.ru_utime, system_s=usage.ru_stime,
                rss_bytes=usage.ru_maxrss)


def measure(root, args, log, metadata):
    a = root / "A"
    b = a if args.mode == "control" else root / "B"

    def pairs(name, count, sample):
        started = time.monotonic()
        for i in range(count + 1):
            for side in ("AB" if i % 2 else "BA"):
                row = dict(case=name, pair=i, side=side, warmup=i == 0)
                try:
                    row.update(sample(a if side == "A" else b))
                except Exception as exc:
                    row["error"] = str(exc)
                    raise
                finally:
                    print(json.dumps(row), file=log, flush=True)
        print(f"{name}: {count} pairs, {time.monotonic()-started:.1f}s", flush=True)

    quick = args.mode == "quick"
    if args.part != "index":
        extract_only = args.part == "extract"
        for name, folder, cmd, initial, expected, size in scenarios(root, a / "zpaq", extract_only):
            if extract_only and cmd[0] != "x":
                continue
            metadata["cases"][name] = dict(command=cmd, input_bytes=size,
                                           archive=sha(initial) if initial else None,
                                           tree=fingerprint(folder / "data"))

            def cli(binary):
                nonlocal expected
                reset(folder, initial)
                result = timed([binary / "zpaq", *cmd], folder)
                expected, length = validate(folder, cmd, folder / "stdout", expected)
                return dict(**result, result_sha256=expected, archive_bytes=length,
                            messages=message_hashes(folder))

            pairs(name, metadata["cli_pairs"], cli)
    if args.part in ("all", "index"):
        for count, width in ((50000, 1), (50000, 64), (5000, 1024)):
            for replace in (0, 1):
                name = ("replace" if replace else "insert") + f"-{count}x{width}"
                cmd = [str(count), str(width), str(replace)]
                allocations = {}
                for side, folder in (("A", a), ("B", b)):
                    data = subprocess.check_output([folder / "index-count", *cmd], timeout=90)
                    calls, size = map(int, data.split())
                    allocations[side] = dict(calls=calls, requested_bytes=size)
                metadata["cases"][name] = dict(command=cmd, allocations=allocations)

                def index(binary):
                    timed([binary / "index-bench", *cmd], root)
                    return dict(elapsed_ns=int((root / "stdout").read_text()))

                pairs(name, 3 if quick else 21, index)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mode", choices=("control", "quick", "full"), default="full")
    parser.add_argument("--part", choices=("cli", "index", "extract", "all"), default="all")
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("this protocol uses Darwin wait4 RSS units and macOS hardware metadata")
    os.environ.update(LC_ALL="C", TZ="UTC")
    out = ROOT / "build/bench" / time.strftime("%Y%m%d-%H%M%S", time.gmtime())
    out.mkdir(parents=True)
    print(out, flush=True)
    metadata = dict(environment(), mode=args.mode, part=args.part, cases={}, utc=out.name,
                    cli_pairs=3 if args.mode == "quick" else (24 if args.part == "extract" else 8))
    with tempfile.TemporaryDirectory(dir=out) as tmp, (out / "build.log").open("w") as log:
        root = Path(tmp)
        metadata["A"] = build(root / "A", True, log)
        metadata["B"] = metadata["A"] if args.mode == "control" else build(root / "B", False, log)
        try:
            with (out / "samples.jsonl").open("w") as samples:
                measure(root, args, samples, metadata)
        finally:
            metadata["final_load"] = os.getloadavg()
            (out / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
    summarize(out)


if __name__ == "__main__":
    main()
