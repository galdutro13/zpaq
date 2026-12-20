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

## HCOMP and PCOMP

`VmFrame` passes the integer registers, the flag, the output span and the
visible program counter to the generated leaf. M, H and R are separate
arguments. The status returned to C++ is zero on HALT. On a full OUT it
is the word offset of a continuation in the same image. The dispatcher
commits the entire frame and advances PC past OUT before invoking the
writer. A throwing writer escapes immediately. A successful flush resumes
at that continuation with the output position reset. PCOMP processes the
end marker before the final flush, even when there are no data bytes.

The dispatcher uses `rcode_size` to distinguish positive image sizes, zero
for an unbound image, -1 for a permanent fallback and smaller values for
a finite interpreted prefix. Promotion starts at the next input symbol
and keeps pending output, tables, registers and read cursors. It neither
restarts a block nor changes how many bytes a partial read may consume.
The frame length in an unmodeled stream is only a scheduling hint.
Direct calls to an initialized VM are eligible immediately. The predictor
and the postprocessor may defer compilation to avoid paying the first
publication cost on tiny segments.

## VM control flow

`flow.hpp` builds a graph indexed by byte position. Every reachable
position enters the work queue once. A jump may start at the second or
third byte of another instruction. Block layout is independent of byte
offsets, so emission checks the fallthrough edge after every block.
Uses and definitions include the address registers. The two byte-memory
operands may alias. OUT, HALT and the explicit ERROR instruction expose
the VM state. ERROR uses a distinct return status and the ordinary C++
error path after committing PC. No generated code unwinds.

The graph accepts lengths up to the 16-bit field limit. Individual images
have a separate budget of 65,536 machine words and labels. The offset for an
OUT continuation fits a 16-bit instruction index. Range checks, reserved
opcodes, truncated operands and a missing fallthrough destination can
decline translation. All are detected before publishing an entry point.
Unreachable bytes do not require a valid decoding. The old linear translator
remains callable by tests for comparisons on its original input domain.

## COMP

`ModelPlan` scans the component bytes, including their count and trailing
zero, without allocating component tables. It checks each dependency,
index width and counter parameter. The table footprint counts array payload
only. CM, MATCH index and MIX context masks accept up to 32 bits. ICM and
ISSE row addressing uses at most 26 size bits, SSE at most 27 and the MATCH
ring at most 30. Unsupported native dimensions leave the existing library
responsible for validation, allocation and interpretation. Header-only tests
of large dimensions do not establish that an allocation can succeed.

The emitted entries use x0 through x7 for arguments. Input and output
addresses come from the active predictor. The image contains indexes and
other header constants only. Prediction produces the next probability.
Training updates the component tables. The host then advances c8 and hmap4
and calls HCOMP at each byte boundary. Within an active COMP image
`pcode_size` denotes the update entry's byte offset. The prediction entry
is at zero. `ZPAQ_A64_TRAIN_IMM` selects the experimental immediate counter
limit for CM and SSE. The default reads the component's limit.

### MIX selection

The scalar path is always available. NEON shifts signed 32-bit weights
before the dot product, accumulates in four lanes, and rounds each signed
training product before accumulation and clipping. A row may have any
width from 1 to 254. With at least eight index bits and an unmasked byte
prefix, successive bits within a byte select different rows. These models
use NEON from width four. A fixed row has a tighter dependency between
training and the next prediction. For other masks and smaller context
tables the vector threshold is 16. Widths from 24 use two accumulators.

For a two- or three-item remainder on full-prefix models, the training
kernel preloads the last four items before writing any weight. Each shared
lane is recomputed from its original value and written identically. No
load or store reaches beyond the row. The other remainders use scalar
operations. The CSSC scalar clamp remains an independent experiment.
Even when requested, it requires a positive runtime capability check.

