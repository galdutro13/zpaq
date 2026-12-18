"""Build isolated, instrumented variants, then run the same test targets."""
import os
from pathlib import Path
import subprocess
import sys

from reference import ROOT

mode = sys.argv[1].removeprefix("check-")
coverage = mode == "coverage"
build = Path("build") / mode
flags = {
    "coverage": "-fprofile-instr-generate -fcoverage-mapping",
    "sanitize": "-fsanitize=address,undefined -fno-omit-frame-pointer",
    "tsan": "-fsanitize=thread -fno-omit-frame-pointer",
}[mode]
optimization = "-O1" if mode == "tsan" else "-O0"
build.mkdir(parents=True, exist_ok=True)
env = dict(os.environ)
if coverage:
    for p in build.glob("*.profraw"):
        p.unlink()
    env["LLVM_PROFILE_FILE"] = str(ROOT / build / "library-contract-%p.profraw")
    env["ZPAQ_ARCHIVE_PROFILE"] = str(ROOT / build / "archive-contract-%p.profraw")
    env["ZPAQ_API_PROFILE"] = str(ROOT / build / "original-header-contract-%p.profraw")
    env["ZPAQ_CLI_PROFILE"] = str(ROOT / build / "zpaq-%p.profraw")
elif mode == "tsan":
    env["TSAN_OPTIONS"] = "halt_on_error=1:exitcode=66"
else:
    env["UBSAN_OPTIONS"] = "halt_on_error=1:print_stacktrace=1"
    env["ASAN_OPTIONS"] = "halt_on_error=1"
subprocess.run(["make", "-j4", "CXX=clang++", f"BUILD={build}", f"BIN={build}/zpaq",
                f"LIB={build}/libzpaq.a", f"CXXFLAGS={optimization} -g {flags}", f"LDFLAGS={flags}",
                "check"], cwd=ROOT, env=env, check=True)
if coverage:
    subprocess.run([sys.executable, "tests/support/report.py"], check=True)
