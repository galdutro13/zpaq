"""Run each command in a private directory, including when exercising the reference."""
import argparse
import os
from pathlib import Path
import unittest

from support.reference import TARGET

HERE = Path(__file__).resolve().parent
parser = argparse.ArgumentParser()
parser.add_argument("groups", nargs="+")
parser.add_argument("--binary", type=Path, default=Path("zpaq"))
parser.add_argument("--capture", action="store_true", help="initial capture from Git reference only")
args = parser.parse_args()
if args.capture and args.binary.resolve() != TARGET / "zpaq":
    parser.error("capture requires build/reference/zpaq")
os.environ["ZPAQ_TEST_BINARY"] = str(args.binary.resolve())
os.environ["ZPAQ_CAPTURE"] = str(int(args.capture))
if "ZPAQ_CLI_PROFILE" in os.environ:
    os.environ["LLVM_PROFILE_FILE"] = os.environ["ZPAQ_CLI_PROFILE"]
suite = unittest.TestSuite()
for group in args.groups:
    if group not in ("contract", "characterization", "compatibility", "regression", "fixes"):
        parser.error(f"unknown test group {group}")
    tests = unittest.TestLoader().discover(str(HERE / group))
    if not tests.countTestCases():
        parser.error(f"no tests found for {group}")
    suite.addTests(tests)
raise SystemExit(not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful())
