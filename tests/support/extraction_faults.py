"""Exercise extraction failures in a throwaway copy of the release worker."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

from fragments import fragments
from normalization import STAMP, stamp

ROOT = Path(__file__).resolve().parents[2]


def build(directory, tree=ROOT):
    source = (tree / "src/archive/extract_jobs.cpp").read_text()
    # Exercise a short write and a failed seek independently.
    write = "fwrite(out.c_str()+q, 1, usize, job.outf.get())"
    seek = "fseeko(job.outf.get(), offset, SEEK_SET)"
    if source.count(write) != 1 or source.count(seek) != 1:
        raise ValueError("check the output injection points")
    source = source.replace(write, """fwrite(out.c_str()+q, 1,
              offset==0 && std::getenv("ZPAQ_TEST_SHORT") ? 1 : usize, job.outf.get())""")
    source = source.replace(seek, """(offset==64 && std::getenv("ZPAQ_TEST_BAD_SEEK")
              ? -1 : """ + seek + ")")
    if tree == ROOT:
        source = source.replace("position==offset ||", '(position==offset && !std::getenv("ZPAQ_TEST_BAD_SEEK")) ||')
        source = inject_allocation_failures(source)
    directory.mkdir()
    worker = directory / "extract_jobs.cpp"
    worker.write_text("#include <cstdlib>\n" + source)
    objects = tree / "build/release/src"
    app = [objects / part / p.with_suffix(".o").name for part in ("cli", "archive", "platform")
           for p in sorted((tree / "src" / part).glob("*.cpp")) if p.name != "extract_jobs.cpp"]
    binary = directory / "zpaq"
    subprocess.run(["clang++", "-std=c++23", "-DNOJIT", "-O3", "-march=native",
                    "-pthread", "-I", tree, "-I", tree / "src", worker, *app, tree / "libzpaq.a",
                    "-o", binary], check=True)
    return binary


def inject_allocation_failures(source):
    # Fail immediately after reserving a block, inside the real recovery
    # handler. Refuse the optional offset table independently of that fault.
    anchor = "    try {\n      assert(b.start>0);"
    table = "offsets.reset(new (std::nothrow) uint32_t[b.size]);"
    if source.count(anchor) != 1 or source.count(table) != 1:
        raise ValueError("check the two worker injection points")
    source = source.replace(anchor, anchor + """
      if (jobNumber<=std::atoi(std::getenv("ZPAQ_TEST_FAILURES")))
        throw std::bad_alloc();""")
    source = source.replace(table, """{
          if (std::getenv("ZPAQ_TEST_REFUSE_TABLE")) fputs("table refused\\n", stderr);
          else """ + table + """
        }""")
    return source


def check_output(root, program, payload, bad_seek, historical=False):
    env = dict(os.environ, LC_ALL="C", TZ="UTC", ZPAQ_TEST_FAILURES="0")
    if historical or not bad_seek:
        env["ZPAQ_TEST_SHORT"] = "1"
    if bad_seek:
        env["ZPAQ_TEST_BAD_SEEK"] = "1"
    result = subprocess.run([program, "x", "test", "-only", "reverse", "-to", "io", "-t1"],
                            env=env, cwd=root, capture_output=True, text=True, timeout=90)
    target = root / "io/reverse"
    expected = bytearray(payload)
    expected[1:64] = bytes(63)
    if bad_seek:
        expected[1:65] = payload[64:128]
        expected[65:128] = bytes(63)
    if historical:
        ok = not result.returncode and target.read_bytes() == expected and target.stat().st_mtime == STAMP
    else:
        ok = (result.returncode == 1 and target.stat().st_mtime != STAMP and
              target.read_bytes() == payload[:64 if bad_seek else 1] and "Failed" in result.stderr)
    if not ok:
        raise ValueError(("write failure", bad_seek, result))
    target.unlink()
    target.parent.rmdir()


def check(reference):
    for key in ("ZPAQ_TEST_SHORT", "ZPAQ_TEST_BAD_SEEK", "ZPAQ_TEST_REFUSE_TABLE"):
        os.environ.pop(key, None)
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        program = build(root / "candidate")
        original = build(root / "original", reference.resolve()) if reference else None
        parts = fragments(512)
        payload = b"".join(reversed(parts))
        for name, data in (("first", b"".join(parts)), ("reverse", payload)):
            (root / name).write_bytes(data)
            stamp(root / name, STAMP, 0o640)
        subprocess.run([ROOT / "zpaq", "a", "test", "first", "reverse", "-fragment", "0",
                        "-m00", "-t1", "-until", "2020-01-02"], cwd=root, capture_output=True,
                       check=True, timeout=90)
        for threads, failures, refuse in ((1, 0, True), (8, 1, False), (8, 7, True),
                                          (1, 1, False), (8, 8, False)):
            env = dict(os.environ, LC_ALL="C", TZ="UTC", ZPAQ_TEST_FAILURES=str(failures))
            if refuse:
                env["ZPAQ_TEST_REFUSE_TABLE"] = "1"
            name = f"out-{threads}-{failures}"
            result = subprocess.run([program, "x", "test", "-only", "reverse", "-to", name,
                                     f"-t{threads}"], env=env, cwd=root, capture_output=True, timeout=90)
            target = root / name / "reverse"
            exhausted = threads == failures
            if (result.returncode != int(exhausted) or result.stderr.count(b"killed:") != failures
                    or result.stderr.count(b"table refused") != int(refuse)
                    or target.exists() == exhausted):
                raise ValueError((name, result.returncode, result.stderr))
            if not exhausted and (target.read_bytes() != payload or target.stat().st_mtime != STAMP
                                  or target.stat().st_mode != (root / "reverse").stat().st_mode):
                raise ValueError(f"wrong data or metadata: {name}")
            print(f"{threads} requested, {failures} failed, table refused={refuse}: OK")
        for bad_seek in (False, True):
            check_output(root, program, payload, bad_seek)
            if original:
                check_output(root, original, payload, bad_seek, historical=True)
            print(f"{'failed seek' if bad_seek else 'short write'}: OK")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, help="built tree of 53a9dab for output comparisons")
    check(parser.parse_args().reference)
