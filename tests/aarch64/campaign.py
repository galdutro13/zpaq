#!/usr/bin/env python3
"""ZPAQ 5x experiments. Run a single campaign at a time. A different process per observation."""

import argparse
import csv
import datetime
import hashlib
import json
import os
import platform
import random
import shutil
import stat
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

from isolation import measure_cell

from build import BASE, ENV, digest

HERE = Path(__file__).resolve().parent
FROZEN = json.loads((HERE / "frozen.json").read_text())
UTC = datetime.timezone.utc
STAMP = 1577836800


def utc():
    return datetime.datetime.now(UTC).isoformat(timespec="milliseconds")


def check(c, msg):
    if not c:
        raise RuntimeError(msg)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def runtext(cmd):
    return subprocess.check_output(cmd, text=True).strip()


def power():
    return runtext(["pmset", "-g", "batt"]).splitlines()[0]


POWER_SOURCES = {"ac": "AC Power", "battery": "Battery Power"}


def matches_power(probe, source):
    return source in POWER_SOURCES and probe == f"Now drawing from '{POWER_SOURCES[source]}'"


def other_campaign(rows, own_pid):
    # The benchmark executable can be absent between timed observations.
    # Check for the driver as well. Only return a boolean, never command lines.
    for row in rows.splitlines():
        pieces = row.split(None, 3)
        if len(pieces) < 3 or not pieces[0].isdigit() or int(pieces[0]) == own_pid:
            continue
        if not Path(pieces[1]).name.lower().startswith("python"):
            continue
        script = pieces[2]
        if script in ("-u", "-B", "-I") and len(pieces) > 3:
            script = pieces[3].split(None, 1)[0]
        if Path(script).name == "campaign.py":
            return True
    return False


def audit():
    names = {"zpaq", "operations-bench", "index-bench", "clang", "clang++", "cc1", "bench"}
    observed = []
    for line in runtext(["ps", "-A", "-o", "comm="]).splitlines():
        name = Path(line.strip(" ()")).name
        if name in names:
            observed.append(name)
    programs = subprocess.check_output(
        ["ps", "-Aww", "-o", "pid=,command="], text=True, errors="replace"
    )
    if other_campaign(programs, os.getpid()):
        observed.append("campaign.py")
    return dict(time=utc(), power=power(), load=list(os.getloadavg()), other=observed)


