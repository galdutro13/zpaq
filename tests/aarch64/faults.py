#!/usr/bin/env python3
"""Inject failures into temporary objects, leaving every measured build untouched."""

import argparse
import json
import os
import re
import subprocess
import tempfile
from contextlib import chdir
from pathlib import Path

from campaign import check, make_data, sha
from workloads import STAMP, save, snapshot, stable

from build import BENCH, ENV, digest

HERE = Path(__file__).resolve().parent


def change(source, before, after):
    check(source.count(before) == 1, ("injection point", before))
    return source.replace(before, after)


def compile_with_faults(root, name, out):
    src = root / name
    info = json.loads((root / (name + ".json")).read_text())
    for file in ("zpaq", "libzpaq.a"):
        check(info["hashes"][file] == digest(src / file), (name, file))
    out.mkdir()
    opts = [*BENCH, *["-D" + d for d in info["defines"]]]

    def compile_unit(cpp, data):
        tmp = out / (cpp + ".cpp")
        obj = out / (cpp + ".o")
        tmp.write_text("#include <cstdio>\n" + data)
        subprocess.run([*opts, "-Isrc/libzpaq", "-c", tmp, "-o", obj], cwd=src, check=True)
        return obj

    # Fail after one successful verification. Reusing a reader must not
    # expose a stale fragment count or leave a partially written file.
    extract = (src / "src/archive/extract_jobs.cpp").read_text()
    extract = change(
        extract,
        "        ++b.extracted;",
        """        ++b.extracted;
        if (const char* failures=std::getenv("ZPAQ_TEST_MEM")) {
          if (jobNumber<=std::atoi(failures)) throw std::bad_alloc();
        }""",
    )
    extract = change(
        extract,
        "offsets.reset(new (std::nothrow) uint32_t[b.size]);",
        r"""{
          if (std::getenv("ZPAQ_TEST_NO_OFFSETS")) {
            std::fputs("injected offset allocation failure\n",stderr);
            offsets.reset();
          } else offsets.reset(new (std::nothrow) uint32_t[b.size]);
        }""",
    )
    compress = (src / "src/archive/compress_jobs.cpp").read_text()
    compress = change(
        compress,
        "libzpaq::compressBlock(&slot.in,",
        """if (std::getenv("ZPAQ_TEST_COMPRESS")) throw std::bad_alloc();
      libzpaq::compressBlock(&slot.in,""",
    )
    compress = change(
        compress,
        "out->write(p, n);",
        """if (std::getenv("ZPAQ_TEST_WRITE")) throw std::runtime_error("injected write failure");
        out->write(p, n);""",
    )
    replacements = {
        "extract_jobs.o": compile_unit("extract_jobs", "#include <cstdlib>\n" + extract),
        "compress_jobs.o": compile_unit(
            "compress_jobs", "#include <cstdlib>\n#include <stdexcept>\n" + compress
        ),
    }
    app = src / "build/release/src"
    objs = [
        replacements.get(p.name, p)
        for d in ("cli", "platform", "archive")
        for p in sorted((app / d).glob("*.o"))
    ]
    check(all(x in objs for x in replacements.values()), "missing application objects")
    exe = out / "faults"
    subprocess.run(
        ["clang++", "-o", exe, *objs, src / "libzpaq.a", "-pthread"],
        check=True,
        cwd=src,
    )

    # Refuse only speculative reservations. The normal allocation calls in
    # StringBuffer remain intact and the checks compare both paths at EOF.
    if "ZPAQ_NATIVE_A64" in info["defines"]:
        reserves = [("codec", "stored"), ("compressor", "batch")]
        if (src / "src/libzpaq/aarch64/stored.hpp").exists() and not any(
            x in info["defines"] for x in ("ZPAQ_A64_NO_BLOCK", "ZPAQ_A64_NO_FORWARD")
        ):
            reserves.append(("codec", "plain"))
        for unit, observer in reserves:
            data = (src / f"src/libzpaq/{unit}.cpp").read_text()
            if "std::realloc(dst.p," not in data:
                continue
            pattern = r"std::realloc\(dst\.p,\s*[\w.]+\)"
            changed, count = re.subn(
                pattern, r"(std::fputc(33,stderr), static_cast<void*>(nullptr))", data
            )
            check(count == 1, ("unexpected reserve calls", unit, count))
            obj = compile_unit(unit, changed)
            test = (HERE / (observer + ".cpp")).read_text()
            if observer == "stored":
                test = change(
                    test,
                    'require(s.forwarded >= 500, "unused transfer");',
                    'require(s.forwarded > 0 && s.forwarded < 500, "expected allocation fallback");',
                )
            path = out / (observer + ".cpp")
            path.write_text(test)
            program = out / observer
            subprocess.run(
                [
                    *opts,
                    "-I" + str(HERE),
                    "-fno-access-control",
                    path,
                    HERE / "abi.S",
                    obj,
                    src / "libzpaq.a",
                    "-o",
                    program,
                ],
                cwd=src,
                check=True,
            )
            r = subprocess.run([program], check=False, capture_output=True, timeout=90)
            check(
                r.returncode == 0 and r.stderr and r.stderr.strip(b"!") == b"",
                (unit, r.returncode, r.stderr[-512:]),
            )
            print(
                name,
                unit,
                observer,
                len(r.stderr),
                "refused speculative allocations",
                r.stdout.decode().strip(),
                flush=True,
            )
    return exe


