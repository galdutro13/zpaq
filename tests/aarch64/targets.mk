# An ordinary make (including its historical x86 JIT policy) is unchanged.
A64_JIT ?= 1
A64_NATIVE ?= 1
A64_ID = j$(A64_JIT)-n$(A64_NATIVE)
A64_BUILD = build/jit-a64/local/$(A64_ID)
A64_FLAGS = $(if $(filter 1,$(A64_JIT)),-DZPAQ_JIT_A64) \
            $(if $(filter 1,$(A64_NATIVE)),-DZPAQ_NATIVE_A64)
A64_MAKE = $(MAKE) BUILD=$(A64_BUILD) BIN=$(A64_BUILD)/zpaq LIB=$(A64_BUILD)/libzpaq.a \
           CPPFLAGS="$(CPPFLAGS) $(A64_FLAGS)"
A64_TESTS = reference lattice reads interpreter bytes batch digest stored plain scan lz_kernel lz_bits suffix prefix transform
ifneq (,$(filter -DZPAQ_NATIVE_A64,$(CPPFLAGS)))
A64_TESTS += streaming repeat indexed fragment_input
endif
ifneq (,$(filter -DZPAQ_JIT_A64,$(CPPFLAGS)))
ifeq (,$(filter -DZPAQ_A64_NO_ADVANCE -DZPAQ_A64_FUSION=0 -DZPAQ_A64_FUSION=2 -DZPAQ_A64_POLICY=0 -DZPAQ_A64_POLICY=1 -DZPAQ_A64_DENY,$(CPPFLAGS)))
A64_TESTS += advance
endif
ifneq (,$(filter -DZPAQ_NATIVE_A64,$(CPPFLAGS)))
A64_TESTS += sink
endif
A64_TESTS += runtime hcomp pcomp flow comp mix ssa cache codec policy history paired
ifeq (,$(filter -DZPAQ_A64_NO_LAZY -DZPAQ_A64_NO_BATCH -DZPAQ_A64_DENY,$(CPPFLAGS)))
A64_TESTS += lazy
ifneq (,$(filter -DZPAQ_NATIVE_A64,$(CPPFLAGS)))
A64_TESTS += deferred
endif
endif
$(BUILD)/a64-reference: A64_TEST_FLAGS += -DEXPECT_PCOMP
$(BUILD)/a64-bytes: A64_TEST_FLAGS += -DEXPECT_COMP
endif
A64_CHECKS = $(addprefix $(BUILD)/a64-,$(A64_TESTS))
A64_TEST_FLAGS = -pthread -fno-access-control

.PHONY: jit-a64 check-jit-a64 check-a64-observers require-a64
require-a64:
	@test "$$(uname -sm)" = "Darwin arm64" || { echo "Requires native macOS arm64"; exit 1; }
	@case "$(A64_ID)" in j[01]-n[01]) ;; *) echo "Use 0 or 1 for A64_JIT and A64_NATIVE"; exit 1;; esac

jit-a64: require-a64
	$(A64_MAKE) $(A64_BUILD)/zpaq

check-jit-a64: require-a64
	$(A64_MAKE) check check-a64-observers

$(BUILD)/a64-reads: $(ARCHIVE_DEPS)
$(BUILD)/a64-reads: A64_SUPPORT = $(ARCHIVE_DEPS)

$(BUILD)/a64-history: $(BUILD)/a64-abi.o
$(BUILD)/a64-history: A64_SUPPORT = $(BUILD)/a64-abi.o

$(BUILD)/a64-abi.o: tests/aarch64/abi.S
	@mkdir -p $(@D)
	$(CXX) -c $< -o $@

$(BUILD)/a64-runtime $(BUILD)/a64-hcomp $(BUILD)/a64-pcomp $(BUILD)/a64-lazy $(BUILD)/a64-comp $(BUILD)/a64-ssa $(BUILD)/a64-codec $(BUILD)/a64-batch: $(BUILD)/a64-abi.o
$(BUILD)/a64-runtime $(BUILD)/a64-hcomp $(BUILD)/a64-pcomp $(BUILD)/a64-lazy $(BUILD)/a64-comp $(BUILD)/a64-ssa $(BUILD)/a64-codec $(BUILD)/a64-batch: A64_SUPPORT = $(BUILD)/a64-abi.o

$(BUILD)/a64-%: tests/aarch64/%.cpp tests/aarch64/observe.hpp tests/aarch64/targets.mk $(LIB)
	$(CXX) $(INCLUDES) $(PLATFORM_FLAGS) $(CPPFLAGS) $(CXXFLAGS) $(CXXSTD) $(LDFLAGS) \
	  $(A64_TEST_FLAGS) -MMD -MP $< $(A64_SUPPORT) $(LIB) -o $@

-include $(A64_CHECKS:=.d)

# Generated assembly text is assembled only in this offline consistency test.
# Separate llvm profiles per binary, including alternate invocations.
a64_run = $(if $(ZPAQ_A64_PROFILE_DIR),LLVM_PROFILE_FILE="$(ZPAQ_A64_PROFILE_DIR)/$(notdir $(1))-%p.profraw" )$(1)
.PHONY: check-a64-assembler
check-a64-assembler: $(BUILD)/a64-assembler
	$(if $(ZPAQ_A64_PROFILE_DIR),LLVM_PROFILE_FILE="$(ZPAQ_A64_PROFILE_DIR)/a64-assembler-%p.profraw" )$(PYTHON) tests/aarch64/assemble.py $<

-include $(BUILD)/a64-assembler.d

check-a64-observers: $(A64_CHECKS) check-a64-assembler
	@set -e; $(foreach input,$(A64_CHECKS),$(call a64_run,$(input));)
ifneq (,$(filter cache,$(A64_TESTS)))
	@$(call a64_run,$(BUILD)/a64-bytes) --padded
	@$(call a64_run,$(BUILD)/a64-policy) full
	@$(call a64_run,$(BUILD)/a64-history) 715
	@$(call a64_run,$(BUILD)/a64-history) 737
	@set -e; for n in 1 4 8; do for d in 0 1; do $(call a64_run,$(BUILD)/a64-cache) workers $$n $$d; done; done
	@set -e; for limit in entries bytes keys; do $(call a64_run,$(BUILD)/a64-cache) $$limit; done
endif
	$(PYTHON) tests/aarch64/protocol_test.py
