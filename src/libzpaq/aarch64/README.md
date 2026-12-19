# AArch64 JIT internals

This backend is opt-in for the macOS arm64 ABI. Build and measurement
instructions are in [the tests](../../../tests/aarch64/README.md).
`ZPAQ_JIT_A64` selects it while `NOJIT` continues to suppress x86 code.
The default build and the public class layouts stay unchanged.

## Machine code and publication

`assembler.hpp` checks registers, immediate fields, scaled addresses, buffer
limits, labels and branch displacements before publishing any instruction.
`stencils.py` builds `generated.hpp` from `stencils.a64` with Clang offline.
Regenerate it when changing a fragment, and run `make check-jit-a64`. The
JIT uses no assembler subprocesses or writable disk cache at runtime.

The backend follows [Apple's JIT guidance](https://developer.apple.com/documentation/apple-silicon/porting-just-in-time-compilers-to-apple-silicon)
and the [Apple arm64 calling convention](https://developer.apple.com/documentation/xcode/writing-arm64-code-for-apple-platforms).
It supports a main executable linked with the library at build time on
macOS 11.4 or later. Its sole registered write callback is in `jit.cpp`.
Host processes with a competing list, late callback freezing, or runtime
loading of this backend are unsupported. A failed policy check, denied
mapping or exhausted arena leaves the interpreter available. A hardened
host needs its own authorization for JIT. The library never modifies the
host's entitlements or freezes the host callback list.

The process arena is bounded at 8 MiB. Only a complete, validated image may
be passed to the internal publisher. Writes are serialized and append-only.
The write callback accepts only the currently pending thread-local request,
checks its bounds, and returns normally. It makes no calls to application
code. After the callback restores execution on the publishing thread, the
host invalidates the instruction cache for the new range. Only then can an
entry be returned to a caller. On failure, no entry or cursor advance is
exposed. Images use offsets and function arguments rather than storing live
pointers into application objects.

Generated leaves do not use x18 or unwind through host callbacks. Host
sanitizers instrument C++ paths. The Apple callback list must remain a
two-pointer Mach-O record, so its declaration excludes AddressSanitizer
global padding. The indirect call shim alone disables Clang's function
metadata check because the generated code has no Clang type prefix.
Machine instructions emitted at runtime are verified by differential tests.
