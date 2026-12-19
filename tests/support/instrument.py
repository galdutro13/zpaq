"""Build isolated, instrumented variants, then run the same test targets."""
import os
from pathlib import Path
import shlex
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
# GNU Make exports command-line variables to recursive invocations. Opt-in
# instrumentation uses the very same object files for observers and CLI.
defines = shlex.split(env.get("CPPFLAGS", ""))
arm = any(arg in defines for arg in ("-DZPAQ_JIT_A64", "-DZPAQ_NATIVE_A64"))
checks = ["check"]
if arm:
    checks.append("check-a64-observers")
if coverage:
    for p in build.glob("*.profraw"):
        p.unlink()
    if arm:
        env["ZPAQ_A64_PROFILE_DIR"] = str(ROOT / build)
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
                *checks], cwd=ROOT, env=env, check=True)
if coverage:
    command = [sys.executable, "tests/support/report.py"]
    if arm:
        command.extend(["coverage", "--a64"])
    subprocess.run(command, check=True)