For the isolated experiments, select one of `ZPAQ_A64_MIX_SCALAR`,
`ZPAQ_A64_MIX_NEON` and `ZPAQ_A64_MIX_DUAL` to override automatic selection.
`ZPAQ_A64_MIX_OVERLAP` requests the overlapping tail in fixed modes.
`ZPAQ_A64_MIX_CSSC` requests the optional scalar instructions and
`ZPAQ_A64_NO_CSSC` tests the runtime path for a system without them.

## SSA lowering

`ssa.hpp` represents each block's five incoming registers as parameters.
Predecessor edges supply their outgoing SSA names. A worklist widens the
known constants and possible one bits at joins. Liveness starts from
observable effects, including all registers at HALT, ERROR and OUT. Reads
of M, H and R never move across writes. Addresses use only facts proved
for *every* incoming path. The branch pass requires a single local producer
of F, sole use by the adjacent branch and no outgoing use on either path.

A per-block linear scan ties read-modify-write operands, coalesces a dying
copy source and emits parallel moves to agree on the state at edges.
`lower.inc` restores the stack before any edge. Its parallel moves and
spill transfers preserve NZCV. The five register budget normally needs
no stack. Smaller budgets use one stable slot per logical register.
Runs only combine adjacent increments or adjacent decrements in the same
block. Even an incoming edge from an overlapping instruction ends a run.
The fallthrough successor belongs to the final source instruction.

`ZPAQ_A64_VM_PASSES=-1` selects the direct graph compiler. A nonnegative
mask forces SSA. The bits select constants (1), proved address masks (2),
dead definitions (4), copy coalescing (8), CMP and conditional branch (16),
direct loads (32) and runs (64). `ZPAQ_A64_VM_REGISTERS=1..5` varies pressure.
All policies use direct generation beyond 8192 reachable instructions or
when SSA exceeds the image size limit. The default `-2` avoids SSA analysis
below 32 instructions. It selects SSA for multiple branch fusions, long runs
or substantial context programs. The small LZ77 program with a single
fusion keeps the direct emitter.

## Process cache

`cache.hpp` uses a power-of-two index at no more than half occupancy.
A hit requires exact equality of both byte sequences, their lengths, the
entry kind, VM dimensions, emitter and ABI versions, selected instructions,
register budget and fusion options. The ordinary predictor serves both
directions and its COMP bytes include the dimensions of every component.
It never depends on a particular HCOMP program. Standalone VM entries use
only their own bytecode and memory dimensions.

The cache lock covers lookup, compilation and installation. All allocation
for a retained key is complete before publication. A failed compilation
can be retried by a different client. Only installed immutable images are
shared. The interpreter runs after a refusal. A client with an active
binding needs no further cache lookup in a bit or byte loop.

The maximums are 2048 entries, 8 MiB of executable memory including alignment,
and separately 8 MiB of copied key bytes plus bounded index overhead. At a
limit the process can keep using earlier entries. There is no eviction.
The global instances of the index and arena live through static destruction.
Each record owns both byte sequences. Local test instances use ordinary RAII.
`ZPAQ_A64_UNCACHED` selects the diagnostic direct publication path.
`ZPAQ_A64_TRACE` adds `@@cache` lines with entry kind, failure reason and
lock wait, generation and installation durations in nanoseconds.

## Arithmetic byte entries

`ZPAQ_A64_FUSION` is an experimental bitmask (1 encode, 2 decode).
`ZPAQ_A64_EAGER` emits both entries on the first eligible symbol even if
only one is needed. The normal policy requests one direction at a time.
The cache includes this choice. Its key also contains the encoder training
mask `ZPAQ_A64_EARLY` (1 ICM, 2 ISSE). An encoder knows the bit before
prediction. An early component computes its probability using its old
weights and state, then updates its private tables. Later components
consume the stored prediction. No component uses another's mutable tables.
A decoder always predicts, determines the bit from the coded interval,
and only then trains.

A byte image starts with three branch slots. Prediction enters at 0.
Encoding can enter at byte offset 4 and decoding at 8. The aligned update
offset stored in `pcode_size` now carries two availability bits in the
low positions. Bit 30 on a positive value records a declined extension.
Only the masked offset is used to call the generic training function.