def make_data(kind, n, ref, seed=715):
    r = random.Random(seed)
    if kind == "source":
        files = [ref / "Makefile", ref / "libzpaq.h"] + sorted(
            p
            for root in [ref / "src", ref / "third_party"]
            for p in root.rglob("*")
            if not p.name.startswith("._") and p.suffix in {".cpp", ".h", ".hpp"}
        )
        chunks = [p.read_bytes() for p in files]
        data = b"".join(chunks)
        return data, [[str(p.relative_to(ref)), sha(b)] for p, b in zip(files, chunks, strict=True)]
    if kind == "random":
        return r.randbytes(n), []
    if kind == "periodic":
        return (r.randbytes(8192) * (1 + n // 8192))[:n], []
    b = bytearray()
    if kind == "records":
        i = 0
        while len(b) < n:
            b += f"id={i:06d} value={r.randrange(10000):04d} field=ZPAQ\n".encode()
            i += 1
    elif kind == "mixed":
        while len(b) < n:
            b += (
                f"row={len(b):08x} field={r.randrange(100000):05d} value=".encode()
                + r.randbytes(18)
                + b"\n"
            )
    else:
        raise ValueError(kind)
    return bytes(b[:n]), []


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


def observe(exe, scope, op, level, threads, loops, data, golden):
    if scope == "cli":
        cmd = cli_args(exe, op, level, threads)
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
        full = elapsed
    elif scope == "lib":
        cmd = [
            exe,
            "make" if golden is None else op,
            str(level),
            "payload",
            "gold.zpaq",
            str(loops),
        ]
        full, _, rss, stdout, stderr = process(cmd)
        elapsed, cpu, size = map(int, stdout.split())
        check(elapsed > 0 and cpu >= 0, "invalid timing")
        new = Path("gold.zpaq").read_bytes() if golden is None else None
        if golden is not None:
            check(size == (len(golden) if op == "c" else len(data)), "lib size")
    else:
        raise ValueError(scope)
    return (elapsed / loops, cpu / loops, rss, full), new, stderr


def case_size(scope, kind, n):
    if n:
        return n
    if scope == "lib":
        return 262144 if kind == "random" else 524288
    return 524288 if kind == "random" else 1048576


def check_builds(infos, args):
    a = infos["A"]
    check(a["variant"] == "A" and a["revision"] == BASE and not a["defines"], "wrong baseline")
    for info in infos.values():
        check(
            all(d.split("=", 1)[0] != "ZPAQ_A64_TRACE" for d in info["defines"])
            and "diagnostic" not in info,
            "diagnostic binary",
        )
        for field in ("macos", "compiler", "cpu", "flags", "env", "reference", "driver"):
            check(info[field] == a[field], ("unmatched build", field))
        check(info["env"] == ENV, "wrong environment")
    if args.series != ["control"]:
        left, right = infos[args.reference], infos[args.candidate]
        for scope in args.scope:
            exe = "zpaq" if scope == "cli" else "bench"
            check(left["hashes"][exe] != right["hashes"][exe], ("same binary", exe))


def check_case(desc):
    name = desc["name"]
    golden = FROZEN["cases"][name]
    check(
        desc == dict(golden, name=name, sources=FROZEN["sources"] if "-source-" in name else []),
        ("different frozen data", name),
    )


def execute(args, w, dest):
    # The corpus and extraction streams always originate from A, even for C/D.
    base = w / "A"
    infos = {}
    names = {"A", args.reference}
    if args.series != ["control"]:
        names.add(args.candidate)
    for name in sorted(names):
        src = w / (name + ".json")
        info = infos[name] = json.loads(src.read_text())
        check(info["name"] == name, "build label mismatch")
        for binary in ("zpaq", "bench"):
            check(sha((w / name / binary).read_bytes()) == info["hashes"][binary], "binary hash")
        saved = dest / (name + ".json")
        if saved.exists():
            check(saved.read_bytes() == src.read_bytes(), "binary changed")
        else:
            shutil.copyfile(src, saved)
    check_builds(infos, args)
    start = audit()
    settings = dict(
        start=start,
        required_power=args.power,
        power_profile=[
            row.strip()
            for row in runtext(["pmset", "-g", "custom"]).splitlines()
            if "powermode" in row or row.endswith("Power:")
        ],
        system=platform.platform(),
        python=platform.python_version(),
        scripts={
            p.name: digest(p)
            for p in HERE.iterdir()
            if p.suffix in {".cpp", ".py", ".json", ".h", ".hpp"}
        },
        hardware={
            k: runtext(["sysctl", "-n", k])
            for k in (
                "hw.memsize",
                "hw.ncpu",
                "hw.model",
                "hw.pagesize",
                "machdep.cpu.brand_string",
            )
        },
        seed=args.seed,
        threads=args.threads,
        scope=args.scope,
        kinds=args.kinds,
        levels=args.levels,
        operations=args.ops,
        series=args.series,
        repeat=args.repeat,
        bytes_override=args.nbytes,
        reference=args.reference,
        candidate=args.candidate,
        env={k: os.environ.get(k) for k in ["LC_ALL", "TZ", "SOURCE_DATE_EPOCH"]},
    )
    if args.batch:
        check(args.scope == ["lib"] and args.batch > 0, "use --batch only with --scope lib")
        settings["operations_per_process"] = args.batch
    methods = {}
    if args.methods:
        check(
            len(args.methods) == len(args.levels) and len(args.scope) == 1 and len(args.kinds) == 1,
            "method override needs one method per level for one scope and corpus",
        )
        methods = dict(zip(args.levels, args.methods, strict=True))
        settings["methods"] = methods
    print(json.dumps(settings), flush=True)
    check(matches_power(start["power"], args.power), ("unexpected power source", args.power))
    processes = {}
    log = dest / ("run-" + "-".join(args.series) + ".json")
    check(not log.exists(), ("use a new destination or different series", log))
    settings["records"] = processes
    log.write_text(json.dumps(settings, indent=1))
    settings["isolation"] = "complete-cell-1"
    settings["intermediate"] = {}
    settings["retries"] = {}
    for series in args.series:
        with (dest / (series + ".csv")).open("x", newline="") as out:
            csv.writer(out).writerow(
                "series scope corpus level op threads input_bytes output_bytes pair slot role binary loops wall_ns cpu_ns rss_bytes proc_ns utc".split()
            )

    for scope in args.scope:
        exe = "zpaq" if scope == "cli" else "bench"
        reps = args.repeat or (8 if scope == "cli" else 21)
        for kind in args.kinds:
            data, files = make_data(kind, case_size(scope, kind, args.nbytes), base, args.seed)
            payload = Path("payload")
            payload.write_bytes(data)
            payload.chmod(0o644)
            os.utime(payload, (STAMP, STAMP))
            for level in args.levels:
                method = methods.get(level, level)
                _, golden, _ = observe(base / exe, scope, "c", method, args.threads, 1, data, None)
                Path("gold.zpaq").write_bytes(golden)
                ident = f"{scope}-{kind}-{level}"
                manifest = dest / "cases" / f"{ident}.json"
                desc = dict(
                    name=ident,
                    bytes=len(data),
                    archive_bytes=len(golden),
                    input_sha256=sha(data),
                    archive_sha256=sha(golden),
                    sources=files,
                )
                if methods:
                    desc["explicit_method"] = method
                elif args.nbytes == 0 and ident in FROZEN["cases"]:
                    check_case(desc)
                if manifest.exists():
                    check(desc == json.loads(manifest.read_text()), "different golden data")
                else:
                    manifest.write_text(json.dumps(desc, indent=1))
                for op in args.ops:
                    # Main protocol only aggregates the very short unmodeled runs.
                    # A separately named batch series also measures code reuse.
                    loops = args.batch or (16 if scope == "lib" and level == 0 else 1)

                    def collect(
                        series,
                        append,
                        checkpoint,
                        *,
                        reps=reps,
                        exe=exe,
                        scope=scope,
                        kind=kind,
                        level=level,
                        op=op,
                        method=method,
                        loops=loops,
                        data=data,
                        golden=golden,
                        payload=payload,
                    ):
                        ratios = []
                        last_probe = time.monotonic()
                        for pair in range(reps + 1):
                            times = {}
                            # Fresh pair directory. Neither process can see an old archive or restored file.
                            pairdir = Path("pair")
                            pairdir.mkdir()
                            os.link("payload", pairdir / "payload")
                            os.link("gold.zpaq", pairdir / "gold.zpaq")
                            os.chdir(pairdir)
                            for slot, role in enumerate("BA" if pair % 2 == 0 else "AB"):
                                name = (
                                    args.reference
                                    if role == "A" or series == "control"
                                    else args.candidate
                                )
                                obs, _, err = observe(
                                    w / name / exe,
                                    scope,
                                    op,
                                    method,
                                    args.threads,
                                    loops,
                                    data,
                                    golden,
                                )
                                check(b"@@" not in err, "instrumented binary in timing")
                                append(
                                    [
                                        series,
                                        scope,
                                        kind,
                                        level,
                                        op,
                                        args.threads,
                                        len(data),
                                        len(golden),
                                        pair,
                                        slot,
                                        role,
                                        name,
                                        loops,
                                        *obs,
                                        utc(),
                                    ]
                                )
                                times[role] = obs[0]
                            check(
                                payload.read_bytes() == data
                                and Path("gold.zpaq").read_bytes() == golden,
                                "input modified",
                            )
                            os.chdir("..")
                            shutil.rmtree(pairdir)
                            if pair:
                                ratios.append(times["A"] / times["B"])

                            if pair < reps and time.monotonic() - last_probe >= 0.20:
                                checkpoint()
                                last_probe = time.monotonic()
                        return ratios

                    label = f"{ident}-{op}"
                    values, probes, ratios, retries = measure_cell(
                        dest, label, args.series, start["power"], audit, collect
                    )
                    settings["retries"][label] = retries
                    for series in args.series:
                        bench = f"{series}-{label}"
                        with (dest / (series + ".csv")).open("a", newline="") as out:
                            csv.writer(out).writerows(values[series])
                        records = probes[series]
                        processes[bench] = [records[0], records[-1]]
                        settings["intermediate"][bench] = records[1:-1]
                        print(
                            utc(),
                            bench,
                            round(statistics.median(ratios[series]), 3),
                            "x",
                            sum(x >= 5 for x in ratios[series]),
                            "/",
                            reps,
                            flush=True,
                        )
                    log.with_suffix(".tmp").write_text(json.dumps(settings, indent=1))
                    os.replace(log.with_suffix(".tmp"), log)
                Path("gold.zpaq").unlink()
    settings["end"] = audit()
    check(settings["end"]["power"] == start["power"], "power source changed")
    for p, signature in settings["scripts"].items():
        check(digest(HERE / p) == signature, ("benchmark script changed", p))
    for name, info in infos.items():
        for binary in ("bench", "zpaq"):
            check(digest(w / name / binary) == info["hashes"][binary], "binary changed")
    log.write_text(json.dumps(settings, indent=1))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("build", type=Path)
    p.add_argument("result", type=Path)
    p.add_argument("--series", nargs="+", default=["control", "s1", "s2"])
    p.add_argument("--levels", type=int, nargs="+", default=list(range(6)))
    p.add_argument("--methods", nargs="+")
    p.add_argument(
        "--kinds",
        nargs="+",
        choices=["records", "source", "random", "mixed", "periodic"],
        default=["records", "source", "random"],
    )
    p.add_argument("--scope", nargs="+", choices=["cli", "lib"], default=["cli", "lib"])
    p.add_argument("--ops", nargs="+", choices=["c", "d"], default=["c", "d"])
    p.add_argument("--reference", default="A")
    p.add_argument("--candidate", default="D")
    p.add_argument("--repeat", type=int, default=0)
    p.add_argument("--threads", type=int, default=1)
    p.add_argument("--nbytes", type=int, default=0)
    p.add_argument("--seed", type=int, default=715, help="separate generated-data experiments only")
    p.add_argument("--batch", type=int, default=0)
    p.add_argument(
        "--power",
        choices=POWER_SOURCES,
        default="ac",
        help="declare one power source before starting the complete series",
    )
    args = p.parse_args()
    if args.seed != 715 and (not args.nbytes or "source" in args.kinds):
        p.error("other seeds require --nbytes and generated corpora")
    if args.repeat < 0 or args.threads < 1 or args.nbytes < 0:
        p.error("invalid size")
    for seq in (args.series, args.levels, args.kinds, args.scope, args.ops):
        if len(set(seq)) != len(seq):
            p.error("duplicate option")
    if args.scope != ["cli"] and args.threads != 1:
        p.error("threads apply only to CLI")
    if not set(args.series) <= {"control", "s1", "s2"}:
        p.error("unknown series")
    for name in (args.reference, args.candidate):
        if not name.replace("-", "").replace("_", "").isalnum():
            p.error("invalid label")
    os.environ.update(ENV)
    old = Path.cwd()
    w = args.build.resolve()
    dest = args.result.resolve()
    (dest / "cases").mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(prefix="zpaq-j5-") as tmp:
        try:
            os.chdir(tmp)
            execute(args, w, dest)
        finally:
            os.chdir(old)


if __name__ == "__main__":
    main()
