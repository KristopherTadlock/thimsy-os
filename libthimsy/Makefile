# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# libthimsy's host build (g++ and make only; CMakeLists.txt is for the image build).
#
#   make            libthimsy.a, thimsy-prop, thimsy-readfile and thimsy-readahead (-O2)
#   make check      also the tests, with AddressSanitizer and UBSan, and runs them
#   make clean
#
# Builds out of tree (O, default ~/.cache/thimsy/libthimsy), so no object file lands in the
# repository. The machine may be running an AOSP build in the same VM, so every target first checks
# MemAvailable (MEM_FLOOR_KB) and refuses below it; compilers run at nice 19 under a 3 GiB address
# space limit, and compilers and tests ask the OOM killer to take them first. Run it as
#   nice -n 19 make -C libthimsy -j1 check

O ?= $(HOME)/.cache/thimsy/libthimsy
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 300

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
CXX ?= g++
AR ?= ar

STD := -std=c++17
WARN := -Wall -Wextra -Werror
INC := -I$(SRC)/include
REL_FLAGS := -O2 -g
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
LIBS := -pthread

LIB_NAMES := atomic_file config json uevent watch kms
TESTS := gtest_standin_test atomic_file_test json_test uevent_test watch_test config_test thimsy_prop_test \
	thimsy_readfile_test thimsy_readahead_test shade_store_test kms_test

REL_OBJS := $(LIB_NAMES:%=$(O)/rel/%.o)
ASAN_OBJS := $(LIB_NAMES:%=$(O)/asan/%.o)
TEST_BINS := $(TESTS:%=$(O)/test/%) $(O)/test/gtest_selfcheck_cases

# Last in line for the OOM killer; compilers also get the address space limit. Sanitized test
# programs can't run under an address space limit (ASan reserves terabytes of shadow), so they run
# with the OOM score and a timeout only; they are small (tens of MB).
#
# GCC 9's ASan fails at random ("AddressSanitizer:DEADLYSIGNAL", forever) on kernels with 32 bits of
# mmap randomness (WSL2's 6.6 does: about 1 run in 5), so test programs, and the programs they start,
# run with address space randomisation off (setarch -R).
RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) setarch $$(uname -m) -R timeout $(TEST_TIMEOUT)
TEST_ENV = THIMSY_PROP=$(O)/asan/thimsy-prop THIMSY_READFILE=$(O)/asan/thimsy-readfile THIMSY_READAHEAD=$(O)/asan/thimsy-readahead \
	THIMSY_GTEST_SELFCHECK=$(O)/test/gtest_selfcheck_cases \
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: check-programs all check clean guard
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/libthimsy.a $(O)/rel/thimsy-prop $(O)/rel/thimsy-readfile $(O)/rel/thimsy-readahead

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "libthimsy: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi
	@for tool in prlimit setarch timeout; do \
		command -v $$tool >/dev/null || { echo "libthimsy: $$tool is needed" >&2; exit 1; }; \
	done

$(O)/rel/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/asan/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/rel/libthimsy.a: $(REL_OBJS)
	$(AR) rcs $@.new $^ && mv -f $@.new $@

$(O)/asan/libthimsy.a: $(ASAN_OBJS)
	$(AR) rcs $@.new $^ && mv -f $@.new $@

$(O)/rel/thimsy-prop: $(SRC)/tools/thimsy-prop.cpp $(O)/rel/libthimsy.a | guard
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP $< $(O)/rel/libthimsy.a $(LIBS) -o $@

$(O)/asan/thimsy-prop: $(SRC)/tools/thimsy-prop.cpp $(O)/asan/libthimsy.a | guard
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP $< $(O)/asan/libthimsy.a $(LIBS) -o $@

$(O)/rel/thimsy-readfile: $(SRC)/tools/thimsy-readfile.cpp $(O)/rel/libthimsy.a | guard
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP $< $(O)/rel/libthimsy.a $(LIBS) -o $@

$(O)/asan/thimsy-readfile: $(SRC)/tools/thimsy-readfile.cpp $(O)/asan/libthimsy.a | guard
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP $< $(O)/asan/libthimsy.a $(LIBS) -o $@

$(O)/rel/thimsy-readahead: $(SRC)/tools/thimsy-readahead.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP $< -static-libstdc++ -static-libgcc -o $@

$(O)/asan/thimsy-readahead: $(SRC)/tools/thimsy-readahead.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP $< -o $@

# shade_store_test also links libthimsy-shade's C store reader (the shader hook's), which reads what
# this library writes (docs/linux/global-shaders.md 6.2), and the shared shader model it includes.
CC ?= cc
SHADE := $(SRC)/../linux/src/libthimsy-shade
SHADE_INC := -I$(SHADE)/include -I$(SHADE)/src -I$(SRC)/../nano/shade
SHADE_NAMES := core/text core/store core/settings core/manifest io/store_io io/bundle_io

$(O)/shade/%.o: $(SHADE)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) -std=c11 $(WARN) $(ASAN_FLAGS) $(SHADE_INC) -MMD -MP -c $< -o $@

$(O)/test/shade_store_test: $(SRC)/tests/shade_store_test.cpp $(O)/asan/libthimsy.a $(SHADE_NAMES:%=$(O)/shade/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $(SHADE_INC) -I$(SRC)/testing -I$(SRC)/tests -MMD -MP \
		$< $(SHADE_NAMES:%=$(O)/shade/%.o) $(O)/asan/libthimsy.a $(LIBS) -lm -o $@

$(O)/test/%: $(SRC)/tests/%.cpp $(O)/asan/libthimsy.a | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -I$(SRC)/testing -I$(SRC)/tests -MMD -MP \
		$< $(O)/asan/libthimsy.a $(LIBS) -o $@

# Everything check runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: guard all $(TEST_BINS) $(O)/asan/thimsy-prop $(O)/asan/thimsy-readfile $(O)/asan/thimsy-readahead

# Runs every test program, prints its output and a total; fails if any program fails.
check: guard all $(TEST_BINS) $(O)/asan/thimsy-prop $(O)/asan/thimsy-readfile $(O)/asan/thimsy-readahead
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
	echo "libthimsy: $$total tests, $$failed failed"; \
	if [ -n "$$bad" ]; then echo "libthimsy: FAILED:$$bad" >&2; exit 1; fi

# Removes only this Makefile's own output directories.
clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)/rel" "$(O)/asan" "$(O)/test" "$(O)/log" "$(O)/shade"

-include $(wildcard $(O)/*/*.d)