An exact `StringBuffer` with room for 32 additional bytes cannot allocate,
exceed its output limit or invoke user code in the eight-bit loop. All
other writers retain their original per-bit calls. Decoding checks for
at least 32 buffered bytes on an exact `Decoder`. Each bit can consume
at most four bytes of renormalization. Only actual bytes are committed.
The remaining input, segment sentinel, refills, HCOMP, and exceptions
are handled in C++. A corrupt interval saves the partially consumed byte
and the prediction made just before the failing bit.

The defaults enable the interval branch (`ZPAQ_A64_DEC_BRANCH=1`) and
the two-component nibble loop (`ZPAQ_A64_DUO=1`). Its exact guard requires
CSSC and the model ICM followed by ISSE referencing component zero. Each
nibble performs both row lookups once. Its error exit restores the partial
prefix. C++ reconstructs the history index from that prefix before raising
the same error as the scalar decoder. The optional general-history
experiments (`ZPAQ_A64_HISTORY`, bit 0 packed lookup, bit 1 register
forwarding) default to zero.

## Buffered PCOMP and stored frames

`ZPAQ_A64_NO_BATCH` switches off multi-symbol PCOMP. Normal postprocessor
entries have a separate cache key and ABI version. After the first byte,
HALT can consume another byte from the same bounded input span without
returning to the host. All other VM registers persist. No batch crosses a
refill, a frame header, the caller's requested length or a segment marker.

The cursor lives in x17 and the number of following bytes in w16. Plans
that use these registers for spills save the cursor in the frame at each
iteration instead. A full OUT, an explicit VM error and the final HALT
return the exact remaining count. C++ advances the decoder by the change
in that count *before* calling the writer. Subsequent OUTs on the same
input advance it by zero. The end marker still takes its own scalar call.

The independent `ZPAQ_NATIVE_A64` path can bypass the 16 KiB input stage
and a 64 KiB unmodeled output frame. It checks for distinct, exact
`StringBuffer` objects, a disabled verification pass and preallocated
space before writing a frame directly. A capacity or output-limit boundary
retains all four header writes, the pending frame and the full logical
read containing the next symbol. In the opposite direction only an
immediately flushable 16 KiB chunk can bypass staging. When the exact
output buffer throws, its pending bytes are copied back before propagating
the exception. SHA1 observes the same bytes in the same order. `ZPAQ_A64_NO_STORE` disables these paths.

## Stream-size policy

`ZPAQ_A64_POLICY` selects one of the following configurations.

| Value | Behavior |
| --- | --- |
| 0 | Interpreter throughout with no code publication |
| 1 | Direct VM translation and the compact predictor |
| 2 | Immediate optimized translation with byte entries on compatible I/O |
| 3 | Adaptive dispatch for the approved families (default) |
| 4 | Fixed warm-up of the earlier arm64 backend |

The public predictor, an isolated VM and an arithmetic stream do not have
the same information. Only a codec can estimate the remaining amount of
input. The adaptive policy uses the actual in-memory source bounds, the
preprocessor's current position, a declared unmodeled frame length or the
bytes already buffered. For modeled decoding a bounded numeric size in the
first comment can refine that estimate. No hint changes a frame limit, an
allocation, a loop bound on decoded data, a checksum or an input cursor.

`policy.hpp` estimates work in complete symbols. A cold binding includes
the one-time system frameworks and MAP_JIT setup. A warm cache miss pays
for compilation and installation. A hit needs a lookup and transition.
Each candidate must save strictly more than its setup cost over the
estimated remaining work. If both qualify the larger net saving wins.
A direct image can later upgrade at a byte boundary. Only the extra
savings of the fused loop count toward that decision. Bit 29 of
`pcode_size` marks an intentionally compact entry. Bit 30 records a
failed extension. Both are removed before calling the update function.

