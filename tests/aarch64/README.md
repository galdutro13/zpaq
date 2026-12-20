# Reproducing the arm64 experiments

Use a native arm64 process on macOS with Apple Clang, Git history containing
`291bc0c6ca21e20724a1f00fb15e98d14c4bee7a` and `9ab539f`, and Python 3.12+
with its standard library. Run from the repository root. Keep the machine
on AC power for the release matrix. Keep compilers and other measurements
idle during timing. Separate diagnostic runs can declare a fixed source with
`--power battery`. They must restart the complete comparison, including the
control. The audit rejects mixed power sources and excludes these diagnostic
runs from `--main`.

## Correctness

```sh
make CXX=clang++ check
make CXX=clang++ check-jit-a64 A64_JIT=0 A64_NATIVE=0
make CXX=clang++ check-jit-a64 A64_JIT=1 A64_NATIVE=1
```

`jit-a64` and `check-jit-a64` keep build products in separate directories
under `build/jit-a64/local/`. The two selectors enable the AArch64 JIT and
native optimizations independently. `NOJIT` suppresses the historical x86
backend in all arm64 builds. Private fields are accessed solely by test
observers using `-fno-access-control`. The original public header is also
compiled and linked against the library by `check-api`.

`reference.cpp` compares single steps, `run0` and normal dispatch. Its
repeated swaps include the case where two B/A swaps must output 42.
`bytes.cpp` compares individual scalar predictions and updates against the
byte codec at each byte boundary through end of stream. It compares live
state including VM arrays, output, range, buffered input, adaptive tables,
and all intermediate predictions. The seed is 715.

## Paired measurements

Choose an unused directory per build or run. `build.py` exports Git commits,
so record your work on a local branch first. A always comes from the original
commit. B enables JIT, C enables native changes, D enables both. The latter
three use the same commit by default. The same benchmark driver is used for
all four variants. Build logs and JSON manifests record commands and hashes.

```sh
t=tests/aarch64
w=build/jit-a64/reproduce
python3 "$t/build.py" "$w/bin" A B C D
python3 "$t/cross.py" "$w/bin" B C D --cli --lib
python3 "$t/campaign.py" "$w/bin" "$w/AA" --series control
python3 "$t/summarize.py" "$w/AA" --calibrate
for pair in AD AB AC CD BD; do
  python3 "$t/campaign.py" "$w/bin" "$w/$pair" \
    --reference "${pair%?}" --candidate "${pair#?}" || exit 1
  python3 "$t/summarize.py" "$w/$pair" --main || exit 1
done
```

`frozen.json` pins both the generated inputs and the byte-identical archives
for 36 level, corpus and interface combinations. The source corpus is the
ordered concatenation of 63 files from A. All decompressions use streams
from A. The CLI includes startup, disk I/O and the full archival operation.
Library timing includes the complete call to `compressBlock` or `decompress`,
with the source ready in memory. The process starts afresh for each sample.
Only level 0 in the library averages 16 calls with new state. Output bytes,
metadata and exit status are checked outside the timed operation.

Each cell runs its control and two comparisons together, in order. A
separate probe before and after every series records the power source,
load and competing compiler or benchmark process names. Long series also
sample between pairs, at most once per 200 ms. These probes are outside
the measurement clock. A competing process discards the entire attempt
for that cell, including its control. The program keeps the raw attempt
under `interrupted/` and tries the cell again for up to five minutes.
Power changes and output mismatches end the campaign. The detector is
sampled and cannot exclude all interference between probes.

Each series begins with a discarded BA pair (pair 0, still logged), then alternates AB and BA over eight
CLI or 21 library pairs. The CSV columns A and B denote left and right roles
within each contrast. The binary column identifies the actual variant. Wall
time is monotonic, RSS is the process high-water mark in bytes on Darwin,
and CPU time sums user and system. Rates use original input bytes. Reports
use paired ratios and unrounded values for decisions.

