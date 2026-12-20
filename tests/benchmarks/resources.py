"""Compare two release CLIs on the same immutable inputs, including encrypted archives."""
import argparse
from datetime import date, timedelta
import json
import os
from pathlib import Path
import random
import shutil
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace

from assess import assess, write_csv
from build import PERF, environment, power_source, sha
from compare import pair_runner, timed
from results import summarize
from workloads import MIB, STAMP, fingerprint, message_hashes, put, stamp
from support.fragments import fragments

GROUPS = ("listing", "cutoff", "buffers", "readers", "keys", "offsets", "writes", "shared", "idle", "queue", "pressure", "parts",
          "filters", "index", "directories", "codec", "crypto", "append", "transforms")
KEY = ["-key", "benchmark-only"]


def create(program, folder, name, files, method="00", extra=(), day=2):
    subprocess.run([program, "a", name, *files, "-m" + method, "-t1", "-s1",
                    "-until", str(date(2020, 1, 1) + timedelta(days=day-1)), *extra], cwd=folder, check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=180)


def listing(target, program, count):
    # Vary file sizes and create ties and duplicates without writing 100,000 payloads.
    rng = random.Random(715)
    with tempfile.TemporaryDirectory(dir=target.parent) as temp:
        root = Path(temp)
        for i in range(1024):
            put(root / str(i), rng.randbytes(i + 1))
        data = root / "data"
        data.mkdir()
        for i in range(count):
            os.link(root / str(rng.randrange(1024)), data / f"document-{i:08}.bin")
        stamp(data, STAMP, 0o755)
        create(program, root, "arc", ["data/"])
        (root / "arc.zpaq").replace(target)