Per-worker history stores one bounded, exact byte string for each
direction and VM use. The second matching span predicts eight spans,
the third and subsequent spans predict sixteen. An unseen shape, a
different direction or an oversized key receives no reuse multiplier.
This is an estimate, independent of the executable cache. No clocks
or locks are added to the per-bit hot path. With no size estimate the
codec waits for a complete observed prefix. A rejected publication
falls back once and retains the trained state.

In repeated short streams the delayed encoder lost time for long
context programs and larger component sets. These families retain
the earlier immediate path. `ZPAQ_A64_SCHEDULE_ALL` enables the wider
experiment. A compilation policy is a scheduling hint only. It cannot
override a rejected model or a platform refusal.

### Direct storage and checksums

`ZPAQ_NATIVE_A64` enables two independent changes. With hardware SHA-1
available on Apple Silicon, complete blocks go through the existing arm64
operation in batches. Partial blocks and padding use the same byte routine.
Define `ZPAQ_A64_NO_DIGEST_BATCH` to isolate this change.

The decoder can finish a pass-through segment by copying validated spans
from its read-ahead buffer and the remaining input to a distinct, exact
`StringBuffer` output. This requires an unlimited request, no pending bytes,
no output digest and no PCOMP. The preflight checks every length up to the
zero trailer, checks output limits, and attempts to allocate the same final
capacity as the ordinary flush sequence. On refusal it leaves all cursors
unchanged. On success it replays the final reader refill, including bytes
of the following segment. Define `ZPAQ_A64_NO_FORWARD` to force the ordinary
loop. Subclasses continue to receive their virtual calls in order.

### Suffix index for LZ77

`ZPAQ_A64_NO_SUFFIX` disables both native index strategies.
`ZPAQ_A64_NO_PREFIX` disables only the sparse strategy. Neither strategy
changes the method string, search distance or match scoring.

* For lookahead of zero or one, a successful internal sort can use a
  complete inverse index and a bitmap of positions reached so far. The
  bitmap uses scratch space reserved for the original partial inverse.
  Consume set bits from nearest to farthest in each direction and count
  every skipped position toward the search limit. For a gap of at least
  512 source bytes, walk the bounded neighborhood directly. Resume
  updates when the next query is closer. The inverse shares
  the same allocation if possible. Otherwise at most 16 MiB is allocated
  per active block. On allocation failure, for an externally supplied
  array, or beyond 4 MiB, use the original partial inverse.
* A two-byte index can replace the full sort when the hard constraints
  in `prefix.hpp` hold. Short samples avoid unnecessary indexing.
  The full build checks group sizes. A match filter can trigger an extra
  search on a collision. It never creates a match itself. Bound the cost
  of resolving ties by declining runs of 64 consecutive filter hits.
  A refusal after a tentative build restores the scratch area.
  The explicit window check also preserves an unsearched lookahead
  at each partial-inverse boundary.

### Instruction cursor during interpretation

`ZPAQ_NATIVE_A64` keeps the instruction index in a local variable inside the
run-to-HALT loop, including interpreted prefixes before JIT publication.
The VM exposes the current PC before each OUT, ERROR, failed long jump and
HALT. A returning writer may change it. The single-instruction path keeps a
reference to the object field and the original switch. Define
`ZPAQ_A64_NO_LOCAL_PC` to isolate the previous behavior. This change belongs
to the library in variants C and D. Measurements against A retain the
untouched interpreter of the frozen baseline.

After building the four variants, `python3 tests/aarch64/interpreter.py BUILD B C D`
links the same observer against each static library, including A. It compares
the dumps of all registers, data memories, observable callbacks and pending
output byte for byte. These tests use private state only in test code.

The loop may execute consecutive operations in one dispatch. This
includes loading from R or D before an immediate test and optional JF. A
shift from C may be stored back to C. A byte copy may increment both
cursors. Lookahead uses fall-through only. Jumps still enter individual
instructions and single steps never fuse. Use `ZPAQ_A64_NO_JOIN` for a
control.

## Exact lazy2 code generation

