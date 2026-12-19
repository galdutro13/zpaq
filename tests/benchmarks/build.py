"""Build both sides in fresh directories, outside the measured workload."""
import hashlib
import io
import os
from pathlib import Path
import platform
import shutil
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[2]
BASE = "855cd22c45735d4ce3144ad4dc1237791a074282"
CPP23 = "53b77318d37db748c9df0b4f08b537d1dcd0338b"
PERF = "53a9dab446d03aaab912a85af325a810d3d852f4"
SOURCES = ("Makefile", "libzpaq.h", "src", "third_party")
FLAGS = "-O3 -march=native"
PLATFORM = "-Dunix -DNOJIT"
STANDARDS = {"A": "c++14", "B": "c++23", "C": "c++23"}
COMPARISONS = {"standard": "AB", "code": "BC", "total": "AC", "meta": "BC", "perf": "BC"}


def reference_for(comparison):
    return {"meta": CPP23, "perf": PERF}.get(comparison, BASE)


def sha(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1048576), b""):
            digest.update(chunk)
    return digest.hexdigest()


def output(*args):
    return subprocess.check_output(args, cwd=ROOT, text=True).strip()


def power_source():
    return output("pmset", "-g", "batt").splitlines()[0]


def environment(reference):
    harness = [*Path(__file__).parent.glob("*.py"), *Path(__file__).parent.glob("*.cpp"),
               ROOT / "tests/support/normalization.py", ROOT / "tests/support/fragments.py"]
    return dict(system=platform.platform(), cpu=output("sysctl", "-n", "machdep.cpu.brand_string"),
                model=output("sysctl", "-n", "hw.model"),
                cores=os.cpu_count(), ram=output("sysctl", "-n", "hw.memsize"),
                compiler=output("clang++", "--version"), flags=FLAGS + " " + PLATFORM + " -pthread",
                locale=os.environ["LC_ALL"], timezone=os.environ["TZ"],
                source_date_epoch=os.environ.get("SOURCE_DATE_EPOCH"),
                load=os.getloadavg(), power=power_source(),
                python=platform.python_version(), revision=output("git", "rev-parse", "HEAD"),
                reference=reference, seed=715, harness={p.name: sha(p) for p in sorted(harness)})


def stage(folder, variant, reference):
    folder.mkdir()
    if variant != "C":
        data = subprocess.check_output(["git", "archive", "--format=zip", reference, *SOURCES], cwd=ROOT)
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            archive.extractall(folder)
    else:
        for name in SOURCES:
            source = ROOT / name
            if source.is_dir():
                shutil.copytree(source, folder / name)
            else:
                shutil.copyfile(source, folder / name)
    return {p.relative_to(folder).as_posix(): sha(p)
            for p in sorted(folder.rglob("*")) if p.is_file()}


def source_hash(files):
    return hashlib.sha256(repr(files).encode()).hexdigest()


def build(folder, variant, log, reference, operations=False):
    standard = STANDARDS[variant]
    defines = output("clang++", f"-std={standard}", "-dM", "-E", "-x", "c++",
                     "-include", "version", os.devnull)
    macros = {line.split()[1]: line.split()[2] for line in defines.splitlines()
              if line.startswith(("#define _LIBCPP_VERSION ", "#define __cplusplus "))}
    files = stage(folder, variant, reference)
    env = dict(os.environ)
    for var in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL"):
        env.pop(var, None)

    def run(*cmd):
        print(*cmd, file=log, flush=True)
        subprocess.run(cmd, cwd=folder, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)

    run("make", "-j4", "CXX=clang++", f"CXXFLAGS={FLAGS}", f"PLATFORM_FLAGS={PLATFORM}",
        f"CXXSTD=-std={standard}", "CPPFLAGS=", "LDFLAGS=", "zpaq")
    obj = folder / "build/release/src"

    def benchmark(program, source, *extra):
        run("clang++", *FLAGS.split(), f"-std={standard}", *PLATFORM.split(), "-I.", "-Isrc", "-pthread", *extra,
            ROOT / "tests/benchmarks" / source, *sorted((obj / "platform").glob("*.o")),
            *(obj / "archive" / (name + ".o") for name in ("journal", "io", "selection")),
            "libzpaq.a", "-o", program)

    benchmark("index-bench", "index.cpp")
    benchmark("index-count", "index.cpp", "-DZPAQ_COUNT_NEW")
    info = dict(variant=variant, standard=standard, cplusplus=macros["__cplusplus"],
                libcxx=macros["_LIBCPP_VERSION"], source_sha256=source_hash(files),
                cli_sha256=sha(folder / "zpaq"),
                index_sha256=sha(folder / "index-bench"), counter_sha256=sha(folder / "index-count"))
    if operations:
        benchmark("operations", "operations.cpp")
        info["operations_sha256"] = sha(folder / "operations")
    if variant == "C":
        patch = subprocess.check_output(["git", "diff", "--no-ext-diff", "--binary", reference,
                                         "--", *SOURCES], cwd=ROOT)
        info["patch_sha256"] = hashlib.sha256(patch).hexdigest()
        new = output("git", "ls-files", "--others", "--exclude-standard", "--", *SOURCES)
        info["new_sources"] = {name: files[name] for name in new.splitlines() if name in files}
    return info