A cell passes only when **both** series have median speedup of at least 5,
at least 7/8 or 19/21 individual ratios of at least 5, and median time
reduction strictly greater than the control median absolute percentage
change. Each operation and level must pass for all three corpora in both
interfaces. Missing observations, wrong order, identical executables in a
contrast, or altered conditions invalidate the comparison. Keep rejected
runs for diagnosis. Repeat the entire affected comparison in a new directory.

For exploratory work, use `--scope`, `--ops`, `--kinds`, `--levels` and
`--nbytes`. Omit `--main` when summarizing subsets. Reduced repetition
counts are for triage only. They cannot establish the performance target.

### Routes, instrumentation and release audit

Generate diagnostic copies in the same directory as the four release
images. The separate names prevent timing a trace build. Each trace
records expanded block methods and contains the verification data used
to check aliases and count interpreted, compiled and specialized work.

```sh
python3 "$t/diagnostic.py" "$w/bin" A B C D
for v in A B C D; do
  python3 "$t/trace.py" "$w/bin" "Trace$v" "$w/routes/$v" --levels 0 1 2 3 4 5 6 7 8 9 || exit 1
done
python3 "$t/routes.py" "$w/routes"
python3 "$t/wire.py" "$w/bin" "$w/wire-all" B C D --levels 0 1 2 3 4 5 6 7 8 9
```

On the Apple M5 used for the release experiment, recheck the five
comparisons directly from their raw CSVs. The independent audit uses
rational arithmetic, the paired order, the measured build hashes and
the generated input manifest. The report also checks that binaries,
measurement scripts and system settings agree across all comparisons
and that the series do not overlap.

```sh
python3 "$t/audit_matrix.py" "$w/AD" "$w/AB" "$w/AC" "$w/CD" "$w/BD" \
  --build "$w/bin" --out "$w/audit.json"
python3 "$t/matrix_report.py" "$w/AD" "$w/AB" "$w/AC" "$w/CD" "$w/BD" \
  --build "$w/bin" --out "$w/report"
```

For an offline review of a previously archived campaign, verify the
archive checksum first. Use the exact source revision and the five
folders containing the raw observations. Replace the --build option and
its argument in matrix_report.py with --from-archive. Select a separate
--out directory. This mode recomputes the tables and checks the Git
revision identifiers, scripts, manifests and measurements. It cannot
check the original executables. Use --build for a new release run.

Run instrumented targets in a separate source tree with no performance
measurements in progress. Use the same defines on every submake.

```sh
for target in coverage check-sanitize check-tsan; do
  make -j4 CXX=clang++ CPPFLAGS="-DZPAQ_JIT_A64 -DZPAQ_NATIVE_A64" "$target" || exit 1
done
```

Coverage includes the observer executables, applies the project thresholds
to the arm64 source directory as well as to the entire library and checks
host C++ code. Runtime-generated instructions require separate state and ABI
comparisons. Additional history seeds 715 and 737 exercise models with
nonconsecutive inputs, collisions and deliberately corrupted prefixes.

### CLI extraction in 16 KiB slices

The first request to an unmodeled lazy2 postprocessor may defer
publication. Later slices of the same short frame must not by themselves
trigger a cold compilation near the end of that frame. See the cases
in `deferred.cpp`, including the cold start, warmed cache, output failures
and per-call VM state. Make sure to keep the public read limit independent
of the scheduling hint.

With the release builds above and a separate TraceD, run the CLI regression
from the repository root. The script builds no executables during timing.

```sh
python3 "$t/build.py" "$w/bin" D --revision cb36d6ba7295213abfba178634d6e833f3b71d59 --name V13
python3 "$t/build.py" "$w/bin" D --revision d5c3d23c48b0e97000cd8727028d43c60eb2668f --name V14Stream
python3 "$t/partial_regression.py" "$w/bin" "$w/partial" --trace TraceD --indexed
```

With the current native CLI, `--indexed` requires the exact lazy2 path
and checks the encoded, expected and visible byte counts. Omit the
option to test earlier releases or the ordinary sliced decoder. The
launch, archive and timing checks apply in either case.

The native observer `a64-indexed` compares complete indexed blocks with
the ordinary 16 KiB requests. It checks short refills, seeking after
a failed speculative read, noncanonical inputs, literal and overlap
cases, progress at request boundaries and inverse BWT columns.
`a64-fragment_input` compares each fragment, split and prediction count
against a scalar scan across short and long files and window boundaries.

