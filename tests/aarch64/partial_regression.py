#!/usr/bin/env python3
"""Validate 16 KiB CLI slices against ARM-13 and the last pre-fix revision.

Use only on the target Mac, after building A, D, V13 and V14Stream. The
diagnostic process is separate from both paired timing series. Recheck
the output bytes of every invocation, and the inputs and archive hashes
of every run. A speedup here is incremental, outside the main matrix.
"""

import argparse
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

from campaign import STAMP, make_data, observe, sha
from summarize import require, summarize, writer

from build import ENV, VARIANTS, digest

HERE = Path(__file__).resolve().parent
OLD = "cb36d6ba7295213abfba178634d6e833f3b71d59"
STREAM = "d5c3d23c48b0e97000cd8727028d43c60eb2668f"
CASES = {
    "records": (
        131072,
        "8701c09b18afd01d46c2b46bb46d0e89ed5da5d27af39ec79bde7b1dda209bad",
        (
            "a95e99b9b3e6d566d917bf2c25a6401fdcaf9cffc8ac028b5a49d2d5a01bbb77",
            "5103a8cddb9c272a75b478fd96ae6987e2b3e93702d0990816038a0f4e4d6de5",
        ),
    ),
    "mixed": (
        4194304,
        "2ee7ebc56373c3e90ad7b661ad752906352f039939a7f93e31cbb6fbbb84ffd2",
        (
            "e973c61e1449cbaa2061bd51c8723dbfa9199dad744532ed7dbafab82b1da297",
            "5fe2b8fc9f720aaf9a1bb37d76a821533cb660e5c655e0451b042e93c5d7964e",
        ),
    ),
}


def image(work, name, parent=None):
    info = json.loads((work / (name + ".json")).read_text())
    require(
        info["name"] == name and info["variant"] == "D" and info["defines"] == VARIANTS["D"],
        ("wrong variant", name),
    )
    if parent is not None:
        changed = subprocess.check_output(
            ["git", "diff", "--name-only", parent, info["revision"]], text=True
        ).splitlines()
        require(
            all(
                x in ("src/libzpaq/aarch64/README.md", "tests/aarch64/README.md")
                for x in changed
            ),
            ("different source", name, changed),
        )
    require(digest(work / name / "zpaq") == info["hashes"]["zpaq"], ("binary changed", name))
    return info["hashes"]["zpaq"]


def integrity(work, dest, names, trace, indexed=False):
    real = Path.cwd()
    for kind, (size, digest_in, digest_z) in CASES.items():
        payload, _ = make_data(kind, size, work / "A", 715)
        require(sha(payload) == digest_in, (kind, "input"))
        for level in (1, 2):
            with tempfile.TemporaryDirectory(dir=dest) as tmp:
                os.chdir(tmp)
                try:
                    p = Path("payload")
                    p.write_bytes(payload)
                    p.chmod(0o644)
                    os.utime(p, (STAMP, STAMP))

                    def invoke(name, op, gold, level=level, payload=payload):
                        return observe(
                            work / name / "zpaq", "cli", op, level, 1, 1, payload, gold
                        )

                    _, gold, _ = invoke("A", "c", None)
                    require(sha(gold) == digest_z[level - 1], (kind, level, "archive"))
                    Path("gold.zpaq").write_bytes(gold)
                    for name in names:
                        invoke(name, "c", gold)
                        invoke(name, "d", gold)
                    if trace:
                        _, _, log = invoke(trace, "d", gold)
                        lines = [
                            v[v.index("@@") :]
                            for v in log.decode(errors="replace").splitlines()
                            if "@@" in v
                        ]
                        (dest / f"{kind}-{level}.txt").write_text("\n".join(lines) + "\n")
                        cold = any(v.startswith("@@bind P ") for v in lines)
                        direct = [v.split() for v in lines if v.startswith("@@indexed ")]
                        if indexed or direct:
                            require(len(direct) == 1 and not cold, (kind, level, "indexed", lines))
                            encoded, total, visible = map(int, direct[0][1:])
                            require(
                                0 < encoded < len(gold) and size <= visible <= total <= size + 4096,
                                (kind, level, "indexed bounds", direct),
                            )
                        elif kind == "records":
                            remaining = 15521 if level == 1 else 15883
                            require(
                                not cold and f"@@partial 0 {remaining} 16384" in lines,
                                (level, "late binding", lines),
                            )
                        else:
                            require(
                                cold and any(v.startswith("@@lazy2 ") for v in lines),
                                (level, "missed batch path", lines),
                            )
                    print(
                        kind,
                        level,
                        len(gold),
                        sha(gold),
                        "bytes, metadata and routes OK",
                        flush=True,
                    )
                finally:
                    os.chdir(real)


