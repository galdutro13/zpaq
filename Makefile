CXX?=g++
INCLUDES=-I. -Isrc
PLATFORM_FLAGS=
ifeq (,$(filter i%86 x86_64 amd64,$(firstword $(subst -, ,$(shell $(CXX) -dumpmachine)))))
PLATFORM_FLAGS+=-DNOJIT
endif
CXXFLAGS=-O3 -march=native
CXXSTD=-std=c++23
PREFIX=/usr/local
BINDIR=$(PREFIX)/bin
MANDIR=$(PREFIX)/share/man
PYTHON=python3

BUILD=build/release
BIN=zpaq
LIB=libzpaq.a
APP_SRC=$(wildcard src/cli/*.cpp src/platform/*.cpp src/archive/*.cpp)
LIB_SRC=$(wildcard src/libzpaq/*.cpp) third_party/divsufsort/divsufsort.cpp
APP_OBJ=$(addprefix $(BUILD)/,$(APP_SRC:.cpp=.o))
LIB_OBJ=$(addprefix $(BUILD)/,$(LIB_SRC:.cpp=.o))
CONTRACT=$(BUILD)/library-contract
OLD_API=$(BUILD)/original-header-contract
ARCHIVE_TEST=$(BUILD)/archive-contract
ARCHIVE_DEPS=$(filter $(BUILD)/src/platform/%,$(APP_OBJ)) \
    $(addprefix $(BUILD)/src/archive/,io.o journal.o reader.o selection.o deduplication.o compress_jobs.o)
REF=build/reference/zpaq

.PHONY: all install clean check check-characterization check-regression check-fixes check-contract \
        check-api check-compat coverage coverage-reference check-sanitize check-tsan benchmark benchmark-matrix
all: $(BIN) zpaq.1

$(BUILD)/%.o: %.cpp Makefile
	@mkdir -p $(@D)
	$(CXX) $(INCLUDES) $(PLATFORM_FLAGS) $(CPPFLAGS) $(CXXFLAGS) $(CXXSTD) -MMD -MP -pthread -c $< -o $@

-include $(APP_OBJ:.o=.d) $(LIB_OBJ:.o=.d)

$(LIB): $(LIB_OBJ)
	$(RM) $@
	$(AR) rcs $@ $^

$(BIN): $(APP_OBJ) $(LIB)
	$(CXX) $(LDFLAGS) -o $@ $^ -pthread

zpaq.1: zpaq.pod
	pod2man $< >$@

install: all
	install -m 0755 -d $(DESTDIR)$(BINDIR)
	install -m 0755 $(BIN) $(DESTDIR)$(BINDIR)/zpaq
	install -m 0755 -d $(DESTDIR)$(MANDIR)/man1
	install -m 0644 zpaq.1 $(DESTDIR)$(MANDIR)/man1

clean:
	$(RM) -r build/release build/coverage build/coverage-reference build/coverage-smoke build/sanitize build/tsan build/reference
	$(RM) -r build/jit-a64/local
	$(RM) zpaq libzpaq.a zpaq.1

$(REF): tests/support/reference.py
	$(PYTHON) $<

$(CONTRACT): tests/contract/library.cpp libzpaq.h $(LIB)
	$(CXX) $(INCLUDES) $(PLATFORM_FLAGS) $(CPPFLAGS) $(CXXFLAGS) $(CXXSTD) $(LDFLAGS) $< $(LIB) -o $@

# Exercise the common API with the original header, also in C++23 mode.
$(OLD_API): tests/contract/library.cpp $(LIB) $(REF)
	$(CXX) -I$(dir $(REF)) $(PLATFORM_FLAGS) $(CPPFLAGS) $(CXXFLAGS) $(CXXSTD) -DZPAQ_ORIGINAL_HEADER $(LDFLAGS) $< $(LIB) -o $@

check-api: $(OLD_API)
	@message=$$(printf '#include "libzpaq.h"\n' | $(CXX) $(INCLUDES) $(PLATFORM_FLAGS) $(CPPFLAGS) -std=c++20 -x c++ -fsyntax-only - 2>&1) && \
	  { echo "libzpaq.h unexpectedly accepted C++20"; exit 1; }; \
	  echo "$$message" | grep -Fq 'libzpaq requires C++23' || { echo "$$message"; exit 1; }
	$(if $(ZPAQ_API_PROFILE),LLVM_PROFILE_FILE="$(ZPAQ_API_PROFILE)") $(OLD_API)

check-characterization check-regression check-fixes: $(BIN)
	$(PYTHON) tests/run.py --binary $(BIN) $(@:check-%=%)

$(ARCHIVE_TEST): tests/contract/archive.cpp $(ARCHIVE_DEPS) $(LIB)
	$(CXX) $(INCLUDES) $(PLATFORM_FLAGS) $(CPPFLAGS) $(CXXFLAGS) $(CXXSTD) $(LDFLAGS) -pthread $^ -o $@

check-contract: $(CONTRACT) $(ARCHIVE_TEST) $(BIN)
	$(CONTRACT)
	$(if $(ZPAQ_ARCHIVE_PROFILE),LLVM_PROFILE_FILE="$(ZPAQ_ARCHIVE_PROFILE)") $(PYTHON) tests/support/archive_contract.py $(ARCHIVE_TEST)
	$(PYTHON) tests/run.py --binary $(BIN) contract

check-compat: $(BIN) $(REF)
	$(PYTHON) tests/run.py --binary $(BIN) compatibility

check: check-characterization check-regression check-fixes check-contract check-api check-compat

coverage-reference: $(REF)
	$(PYTHON) tests/support/baseline.py

coverage check-sanitize check-tsan: $(REF)
	$(PYTHON) tests/support/instrument.py $@

benchmark:
	$(PYTHON) tests/benchmarks/compare.py $(BENCH_ARGS)

benchmark-matrix:
	$(PYTHON) tests/benchmarks/campaign.py

# Opt-in ARM builds and tests keep isolated output paths.
-include tests/aarch64/targets.mk

# Native macOS ARM64. Keep the baseline, LTO and instrumented objects separate.
PGO_DIR := $(abspath build/pgo-a64)
PGO_PROFILE := $(PGO_DIR)/training.profdata
PGO_USE := -fprofile-instr-use=$(PGO_PROFILE)
PGO_GEN := -fprofile-instr-generate
define build_a64_variant
$(MAKE) jit-a64 A64_BUILD=build/pgo-a64/$(1) A64_JIT=1 A64_NATIVE=1 \
  CXXFLAGS="-O3 -march=native $(2)" LDFLAGS="$(LDFLAGS) $(2)"
endef

.PHONY: pgo-baseline pgo-lto pgo-train jit-a64-pgo
pgo-baseline:
	$(call build_a64_variant,B,)
pgo-lto:
	$(call build_a64_variant,C,-flto)
pgo-train:
	$(call build_a64_variant,instrumented,-flto $(PGO_GEN))
	$(PYTHON) tests/benchmarks/train_a64.py $(PGO_DIR)
jit-a64-pgo: pgo-train
	$(call build_a64_variant,refined,-flto $(PGO_USE))

ifeq ($(BUILD),build/pgo-a64/refined)
$(APP_OBJ) $(LIB_OBJ): $(PGO_PROFILE)
endif

# Profile feedback on transforms.cpp regresses ARM64 level-1 LZ77.
# Retain -O3 and LTO for this translation unit.
ifeq ($(BUILD),build/pgo-a64/refined)
$(BUILD)/src/libzpaq/transforms.o: override CXXFLAGS := $(filter-out -fprofile-instr-use=%,$(CXXFLAGS))
endif