For levels 1 and 2, the script verifies each deterministic archive, the
restored bytes, timestamp and mode on 128 KiB of records and 4 MiB of
mixed input. It checks that TraceD is built from the candidate source
tree and uses the same toolchain. All runs use seed 715 and one thread.
It runs two independent comparisons with ARM-13 on the small input. It
also measures the change since ARM-14.12 and checks that improvements over
ARM-13 persist on mixed input. Each run has its own paired control. A
confirmed regression fails the check. An inconclusive comparison remains
open and cannot establish a gain. These are independent experiments
outside the main matrices.

### SSA experiments

`ssa.cpp` includes a mid-run entry regression, all six repeated swaps,
live flags, alternative jump entries, continuations, all individual passes,
each pass disabled, and combinations under register pressure. For the
diagnostic VM and COMP crossover, after `make CXX=clang++ jit-a64` run

```sh
out=build/jit-a64/local/j1-n1
clang++ -I. -Isrc -Dunix -DNOJIT -DZPAQ_JIT_A64 -DZPAQ_NATIVE_A64 \
  -O3 -march=native -std=c++23 -pthread -fno-access-control \
  tests/aarch64/ssa_bench.cpp "$out/libzpaq.a" -o "$out/ssa_bench"
"$out/ssa_bench" > "$out/ssa.csv"
python3 tests/aarch64/ssa_summary.py "$out/ssa.csv" > "$out/ssa_summary.csv"
```

The mask columns describe the active passes. Negative one is the direct
graph emitter. VM time refers to input symbols. COMP time includes
prediction, training and HCOMP per bit. Both sides receive equal bit
streams with separate adaptive state, continuing between pairs. Role order
alternates. The first round of each series warms up. Neither the diagnostic
time nor a ratio of the separate medians decides whole-operation speedup.

### Code cache

With the JIT active the checks include collision, interrupted installation,
1, 4 and 8 workers, entry, code and metadata pressure. Each limit uses
a new process. To repeat the longer stress run after `check-jit-a64`

```sh
build/jit-a64/local/j1-n1/a64-cache stress 90
```

To isolate the repeated binding cost, build the same revision with JIT
enabled once with `-DZPAQ_A64_UNCACHED` and once without it, applying each
configuration to both library and `cache.cpp`. Compile the observer as in
the SSA example. Pass the uncached and cached observers, in that order,
to `python3 tests/aarch64/cache_bench.py`. Its stdout is the raw CSV.
The two halves of the predictor and context binding are separate lookups.
Each worker measures its own time. The diagnostic reports the slowest
worker per phase. Use `campaign.py --scope lib --batch 8` separately
to measure end-to-end reuse. For multiple blocks, use a 4 MiB CLI case
with `--levels 1 --methods 10 --kinds mixed --nbytes 4194304`. These
diagnostics are separate from the 72-cell comparison.

### Arithmetic byte loops

`make check-jit-a64` runs `bytes.cpp` twice. The second pass preallocates
the output and appends 32 bytes of input lookahead. The diagnostic variant
with both byte directions enabled can thus exercise every one of the
73,728 byte boundaries in generated code. `codec.cpp` checks callback
observability, limits, refill failures, a corrupted second bit following
four renormalizations, stack and callee-saved registers, and a model that
requires falling back to the ordinary native predictor.

For separate arithmetic costs, compile `codec_bench.cpp` like the SSA
observer with flags matching its linked library. Its CSV contains each
first byte, the subsequent nanoseconds per input byte, and the installed
entry mask. The encoder and decoder use the same process. For cold
decoder-only cost, use a diagnostic extraction of a previously generated
archive. The traces record the image size, installation and hits.

To compare the four ICM/ISSE training orders, build the library with
`ZPAQ_A64_EARLY` set to 0, 1, 2 or 3 and `ZPAQ_A64_DUO=0`. The latter
isolates the general model. Vary `ZPAQ_A64_FUSION` independently over the
same range (no fusion, encode, decode or both). Use matching definitions
for the benchmark and add `ZPAQ_A64_EAGER` only for the two-entry control.

