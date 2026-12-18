"""Build isolated, instrumented variants, then run the same test targets."""
import os
from pathlib import Path
import subprocess
import sys

from reference import ROOT

coverage = sys.argv[1] == "coverage"
build = Path("build") / ("coverage" if coverage else "sanitize")
flags = ("-fprofile-instr-generate -fcoverage-mapping" if coverage else
         "-fsanitize=address,undefined -fno-omit-frame-pointer")
build.mkdir(parents=True, exist_ok=True)
env = dict(os.environ)
if coverage:
    for p in build.glob("*.profraw"):
        p.unlink()
    env["LLVM_PROFILE_FILE"] = str(ROOT / build / "library-contract-%p.profraw")
    env["ZPAQ_ARCHIVE_PROFILE"] = str(ROOT / build / "archive-contract-%p.profraw")
    env["ZPAQ_CLI_PROFILE"] = str(ROOT / build / "zpaq-%p.profraw")
else:
    env["UBSAN_OPTIONS"] = "halt_on_error=1:print_stacktrace=1"
    env["ASAN_OPTIONS"] = "halt_on_error=1"
subprocess.run(["make", "-j4", "CXX=clang++", f"BUILD={build}", f"BIN={build}/zpaq",
                f"LIB={build}/libzpaq.a", f"CXXFLAGS=-O0 -g {flags}", f"LDFLAGS={flags}",
                "check"], cwd=ROOT, env=env, check=True)
if coverage:
    subprocess.run([sys.executable, "tests/support/report.py"], check=True)
