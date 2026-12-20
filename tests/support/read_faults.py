"""Exercise real stdio errors after a prefix or after an entire block on macOS/BSD."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def exercise(binary, case, stop, method):
    case.mkdir()

    def call(*args, code=0, fault=False):
        env = dict(os.environ, LC_ALL="C", TZ="UTC")
        env.pop("ZPAQ_TEST_IO_AFTER", None)
        if fault:
            env["ZPAQ_TEST_IO_AFTER"] = str(stop)
        result = subprocess.run([binary, *args], cwd=case, env=env, capture_output=True, timeout=45)
        if result.returncode != code:
            raise AssertionError((args, result.returncode, result.stdout[-500:], result.stderr[-500:]))

    partial = case / "partial"
    partial.write_bytes(b"previous")
    call("a", "arc", "partial", "-m"+method, "-t2")
    partial.write_bytes(b"a" * (stop + 9000))
    (case / "other").write_bytes(b"complete")
    call("a", "arc", "partial", "other", "-m"+method, "-t2", fault=True, code=1)
    call("x", "arc", "-test")
    call("x", "arc", "-to", "out")
    if (case / "out/partial").read_bytes() != b"previous" or (case / "out/other").read_bytes() != b"complete":
        raise AssertionError("incomplete input published or independent file lost")
    call("a", "arc", "partial", "-m"+method)
    call("x", "arc", "-to", "retry")
    if (case / "retry/partial").read_bytes() != partial.read_bytes():
        raise AssertionError("retry failed")
    print(method, stop, "previous preserved, independent file saved, retry OK")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--native", action="store_true")
    native = parser.parse_args().native
    lib = ROOT / ("build/jit-a64/local/j1-n1/libzpaq.a" if native else "libzpaq.a")
    flags = ["-DZPAQ_JIT_A64", "-DZPAQ_NATIVE_A64"] if native else []
    with tempfile.TemporaryDirectory(prefix="zpaq-read-") as tmp:
        target = Path(tmp) / "zpaq"
        sources = [p for d in ("cli", "platform", "archive") for p in sorted((ROOT / "src" / d).glob("*.cpp"))]
        subprocess.run(["clang++", "-std=c++23", "-Dunix", "-DNOJIT", "-O1", "-pthread", *flags,
                        "-I.", "-Isrc", "-include", "tests/support/read_faults.h", *sources,
                        lib, "-o", target], cwd=ROOT, check=True)
        for method in ("00", "s0"):
            for stop in (4096, 1130000):
                exercise(target, Path(tmp) / (method + "-" + str(stop)), stop, method)


if __name__ == "__main__":
    main()
