# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-btagent's host build (g++ and make only; CMakeLists.txt is for the image build). The same
# pattern as linux/src/thimsy-session/Makefile, whose libthimsy sources it compiles alongside its own.
#
#   make            thimsy-btagent (-O2; needs libdbus-1's headers and library, through pkg-config)
#   make check      the core's tests (AddressSanitizer and UBSan), which need no libdbus, and runs them
#   make check-bus  io/DbusBus.cpp's test on a bus of its own (libdbus; skipped without dbus-daemon)
#   make clean
#
# Every tests/<name>_test.cpp is a test program, linked with the core (src/core/) and libthimsy;
# io/DbusBus.cpp is in the binary and in tests/bus/bus_test.cpp, main.cpp only in the binary.
#
# Builds out of tree (O, default ~/.cache/thimsy/thimsy-btagent). The machine may be running an AOSP
# build in the same VM, so every target first checks MemAvailable (MEM_FLOOR_KB) and refuses below
# it; compilers run at nice 19 under a 3 GiB address space limit, and compilers and tests ask the
# OOM killer to take them first. Run it as
#   nice -n 19 make -C linux/src/thimsy-btagent -j1 check

O ?= $(HOME)/.cache/thimsy/thimsy-btagent
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 300
PKG_CONFIG ?= pkg-config

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
LIBTHIMSY ?= $(abspath $(SRC)/../../../libthimsy)
CXX ?= g++

STD := -std=c++17
WARN := -Wall -Wextra -Werror
INC := -I$(SRC)/src -I$(LIBTHIMSY)/include
REL_FLAGS := -O2 -g
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
LIBS := -pthread
# libdbus-1 for the binary only (evaluated when the binary is built).
DBUS_CFLAGS = $(shell $(PKG_CONFIG) --cflags dbus-1)
DBUS_LIBS = $(shell $(PKG_CONFIG) --libs dbus-1)

LIB_NAMES := atomic_file config json uevent watch
# libthimsy's code, which is Rust; its src/ is only the headers' C++ over it.
include $(LIBTHIMSY)/../rust/libthimsy.mk
CORE_NAMES := core/Protocol core/Agent core/MediaBridge
APP_NAMES := io/DbusBus main
TESTS := $(sort $(basename $(notdir $(wildcard $(SRC)/tests/*_test.cpp))))

REL_OBJS := $(LIB_NAMES:%=$(O)/rel/lib/%.o) $(CORE_NAMES:%=$(O)/rel/%.o) $(APP_NAMES:%=$(O)/rel/%.o) $(THIMSY_RUST)
ASAN_LIB_OBJS := $(LIB_NAMES:%=$(O)/asan/lib/%.o) $(CORE_NAMES:%=$(O)/asan/%.o) $(THIMSY_RUST)
TEST_BINS := $(TESTS:%=$(O)/test/%)

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
# GCC 9's ASan hangs at random on WSL2's kernel unless address space randomisation is off
# (libthimsy/Makefile has the numbers), so test programs run under setarch -R.
TEST_RUN = $(RUN) setarch $$(uname -m) -R timeout $(TEST_TIMEOUT)
TEST_ENV = ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: check-programs check-bus-programs all check check-bus unit clean guard
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/thimsy-btagent

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "thimsy-btagent: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi
	@for tool in prlimit setarch timeout; do \
		command -v $$tool >/dev/null || { echo "thimsy-btagent: $$tool is needed" >&2; exit 1; }; \
	done

$(O)/rel/lib/%.o: $(LIBTHIMSY)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/asan/lib/%.o: $(LIBTHIMSY)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/rel/io/DbusBus.o: $(SRC)/src/io/DbusBus.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) $(DBUS_CFLAGS) -MMD -MP -c $< -o $@

$(O)/rel/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/asan/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/rel/thimsy-btagent: $(REL_OBJS)
	$(CC_RUN) $(CXX) $(REL_FLAGS) $^ $(DBUS_LIBS) $(LIBS) -o $@

$(O)/rel/bus_test: $(SRC)/tests/bus/bus_test.cpp $(filter-out $(O)/rel/main.o,$(REL_OBJS)) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -I$(LIBTHIMSY)/testing $(DBUS_CFLAGS) -MMD -MP \
		$(filter %.cpp %.o %.a,$^) $(DBUS_LIBS) $(LIBS) -o $@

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
	echo "thimsy-btagent unit: $$total tests, $$failed failed"; \
	if [ -n "$$bad" ]; then echo "thimsy-btagent: FAILED:$$bad" >&2; exit 1; fi

# The tests need no libdbus, so check does not build the binary (a host without libdbus-1-dev can
# still run them); `make all` does.
# Everything check (or check-bus) runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: guard $(TEST_BINS)
check-bus-programs: guard $(O)/rel/bus_test

check: guard unit

check-bus: guard $(O)/rel/bus_test
	@if command -v dbus-daemon >/dev/null 2>&1; then \
		$(TEST_RUN) $(O)/rel/bus_test; \
	else \
		echo "thimsy-btagent: check-bus not run: no dbus-daemon"; \
	fi

# Removes only this Makefile's own output directories.
clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)/rel" "$(O)/asan" "$(O)/test" "$(O)/log"

-include $(wildcard $(O)/*/*.d $(O)/*/*/*.d)