The automatic, batched PCOMP compiler has one extra lowering for the
302-byte lazy2 program emitted by `makeConfig` with no extra offset bits
and no E8E9 filter. Selection compares the entire code string. Other
programs and forced compiler passes continue through the general VM.
`ZPAQ_A64_NO_LAZY` disables the specialization.

`lazy.hpp` emits the state machine for the actual ring width. C holds the
pending bits, D their count, and R1 selects length, offset or literal
processing. R2 through R4 retain the length, offset width and ring cursor.
The live match state in R6/R7 is preserved. The emitter also handles
malformed bitstreams. EOS, both OUTs and HALT expose exactly the original
registers and PC. The code reads only the supplied input span. An OUT that
fills the buffer is always scalar, with the regular continuation protocol.

Literal vectors require a valid bit count, sufficient visible input, a
valid carry and room for an interior group of 16. Match copies can use
16 or four bytes, with independent source and destination ring checks.
A group may depend on bytes written by prior groups but cannot depend
on a write within itself. Use scalar steps on overlap or at the edges.

Admission prices input and estimated expansion separately. A decimal
size in an already buffered segment comment is an optional, untrusted
estimate. It is capped and discounted on partial requests. It cannot set
a byte count for reading, writing or allocating. Initial cost differs
between B and D because C and D have the cheaper interpreter loop.
`tests/aarch64/lazy.cpp` checks mutations of every signature byte, ring
wrap, input guard pages, arbitrary VM states, ABI preservation, suspended
and failing writes, checksums and misleading comments.

### Reading single-part archives

With `ZPAQ_NATIVE_A64`, the CLI reuses the handle opened to check the
length of a single regular file. It obtains that length with `fstat`
before any data read. The decoder provides a 64 KiB buffer, so the CLI
requests unbuffered stdio on this handle. Every indexed worker still
opens its own file. The password and salt checks, independent cursors,
multi-part probe and the length observed at open are preserved. Set
`ZPAQ_A64_NO_SINGLE_FILE` to isolate the earlier path. The additional
`reads` test checks EOF, independent readers and a length change
between opens.

### Packing CLI fragments

The native reader keeps one window per producer. The fragment stays
valid through deduplication, hashing and append. A refill moves only
an unfinished fragment, and a file boundary resets both cursors. The
last NEON lane carries the rolling hash into the next four bytes. At
a possible cut the scalar replay starts with the previous hash and
prediction table. `ZPAQ_A64_NO_SCAN` restores the scalar reader.

For the fixed level-1 presets, matches with enough remaining lookahead
can update all intervening hash entries without another bounds test per
byte. A six-byte preset with eight matching tags can visit the entire
row in XOR order. `ZPAQ_A64_NO_MATCH_INSERT` and `ZPAQ_A64_NO_FULL_ROW`
isolate these loops. For the small index segments emitted by the CLI,
the five-byte preset can map its 20-bit keys onto at most one row per
input byte, with the original collision and tie rules. This last
specialization is limited to 1,024 input bytes and can be disabled with
`ZPAQ_A64_NO_SHORT_INDEX`. The LZ optimizations also apply to identical
library calls.

With both engines and the adaptive policy, the existing writer can
perform the normal host checks and reserve the shared JIT arena while
the first large modeled block is being prepared. This changes neither
the number of workers nor code publication. The model selection still
belongs to `compressBlock`. Use `ZPAQ_A64_NO_PREPARE` to disable the hint.

### Reading complete indexed CLI blocks

With `ZPAQ_NATIVE_A64`, the CLI can consume the last required fragment
of a complete, unencrypted indexed block using private knowledge of its
output buffer and byte limit. Neither the public incremental API nor
streaming extraction takes this route. All fragment checks remain in
the ordinary CLI code, before any extracted file is written.

* For the exact lazy2 program with no extra offset bits, check the model,
  window, full program, frame sizes and trailer. Compact the compressed
  bytes into one temporary buffer of at most 16 MiB plus eight bytes.
  A reference must point into already produced data. Commit only after
  checking all lengths, residual bits and expected output size. If the
  ordinary decoder would have finished at a full 16 KiB request, report
  the same visible prefix. A rejected attempt restores the underlying
  file position and leaves the decoder refill intact.
