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

from build import ROOT, COMPARISONS, build, environment, power_source, sha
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
        metadata["cases"][name]["power_after"] = power_source()
        if metadata["cases"][name]["power_after"] != metadata["power"]:
            raise RuntimeError(f"power source changed during {name}, repeat this series")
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
        layouts = [(50000, 1, "sorted"), (50000, 64, "sorted"), (5000, 1024, "sorted"),
                   (50000, 1, "renamed"), (50000, 1, "reverse"), (50000, 1, "shuffled")]
        for count, width, layout in layouts:
            for replace in (0, 1):
                name = ("replace" if replace else "insert") + f"-{count}x{width}"
                if layout != "sorted":
                    name += "-" + layout
                cmd = [str(count), str(width), str(replace), layout]
                allocations = {}
                digests = set()
                for side, folder in (("A", a), ("B", b)):
                    data = subprocess.check_output([folder / "index-count", *cmd], timeout=90)
                    digest, calls, size = data.decode().split()
                    digests.add(digest)
                    allocations[side] = dict(calls=int(calls), requested_bytes=int(size))
                if len(digests) != 1:
                    raise ValueError(f"different index fixtures: {name}")
                metadata["cases"][name] = dict(command=cmd, allocations=allocations,
                                               index_sha1=digests.pop())

                def index(binary):
                    timed([binary / "index-bench", *cmd], root)
                    return dict(elapsed_ns=int((root / "stdout").read_text()))

                pairs(name, 3 if quick else 21, index)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mode", choices=("control", "quick", "full"), default="full")
    parser.add_argument("--comparison", choices=COMPARISONS, default="total",
                        help="compare 855cd22 in C++14/23, code changes in C++23, or both")
    parser.add_argument("--part", choices=("cli", "index", "extract", "all"), default="all")
    parser.add_argument("--output", type=Path, help="new directory for this series")
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("this protocol uses Darwin wait4 RSS units and macOS hardware metadata")
    os.environ.update(LC_ALL="C", TZ="UTC")
    utc = time.strftime("%Y%m%d-%H%M%S", time.gmtime())
    out = args.output.resolve() if args.output else ROOT / "build/bench" / utc
    out.mkdir(parents=True)
    print(out, flush=True)
    metadata = dict(environment(), comparison=args.comparison,
                    mode=args.mode, part=args.part, cases={}, utc=utc,
                    cli_pairs=3 if args.mode == "quick" else (24 if args.part == "extract" else 8))
    with tempfile.TemporaryDirectory(dir=out) as tmp, (out / "build.log").open("w") as log:
        root = Path(tmp)
        # A/B in the raw samples denote the left and right side of a pair.
        left, right = COMPARISONS[args.comparison]
        metadata["A"] = build(root / "A", left, log)
        metadata["B"] = metadata["A"] if args.mode == "control" else build(root / "B", right, log)
        try:
            with (out / "samples.jsonl").open("w") as samples:
                measure(root, args, samples, metadata)
        finally:
            metadata["final_load"] = os.getloadavg()
            metadata["final_power"] = power_source()
            (out / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
    if metadata["final_power"] != metadata["power"]:
        raise RuntimeError("power source changed, repeat this series")
    summarize(out)


if __name__ == "__main__":
    main()
