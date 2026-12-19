#!/usr/bin/env python3
"""Trace actual model selection outside timing, including level-zero controls."""

import argparse
import csv
import json
import os
import tempfile
from pathlib import Path

from campaign import FROZEN, STAMP, case_size, check, make_data, observe, sha

from build import ENV


def write(path, rows):
    with path.open("w", newline="") as f:
        out = csv.DictWriter(f, fieldnames=list(rows[0]), lineterminator="\n")
        out.writeheader()
        out.writerows(rows)


def collect(work, trace, dest, levels):
    ref = work / "A"
    info = json.loads((work / (trace + ".json")).read_text())
    check("ZPAQ_A64_TRACE" in info["defines"], "use a diagnostic build")
    for name, expected in info["hashes"].items():
        check(
            sha((work / trace / name).read_bytes()) == expected,
            ("diagnostic binary mismatch", trace, name),
        )
    (dest / "build.json").write_text(json.dumps(info, indent=2) + "\n")
    has_jit = "ZPAQ_JIT_A64" in info["defines"]
    native = "ZPAQ_NATIVE_A64" in info["defines"]
    routes = []
    bindings = []
    aliases = []
    blocks = {}
    for scope in ("cli", "lib"):
        exe = "zpaq" if scope == "cli" else "bench"
        for corpus in ("records", "source", "random"):
            data, _ = make_data(corpus, case_size(scope, corpus, 0), ref)
            payload = Path("payload")
            payload.write_bytes(data)
            payload.chmod(0o644)
            os.utime(payload, (STAMP, STAMP))
            for level in levels:
                name = f"{scope}-{corpus}-{level}"
                print(name, flush=True)
                _, golden, _ = observe(ref / exe, scope, "c", level, 1, 1, data, None)
                case = FROZEN["cases"][f"{scope}-{corpus}-{min(level, 5)}"]
                check(
                    sha(golden) == case["archive_sha256"] and sha(data) == case["input_sha256"],
                    name,
                )
                Path("gold.zpaq").write_bytes(golden)
                for op in ("c", "d"):
                    tag = {"scope": scope, "corpus": corpus, "level": level, "op": op}
                    _, _, err = observe(
                        work / trace / exe, scope, op, level, 1, 1, data, golden
                    )
                    lines = [
                        x[x.index("@@") :]
                        for x in err.decode(errors="replace").splitlines()
                        if "@@" in x
                    ]
                    (dest / "traces" / f"{name}-{op}.txt").write_text("\n".join(lines) + "\n")

                    def get(kind, log=lines):
                        return [x.split()[1:] for x in log if x.startswith("@@" + kind + " ")]

                    if op == "c":
                        requested = get("block")
                        block, method, typ, expanded = max(requested, key=lambda x: int(x[0]))
                        if level >= 5:
                            blocks[scope, corpus, level] = [
                                (int(size), typ, model) for size, _, typ, model in requested
                            ]
                    (counters,) = get("counts")
                    h, p, bits, batched, slow, fused = map(int, counters)
                    deferred = get("deferred")
                    (extra,) = get("extra")
                    bulk = get("bulk")
                    if bulk:
                        pe, direct_in, direct_out, in_buf, out_buf = map(int, bulk[0])
                    else:
                        pe = direct_in = direct_out = in_buf = out_buf = 0
                    hs, ps, cs, flushes = map(int, extra)
                    implicit = sum(int(row[0]) for row in get("one"))
                    literals = sum(int(row[0]) for row in get("literals"))
                    offsets = sum(int(row[0]) for row in get("offsets"))
                    coupled = sum(int(row[0]) for row in get("coupled"))
                    vm = get("vm")
                    comp = get("comp")
                    hcompiled = sum(x[0] == "H" and int(x[2]) > 0 for x in vm)
                    pcompiled = sum(x[0] == "P" and int(x[2]) > 0 for x in vm)
                    compiled = sum(int(x[1]) > 0 for x in comp)
                    code = sum(int(x[2]) for x in vm if int(x[2]) > 0 and x[3] == "0")
                    code += sum(int(x[1]) for x in comp if int(x[1]) > 0 and x[3] == "0")
                    events = get("bind")
                    for kind, hit, ns in events:
                        bindings.append({**tag, "kind": kind, "hit": hit, "ns": ns})
                    routes.append(
                        {
                            **tag,
                            "jit_enabled": int(has_jit),
                            "native_enabled": int(native),
                            "H_plain": 0 if has_jit else h,
                            "P_plain": 0 if has_jit else p,
                            "COMP_plain": 0 if has_jit else bits,
                            "lazy2_images": len(get("lazy2")),
                            "inverse_images": len(get("ibwt")),
                            "implicit_contexts": sum(int(row[0]) for row in get("one")),
                            "advanced_symbols": sum(int(row[1]) for row in get("ahead")),
                            "special_models": len(get("special")),
                            "main_bytes": int(block),
                            "requested": method,
                            "type_code": typ,
                            "expanded": expanded,
                            "H_calls": h,
                            "H_implicit": implicit,
                            "P_calls": p,
                            "P_native_steps": coupled,
                            "P_literals": literals,
                            "P_offsets": offsets,
                            "bits": bits,
                            "batch_bytes": batched,
                            "fused_bits": fused,
                            "fallback_calls": slow,
                            "H_models": hcompiled,
                            "P_models": pcompiled,
                            "COMP_models": compiled,
                            "H_fallback": hs,
                            "P_fallback": ps,
                            "COMP_fallback": cs,
                            "flushes": flushes,
                            "H_deferred": int(deferred[0][0]) if deferred else 0,
                            "P_deferred": int(deferred[0][1])
                            if deferred and len(deferred[0]) > 1
                            else 0,
                            "COMP_deferred": int(deferred[0][2])
                            if deferred and len(deferred[0]) > 2
                            else 0,
                            "P_entries": pe,
                            "direct_read_bytes": direct_in,
                            "direct_write_bytes": direct_out,
                            "streamed_bytes": sum(int(row[0]) for row in get("stream")),
                            "staged_input_bytes": in_buf,
                            "staged_output_bytes": out_buf,
                            "vm_entries": 0
                            if not has_jit
                            else h - hs - implicit - int(deferred[0][0]) + pe
                            if bulk and deferred
                            else h
                            + p
                            - hs
                            - ps
                            - coupled
                            - literals
                            - offsets
                            + flushes
                            - (sum(map(int, deferred[0][:2])) if deferred else 0),
                            "max_components": max(
                                [int(x[0]) for x in comp + get("interpreted")] + [0]
                            ),
                            "unique_code_bytes": code,
                            "hits": sum(int(x[1]) for x in events),
                            "bind_ns": sum(int(x[2]) for x in events),
                        }
                    )
                    check(
                        h >= hs + implicit
                        and literals <= p
                        and p >= ps + coupled + literals + offsets
                        and bits >= cs
                        and batched <= p
                        and fused <= bits,
                        "counts",
                    )
                    if not has_jit:
                        check(
                            not (slow or fused or batched or vm or comp or events),
                            "unexpected JIT",
                        )
                    if level == 0:
                        check(h == 0 and bits == 0, "modeled level-zero data")
                write(dest / "routes.csv", routes)
                if bindings:
                    write(dest / "bindings.csv", bindings)
                Path("gold.zpaq").unlink()
    if 5 in levels:
        for (scope, corpus, level), items in blocks.items():
            if level == 5:
                continue
            check(items == blocks[scope, corpus, 5], ("alias blocks", scope, corpus, level))
            aliases.append(
                {
                    "scope": scope,
                    "corpus": corpus,
                    "level": level,
                    "archive_sha256": FROZEN["cases"][f"{scope}-{corpus}-5"]["archive_sha256"],
                    "blocks": len(items),
                    "same_order_and_methods": 1,
                }
            )
        if aliases:
            write(dest / "aliases.csv", aliases)
            print(
                "aliases",
                len(aliases),
                "block order, sizes, types, expanded models and bytes OK",
            )
    print("routes", len(routes), "bindings", len(bindings))
    for field in ("H_calls", "P_calls", "bits", "H_fallback", "P_fallback", "COMP_fallback"):
        print(field, sum(row[field] for row in routes))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("work", type=Path)
    p.add_argument("variant")
    p.add_argument("dest", type=Path)
    p.add_argument("--levels", type=int, nargs="+", default=list(range(6)))
    args = p.parse_args()
    work = args.work.resolve()
    dest = args.dest.resolve()
    (dest / "traces").mkdir(parents=True)
    os.environ.update(ENV)
    cwd = Path.cwd()
    with tempfile.TemporaryDirectory() as tmp:
        try:
            os.chdir(tmp)
            collect(work, args.variant, dest, args.levels)
        finally:
            os.chdir(cwd)


if __name__ == "__main__":
    main()
