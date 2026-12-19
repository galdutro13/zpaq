"""Refuse the optional rank vector at the allocation site and compare with A."""

import argparse
import json
import os
import subprocess
import tempfile
from contextlib import chdir
from pathlib import Path

from campaign import check, make_data

from build import BENCH, ENV, digest


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("variants", type=Path)
    p.add_argument("label")
    p.add_argument("out", type=Path)
    args = p.parse_args()
    work = args.variants.resolve()
    src = work / args.label
    out = args.out.resolve()
    out.mkdir()
    os.environ.update(ENV)
    info = json.loads((work / (args.label + ".json")).read_text())
    check("ZPAQ_NATIVE_A64" in info["defines"], "native variant")
    check(digest(src / "libzpaq.a") == info["hashes"]["libzpaq.a"], "changed library")
    opts = BENCH + ["-D" + k for k in info["defines"]]
    code = (src / "src/libzpaq/transforms.cpp").read_text()
    ranks = (src / "src/libzpaq/aarch64/ranks.hpp").read_text()
    marker = "new (std::nothrow) unsigned[n]"
    check(ranks.count(marker) == 1, "allocation hook")
    ranks = ranks.replace(
        marker, '(std::fputs("refused-ranks\\n", stderr), static_cast<unsigned*>(nullptr))'
    )
    include = '#include "aarch64/ranks.hpp"'
    check(code.count(include) == 1, "rank header")
    code = code.replace(include, '#include "refused.hpp"')
    attempts = 0
    rows = []
    with tempfile.TemporaryDirectory(prefix="zpaq-ranks-") as tmp:
        (Path(tmp) / "refused.hpp").write_text(ranks)
        cpp = Path(tmp) / "transforms.cpp"
        cpp.write_text("#include <cstdio>\n" + code)
        exe = Path(tmp) / "bench"
        subprocess.run(
            opts + ["-Isrc/libzpaq", "tests/aarch64/bench.cpp", cpp, "libzpaq.a", "-o", exe],
            cwd=src,
            check=True,
        )
        with chdir(tmp):
            for n in [131071, 131072, 131073, 262144, 475717, 524288, 1044481]:
                for kind in ["random", "records", "periodic"]:
                    data = make_data(kind, n, work / "A", 6842)[0]
                    Path("payload").write_bytes(data)
                    for method in ["2", "x1,2,12,0,7,22,1"]:
                        cmd = [method, "payload", "archive", "1"]
                        subprocess.run(
                            [work / "A/bench", "make", *cmd], check=True, capture_output=True
                        )
                        r = subprocess.run([exe, "c", *cmd], capture_output=True, timeout=30)
                        check(r.returncode == 0, (kind, n, method, r.stderr))
                        actual = r.stderr.count(b"refused-ranks")
                        check(actual <= 1, (kind, n, method, actual))
                        attempts += actual
                        rows.append([n, kind, method, actual, digest(Path("archive"))])
    check(attempts >= 6, "rank failure injection not exercised")
    (out / "rank-failures.json").write_text(json.dumps(rows, indent=2) + "\n")
    print("compressed outputs", len(rows), "rank failures", attempts, "identical to A")


if __name__ == "__main__":
    main()