def run(work, dest, candidate, trace, indexed=False):
    os.environ.update(ENV)
    dest.mkdir(parents=True)
    require(candidate not in ("A", "V13", "V14Stream", trace), "distinct builds required")
    paths = {
        "V13": image(work, "V13", OLD),
        "V14Stream": image(work, "V14Stream", STREAM),
        candidate: image(work, candidate),
    }
    if trace:
        log = json.loads((work / (trace + ".json")).read_text())
        match = json.loads((work / (candidate + ".json")).read_text())
        require(
            log["name"] == trace
            and log["defines"] == VARIANTS["D"] + ["ZPAQ_A64_TRACE"]
            and log["hashes"]["zpaq"] == digest(work / trace / "zpaq"),
            "missing trace",
        )
        for field in (
            "variant",
            "tree",
            "reference",
            "compiler",
            "flags",
            "env",
            "driver",
            "cpu",
            "macos",
        ):
            require(match[field] == log[field], ("wrong diagnostic build", trace, field))
        (dest / "diagnostic.json").write_text(json.dumps(log, indent=2) + "\n")
    integrity(work, dest, paths, trace, indexed)
    rows = []
    errors = []
    for key, ref, kind in (
        ("small", "V13", "records"),
        ("repeat", "V13", "records"),
        ("repair", "V14Stream", "records"),
        ("large", "V13", "mixed"),
        ("preserve", "V14Stream", "mixed"),
    ):
        path = dest / key
        size, h, archives = CASES[kind]
        subprocess.run(
            [
                sys.executable,
                HERE / "campaign.py",
                work,
                path,
                "--reference",
                ref,
                "--candidate",
                candidate,
                "--scope",
                "cli",
                "--levels",
                "1",
                "2",
                "--kinds",
                kind,
                "--nbytes",
                str(size),
                "--ops",
                "d",
                "--seed",
                "715",
                "--threads",
                "1",
            ],
            check=True,
        )
        cells = summarize(path)
        require(len(cells) == 2 and {r["level"] for r in cells} == {1, 2}, (key, "levels"))
        for r in cells:
            require(
                r["scope"] == "cli"
                and r["op"] == "d"
                and r["corpus"] == kind
                and int(r["input_bytes"]) == size
                and int(r["threads"]) == 1,
                (key, "wrong case"),
            )
            level = r["level"]
            case = json.loads((path / "cases" / f"cli-{kind}-{level}.json").read_text())
            require(
                case["input_sha256"] == h and case["archive_sha256"] == archives[level - 1],
                "golden mismatch",
            )
            rows.append(
                dict(
                    run=key,
                    reference=ref,
                    candidate=candidate,
                    archive_hash=case["archive_sha256"],
                    ref_hash=paths[ref],
                    new_hash=paths[candidate],
                    **r,
                )
            )
            if r["status"] == "slower" or (
                key == "large" and r["status"] not in ("faster", "5x")
            ):
                errors.append((key, level, r["status"]))
    require(len(rows) == 10, "incomplete")
    writer(dest / "summary.csv", rows)
    require(not errors, errors)
    print("No confirmed CLI slowdown. Report open contrasts separately.")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("build", type=Path)
    p.add_argument("dest", type=Path)
    p.add_argument("--candidate", default="D")
    p.add_argument("--trace")
    p.add_argument("--indexed", action="store_true", help="require the direct indexed decoder")
    a = p.parse_args()
    if a.indexed and not a.trace:
        p.error("--indexed needs a separate --trace build")
    run(a.build.resolve(), a.dest.resolve(), a.candidate, a.trace, a.indexed)