* For the matching BWT program, the ordinary arithmetic decoder still
  reads every symbol. After a complete first request and an exact EOS,
  the CLI can invert the column using the VM's scratch words. For at
  least 512 KiB, an optional pair histogram lets each dependent lookup
  recover two bytes. Check the sentinel, primary row, window bounds
  and cycle length. If inversion fails, restore the scratch words before running the normal EOS.
* `ZPAQ_A64_NO_INDEXED` disables the entire CLI route.
  `ZPAQ_A64_NO_INDEXED_LZ` and `ZPAQ_A64_NO_INDEXED_BWT` isolate each
  transform. A trace build reports `@@indexed` and `@@indexed-bwt`
  separately from calls to generated code.

## Which engine handles each symbol

`ZPAQ_JIT_A64` and `ZPAQ_NATIVE_A64` are independent options. A
standard build keeps the original policy. A benchmark that changes
both includes improvements in C++, even for a block with no model
and no executable code. The following table separates the routes.

| Route | Minimum selection | How to identify it |
| --- | --- | --- |
| Fused byte with ICM followed by ISSE | JIT, eligible shape, CSSC | The specialized entry owns the eight bits. Only the two recognized HCOMP programs can also update the VM in that entry. |
| General fused byte | JIT, eligible model and bounded I/O | Row pointers can live across each nibble. A partial decoder failure records the exact prefix, range, cursor and prediction before training. |
| Ahead-of-time context calculation within the encoder | JIT, eligible private input, verified HCOMP, bounded output | Only prefetch instructions use the following context. Normal prediction sees the current one. |
| Stored segment through `decompress` | Native, complete block and two distinct exact StringBuffers | `StoredBlock::parse` validates the layout. `reserveOutput` plans the capacity before writing. The ordinary segment decoder handles refusals. |
| Deferred literals before lazy2 publication | Both switches, adaptive PCOMP, exact lazy2 code | `P_literals` counts C++ symbols. An opening long run may defer compilation without charging those transfers. |
| Deferred lazy2 offsets | Both switches, adaptive PCOMP, exact lazy2 code and no visible output flush | `P_offsets` counts each complete or pending input symbol handled by C++. |
| Modeled postprocessing | Both switches, adaptive PCOMP with a bound image | `P_native_steps` counts verified single-symbol C++ steps. A flush, callback or EOF returns to the original VM path. |

An unmodeled frame can span several CLI reads. Count up to four requests
when estimating the first slice of a cold lazy2 frame. The
`@@partial` trace records each adjustment. A leading literal prefix can
also reduce warm-up costs on a complete stream, marked by `@@openlit`.
Neither hint changes the read limit or the conditions for an output callback.

History and probability hints have no effect on the choice of a row,
the replacement policy, the arithmetic interval or table updates. They
use addresses within the validated table dimensions. The emitter
checks the CPU feature before using the extra integer clamp
instructions. All three probes in the history lookup respect
the interpreter's ties.

The two modeled postprocessors are identified by their entire byte
strings in `modeled.hpp`. The inverse transform only accumulates input
bytes here. Its final traversal remains a VM operation. The LZ case
handles commands, offsets and pending output inside the ring. Wide
copies are confined to nonoverlapping regions. A match may otherwise
read bytes written earlier in the same match.

The internal LZ suffix index also supports early termination on a
provable tie. With lookahead one the largest positive score at length
L is 5L − 8. A mismatch at zero-based offset (best + 8) / 5 therefore
precludes a strict improvement along the same monotone scan. The code
checks bounds before probing. A dense scan of more than 512 KiB may
prefetch the suffix and bitmap for the position 16 bytes ahead.
Activation and tie breaking still occur in source order.

See [the test guide](../../../tests/aarch64/README.md) for the
individual switches, forced paths and observer programs. Keep all
trace switches out of the timed executables.
