zpaq715.zip, Aug. 17, 2016.

zpaq is a journaling archiver optimized for user-level incremental
backup of directory trees in Windows and *nix. It supports AES-256
encryption, 5 multi-threaded compression levels, and content-aware
file fragment level deduplication. For backups it adds only files
whose date has changed, and keeps both old and new versions. You can roll
back the archive date to restore from old versions of the archive.
The default compression level is faster than zip usually with better
compression. zpaq uses a self-describing compressed format to allow
for future improvements without breaking compatibility with older
versions of the program. Contents:

This tree contains the modular sources of ZPAQ 7.15. The public library
header is libzpaq.h. The command-line front end, archive services, platform
adapters and library are in src/cli, src/archive, src/platform and
src/libzpaq respectively. The command reference is zpaq.pod.

All versions of this software can be found at
http://mattmahoney.net/dc/zpaq.html
Please report bugs to Matt Mahoney at mattmahoneyfl@gmail.com

The original divsufsort.c section is in third_party/divsufsort/.
divsufsort.c is (C) 2003-2008 Yuta Mori, MIT license (see source code).
It is also available from libdivsufsort-lite 2.0 from
http://code.google.com/p/libdivsufsort/
All remaining code is public domain. See COPYING.

BUILDING

Run make with a C++23 compiler and standard library to build zpaq,
libzpaq.a and the manual page. Building the
manual requires pod2man. The executable and static library can also be
built individually with make zpaq or make libzpaq.a. Run make install to
install the executable and manual. PREFIX and DESTDIR are supported.

The Makefile targets Unix-like systems and selects -DNOJIT for non-x86
compiler targets. Use make clean before changing compiler or flags.
The tested configuration is macOS arm64 with Apple Clang and -DNOJIT.
Windows, Linux and the x86 JIT have no runtime validation in this cycle.

The optional Apple arm64 backend has an independent build target.
On a native Mac use make CXX=clang++ jit-a64 to build the application
and library in build/jit-a64/local/j1-n1/. The regular build and install
targets keep their original settings. See tests/aarch64/README.md for
the A64_JIT and A64_NATIVE switches, verification and paired measurements.
See src/libzpaq/aarch64/README.md for code publication and fallback.

Recompile applications that include libzpaq.h with -std=c++23 or later,
supply libzpaq::error and link against libzpaq.a. The Reader and Writer
interfaces are unchanged. StringBuffer::view() exposes the written bytes
as a borrowed span. See tests/contract/library.cpp for a consumer example.

TESTING

Run make check for integration, regression, contract and interoperability
tests. This requires Python 3.9+ and the Git object for 9ab539f. Clang
and its LLVM tools are used by make coverage, make coverage-reference,
make check-sanitize (ASan and UBSan) and make check-tsan (ThreadSanitizer).
Run make benchmark on macOS to compare optimized builds against the
C++14 revision 855cd22. Run make benchmark-matrix for both controls
and all three paired comparisons. Results are saved under build/bench.

See docs/architecture/README.md for module boundaries,
docs/behavior/README.md for the behavior matrix and
docs/testing/README.md for test commands and results. The migration
protocol and results are in docs/testing/cpp23/README.md.

Options have the following meanings:

-Dunix   = select Unix or Linux target in zpaq and libzpaq. The default is
           Windows. Most Linux compilers automatically define unix.
-DDEBUG  = turn on run time checks.
-DNOJIT  = turn off run time optimization of ZPAQL to 32 or 64 bit x86
           in libzpaq. Use this for a non-x86 processor, or old
           processors not supporting SSE2 (mostly before 2001).
-pthread = link to pthread library (required in unix/Linux).

General options:

-O3 or /O2   = optimize for speed.
/EHsc        = enable C++ exception handling (VC++).
-s           = strip debugging symbols. (Some compilers ignore this).
-m32 or -m64 = select a 32 or 64 bit executable.
-msse2       = assume x86 SSE2 support (minimum level without -DNOJIT).
-static      = use this if you plan to run the program on a different
               machine than you compiled it on. Makes the executable bigger.
