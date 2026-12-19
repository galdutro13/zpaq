#!/usr/bin/env python3
"""Assemble local A64 fragments. Generate checked C++ copy-and-patch recipes.
No compiler, assembler, disassembler or linker is used at runtime.
All non-local jumps are added by the runtime, not by the stencils.
"""

import re
import struct
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
# Tuple: C++ expression, scale in assembler, minimum and maximum field value.
params = {
    k: (f"(std::uint64_t(i)*14+{n})", 8, 0, 4095)
    for k, n in {
        "lim": 0,
        "cxt": 1,
        "a": 2,
        "b": 3,
        "c": 4,
        "cm": 5,
        "ht": 8,
        "a16": 11,
    }.items()
}
params.update({k: (k, 4, 0, 255) for k in ["i", "j", "k", "lane"]})
params.update({k: (k, 1, 0, 255) for k in ["rate", "mask", "mul", "wt"]})
params.update({k: (k, 1, 1, 32) for k in ["bits", "bufbits", "rowbits", "ssebits"]})
params.update(
    {
        "tail": ("(std::uint64_t(mul)-4)*4", 1, 0, 1000),
        "shift": ("rowbits", 1, 0, 31),
        "jbytes": ("j*4", 1, 0, 1020),
        "q": ("quadIndex(lane)", 16, 0, 63),
        "woff": ("lane", 4, 0, 254),
        # Positive LDP/STP displacements are limited to 63 eight-byte words.
        "frameWords": ("(rowStack ? 62u : 10u)", 8, 0, 62),
        "savedRow": ("(10u + i*2)", 8, 0, 60),
    }
)


def textsection(path):
    data = path.read_bytes()
    magic, cputype, _, _, ncmds, _, _, _ = struct.unpack_from("<8I", data)
    if magic != 0xFEEDFACF or cputype != 0x100000C:
        raise ValueError("expected Mach-O arm64")
    offset = 32
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<2I", data, offset)
        if cmd == 0x19:
            n = struct.unpack_from("<I", data, offset + 64)[0]
            for i in range(n):
                loc = offset + 72 + i * 80
                sect, _seg, _addr, sz, off, _align, _reloff, nreloc = struct.unpack_from(
                    "<16s16sQQ4I", data, loc
                )
                if sect.rstrip(b"\0") == b"__text":
                    if nreloc or sz % 4:
                        raise RuntimeError("relocation or unaligned text")
                    return list(struct.unpack_from("<" + str(sz // 4) + "I", data, off))
        offset += size
    raise RuntimeError("no text found")


def compile_all(asm):
    with tempfile.TemporaryDirectory() as t:
        src = Path(t) / "s.s"
        obj = Path(t) / "s.o"
        src.write_text(".text\n" + asm)
        subprocess.run(
            ["clang", "-arch", "arm64", "-march=armv8.9-a", "-c", str(src), "-o", str(obj)],
            check=True,
        )
        return textsection(obj)


def check_labels(rows):
    """Each fragment may be relocated independently. Forbid links across fragments."""
    start = 0
    while start < len(rows):
        name = rows[start][0]
        end = start + 1
        while end < len(rows) and rows[end][0] == name:
            end += 1
        labels = {}
        for i in range(start, end):
            line = rows[i][1]
            if line.endswith(":"):
                if not re.fullmatch(r"[0-9]+:", line):
                    raise ValueError(f"invalid local label in {name}: {line}")
                labels.setdefault(line[:-1], []).append(i)
        for i in range(start, end):
            line = rows[i][1]
            op = line.split()[0].lower()
            if op in {"bl", "br", "blr", "adr", "adrp"} or op.startswith("."):
                raise ValueError(f"non-local transfer in {name}: {line}")
            # Accept both spellings of the conditional branch mnemonic.
            conditional = re.fullmatch(
                r"b(?:c?\.)?(?:eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al|nv)", op
            )
            if op in {"b", "cbz", "cbnz", "tbz", "tbnz"} or conditional:
                m = re.search(r"(?:\s|,)([0-9]+)([fb])$", line)
                if m:
                    forward = m[2] == "f"
                    if any((dest > i) == forward for dest in labels.get(m[1], ())):
                        continue
                raise ValueError(f"branch leaves fragment {name}: {line}")
        start = end


def build(filename="stencils.a64"):
    raw = (HERE / filename).read_text()
    for line in raw.splitlines():
        if re.search(r"\b[wx]18\b", line.split("//", 1)[0]):
            raise ValueError("reserved register: " + line)
    rows = []
    names = {}
    for line in raw.splitlines():
        line = line.split("//")[0].strip()
        if not line:
            continue
        if line.startswith(":"):
            name = line[1:]
            if name in names:
                raise ValueError("duplicate fragment " + name)
            names[name] = len(rows)
        else:
            if not names or len(re.findall(r"@(\w+)", line)) > 1:
                raise ValueError("invalid stencil " + line)
            rows.append((name, line))

    check_labels(rows)

    def inputs(test):
        def sub(m):
            _, scale, low, high = params[m.group(1)]
            return str([low, low + 1, high, (low + high) // 2][test] * scale)

        return "\n".join(re.sub(r"@(\w+)", sub, line) for _, line in rows) + "\n"

    asm = "".join(inputs(t) for t in range(4))
    text = compile_all(asm)
    count = sum(not line.endswith(":") for _, line in rows)
    if len(text) != 4 * count:
        raise ValueError("each stencil line must be one instruction")
    out = [f"// Generated by stencils.py from {filename}, macOS arm64. Do not hand-edit."]
    last = None
    loc = 0
    for name, line in rows:
        if name != last:
            if last:
                out.append("  }\n")
            out += ["  void " + name + "() {"]
            last = name
        if line.endswith(":"):
            continue
        a, b, c, d = text[loc::count]
        loc += 1
        fields = re.findall(r"@(\w+)", line)
        word = f"0x{a:08x}u"
        if fields:
            expr, _, low, high = params[fields[0]]
            delta = b - a
            if (
                delta <= 0
                or delta & (delta - 1)
                or a + delta * (high - low) != c
                or a + delta * ((high - low) // 2) != d
            ):
                raise ValueError((line, a, b, c, d))
            shift = delta.bit_length() - 1
            word += f" | field<{low},{high},{shift}>({expr})"
            if low:
                # ubfx #0,#n is a low-bit mask. For a zero-width table the only index is zero.
                if not line.startswith("ubfx ") or ", #0, #" not in line:
                    raise ValueError(line)
                dst = int(re.match(r"ubfx w(\d+)", line)[1])
                word = expr + " ? (" + word + ") : 0x%08xu" % (0x2A1F03E0 | dst)
        elif not a == b == c == d:
            raise ValueError((line, a, b, c, d))
        out.append("    emit(" + word + ");  // " + line)
    out.append("  }\n")
    return "\n".join(out).rstrip() + "\n"


if __name__ == "__main__":
    data = build()
    (HERE / "generated.hpp").write_text(data)
    print("stencils ready:", len(data), "characters")
