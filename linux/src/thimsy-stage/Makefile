# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-stage's host build (g++ and make only; CMakeLists.txt is for the image build). The same
# pattern as thimsy-session's Makefile, whose libthimsy sources it compiles alongside its own.
#
#   make            thimsy-stage (-O2)
#   make check      also the core and io tests (AddressSanitizer and UBSan) and the shell E2E
#                   (tests/e2e: a fake session on the launch channel, a fake game and overlay, a fake
#                   cgroup tree of plain files; Python 3.9+ for os.pidfd_open), and runs them
#   make clean
#
# Every tests/<name>_test.cpp is a test program (found by wildcard). RetroArch's pause rule comes from
# Nano's MIT header nano/NanoRetroArchCmd.h (NANO: ../../../nano), by include path only (I5).
#
# Builds out of tree (O, default ~/.cache/thimsy/thimsy-stage). The machine may be running an AOSP
# build in the same VM, so every target first checks MemAvailable (MEM_FLOOR_KB) and refuses below
# it; compilers run at nice 19 under a 3 GiB address space limit, and compilers and tests ask the
# OOM killer to take them first. Run it as
#   nice -n 19 make -C linux/src/thimsy-stage -j1 check

O ?= $(HOME)/.cache/thimsy/thimsy-stage
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 300
PYTHON ?= python3

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
LIBTHIMSY ?= $(abspath $(SRC)/../../../libthimsy)
NANO ?= $(abspath $(SRC)/../../../nano)
CXX ?= g++

STD := -std=c++17
WARN := -Wall -Wextra -Werror
INC := -I$(SRC)/src -I$(LIBTHIMSY)/include -I$(NANO)
REL_FLAGS := -O2 -g
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
LIBS := -pthread

LIB_NAMES := atomic_file config json uevent watch
# libthimsy's code, which is Rust; its src/ is only the headers' C++ over it.
include $(LIBTHIMSY)/../rust/libthimsy.mk
CORE_NAMES := core/Protocol core/Ladder core/Respawn core/RunState core/LaunchInfo core/MissRecord \
	core/Output core/StageCore io/Cgroup io/Seqpacket io/Proc
APP_NAMES := Stage main
TESTS := $(sort $(basename $(notdir $(wildcard $(SRC)/tests/*_test.cpp))))

REL_OBJS := $(LIB_NAMES:%=$(O)/rel/lib/%.o) $(CORE_NAMES:%=$(O)/rel/%.o) $(APP_NAMES:%=$(O)/rel/%.o) $(THIMSY_RUST)
ASAN_LIB_OBJS := $(LIB_NAMES:%=$(O)/asan/lib/%.o) $(CORE_NAMES:%=$(O)/asan/%.o) $(THIMSY_RUST)
ASAN_APP_OBJS := $(APP_NAMES:%=$(O)/asan/%.o)
TEST_BINS := $(TESTS:%=$(O)/test/%)

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
# GCC 9's ASan hangs at random on WSL2's kernel unless address space randomisation is off
# (libthimsy/Makefile has the numbers), so test programs and the E2E run under setarch -R.
TEST_RUN = $(RUN) setarch $$(uname -m) -R timeout $(TEST_TIMEOUT)
TEST_ENV = ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: check-programs all check unit e2e clean guard
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/thimsy-stage

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "thimsy-stage: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi
	@for tool in prlimit setarch timeout; do \
		command -v $$tool >/dev/null || { echo "thimsy-stage: $$tool is needed" >&2; exit 1; }; \
	done

$(O)/rel/lib/%.o: $(LIBTHIMSY)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/asan/lib/%.o: $(LIBTHIMSY)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/rel/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/asan/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/rel/thimsy-stage: $(REL_OBJS)
	$(CC_RUN) $(CXX) $(REL_FLAGS) $^ $(LIBS) -o $@

$(O)/asan/thimsy-stage: $(ASAN_LIB_OBJS) $(ASAN_APP_OBJS)
	$(CC_RUN) $(CXX) $(ASAN_FLAGS) $^ $(LIBS) -o $@

$(O)/test/%: $(SRC)/tests/%.cpp $(ASAN_LIB_OBJS) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -I$(LIBTHIMSY)/testing -I$(SRC)/tests -MMD -MP \
		$< $(ASAN_LIB_OBJS) $(LIBS) -o $@

# Runs every test program, prints its output and a total; fails if any program fails.
unit: guard $(TEST_BINS)
	@mkdir -p $(O)/log; total=0; failed=0; bad=""; \
	for t in $(TESTS); do \
		echo "== $$t"; \
		if $(TEST_ENV) $(TEST_RUN) $(O)/test/$$t >$(O)/log/$$t.log 2>&1; then ok=1; late=; else \
			if [ $$? = 124 ]; then late="(timed out after $(TEST_TIMEOUT) s)"; else late=; fi; ok=0; fi; \
		cat $(O)/log/$$t.log; \
		line=$$(grep -E '^[0-9]+ tests, [0-9]+ failed$$' $(O)/log/$$t.log | tail -n 1); \
		n=$$(echo "$$line" | awk '{print $$1}'); m=$$(echo "$$line" | awk '{print $$3}'); \
		total=$$((total + $${n:-0})); failed=$$((failed + $${m:-0})); \
		if [ $$ok = 0 ] || [ -z "$$line" ]; then bad="$$bad $$t$$late"; fi; \
	done; \
	echo "thimsy-stage unit: $$total tests, $$failed failed"; \
	if [ -n "$$bad" ]; then echo "thimsy-stage: FAILED:$$bad" >&2; exit 1; fi

e2e: guard $(O)/asan/thimsy-stage
	$(TEST_ENV) THIMSY_STAGE_BIN=$(O)/asan/thimsy-stage $(TEST_RUN) \
		$(PYTHON) -B $(SRC)/tests/e2e/test_e2e.py

# Everything check runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: guard all $(TEST_BINS) $(O)/asan/thimsy-stage

check: guard all unit e2e

# Removes only this Makefile's own output directories.
clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)/rel" "$(O)/asan" "$(O)/test" "$(O)/log"

-include $(wildcard $(O)/*/*.d $(O)/*/*/*.d)
