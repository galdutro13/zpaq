"""Bound worker shutdown and isolate the C++ file ownership checks."""
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory(prefix="zpaq-contract-") as directory:
    subprocess.run([sys.argv[1], directory], check=True, timeout=90)
