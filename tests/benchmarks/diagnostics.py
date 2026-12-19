"""Count work in throwaway instrumented builds. Never use these binaries for A/B times."""
import argparse
import csv
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

import resources
from build import ROOT


def change(path, old, new):
    text = path.read_text()
    if old not in text:
        raise ValueError(f"probe location missing in {path}: {old}")
    path.write_text(text.replace(old, new))


def build(root, src):
    for file in ("Makefile", "libzpaq.h"):
        shutil.copy(src / file, root / file)
    shutil.copytree(src / "src", root / "src")
    shutil.copytree(ROOT / "third_party", root / "third_party")
    crypto = root / "src/libzpaq/crypto.cpp"
    line = "void stretchKey(char* out, const char* in, const char* salt) {"
    change(crypto, line, line+'\n  fputs("probe:derivation\\n", stderr);')
    fs = root / "src/platform/filesystem.h"
    change(fs, "fopen(name, mode)", '(fputs("probe:open\\n", stderr), fopen(name, mode))')
    io = root / "src/archive/io.cpp"
    change(io, "fseeko(fp.get(),", 'fputs("probe:seek\\n", stderr); fseeko(fp.get(),')

    job = root / "src/archive/extract_jobs.cpp"
    change(job, '#include "archive/extract_jobs.h"', '#include "archive/extract_jobs.h"\n#include <chrono>')
    change(job, "std::lock_guard<std::mutex> writing(job.write_mutex);", """
    long long seeks=0;
    using Clock=std::chrono::steady_clock;
    using Ns=std::chrono::nanoseconds;
    const auto start=Clock::now();
    std::unique_lock<std::mutex> writing(job.write_mutex);
    const auto acquired=Clock::now();""")
    # Count seeks locally. Report only after releasing the lock.
    seek = "fseeko(job.outf.get(), offset, SEEK_SET)"
    change(job, seek, f"(++seeks, {seek})")
    change(job, "} // end for ip", """} // end for ip
    const auto done=Clock::now();
    writing.unlock();
    fprintf(stderr, "probe:lock %lld %lld %lld\\n",
            (long long)std::chrono::duration_cast<Ns>(acquired-start).count(),
            (long long)std::chrono::duration_cast<Ns>(done-acquired).count(), seeks);""")

    queue = root / "src/archive/compress_jobs.cpp"
    line = "slot.state=SlotState::FULL;"
    change(queue, line, line+"""
      if (!method.empty()) {
        int used=0;
        for (auto& s : slots) if (s.state!=SlotState::EMPTY) ++used;
        fprintf(stderr, "probe:queue %d %d\\n", used, int(slots.size()));
      }""")
    line = "void CompressJob::compress(size_t index) {"
    change(queue, line, line+'\n  fputs("probe:worker\\n", stderr);')
    subprocess.run(["make", "-j4", "CXX=clang++", "zpaq"], cwd=root,
                   stdout=subprocess.DEVNULL, check=True)
    return root / "zpaq"


def run():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="source tree to instrument")
    parser.add_argument("baseline", type=Path, help="release CLI for fixture generation")
    parser.add_argument("groups", nargs="+", choices=resources.GROUPS)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        program = build(root, args.source.resolve())
        output = csv.writer(sys.stdout, lineterminator="\n")
        output.writerow(["case", "repetition", "derivations", "opens", "seeks", "locks", "wait_us",
                         "held_us", "output_seeks", "workers", "max_busy", "slots"])
        cases = resources.scenarios(root, args.baseline.resolve(), args.groups, None)
        for name, folder, cmd, initial in cases:
            for i in range(5 if name.startswith(("many-", "shared-")) else 1):
                resources.sample(program, folder, cmd, initial)
                data = (folder / "stderr").read_text()
                counts = [data.count("probe:" + word) for word in ("derivation", "open", "seek")]
                locks = re.findall(r"probe:lock (\d+) (\d+) (\d+)", data)
                loads = re.findall(r"probe:queue (\d+) (\d+)", data)
                wait, held, seeks = [sum(int(row[j]) for row in locks) for j in range(3)]
                peak = max((tuple(map(int, row)) for row in loads), default=(0, 0))
                output.writerow([name, i, *counts, len(locks), wait // 1000, held // 1000,
                                 seeks, data.count("probe:worker"), *peak])


if __name__ == "__main__":
    run()
