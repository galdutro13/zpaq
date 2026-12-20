"""Rebuild the immutable 7.15 reference without touching the worktree."""
import pathlib
import subprocess

REVISION = "9ab539f644e364f0d92e2918b90ce2534c75653f"
ROOT = pathlib.Path(__file__).resolve().parents[2]
TARGET = ROOT / "build/reference"

if __name__ == "__main__":
    TARGET.mkdir(parents=True, exist_ok=True)
    for name in ("Makefile", "zpaq.cpp", "libzpaq.h", "libzpaq.cpp"):
        data = subprocess.check_output(["git", "show", f"{REVISION}:{name}"], cwd=ROOT)
        (TARGET / name).write_bytes(data)
    # The frozen 7.15 sources require an explicit Unix target.
    subprocess.run(["make", "-B", "zpaq", "CPPFLAGS=-Dunix -DNOJIT", "CXX=clang++"],
                   cwd=TARGET, check=True)