### Buffered streams

`batch.cpp` exercises exact and derived buffers, read requests split across
16 and 64 KiB, limits within the four-byte frame header, pending bytes on
failure, coupled reader and writer callbacks, consecutive segments, output
suppression, an interior VM error and the ABI of a resumed batch. Compile
with `ZPAQ_A64_VM_REGISTERS=1` and `ZPAQ_A64_VM_PASSES=127` to test the
spill path. `trace.py` records actual PCOMP entries separately from logical
input symbols, staged bytes and direct transfers. Multiple output flushes
from a single symbol can require more than one native entry.

### Adaptive dispatch

The default tests run `policy.cpp` with a fresh cache and then a full
arena. The observer tests all nine pairs of tiers, including a switch at
the final boundary. It checks the model state, VM memory, arithmetic
interval, cursor and pending output. Compile a separate library and
observer with `ZPAQ_A64_DENY` to run `a64-policy denied`. The same
observer can verify fixed policies compiled with `ZPAQ_A64_POLICY` set
to 0, 1, 2 or 4. Rebuild in separate directories when changing defines.

In a trace build each `@@tier` row reports HCOMP, PCOMP, encode or decode
(H, P, E, D), visible symbols, estimated remaining symbols, cache states
for direct and optimized paths (cold, warm, hit, full as 0 through 3),
tier (0 through 2), minimum profitable count, setup nanoseconds, expected
saving per symbol and expected net saving. The independent `@@bind` rows
include measured cost. For a non-default synthetic validation set, specify
both `--seed` and `--nbytes` to `campaign.py`. The analysis regenerates
and checks each such input. The main comparison still requires seed 715.

### Historical and transform checks

After building the four release variants, run from the repository root with
the same `t` and `w` as above. Use new output directories on each run.

```sh
python3 "$t/wire.py" "$w/bin" "$w/wire" B C D
python3 "$t/lz.py" "$w/bin" "$w/lz" B C D --steps --extended
```

