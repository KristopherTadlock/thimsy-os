# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# thimsy-eq's host build (g++ and make only; CMakeLists.txt is for the image build).
#
#   make            libasound_module_pcm_thimsyeq.so (needs alsa-lib's headers: pkg-config alsa)
#   make check      the core tests (tests/eq_test.cpp: the property rules, the gate, the chain
#                   against the golden vectors, the store watch; no alsa-lib needed) and, when
#                   alsa-lib's headers are there, the plugin against alsa-lib's null PCM
#                   (tests/extplug_test.cpp), all with AddressSanitizer and UBSan; also the Python
#                   checks of the golden vectors and of 30-eq.conf
#   make bench      the chain's cost per 512-frame period at 48 kHz (tests/bench.cpp, -O2), for the
#                   Phase 0 measurement on the A55 and the H700 (TODO.md, EQ)
#   make clean
#
# The plugin compiles nano/GammaEqDsp.h (NANO, the repository's nano/ by default) and libthimsy's
# sources (LIBTHIMSY), position independent. Builds out of tree (O, default
# ~/.cache/thimsy/thimsy-eq), behind the same memory guard as the other Thimsy programs (an AOSP
# build may be running in the same VM). Builds are paused (OA-36): written, not yet run. Run it as
#   nice -n 19 make -C linux/src/thimsy-eq -j1 check

O ?= $(HOME)/.cache/thimsy/thimsy-eq
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 120
PYTHON ?= python3

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
LIBTHIMSY ?= $(abspath $(SRC)/../../../libthimsy)
NANO ?= $(abspath $(SRC)/../../../nano)
CXX ?= g++
PKG_CONFIG ?= pkg-config

STD := -std=c++17
WARN := -Wall -Wextra -Werror
# No fused multiply-adds: the chain's float steps are rounded one by one, as the golden vectors
# (tests/gen_golden.py) work them out. PIC: alsa-lib's plugin symbol macros want it (global.h).
FP := -ffp-contract=off
DEFS := -DPIC
INC := -I$(SRC)/src -I$(SRC)/compat -I$(NANO) -I$(LIBTHIMSY)/include
REL_FLAGS := -O2 -g -fPIC -fvisibility=hidden $(FP) $(DEFS)
ASAN_FLAGS := -O0 -g -fPIC $(FP) $(DEFS) -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
HAVE_ALSA := $(shell $(PKG_CONFIG) --exists alsa 2>/dev/null && echo yes)
ALSA_CFLAGS = $(shell $(PKG_CONFIG) --cflags alsa)
ALSA_LIBS = $(shell $(PKG_CONFIG) --libs alsa)
PLUGIN := libasound_module_pcm_thimsyeq.so
GOLDEN := $(SRC)/tests/golden/gammaeq-48k.txt
TEST_DEFS := -DTHIMSY_EQ_GOLDEN='"$(GOLDEN)"'

LIB_NAMES := atomic_file config json watch
# libthimsy's code, which is Rust; its src/ is only the headers' C++ over it.
include $(LIBTHIMSY)/../rust/libthimsy.mk
CORE_NAMES := EqProps EqGate EqChain EqWatch

REL_CORE := $(CORE_NAMES:%=$(O)/rel/%.o) $(LIB_NAMES:%=$(O)/rel/lib/%.o) $(THIMSY_RUST)
ASAN_CORE := $(CORE_NAMES:%=$(O)/asan/%.o) $(LIB_NAMES:%=$(O)/asan/lib/%.o) $(THIMSY_RUST)

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
# GCC 9's ASan hangs at random on WSL2's kernel unless address space randomisation is off
# (libthimsy/Makefile has the numbers).
TEST_RUN = $(RUN) setarch $$(uname -m) -R timeout $(TEST_TIMEOUT)
TEST_ENV = ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: check-programs all check bench clean guard
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/$(PLUGIN)

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "thimsy-eq: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi
	@for tool in prlimit setarch timeout; do \
		command -v $$tool >/dev/null || { echo "thimsy-eq: $$tool is needed" >&2; exit 1; }; \
	done

$(O)/rel/lib/%.o: $(LIBTHIMSY)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/asan/lib/%.o: $(LIBTHIMSY)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/rel/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) $(ALSA_CFLAGS) -MMD -MP -c $< -o $@

$(O)/asan/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $(ALSA_CFLAGS) -MMD -MP -c $< -o $@

# Exports only _snd_pcm_thimsyeq_open and alsa-lib's version symbol: nothing of libthimsy's Rust, whose names a
# program that loads the plugin may have too. -z nodelete: alsa-lib may
# unload a plugin once its last PCM closes; the store watcher's thread has stopped by then
# (src/EqWatch.h), and nodelete makes sure no late callback lands in unmapped code.
HIDE_RUST := -Wl,--exclude-libs,$(notdir $(THIMSY_RUST))
$(O)/rel/$(PLUGIN): $(REL_CORE) $(O)/rel/pcm_thimsyeq.o | guard
	$(CC_RUN) $(CXX) -shared -Wl,-soname,$(PLUGIN) -Wl,-z,defs -Wl,-z,nodelete $(HIDE_RUST) $^ $(ALSA_LIBS) -pthread -o $@

$(O)/asan/$(PLUGIN): $(ASAN_CORE) $(O)/asan/pcm_thimsyeq.o | guard
	$(CC_RUN) $(CXX) -shared $(ASAN_FLAGS) -Wl,-soname,$(PLUGIN) -Wl,-z,nodelete $(HIDE_RUST) $^ $(ALSA_LIBS) -pthread -o $@

$(O)/test/eq_test: $(SRC)/tests/eq_test.cpp $(ASAN_CORE) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -I$(LIBTHIMSY)/testing $(TEST_DEFS) $^ -pthread -o $@

$(O)/test/extplug_test: $(SRC)/tests/extplug_test.cpp $(ASAN_CORE) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -I$(LIBTHIMSY)/testing $(ALSA_CFLAGS) $^ $(ALSA_LIBS) -pthread -o $@

$(O)/bench/eq_bench: $(SRC)/tests/bench.cpp $(REL_CORE) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) -O2 -g $(FP) $(DEFS) $(INC) $^ -pthread -o $@

# Programs check runs, built and not run: tests/run.sh cxx builds them with several compilers at once
# (THIMSY_CXX_JOBS), then has check build what is missing here and run the tests one after another.
check-programs: guard $(O)/test/eq_test
ifeq ($(HAVE_ALSA),yes)
check-programs: $(O)/test/extplug_test $(O)/asan/$(PLUGIN)
endif

PY_CHECKS = $(PYTHON) -B $(SRC)/tests/test_golden.py && $(PYTHON) -B $(SRC)/tests/test_eq_conf.py

ifeq ($(HAVE_ALSA),yes)
check: guard $(O)/test/eq_test $(O)/test/extplug_test $(O)/asan/$(PLUGIN)
	$(TEST_ENV) $(TEST_RUN) $(O)/test/eq_test
	$(TEST_ENV) THIMSY_EQ_PLUGIN=$(O)/asan/$(PLUGIN) $(TEST_RUN) $(O)/test/extplug_test
	$(PY_CHECKS)
else
check: guard $(O)/test/eq_test
	$(TEST_ENV) $(TEST_RUN) $(O)/test/eq_test
	$(PY_CHECKS)
	@echo "thimsy-eq: no alsa-lib headers (pkg-config alsa): the extplug test is skipped" >&2
endif

bench: guard $(O)/bench/eq_bench
	$(O)/bench/eq_bench

clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)"

-include $(shell find $(O) -name '*.d' 2>/dev/null)
