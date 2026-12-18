CXX?=g++
INCLUDES=-I. -Isrc
PLATFORM_FLAGS=-Dunix
ifeq (,$(filter i%86 x86_64 amd64,$(firstword $(subst -, ,$(shell $(CXX) -dumpmachine)))))
PLATFORM_FLAGS+=-DNOJIT
endif
CXXFLAGS=-O3 -march=native
CXXSTD=-std=c++14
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

.PHONY: all install clean check check-characterization check-regression check-contract \
        check-api check-compat coverage coverage-reference check-sanitize check-tsan benchmark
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
	$(RM) zpaq libzpaq.a zpaq.1

$(REF): tests/support/reference.py
	$(PYTHON) $<

$(CONTRACT): tests/contract/library.cpp libzpaq.h $(LIB)
	$(CXX) $(INCLUDES) $(PLATFORM_FLAGS) $(CPPFLAGS) $(CXXFLAGS) -std=c++11 $(LDFLAGS) $< $(LIB) -o $@

# Keep both external consumers at C++11, including the one using the 7.15 header.
$(OLD_API): tests/contract/library.cpp $(LIB) $(REF)
	$(CXX) -I$(dir $(REF)) $(PLATFORM_FLAGS) $(CPPFLAGS) $(CXXFLAGS) -std=c++11 $(LDFLAGS) $< $(LIB) -o $@

check-api: $(OLD_API)
	$(if $(ZPAQ_API_PROFILE),LLVM_PROFILE_FILE="$(ZPAQ_API_PROFILE)") $(OLD_API)

check-characterization check-regression: $(BIN)
	$(PYTHON) tests/run.py --binary $(BIN) $(@:check-%=%)

$(ARCHIVE_TEST): tests/contract/archive.cpp $(ARCHIVE_DEPS) $(LIB)
	$(CXX) $(INCLUDES) $(PLATFORM_FLAGS) $(CPPFLAGS) $(CXXFLAGS) $(CXXSTD) $(LDFLAGS) -pthread $^ -o $@

check-contract: $(CONTRACT) $(ARCHIVE_TEST) $(BIN)
	$(CONTRACT)
	$(if $(ZPAQ_ARCHIVE_PROFILE),LLVM_PROFILE_FILE="$(ZPAQ_ARCHIVE_PROFILE)") $(PYTHON) tests/support/archive_contract.py $(ARCHIVE_TEST)
	$(PYTHON) tests/run.py --binary $(BIN) contract

check-compat: $(BIN) $(REF)
	$(PYTHON) tests/run.py --binary $(BIN) compatibility

check: check-characterization check-regression check-contract check-api check-compat

coverage-reference: $(REF)
	$(PYTHON) tests/support/baseline.py

coverage check-sanitize check-tsan: $(REF)
	$(PYTHON) tests/support/instrument.py $@

benchmark:
	$(PYTHON) tests/benchmarks/compare.py $(BENCH_ARGS)