The wire check compiles its own reader with the unmodified header and source
from 9ab539f. It verifies checksums, the bytes of generated single-segment
blocks, the journal tables, dates, permissions and fragment boundaries. It
compares each new archive with A before reusing the historical decode of
the identical bytes. The [ZPAQ 2.06 specification](https://mattmahoney.net/dc/zpaq206.pdf)
uses inconsistent wording for unmodeled frame lengths. Section 4 assembles
each length by multiplying the current value by 256 before adding the next
byte. Both versions implement that algorithm, most significant byte first.
The test includes asymmetric lengths, empty payloads and frame boundaries.

The LZ77 check starts with 171 original input/method combinations. The
extended set adds 288 cases including ties, long matches, suffix and hash
methods, BWT and E8E9. `--steps` builds a separate instrumented transform
using the same variant definitions. It checks the complete search trace
and transformed output against A at different read sizes. None of those
instrumented objects are linked into the timed executables.

Run the multi-file CLI comparison with a new CSV path. It covers initial
creation, a no-op update and an update with changed contents and names.
Each side runs with 1, 4 and 8 threads. The comparison reads every new
archive back, compares the bytes and listing, then checks restored file
contents, timestamps and permissions. The in-process scan observer also
compares every rolling hash, prediction table and first cut at span
boundaries with the scalar recurrence. Define `ZPAQ_A64_NO_SCAN` to
disable this native optimization independently.

```sh
python3 "$t/workloads.py" "$w/bin" "$w/workloads.csv" B C D
```

Allocation and worker error tests use temporary rebuilt objects and leave
the measured binaries intact. Run on the clean builds from `build.py`.
The script refuses opportunistic buffer allocations in the native paths.
It also injects write and compression exceptions, disables the optional
offset array and fails after checking one fragment. The CLI must reproduce
the original retry count, normalized diagnostics, exit status, archive
prefix and output. Set `ZPAQ_A64_NO_FRAME_RESERVE` to compare the encoder
without its allocation plan.

```sh
python3 "$t/faults.py" "$w/bin" "$w/faults" B C D
```

### LZ77

`lz_kernel` checks the order of all eight hash choices, the detection of
the first unequal byte at a protected page boundary, overlapping suffixes
and the gamma table. `lz_bits` builds the private encoder in a test-only
translation unit. It compares packed codes with an independent bit writer
before and after flushing at every pending bit count and every supported
offset width. Both programs run in `check-jit-a64`.

The native controls `ZPAQ_A64_NO_LZ_WORDS`, `ZPAQ_A64_NO_LZ_SPEC`,
`ZPAQ_A64_NO_LZ_PROBE`, `ZPAQ_A64_NO_LZ_PREFETCH`,
`ZPAQ_A64_NO_LZ_BULK` and `ZPAQ_A64_NO_LZ_PACK` disable word matching,
constant parameters, eight-entry selection, hash address prefetching,
bulk literals and short match packing. Selection and prefetching use
the specialized eight-entry search. Rebuild in separate directories and
use the paired protocol for each comparison. The prefetch queue stores
only addresses. It is restarted after long matches and never speculates
on future table contents.

During a run of literals, a separate NEON mask can prove that no tag
matches. The loop still inserts each position, stops at the flush bound
and returns to the full search on the first possible match. The search
observer records those empty steps too. Use `ZPAQ_A64_NO_LZ_RUN` to
disable just the shortcut. The prefetcher requests the line for writing
since every eligible position updates its bucket.

### Suffix neighborhoods

`suffix` checks the permutation and lexical order of complete suffix
arrays. It compares the transform from an internal index, including the
sparse search when admissible, with a caller-supplied array from
divsufsort. The supplied array always uses the original partial inverse.
`prefix` reconstructs neighborhoods on both sides of each query from
that independent order. It checks positions rejected by the filter and
restoration of all scratch words on refusal.

Run the following against a build directory containing A and D. Keep
the two output directories new. The second test injects a failed optional
rank allocation into a private translation unit. No observer or fault
injection appears in the timed binary.

```sh
build/jit-a64/local/j1-n1/a64-suffix --full
python3 tests/aarch64/lz.py "$variants" "$evidence/lz-suffix" D --steps --extended --prefixes
python3 tests/aarch64/suffix_faults.py "$variants" D "$evidence/suffix-faults"
```

The full suffix check includes both sides of the 4 MiB bound. For each
of nine synthetic permutations, an independent scan checks both
directions, early exits, word edges and transitions between dense and
sparse positions. The
`--prefixes` option adds 100 cases near block, window and scoring
boundaries. It retains the original 171 cases and can be combined with
the 288 cases from `--extended`. The fixed seed 132436 at size 131099
exercises a match that fills the output buffer immediately before
a run of literals. A new run must start in the next invocation.

### E8E9 and Burrows-Wheeler preprocessing

The optional E8E9 filter marks 16 possible opcodes per iteration and
rechecks the fourth following byte at each position in descending order.
An earlier replacement in the loop can change that byte. A scalar tail
handles short buffers. Use `ZPAQ_A64_NO_E8E9` to isolate the vector loop.

For BWT without a caller-supplied suffix array, `divbwt` emits bytes
directly. Its work area starts one word after the byte destination,
so the forward conversion reads each word before its storage can be
overwritten. This uses one more scratch word than the original allocation.
Insert the sentinel at the returned primary index, then append the
four-byte little-endian index. An unsuccessful call continues to the
original sorter. Define `ZPAQ_A64_NO_DIVBWT` for the original path.

The `transform` observer compares the E8E9 filter against scalar forward
and inverse operations. It verifies the BWT order independently on small
inputs, uses the original suffix array on longer ones, alternates single
and bulk reads, supplies external arrays and injects allocation failures
into a private translation unit. Explicit methods `x0,4` and `x0,3` isolate
the two transforms in the library. Their speedups apply to those methods.

### Initial SSE probabilities

In native builds the first 32 values of an SSE table depend only on
the initial count. Repeat that 128-byte pattern up to 8 KiB, then
copy complete chunks to the remaining distinct addresses. The number
of contexts is a power of two. Every copy has the same size as its
source and the final table exactly matches the per-word calculation.
This is a native library optimization in C and D. It is independent
of the JIT and of the CPU instruction sets used for vector arithmetic.

The `lattice` observer checks 31 configurations, from a single context
to 16,777,216 words. It changes the entire table between initializations
and checks a second component with a different limit in every case.
Define `ZPAQ_A64_NO_SSE_INIT` to measure the original initialization
without disabling the other native paths.

### Single stored block

For an exact pair of distinct StringBuffers, the public decompress
function can transfer the data of a complete length-framed block directly.
The format check requires the locator, signature, model-free header,
one segment without a postprocessor, bounded lengths, both terminators
and the exact end of the input. It handles either form of the optional
checksum. The original convenience function also consumes that field
without verifying it. The streaming API and CLI verification are separate.

The parser checks the full block before requesting destination capacity.
The reservation simulates the same output chunks as the streaming path.
A failed check or allocation leaves both cursors untouched and uses the
ordinary decoder. Define `ZPAQ_A64_NO_BLOCK` to disable only this path.

The `plain` observer compares a derived buffer with an exact buffer,
including open cursors, initial allocation, output limits, short headers,
unusual frame splits, checksums, truncations and multiple blocks.
`faults.py` also forces speculative allocation failure in the codec.

### Fused ICM and ISSE contexts

For the matched two-component model the emitter can update the two hashes
inside the successful byte entry. This requires FEAT_CSSC, ISSE reading
the first component, at least 512 words in H and an exact byte comparison
with one of two HCOMP programs. They are the 18-byte program in
`x0,3ci1` and the 85-byte program in `x0,2,12,0,7,21,1c0,0,511i2`.
The program identifier distinguishes the images even when COMP alone is
identical. Both admission and compilation compute this identifier from
the same inputs. Pointers and the circular memory mask belong to the
current call. A failed byte never commits the context update.

`ZPAQ_A64_NO_PAIR_HASH` disables both implicit updates. To disable just
one type, use `ZPAQ_A64_NO_LZ_HASH` or `ZPAQ_A64_NO_ORDER`.
`ZPAQ_A64_PAIR_LOOP` selects a compact loop instead of the expanded
byte. `ZPAQ_A64_DUO=0` uses the general byte kernel. These switches
affect the AArch64 backend only.

The `a64-paired` observer checks modified programs of the same length,
mutated guards, small and wrapping memories, the parser's boundary states,
fallback to bit entries within a stream, cache separation and both coding
directions. In tracing builds H_calls includes implicit updates. H_implicit
reports them separately and vm_entries counts actual calls to an executable
VM image.


In the expanded form all eight bits retain the lower and upper
arithmetic range tests. A failed check transfers to a common recovery
fragment. It saves the prediction that just failed, leaves its training
pending and returns the exact prefix and position. Normal execution
commits the predictions at the last bit. This depends on having
independent component tables and no externally visible calls inside a
fused byte.

### Literal runs and offsets before PCOMP code publication

In the adaptive combined build a program can spend its first bytes in
the interpreter. For the exact 302-byte lazy2 signature the decoder can
transfer consecutive literals in C++ while counting down this interval.
It checks the literal state, the length, the residual bits and all three
buffer limits. It stops before a flush or a refill, at the ring boundary
or at the exact byte due for code publication. This shortcut excludes
matches, headers, EOF, a refused JIT and already bound programs. The special
case leaves the interpreter's post-HALT state, including R, B, F and PC.
P_literals counts these bytes separately in diagnostic builds. Define
ZPAQ_A64_NO_LITERALS to measure the previous behavior.

When R1 is 2, a second shortcut handles one offset symbol, also with
the full signature check. It saves pending bits in C and their count
in D. If it can copy the match before the next output flush, it also
commits R6 and R7 before discarding the offset bits. A length of zero
still consumes the offset. If any byte might invoke a writer, the whole
symbol goes through the VM. See the separate P_offsets counter. Define
ZPAQ_A64_NO_OFFSET to disable this shortcut.

During extraction a client may call decompress(n) more than once on
the same frame. The CLI uses slices of 16 KiB. With no cache and an
exact lazy2 program, the first request of 4096 symbols or more can
price up to four slices, bounded by the current frame length. Further
slices of a previously deferred short frame do not count as independent
observations of reuse. The delay still counts actual input symbols.
The estimate never authorizes an access or changes the number requested.
Define ZPAQ_A64_NO_PARTIAL_HINT to disable this rule.

A valid lazy2 stream may begin with a long run of literal bytes. When
the process has no JIT cache, an unbounded request for a whole unmodeled
segment may supply four already buffered bytes. The two literal tag
bits and 12 continuation flags can suggest a run of at least 4096.
That changes only the initial budget. Count 2048 symbols outside literal
batches towards compilation. Even if the prefix is misleading, all
reads, writes, offsets and calls on the writer follow their usual rules.
Define ZPAQ_A64_NO_COLD_LITERALS to disable the opening test.

The native interpreter can also recognize a 13-byte copy loop at its
back edge. Only complete iterations preceding the next observable OUT
can be grouped. Recheck the bytes on every visit, including after a
writer callback. A single-step execution always visits each opcode.
ZPAQ_A64_NO_REPEAT disables both uses of the forward ring copy.

Run a64-repeat to test wrap, overlap, partial writes, exceptions and
code changes during callbacks. Run a64-deferred to compare transfers
and every offset transition with repeated execute() calls.
The a64-lazy writer tests also force deferred PCOMP and check throw
positions, reader and output cursors, decoder state and digest.

### History tables and the last mixer layers

Three or more components can share the cost of saving a history row for
four bits. The byte emitter reserves a 496-byte frame for models with
history tables and 3–32 components. The first 80 bytes save x19–x28.
Slots 0 through 25 hold pairs of pointers to the selected history row and
the component's own prediction table. Later components use ordinary
loads. Each nibble refreshes both pointers before any use. Both the
normal and corruption exits restore exactly the frame allocated at entry.
The standalone bit functions never read this frame.

The last predictor in a chain can leave its output in w10 for the next
ISSE. The feature check covers the integer clamps. A special dependency
chain for MIX, MIX2, SSE and a one-row MIX2 requires the exact source
indices and prefix mask. It still writes all observable contexts and
predictions for training. The encoder can anticipate both nibbles of an
input byte. The decoder issues hints for the current prefix and possible
children without selecting a history row in advance. Address calculations
respect the validated size, stride and mask of each table.

The separate AArch64 build supports these measurement switches.

- `ZPAQ_A64_NO_ROW_CACHE` disables the pointer slots.
- `ZPAQ_A64_NO_CARRY` selects the previous ISSE calculation unless
  `ZPAQ_A64_HISTORY` is specified explicitly.
- `ZPAQ_A64_NO_TAIL_LINK` disables the mixer chain.
- `ZPAQ_A64_NO_HINTS` suppresses the generated hints. The narrower
  `ZPAQ_A64_NO_HISTORY_HINT`, `ZPAQ_A64_NO_MIX_HINT` and
  `ZPAQ_A64_NO_SSE_HINT` isolate a table family.
- `ZPAQ_A64_NO_CSSC` exercises the baseline Arm instruction set.

Run `a64-history` to test the generated byte ABI against the scalar
reference. It covers ties between replacement priorities, row collisions,
the stack cutoff, the first out-of-range byte on either side of the
interval and a failure after each possible partial prefix.

### Encoder lookahead

When both HCOMP and the fused encoder are active, the internal codec can
produce the next context while the current byte still reads the previous
hashes in the predictor. Only the compressor's private input buffer and
an exact StringBuffer output are eligible. The window excludes verification,
chunks below 256 bytes, models outside 12–32 components, and context programs
longer than 4096 bytes or containing a reachable output, trap or back edge.
The compiler checks reachable instructions. Failure to build this analysis
falls back to normal encoding.

Every advanced byte has at least 36 bytes of room under both the allocation
and the configured write limit. This includes up to four renormalizations for
the segment marker and each of the eight bits. With insufficient space the
normal path handles the whole byte. The next context is committed only after
the arithmetic range and destination pointer have been updated. The emitter
selects the next context only for its prefetch instructions, then restores
the original arguments before prediction and training. A short H array is
expanded using the VM's circular indexing. The last input byte and the
ordinary path use the current context for hints. ZPAQ_A64_NO_ADVANCE turns off lookahead.

The a64-advance test compares predictions, weights, hashes, registers, output
capacity, cursor, encoded bytes and range after short sections and failures.
Tracing counts only the bytes actually processed ahead.

### Modeled PCOMP steps in the combined build

With both AArch64 switches enabled, the adaptive decoder can handle
some individual PCOMP calls directly in C++. This requires an already
compiled program and an exact byte match, including the final zero.
The 123-byte inverse transform only appends a byte to its input array.
The 108-byte LZ parser can read a command, build its offset or append a
literal or a match to the pending output. End of segment and any write
that could trigger a callback are passed to the VM before changing
state. A wide transfer requires two non-overlapping eight-byte regions
that fit before the ring wraps. Short distances use a forward byte loop.

The separate interpreter and JIT-only variants never use this code.
In diagnostics, P_calls counts logical PCOMP calls, P_native_steps
counts this C++ shortcut, and P_entries counts actual calls to generated
code. Define ZPAQ_A64_NO_SINK to disable the shortcut. Define
ZPAQ_A64_NO_BWT_SINK or ZPAQ_A64_NO_LZ_SINK to isolate either route.
The a64-sink observer compares full VM state and tests callbacks,
partial reads, discarded output, mutated programs and checksums.

### Stopping a suffix search at a tie

The complete internal suffix index uses two monotone scans from the
current suffix. For lookahead one and a positive score, the best
possible distance and literal count yield
`floor((8 * length - 12) * 5 / 8) = 5 * length - 8`.
Only a strict improvement may replace an earlier candidate. To beat
the current score, the next common prefix has to include byte
`(score + 8) / 5`, with integer division. A mismatch there bounds
every later candidate in that direction. The code checks the end of
the input first. After computing a length it also checks the upper
bound before advancing the scan. External indices and longer
lookahead settings use the original search. Define
`ZPAQ_A64_NO_CUTOFF` to measure the difference in isolation.

The `suffix` observer checks the bound and its inverse, including
positive ties and lengths through the match limit. Run
`a64-suffix full` to include the larger neighborhoods. The extended
`lz.py` test compares match decisions and encoded bytes with the
reference, including offsets, literals, distances and lookahead.

Dense queries above 512 KiB also hint the index 16 positions ahead.
Only a complete internal permutation is eligible. Neither the live
bitmap nor the result depends on which hints the CPU honors.
Define `ZPAQ_A64_NO_RANK_PREFETCH` to time this independently of the
score check. The rank test covers both sides of the block threshold,
the final 67 queries, different bucket lengths and gaps in activation.

### Fixed table dimensions at level one

The single-table matcher can use constants for two common layouts.
Both require mode 1, bucket mask 7, first shift 4, no secondary match
and no lookahead. A minimum length of 5 requires 2^20 entries and 12
confirmation bits. Length 6 requires 2^21 entries and 11 bits. Every
other combination uses the previous path. The table overwrite order,
position encoding and tie-breaking rules remain shared. Define
`ZPAQ_A64_NO_FIXED_HASH` to retain runtime dimensions in all layouts.

Compare the two builds with `lz.py --steps --extended --prefixes`.
Test the numeric method and nearby explicit parameters, including
different block exponents, table sizes and match lengths.

### Validated stored blocks on SME2

With native routines enabled, the host can transfer a completely parsed
stored segment of at least 384 KiB in one streaming region. It requires
a positive runtime feature check and a compiler supporting the local
SME2 target. No other routine changes instruction set. Define
`ZPAQ_A64_NO_STREAMING` to force the regular frame copies. The streaming
observer checks tails from 0 through 2113 bytes at protected page boundaries,
including a marker-only first frame, and concurrent initial transfers
with eight workers on both sides of the threshold. The data, frame headers
and output guards must remain exact. A build without SME2 support still
checks the fallback. The observer prints which path actually ran.
