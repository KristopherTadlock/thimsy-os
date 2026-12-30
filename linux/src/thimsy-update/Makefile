# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-update's host build (g++ and make only; CMakeLists.txt is for the image build), in the
# pattern of thimsy-session's Makefile, compiling libthimsy's sources alongside its own.
#
#   make            thimsy-update and thimsy-start (-O2)
#   make check      also the unit tests (AddressSanitizer and UBSan; one runs tools/mkupdate.py) and
#                   tools/mkupdate.py's tests
#   make clean
#
# Every tests/<name>_test.cpp is a test program. Builds out of tree (O, default
# ~/.cache/thimsy/thimsy-update), with the same memory floor, nice level and address-space limit as
# thimsy-session's, since an AOSP build may share the machine. Run it as
#   nice -n 19 make -C linux/src/thimsy-update -j1 check

O ?= $(HOME)/.cache/thimsy/thimsy-update
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 1800
PYTHON ?= python3

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
LIBTHIMSY ?= $(abspath $(SRC)/../../../libthimsy)
CXX ?= g++

STD := -std=c++17
WARN := -Wall -Wextra -Werror
INC := -I$(SRC)/src -I$(LIBTHIMSY)/include
REL_FLAGS := -O2 -g
ASAN_FLAGS := -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
LIBS := -pthread

LIB_NAMES := atomic_file config json uevent watch
# libthimsy's code, which is Rust; its src/ is only the headers' C++ over it.
include $(LIBTHIMSY)/../rust/libthimsy.mk
CORE_NAMES := Hash Disk Gpt Record BlockMap UpdateFile Text Power Folder Programs Card Starter Updater
TESTS := $(sort $(basename $(notdir $(wildcard $(SRC)/tests/*_test.cpp))))

REL_OBJS := $(LIB_NAMES:%=$(O)/rel/lib/%.o) $(CORE_NAMES:%=$(O)/rel/%.o) $(O)/rel/main.o $(THIMSY_RUST)
ASAN_OBJS := $(LIB_NAMES:%=$(O)/asan/lib/%.o) $(CORE_NAMES:%=$(O)/asan/%.o) $(THIMSY_RUST)
TEST_BINS := $(TESTS:%=$(O)/test/%)

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) setarch $$(uname -m) -R timeout $(TEST_TIMEOUT)
# In memory where there is a place for it: the power-cut test makes thousands of cards and flushes each write.
TEST_ENV = TMPDIR=$$([ -w /dev/shm ] && echo /dev/shm || echo /tmp) THIMSY_UPDATE_SRC=$(SRC) THIMSY_PYTHON='$(PYTHON)' ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: check-programs all check unit pytest clean guard
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/thimsy-update $(O)/rel/thimsy-start

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "thimsy-update: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi
	@for tool in prlimit setarch timeout; do \
		command -v $$tool >/dev/null || { echo "thimsy-update: $$tool is needed" >&2; exit 1; }; \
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

$(O)/rel/thimsy-update: $(REL_OBJS)
	$(CC_RUN) $(CXX) $(REL_FLAGS) $^ $(LIBS) -o $@

# The start system's program (start_main.cpp), static, with Nano's boot screen code.
NANO ?= $(abspath $(SRC)/../../../nano)
$(O)/rel/thimsy-start: $(SRC)/src/start_main.cpp $(NANO)/platform/linux/splash/NanoBootPack.cpp \
		$(NANO)/platform/linux/splash/StartScreen.cpp $(patsubst %,$(O)/rel/%.o,$(filter-out Programs Updater,$(CORE_NAMES))) | guard
	$(CC_RUN) $(CXX) $(STD) -Wall -Wextra $(REL_FLAGS) $(INC) -I$(NANO) -I$(NANO)/platform/linux $^ -static $(LIBS) -o $@

$(O)/test/%: $(SRC)/tests/%.cpp $(ASAN_OBJS) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -I$(LIBTHIMSY)/testing -MMD -MP \
		$< $(ASAN_OBJS) $(LIBS) -o $@

unit: guard $(TEST_BINS)
	@mkdir -p $(O)/log; failed=""; \
	for t in $(TESTS); do \
		echo "== $$t"; \
		if $(TEST_ENV) $(TEST_RUN) $(O)/test/$$t >$(O)/log/$$t.log 2>&1; then cat $(O)/log/$$t.log; \
		else cat $(O)/log/$$t.log; failed="$$failed $$t"; fi; \
	done; \
	if [ -n "$$failed" ]; then echo "thimsy-update: FAILED:$$failed" >&2; exit 1; fi

pytest:
	$(PYTHON) -B -m unittest discover -s $(SRC)/tests -p "test_*.py"

# Everything check runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: guard all $(TEST_BINS)

check: guard all unit pytest

clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)/rel" "$(O)/asan" "$(O)/test" "$(O)/log"

-include $(wildcard $(O)/*/*.d $(O)/*/*/*.d)
