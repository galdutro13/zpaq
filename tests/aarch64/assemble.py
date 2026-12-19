#!/usr/bin/env python3
"""Compare each instruction with Clang. Never map or execute the output."""

import argparse
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

BACKEND = Path(__file__).resolve().parents[2] / "src/libzpaq/aarch64"
sys.path.insert(0, str(BACKEND))
import stencils


def compare(words, assembly):
    clang = stencils.compile_all("\n".join(assembly) + "\n")
    if len(clang) != len(words):
        raise ValueError(("unexpected instruction count", len(clang), len(words)))
    for i, (observed, expected) in enumerate(zip(words, clang, strict=True)):
        if observed != expected:
            raise ValueError((i, hex(expected), hex(observed)))


def check_integer(executable):
    rows = subprocess.check_output([executable], text=True).splitlines()
    text = [row.split("\t")[1] for row in rows]
    compare([int(row.split("\t")[0], 16) for row in rows], text)
    print("integer instructions match Clang:", len(text), flush=True)


def check_fields(code):
    """Check every representable parameter of every distinct instruction form."""
    seen = set()
    for statement in code:
        fields = re.findall(r"@(\w+)", statement)
        if fields:
            (name,) = fields
            seen.add((statement, name))
    statements = []
    ranges = []
    for line, key in sorted(seen):
        _, scale, low, high = stencils.params[key]
        start = len(statements)
        statements.extend(line.replace("@" + key, str(v * scale)) for v in range(low, high + 1))
        ranges.append((start, len(statements), line))
    words = stencils.compile_all("\n".join(statements) + "\n")
    if len(words) != len(statements):
        raise ValueError("each assembly statement must produce one word")
    for start, end, line in ranges:
        base = words[start]
        delta = words[start + 1] - base
        if delta <= 0 or delta & (delta - 1):
            raise ValueError(line)
        for i in range(start, end):
            if words[i] != (base | ((i - start) * delta)):
                raise ValueError((line, statements[i], words[i]))
    if len(seen) < 64 or len(words) < 111658:
        raise ValueError("lost baseline parameter coverage")
    print("COMP immediate forms:", len(seen), "values:", len(words), flush=True)


def check_relocations():
    # A label at the end of the same fragment names its continuation.
    stencils.check_labels(
        [("a", "1:"), ("a", "cbnz w0, 1b"), ("a", "b.eq 3f"), ("a", "3:"), ("b", "ret")]
    )
    failures = 0
    for branch in (
        "b.ne 3f",
        "cbnz w10, 3f",
        "tbz w4, #7, 3f",
        "b 3f",
        "b 3b",
        "bl 3f",
        "bne 3f",
        "bc.hi 3f",
        "adr x0, 3f",
        ".long 0x14000002",
    ):
        # Clang can assemble both fragments next to each other. Moving the
        # second one must never leave an encoded displacement in the first.
        rows = [("a", branch), ("b", "3:"), ("b", "ret")]
        if branch.endswith("3b"):
            rows = [("a", "3:"), ("a", "ret"), ("b", branch)]
        try:
            stencils.check_labels(rows)
        except ValueError:
            failures += 1
        else:
            raise ValueError(("cross-fragment branch", branch))
    print("branch isolation:", failures, "invalid transfers rejected")


def check_fragments():
    """Execute the C++ fragment *builder* for representative valid model fields."""
    if stencils.build() != (BACKEND / "generated.hpp").read_text():
        raise ValueError("re-run src/libzpaq/aarch64/stencils.py")
    lines = [
        s.split("//", 1)[0].strip() for s in (BACKEND / "stencils.a64").read_text().splitlines()
    ]
    names = [s[1:] for s in lines if s.startswith(":")]
    code = [s for s in lines if s and not s.startswith(":")]
    check_fields(code)
    row_access = {"saveHistoryRow", "readHistoryRow", "trainHistoryRow"}
    cpp = [
        '#include "fragments.hpp"',
        "#include <cstdio>",
        "struct Test : libzpaq::a64::Fragments { void run(unsigned x,unsigned n,unsigned width) {",
        "i=j=k=rate=wt=mask=x; bits=bufbits=rowbits=ssebits=n;",
        "mul=width; lane=(width-4)&~3u;",
        "rowStack = x >= 21;",
        # Indices above 25 use regular table loads in the compiler.
        *(
            ("i=x>25?25:x; " if name in row_access else "i=x; ") + name + "();"
            for name in names
        ),
        "auto w=finish(); std::fwrite(w.data(), sizeof(w[0]), w.size(), stdout);",
        "}};",
        "int main() {",
    ]
    text = []
    # Low bits can be zero, rowbits is also a shift and must be at most 31.
    for x, n, width in ((0, 0, 4), (1, 1, 5), (21, 14, 35), (254, 31, 254)):
        cpp.append(f"Test().run({x},{n},{width});")
        lane = (width - 4) & ~3
        values = dict.fromkeys(["i", "j", "k", "rate", "wt", "mask"], x)
        values.update(dict.fromkeys(["bits", "bufbits", "rowbits", "ssebits", "shift"], n))
        values.update(
            mul=width, lane=lane, tail=(width - 4) * 4, jbytes=x * 4, q=lane // 4, woff=lane
        )
        for key, slot in zip(
            ("lim", "cxt", "a", "b", "c", "cm", "ht", "a16"),
            (0, 1, 2, 3, 4, 5, 8, 11),
            strict=True,
        ):
            values[key] = x * 14 + slot
        values["frameWords"] = 62 if x >= 21 else 10
        values["savedRow"] = 10 + 2 * min(x, 25)
        fragment = ""
        for statement in lines:
            if not statement:
                continue
            if statement.startswith(":"):
                fragment = statement[1:]
                continue
            index = min(x, 25) if fragment in row_access else x
            values["ht"] = index * 14 + 8
            values["cm"] = index * 14 + 5
            values["cxt"] = index * 14 + 1
            if n == 0 and statement.startswith("ubfx ") and "@" in statement:
                dst = statement.split()[1].rstrip(",")
                text.append("mov " + dst + ", wzr")
            else:
                text.append(
                    re.sub(
                        r"@(\w+)",
                        lambda m, v=values: str(v[m[1]] * stencils.params[m[1]][1]),
                        statement,
                    )
                )
    cpp.append("}")
    with tempfile.TemporaryDirectory() as directory:
        exe = Path(directory) / "fragments"
        subprocess.run(
            ["clang++", "-std=c++23", "-I", str(BACKEND), "-x", "c++", "-", "-o", exe],
            input="\n".join(cpp),
            text=True,
            check=True,
        )
        raw = subprocess.check_output([exe])
    compare(struct.unpack(f"<{len(raw) // 4}I", raw), text)
    print(
        "C++ fragment output matches Clang:", len(names), "fragments,", len(raw) // 4, "words"
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    args = parser.parse_args()
    check_integer(args.executable.resolve())
    check_relocations()
    check_fragments()


if __name__ == "__main__":
    main()