def exercise(exe, gold, payload, work):
    work.mkdir()
    results = {}
    with chdir(work):
        p = Path("payload")
        save(p, payload, STAMP, 0o644)
        Path("gold.zpaq").write_bytes(gold)
        for n, (fault, value, threads, ok) in enumerate(
            [
                ("NO_OFFSETS", "1", 1, True),
                ("MEM", "1", 4, True),
                ("MEM", "3", 4, True),
                ("MEM", "1", 1, False),
                ("MEM", "4", 4, False),
                ("COMPRESS", "1", 1, False),
                ("WRITE", "1", 1, False),
            ]
        ):
            out = Path(f"out{n}")
            create = fault in ("COMPRESS", "WRITE")
            if create:
                archive = Path(f"arc{n}.zpaq")
                cmd = ["a", archive, p, "-m0", "-until", "2020-01-02"]
            else:
                cmd = ["x", "gold.zpaq", "-to", out]
            env = dict(os.environ)
            env["ZPAQ_TEST_" + fault] = value
            r = subprocess.run(
                [exe, *cmd, f"-t{threads}", "-s1"],
                env=env,
                check=False,
                capture_output=True,
                timeout=60,
            )
            stdout, stderr = [stable(b.decode(errors="replace")) for b in (r.stdout, r.stderr)]
            check(
                (r.returncode == 0) == ok,
                (exe, fault, value, threads, r.returncode, stdout, stderr),
            )
            if fault == "NO_OFFSETS":
                check("injected offset" in stderr, "offset path inactive")
            elif fault == "MEM":
                check(stderr.count("killed:") == int(value), ("attempt count", stderr))
            else:
                check(
                    ("writeThread: injected write failure" if fault == "WRITE" else "job 1:")
                    in stderr,
                    ("worker failure", stderr),
                )
            files = snapshot(out)
            if ok:
                check(
                    files == {"payload": (sha(payload), 0o644, STAMP)},
                    ("output after retry", files),
                )
            else:
                check(not files, "unexpected partial extraction")
            results[f"{fault}-{value}-{threads}"] = (
                r.returncode,
                stdout,
                stderr,
                files,
                sha(archive.read_bytes()) if create and archive.exists() else None,
            )
    return results


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("build", type=Path)
    p.add_argument("result", type=Path)
    p.add_argument("variants", nargs="+")
    args = p.parse_args()
    root = args.build.resolve()
    dest = args.result.resolve()
    dest.mkdir(parents=True)
    os.environ.update(ENV)
    data = make_data("random", 524301, root / "A", 761)[0]
    with tempfile.TemporaryDirectory(prefix="zpaq-faults-") as tmp, chdir(tmp):
        save(Path("payload"), data, STAMP, 0o644)
        subprocess.run(
            [
                root / "A/zpaq",
                "a",
                "gold.zpaq",
                "payload",
                "-m0",
                "-fragment",
                "0",
                "-t1",
                "-s1",
                "-until",
                "2020-01-02",
            ],
            capture_output=True,
            timeout=60,
            check=True,
        )
        gold = Path("gold.zpaq").read_bytes()
        reference = None
        for name in ["A", *args.variants]:
            exe = compile_with_faults(root, name, Path(tmp) / name)
            actual = exercise(exe, gold, data, Path(tmp) / (name + "-work"))
            (dest / (name + ".json")).write_text(json.dumps(actual, indent=2) + "\n")
            if reference is None:
                reference = actual
            for k, v in reference.items():
                check(actual[k] == v, (name, k, actual[k], v))
            print(
                name,
                len(actual),
                "faults, error messages, retries and files agree",
                flush=True,
            )


if __name__ == "__main__":
    main()
