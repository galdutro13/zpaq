"""Check the macOS ARM instruction selection without changing the release objects."""
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]

# Include this before the two production sources only. The simulated OS
# can withhold a feature, but can never grant one the machine does not have.
PROBE = r"""
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/sysctl.h>
static int featureProbe(const char* name, void* out, size_t* length, void* in, size_t n) {
  const char* mode=getenv("ZPAQ_TEST_FEATURES");
  if (!mode || !out || !length || *length!=sizeof(int)) abort();
  fprintf(stderr, "%s\n", name);
  if (!strcmp(mode, "denied")) {
    errno=EPERM;
    return -1;
  }
  if (!strcmp(mode, "short")) {
    *static_cast<int*>(out)=1;
    *length=1;
    return 0;
  }
  if (!strcmp(mode, name)) return sysctlbyname(name, out, length, in, n);
  *static_cast<int*>(out)=0;
  return 0;
}
#define sysctlbyname featureProbe
"""


def check():
    if sys.platform != "darwin" or platform.machine() != "arm64":
        raise SystemExit("requires a native Apple Silicon build")
    expected = subprocess.check_output([ROOT / "build/release/library-contract", "--crypto-trace"])
    features = ("hw.optional.arm.FEAT_AES", "hw.optional.arm.FEAT_SHA1")
    with tempfile.TemporaryDirectory() as temp:
        directory = Path(temp)
        header = directory / "probe.h"
        header.write_text(PROBE)
        flags = ["clang++", "-std=c++23", "-Dunix", "-DNOJIT", "-O3", "-march=native",
                 "-I", ROOT, "-I", ROOT / "src"]
        objects = []
        for name in ("crypto", "hash"):
            objects.append(directory / (name + ".o"))
            subprocess.run([*flags, "-include", header, "-c", ROOT / f"src/libzpaq/{name}.cpp",
                            "-o", objects[-1]], check=True)
        binary = directory / "consumer"
        subprocess.run([*flags, ROOT / "tests/contract/library.cpp", *objects,
                        ROOT / "libzpaq.a", "-o", binary], check=True)
        for mode in ("denied", "short", "off", *features):
            result = subprocess.run([binary, "--crypto-trace"], capture_output=True, check=True,
                                    env=dict(os.environ, ZPAQ_TEST_FEATURES=mode), timeout=90)
            if result.stdout != expected or sorted(result.stderr.decode().splitlines()) != sorted(features):
                raise ValueError(f"unexpected output or feature queries for {mode}")
            print(f"{mode}: {len(expected)} identical bytes")


if __name__ == "__main__":
    check()