def scenarios(root, program, groups, listings):
    """Yield case, directory, command and optional seed archive to restore before each add."""
    def directory(name):
        folder = root / name
        folder.mkdir()
        return folder

    if set(groups).intersection(("listing", "cutoff", "index", "filters")):
        folder = directory("list")
        for n in (4000, 100000):
            arc = f"list-{n}"
            path = folder / (arc + ".zpaq")
            if listings:
                shutil.copyfile(listings / path.name, path)
            else:
                listing(path, program, n)
            if "listing" in groups:
                for k in (10, 1000, n // 2):
                    yield f"top-{k}-of-{n}", folder, ["l", arc, f"-s{k}"], None
            if "cutoff" in groups:
                # Probe the last partial sort and first full sort for this input.
                for k in (n // 16, n // 8, n // 8 + 1):
                    yield f"top-{k}-of-{n}", folder, ["l", arc, f"-s{k}"], None
            if n == 100000 and "index" in groups:
                yield "filtered-index", folder, ["l", arc, "-only", "data/document-000000??.bin"], None
            if n == 4000 and "filters" in groups:
                for name, pattern in (("literal", "data/document-00000000.bin"),
                                      ("simple", "data/*.bin"),
                                      ("stars", "*0*0*0*0*0*0*nomatch")):
                    yield "filter-" + name, folder, ["l", arc, "-only", pattern], None

    if "directories" in groups:
        folder = directory("directories")
        with tempfile.TemporaryDirectory(dir=folder) as temp:
            home = Path(temp)
            put(home / "payload", b"directory entry\n")
            data = home / "data"
            for i in range(120):
                sub = data / f"long-directory-{i//10:08}" / "a-common-intermediate-prefix" / str(i)
                sub.mkdir(parents=True)
                for j in range(100):
                    os.link(home / "payload", sub / f"item-{j:04}.bin")
            for entry in (data, *data.rglob("*")):
                if entry.is_dir():
                    stamp(entry, STAMP, 0o755)
            create(program, home, "archive", ["data/"])
            (home / "archive.zpaq").replace(folder / "nested.zpaq")
        yield "nested-summary", folder, ["l", "nested", "-s10"], None
        yield "nested-files", folder, ["l", "nested", "-s10", "-only", "*.bin"], None

    for group, size, methods in (("readers", MIB // 4, ("00", "s0")),
                                 ("keys", 8 * MIB, ("00",)),
                                 ("crypto", 32 * MIB, ("00",))):
        if group not in groups:
            continue
        folder = directory(group)
        put(folder / "blob", random.Random(715).randbytes(size))
        for method in methods:
            for key in ([], KEY):
                name = f"{group}-{method}-" + ("encrypted" if key else "plain")
                create(program, folder, name, ["blob"], method, key)
                for t in (1, 8):
                    yield name + f"-t{t}", folder, ["x", name, "-to", "out", "-s1", f"-t{t}", *key], None

    if "buffers" in groups:
        folder = directory("buffers")
        rng = random.Random(715)
        # Selection ends before the end of this one-block archive.
        put(folder / "leading", rng.randbytes(512 * 1024))
        put(folder / "last", rng.randbytes(256 * 1024))
        create(program, folder, "small", ["leading", "last"])
        put(folder / "blob", rng.randbytes(8 * MIB))
        create(program, folder, "large", ["blob"], method="04")
        # The same worker may receive a much larger block on the next pass.
        data = folder / "data"
        data.mkdir()
        put(data / "first", rng.randbytes(64 * 1024))
        stamp(data, STAMP, 0o755)
        create(program, folder, "mixed", ["data/"])
        put(data / "second", rng.randbytes(8 * MIB))
        stamp(data, STAMP, 0o755)
        create(program, folder, "mixed", ["data/"], method="04", day=3)
        for archive, selection in (("small", "leading"), ("large", "blob"), ("mixed", "data/")):
            for t in (1, 8):
                cmd = ["x", archive, "-only", selection, "-to", "out", "-s1", f"-t{t}"]
                yield f"buffer-{archive}-t{t}", folder, cmd, None

    if "append" in groups:
        folder = directory("append")
        put(folder / "initial", b"first version")
        put(folder / "blob", random.Random(715).randbytes(32 * MIB))
        # Each invocation starts from the same real archive and original salt.
        # A deterministic update must match down to the last encrypted byte.
        for key in ([], KEY):
            name = "append-" + ("encrypted" if key else "plain")
            create(program, folder, name, ["initial"], "00", key)
            for t in (1, 8):
                cmd = ["a", "new", "blob", "-m00", f"-t{t}", "-s1", "-until", "2020-01-03", *key]
                yield f"{name}-t{t}", folder, cmd, folder / (name + ".zpaq")

    if "offsets" in groups:
        rng = random.Random(715)
        parts = fragments(12000)
        rng.shuffle(parts)
        for n in (3000, 6000, 12000):
            folder = directory(f"fragments-{n}")
            seq = parts[:n]
            put(folder / "base", b"".join(seq))
            create(program, folder, "archive", ["base"], extra=["-fragment", "0"])
            put(folder / "ordered", b"".join(seq))
            put(folder / "reverse", b"".join(reversed(seq)))
            put(folder / "repeated", seq[-1] * n)
            put(folder / "shuffled", b"".join(rng.sample(seq, n)))
            orders = ("ordered", "reverse", "repeated", "shuffled")
            create(program, folder, "archive", orders, extra=["-fragment", "0"], day=3)
            # Check the actual split points, including the empty final fragment.
            text = subprocess.check_output([program, "l", "archive", "-s-1"], cwd=folder,
                                           stderr=subprocess.PIPE, text=True, timeout=90)
            ids = " ".join(map(str, range(n, 0, -1)))
            if f" ordered 1-{n+1}\n" not in text or f" reverse {ids} {n+1}\n" not in text:
                raise ValueError("unexpected fragment boundaries")
            for order in orders:
                for mode in ("test", "write"):
                    cmd = ["x", "archive", "-only", order, "-to", "out", "-t1", "-s1"]
                    if mode == "test":
                        cmd.append("-test")
                    yield f"{mode}-{order}-{n}", folder, cmd, None

    if "shared" in groups:
        # Eight independent transactions. Each selected file also references
        # the same eight blocks, in a different order.
        folder = directory("shared")
        parts = fragments(12000)
        for i in range(8):
            put(folder / f"seed{i}", b"".join(parts[1500*i:1500*(i+1)]))
            create(program, folder, "joint", [f"seed{i}"], extra=["-fragment", "0"], day=i+1)
        data = folder / "data"
        data.mkdir()
        put(data / "reverse", b"".join(reversed(parts)))
        put(data / "shuffled", b"".join(random.Random(715).sample(parts, len(parts))))
        stamp(data, STAMP, 0o755)
        create(program, folder, "joint", ["data/"], extra=["-fragment", "0"], day=9)
        for t in (1, 3, 8):
            for mode in ("test", "write"):
                cmd = ["x", "joint", "-only", "data/", "-to", "out", f"-t{t}", "-s1"]
                if mode == "test":
                    cmd.append("-test")
                yield f"shared-{mode}-t{t}", folder, cmd, None

    if "writes" in groups:
        folder = directory("writes")
        rng = random.Random(715)
        data = folder / "data"
        data.mkdir()
        for i in range(64):
            put(data / str(i), rng.randbytes(MIB // 4))
        stamp(data, STAMP, 0o755)
        create(program, folder, "many", ["data/"])
        for t in (1, 3, 8):
            for mode in ("test", "write"):
                cmd = ["x", "many", "-to", "out", f"-t{t}", "-s1"]
                if mode == "test":
                    cmd.append("-test")
                yield f"many-{mode}-t{t}", folder, cmd, None

    if "parts" in groups:
        folder = directory("parts")
        put(folder / "blob", random.Random(715).randbytes(8 * MIB))
        create(program, folder, "single", ["blob"])
        contents = (folder / "single.zpaq").read_bytes()
        for count in (1, 10, 100):
            for i in range(count):
                put(folder / f"set{count}-{i+1:03}.zpaq",
                    contents[i*len(contents)//count:(i+1)*len(contents)//count])
            yield f"parts-{count}", folder, ["x", f"set{count}-???", "-to", "out", "-t1", "-s1"], None

        # Many short transactions exercise repeated index-to-data seeks even
        # when a part contains dozens of consecutive blocks.
        rng = random.Random(715)
        for i in range(200):
            put(folder / "version", rng.randbytes(256), i)
            create(program, folder, "journal", ["version"], day=i+2)
        details = subprocess.check_output([program, "l", "journal", "-all", "4", "-s1"], cwd=folder,
                                          stderr=subprocess.PIPE, timeout=90)
        if b"200 versions" not in details:
            raise ValueError("unexpected history length")
        contents = (folder / "journal.zpaq").read_bytes()
        for count in (1, 10, 100):
            for i in range(count):
                put(folder / f"history{count}-{i+1:03}.zpaq",
                    contents[i*len(contents)//count:(i+1)*len(contents)//count])
            cmd = ["l", f"history{count}-???", "-all", "4", "-s10", "-t1"]
            yield f"history-{count}", folder, cmd, None

    if "idle" in groups:
        folder = directory("idle")
        put(folder / "small", random.Random(715).randbytes(256 * 1024))
        create(program, folder, "initial", ["small"])
        for t in (1, 4, 8):
            yield f"unchanged-t{t}", folder, ["a", "new", "small", "-m00", f"-t{t}", "-s1",
                                             "-until", "2020-01-03"], folder / "initial.zpaq"
            for method in ("00", "10", "14", "x0,0ci1", "s0"):
                cmd = ["a", "new", "small", "-m" + method, f"-t{t}", "-s1", "-until", "2020-01-02"]
                yield f"small-{method.replace(',', '_')}-t{t}", folder, cmd, None

    if "pressure" in groups:
        folder = directory("pressure")
        put(folder / "model", random.Random(715).randbytes(4 * MIB))
        put(folder / "stream", random.Random(715).randbytes(16 * MIB))
        for method, data in (("x0,0ci1", "model"), ("s0", "stream")):
            for t in (1, 4, 8):
                cmd = ["a", "new", data, "-m" + method, f"-t{t}", "-s1", "-until", "2020-01-02"]
                yield f"pressure-{data}-t{t}", folder, cmd, None

    if "queue" in groups:
        folder = directory("queue")
        put(folder / "blob", random.Random(715).randbytes(64 * MIB))
        put(folder / "repeated", (b"0123456789abcdef" * (MIB // 16)) * 64)
        create(program, folder, "initial", ["blob"])
        for t in (1, 4, 8):
            yield f"same-large-t{t}", folder, ["a", "new", "blob", "-m00", f"-t{t}", "-s1",
                                             "-until", "2020-01-03"], folder / "initial.zpaq"
            for method, data in (("00", "blob"), ("10", "blob"), ("14", "blob"), ("10", "repeated")):
                cmd = ["a", "new", data, "-m" + method, f"-t{t}", "-s1", "-until", "2020-01-02"]
                yield f"add-{data}-{method}-t{t}", folder, cmd, None

    if "transforms" in groups:
        folder = directory("transforms")
        records = b"".join(f"{i:08} a common field {i % 71:05} end\n".encode() for i in range(8192))
        put(folder / "blob", records)
        for label, method in (("lz", "x0,1,4,0,3,18"), ("bwt", "x0,3ci1")):
            name = "post-" + label
            create(program, folder, name, ["blob"], method)
            yield "restore-" + name, folder, ["x", name, "-to", "out", "-s1", "-t1"], None

    if "codec" in groups:
        folder = directory("add")
        put(folder / "blob", random.Random(715).randbytes(64 * MIB))
        for method in ("00", "s0"):
            name = "codec-" + method
            create(program, folder, name, ["blob"], method)
            yield "add-" + name, folder, ["a", "new", "blob", "-m" + method,
                                          "-t1", "-s1", "-until", "2020-01-02"], None
            yield "extract-" + name, folder, ["x", name, "-to", "out", "-s1", "-t1"], None


def source(root, cmd):
    if "-only" in cmd:
        return root / cmd[cmd.index("-only") + 1]
    if cmd[0] == "a":
        return root / cmd[2]
    return root / ("data" if cmd[1] == "many" else "blob")


def sample(program, root, cmd, initial):
    out = root / "out"
    if out.exists():
        shutil.rmtree(out)
    archive = root / "new.zpaq"
    if cmd[0] == "a":
        archive.unlink(missing_ok=True)
        if initial:
            shutil.copyfile(initial, archive)
    started = time.time_ns()
    result = timed([program, *cmd], root)
    finished = time.time_ns()
    messages = message_hashes(root)
    if cmd[0] == "a":
        digest = sha(archive)
        result["archive_bytes"] = archive.stat().st_size
    elif cmd[0] == "x" and "-test" not in cmd:
        # Only the contents of out are archived, not the newly created parent.
        expected = source(root, cmd)
        restored = out / expected.name
        if "s0" in cmd[1] and restored.stat().st_mtime_ns != expected.stat().st_mtime_ns:
            # Historical streaming readers used the extraction time. Keep a
            # distinct digest so a change of behavior fails the paired check.
            if not started - 10**9 <= restored.stat().st_mtime_ns <= finished + 10**9:
                raise ValueError("unexpected streaming timestamp")
            def check(p):
                return sha(p), p.stat().st_mode
        else:
            check = fingerprint
        digest = {p.name: check(p) for p in sorted(out.iterdir())}
        if digest != {expected.name: check(expected)}:
            raise ValueError(f"unexpected contents or metadata: {cmd}")
    else:
        if out.exists():
            raise ValueError("unexpected output directory")
        digest = messages["stdout"]
    result.setdefault("archive_bytes", 0)
    return dict(**result, result_sha256=digest, messages=messages)


def run_series(root, output, cases, before, after, mode):
    output.mkdir()
    metadata = dict(environment(PERF), mode=mode, part="resources", cases={}, cli_pairs=8,
                    utc=time.time_ns(), A=sha(before), B=sha(after))
    with (output / "samples.jsonl").open("w") as log:
        pairs = pair_runner(root, SimpleNamespace(mode=mode), log, metadata)
        for name, folder, cmd, initial, inputs in cases:
            # Input sizes for the throughput columns exclude unrelated files.
            size = 0
            if cmd[0] != "l":
                data = source(folder, cmd)
                size = (sum(p.stat().st_size for p in data.rglob("*") if p.is_file())
                        if data.is_dir() else data.stat().st_size)
            metadata["cases"][name] = dict(command=cmd, inputs=inputs, input_bytes=size)
            pairs(name, metadata["cli_pairs"],
                  lambda side: sample(side / "zpaq", folder, cmd, initial))
    metadata.update(final_load=os.getloadavg(), final_power=power_source())
    if (sha(before), sha(after)) != (metadata["A"], metadata["B"]):
        raise ValueError("binary changed during the series")
    (output / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
    summarize(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, required=True, help="reference zpaq executable")
    parser.add_argument("--after", type=Path, required=True, help="candidate zpaq executable")
    parser.add_argument("--groups", nargs="+", choices=GROUPS, default=GROUPS)
    parser.add_argument("--cases", nargs="+", help="measure only these case names in the selected groups")
    parser.add_argument("--listings", type=Path, help="reuse existing list-4000 and list-100000 archives")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("resource counters and hardware metadata require macOS")
    os.environ.update(LC_ALL="C", TZ="UTC")
    before, after = args.before.resolve(strict=True), args.after.resolve(strict=True)
    args.output.mkdir(parents=True)
    with tempfile.TemporaryDirectory(dir=args.output) as tmp:
        root = Path(tmp).resolve()
        for side, program in (("A", before), ("B", after)):
            (root / side).mkdir()
            (root / side / "zpaq").symlink_to(program)
        # Generate encrypted inputs only once. Their salts differ between campaigns.
        jobs = list(scenarios(root, before, args.groups, args.listings))
        if args.cases:
            requested = set(args.cases)
            jobs = [job for job in jobs if job[0] in requested]
            missing = requested.difference(job[0] for job in jobs)
            if missing:
                parser.error("cases not in the selected groups: " + ", ".join(sorted(missing)))
        inputs = {folder: {p.name: sha(p) if p.suffix == ".zpaq" else fingerprint(p)
                           for p in sorted(folder.iterdir())}
                  for folder in {job[1] for job in jobs}}
        cases = [(*job, inputs[job[1]]) for job in jobs]
        folders = []
        for label in ("control", "1", "2"):
            folders.append(args.output / label)
            control = label == "control"
            run_series(root, folders[-1], cases, before, before if control else after,
                       "control" if control else "full")
    with (args.output / "report.csv").open("w") as output:
        write_csv(assess(*folders), output)


if __name__ == "__main__":
    main()
