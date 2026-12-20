"""Measure the original smoke test and the portable test suite on Git 9ab539f."""
import os
import shutil
import subprocess
import sys
import tempfile

from reference import ROOT, TARGET

build = ROOT / "build/coverage-reference"
smoke = ROOT / "build/coverage-smoke"
for folder in (build, smoke):
    folder.mkdir(parents=True, exist_ok=True)
    for profile in folder.glob("*.profraw"):
        profile.unlink()


def run(*cmd, cwd=ROOT, profile=None):
    env = dict(os.environ, ZPAQ_HISTORICAL="1")
    if profile:
        env["LLVM_PROFILE_FILE"] = str(profile)
    subprocess.run(cmd, env=env, cwd=cwd, check=True)


# The frozen 7.15 sources require an explicit Unix target.
flags = ["clang++", "-Dunix", "-DNOJIT", "-I", TARGET, "-pthread", "-O0", "-g",
         "-fprofile-instr-generate", "-fcoverage-mapping"]
run(*flags, "-c", TARGET / "libzpaq.cpp", "-o", build / "libzpaq.o")
run(*flags, TARGET / "zpaq.cpp", build / "libzpaq.o", "-o", build / "zpaq")
run(*flags, "-std=c++23", "-DZPAQ_ORIGINAL_HEADER", "-DZPAQ_HISTORICAL", "tests/contract/library.cpp", build / "libzpaq.o",
    "-o", build / "library-contract")

# The original check recipe creates and removes fixed names in its working directory.
shutil.copy2(build / "zpaq", smoke / "zpaq")
with tempfile.TemporaryDirectory(prefix="zpaq-smoke-") as directory:
    shutil.copy2(smoke / "zpaq", directory)
    run("make", "-f", TARGET / "Makefile", "-o", "zpaq", "check",
        cwd=directory, profile=smoke / "zpaq-%p.profraw")
run(sys.executable, "tests/support/report.py", smoke.name)
run(build / "library-contract", profile=build / "library-contract-%p.profraw")
run(sys.executable, "tests/run.py", "--binary", build / "zpaq", "characterization",
    "regression", "contract", "compatibility", profile=build / "zpaq-%p.profraw")
run(sys.executable, "tests/support/report.py", build.name)
