"""Stable file metadata and CLI output for tests and benchmarks."""
import os
import re

STAMP = 1577836800


def stable(text):
    text = re.sub(r"(?m)(^zpaq v7\.15 journaling archiver, compiled )[^\n]+", r"\1<date>", text)
    text = re.sub(r"(\d+\.\d{2}% )\d+:\d{2}:\d{2} ", r"\1<eta> ", text)
    text = re.sub(r"(?m)^\d+\.\d{3} seconds ", "<time> seconds ", text)
    text = re.sub(r"\(default: 0 = \d+ cores\)", "(default: 0 = <cpu> cores)", text)
    return re.sub(r"(?m)^(  -until )\d{4}-\d\d-\d\d \d\d:\d\d:\d\d ", r"\1<now> ", text)


def stamp(path, when=STAMP, mode=0o644):
    path.chmod(mode)
    os.utime(path, (when, when))
    return path
