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
SOURCES = ("Makefile", "libzpaq.h", "src", "third_party")
FLAGS = "-O3 -march=native"
PLATFORM = "-Dunix -DNOJIT"
STANDARDS = {"A": "c++14", "B": "c++23", "C": "c++23"}
COMPARISONS = {"standard": "AB", "code": "BC", "total": "AC"}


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


def environment():
    harness = [*Path(__file__).parent.glob("*.py"), Path(__file__).with_name("index.cpp"),
               ROOT / "tests/support/normalization.py"]
    return dict(system=platform.platform(), cpu=output("sysctl", "-n", "machdep.cpu.brand_string"),
                model=output("sysctl", "-n", "hw.model"),
                cores=os.cpu_count(), ram=output("sysctl", "-n", "hw.memsize"),
                compiler=output("clang++", "--version"), flags=FLAGS + " " + PLATFORM + " -pthread",
                locale=os.environ["LC_ALL"], timezone=os.environ["TZ"],
                load=os.getloadavg(), power=power_source(),
                python=platform.python_version(), revision=output("git", "rev-parse", "HEAD"),
                reference=BASE, seed=715, harness={p.name: sha(p) for p in sorted(harness)})


def build(folder, variant, log):
    folder.mkdir()
    standard = STANDARDS[variant]
    defines = output("clang++", f"-std={standard}", "-dM", "-E", "-x", "c++",
                     "-include", "version", os.devnull)
    macros = {line.split()[1]: line.split()[2] for line in defines.splitlines()
              if line.startswith(("#define _LIBCPP_VERSION ", "#define __cplusplus "))}
    if variant != "C":
        data = subprocess.check_output(["git", "archive", "--format=zip", BASE, *SOURCES], cwd=ROOT)
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            archive.extractall(folder)
    else:
        for name in SOURCES:
            source = ROOT / name
            if source.is_dir():
                shutil.copytree(source, folder / name)
            else:
                shutil.copyfile(source, folder / name)
    files = {p.relative_to(folder).as_posix(): sha(p)
             for p in sorted(folder.rglob("*")) if p.is_file()}
    digest = hashlib.sha256(repr(files).encode()).hexdigest()
    env = dict(os.environ)
    for var in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL"):
        env.pop(var, None)

    def run(*cmd):
        print(*cmd, file=log, flush=True)
        subprocess.run(cmd, cwd=folder, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)

    run("make", "-j4", "CXX=clang++", f"CXXFLAGS={FLAGS}", f"PLATFORM_FLAGS={PLATFORM}",
        f"CXXSTD=-std={standard}", "CPPFLAGS=", "LDFLAGS=", "zpaq")
    obj = folder / "build/release/src"
    for program, extra in (("index-bench", []), ("index-count", ["-DZPAQ_COUNT_NEW"])):
        run("clang++", *FLAGS.split(), f"-std={standard}", *PLATFORM.split(), "-I.", "-Isrc", "-pthread", *extra,
            ROOT / "tests/benchmarks/index.cpp", *sorted((obj / "platform").glob("*.o")),
            *(obj / "archive" / (name + ".o") for name in ("journal", "io", "selection")),
            "libzpaq.a", "-o", program)
    info = dict(variant=variant, standard=standard, cplusplus=macros["__cplusplus"],
                libcxx=macros["_LIBCPP_VERSION"], source_sha256=digest, cli_sha256=sha(folder / "zpaq"),
                index_sha256=sha(folder / "index-bench"), counter_sha256=sha(folder / "index-count"))
    if variant == "C":
        patch = subprocess.check_output(["git", "diff", "--no-ext-diff", "--binary", BASE,
                                         "--", *SOURCES], cwd=ROOT)
        info["patch_sha256"] = hashlib.sha256(patch).hexdigest()
        new = output("git", "ls-files", "--others", "--exclude-standard", "--", *SOURCES)
        info["new_sources"] = {name: files[name] for name in new.splitlines() if name in files}
    return info
