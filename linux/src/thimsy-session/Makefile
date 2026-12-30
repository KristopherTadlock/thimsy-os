# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-session's host build (g++ and make only; CMakeLists.txt is for the image build). The same
# pattern as libthimsy/Makefile, whose sources it compiles alongside its own.
#
#   make            thimsy-session (-O2)
#   make check      also the core and io tests (AddressSanitizer and UBSan) and the fake-hardware E2E
#                   (tests/e2e, Python 3.8+, the sanitized binary), and runs them
#   make clean
#
# Session modules (src/core/Module.h, src/modules/README.md) and tests are found by wildcard: every
# src/modules/<Name>.cpp but ModuleList.cpp is a module, listed in $(O)/gen/modules.inc (rewritten
# only when the set of names changes), and every tests/<name>_test.cpp is a test program. Adding
# either edits nothing here.
#
# Builds out of tree (O, default ~/.cache/thimsy/thimsy-session). The machine may be running an AOSP
# build in the same VM, so every target first checks MemAvailable (MEM_FLOOR_KB) and refuses below
# it; compilers run at nice 19 under a 3 GiB address space limit, and compilers and tests ask the
# OOM killer to take them first. Run it as
#   nice -n 19 make -C linux/src/thimsy-session -j1 check

O ?= $(HOME)/.cache/thimsy/thimsy-session
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 300
# For each script of e2e: test_e2e.py alone takes about 7 minutes on a busy PC.
E2E_TIMEOUT ?= 900
PYTHON ?= python3

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
LIBTHIMSY ?= $(abspath $(SRC)/../../../libthimsy)
# Nano's shared shader-compile contract (nano/shade/ShadeCompile.h and the headers it includes;
# modules/ShaderCompile.h), included as "shade/ShadeCompile.h", the write buffer's rules
# (nano/NanoWriteBufferCap.h; modules/WriteBuffer.h), the Wi-Fi proxy's (nano/NanoProxyKey.h;
# Session.cpp) and the swap file's (nano/NanoSwapPlan.h; modules/Swap.h, swap/SwapStack.h).
NANO ?= $(abspath $(SRC)/../../../nano)
CXX ?= g++

STD := -std=c++17
WARN := -Wall -Wextra -Werror
GEN := $(O)/gen
INC := -I$(SRC)/src -I$(LIBTHIMSY)/include -I$(NANO) -I$(GEN)
REL_FLAGS := -O2 -g
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
LIBS := -pthread

LIB_NAMES := atomic_file config json uevent watch kms
# libthimsy's code, which is Rust; its src/ is only the headers' C++ over it.
include $(LIBTHIMSY)/../rust/libthimsy.mk
# The modules, by name (src/modules/*.cpp without ModuleList.cpp), sorted.
MODULE_NAMES := $(sort $(basename $(notdir $(filter-out %/ModuleList.cpp,$(wildcard $(SRC)/src/modules/*.cpp)))))
CORE_NAMES := core/InputCodes core/KeyMachine core/SleepPlan core/VolumePolicy core/Supervisor core/Requests \
	core/NanoJail core/NodePolicy core/Accounts core/RadioVerbs core/GpuEnv core/AudioRoute core/Module core/PowerWatch core/LedEffects io/Sysfs io/Blkid io/Mounter io/Idmap io/Proc \
	io/Netlink io/Evdev io/Cgroup io/Privileges io/RunPaths modules/ModuleList $(MODULE_NAMES:%=modules/%)
APP_NAMES := Session main
TESTS := $(sort $(basename $(notdir $(wildcard $(SRC)/tests/*_test.cpp))))
# SHARES: the Shares module's pure planner and its system calls (core/ShareMounts.h, io/ShareIo.h).
CORE_NAMES += core/ShareMounts io/ShareIo
# W40-D8c: USB file transfer's rules and its system calls (core/UsbGadget.h, io/UsbIo.h).
CORE_NAMES += core/UsbGadget io/UsbIo
# ROOT-ORDERS-2: the file views of a launched game or app (core/LaunchViews.h, io/LaunchViews.h).
CORE_NAMES += core/LaunchViews io/LaunchViews
# OA-55 Q22: PortMaster's image file (core/PortsImage.h, io/PortsImageIo.h), on a loop device (io/Loop.h).
CORE_NAMES += core/PortsImage io/PortsImageIo io/Loop
# Where a sleep stopped, on a development image (io/SleepLog.h).
CORE_NAMES += io/SleepLog
# The way back from a deep sleep that does not wake (io/DeepSleepGuard.h).
CORE_NAMES += io/DeepSleepGuard
# ROOT-ORDERS-5: who may read and write an evdev node (core/InputNodes.h).
CORE_NAMES += core/InputNodes
# CU-ARCD-PAD-MENUS-4: input devices that join or leave, told to the running programs.
CORE_NAMES += core/InputRepeater
# The drivers a plugged-in USB Wi-Fi stick may load (core/UsbWifi.h).
CORE_NAMES += core/UsbWifi
# CU-MEMORY: the swap file's folder and its cover (core/SwapCover.h).
CORE_NAMES += core/SwapCover
# Device mapper's calls, for the swap file and the programs (io/DeviceMapper.h).
CORE_NAMES += io/DeviceMapper
# CU-PROGRAMS: programs as files on the games drive (core/Programs.h, io/ProgramFiles.h, io/ProgramMounts.h)
# and the covers over what of the system's is there (io/DriveCovers.h).
CORE_NAMES += core/Programs io/ProgramFiles io/ProgramMounts io/DriveCovers
# CU-MEMORY: thimsy-swap, a program of its own (src/swap/main.cpp); the tests take its parts.
SWAP_NAMES := swap/SwapStack swap/RealSwapSys

REL_OBJS := $(LIB_NAMES:%=$(O)/rel/lib/%.o) $(CORE_NAMES:%=$(O)/rel/%.o) $(APP_NAMES:%=$(O)/rel/%.o) $(THIMSY_RUST)
ASAN_LIB_OBJS := $(LIB_NAMES:%=$(O)/asan/lib/%.o) $(CORE_NAMES:%=$(O)/asan/%.o) $(THIMSY_RUST)
SWAP_OBJS := $(LIB_NAMES:%=$(O)/rel/lib/%.o) $(O)/rel/core/SwapCover.o $(O)/rel/io/DeviceMapper.o $(SWAP_NAMES:%=$(O)/rel/%.o) $(O)/rel/swap/main.o $(THIMSY_RUST)
# CU-PROGRAMS: the tool that runs one command with a program in place (src/program/main.cpp).
PROGRAM_OBJS := $(LIB_NAMES:%=$(O)/rel/lib/%.o) $(CORE_NAMES:%=$(O)/rel/%.o) $(O)/rel/program/main.o $(THIMSY_RUST)
SWAP_TEST_OBJS := $(SWAP_NAMES:%=$(O)/asan/%.o)
ASAN_APP_OBJS := $(APP_NAMES:%=$(O)/asan/%.o)
TEST_BINS := $(TESTS:%=$(O)/test/%)

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
# GCC 9's ASan hangs at random on WSL2's kernel unless address space randomisation is off
# (libthimsy/Makefile has the numbers), so test programs and the E2E run under setarch -R.
TEST_RUN = $(RUN) setarch $$(uname -m) -R timeout $(TEST_TIMEOUT)
E2E_RUN = $(RUN) setarch $$(uname -m) -R timeout $(E2E_TIMEOUT)
TEST_ENV = ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: check-programs all check unit e2e clean guard FORCE
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/thimsy-session $(O)/rel/thimsy-swap $(O)/rel/thimsy-program

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "thimsy-session: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi
	@for tool in prlimit setarch timeout; do \
		command -v $$tool >/dev/null || { echo "thimsy-session: $$tool is needed" >&2; exit 1; }; \
	done

# The generated module list: written to a temporary file and moved over the old one only when it
# differs, so a build that adds no module recompiles nothing.
$(GEN)/modules.inc: FORCE
	@mkdir -p $(@D)
	@{ echo "// Generated by thimsy-session's Makefile from src/modules/*.cpp; do not edit."; \
	  for m in $(MODULE_NAMES); do echo "THIMSY_SESSION_MODULE($$m)"; done; } > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv -f $@.tmp $@; fi

$(O)/rel/modules/ModuleList.o $(O)/asan/modules/ModuleList.o: $(GEN)/modules.inc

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

$(O)/rel/thimsy-session: $(REL_OBJS)
	$(CC_RUN) $(CXX) $(REL_FLAGS) $^ $(LIBS) -o $@

$(O)/rel/thimsy-swap: $(SWAP_OBJS)
	$(CC_RUN) $(CXX) $(REL_FLAGS) $^ $(LIBS) -o $@

$(O)/rel/thimsy-program: $(PROGRAM_OBJS)
	$(CC_RUN) $(CXX) $(REL_FLAGS) $^ $(LIBS) -o $@

# For linux/tests/qemu/swap_guest.py, with CXX and O for aarch64: thimsy-swap and the test's own program.
$(O)/rel/swap-guest: $(SRC)/../../tests/qemu/swap/guest.cpp $(LIB_NAMES:%=$(O)/rel/lib/%.o) $(CORE_NAMES:%=$(O)/rel/%.o) $(THIMSY_RUST)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) $^ $(LIBS) -o $@

# For linux/tests/qemu/programs_guest.py, statically linked (LIBS="-pthread -static", for this and thimsy-program).
$(O)/rel/programs-guest: $(SRC)/../../tests/qemu/programs/guest.cpp $(LIB_NAMES:%=$(O)/rel/lib/%.o) $(CORE_NAMES:%=$(O)/rel/%.o) $(THIMSY_RUST)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) $^ $(LIBS) -o $@

$(O)/asan/thimsy-session: $(ASAN_LIB_OBJS) $(ASAN_APP_OBJS)
	$(CC_RUN) $(CXX) $(ASAN_FLAGS) $^ $(LIBS) -o $@

$(O)/test/swap_stack_test: $(SWAP_TEST_OBJS)
$(O)/test/swap_stack_test: MORE_OBJS = $(SWAP_TEST_OBJS)

$(O)/test/%: $(SRC)/tests/%.cpp $(ASAN_LIB_OBJS) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -I$(LIBTHIMSY)/testing -I$(SRC)/tests -MMD -MP \
		$< $(MORE_OBJS) $(ASAN_LIB_OBJS) $(LIBS) -o $@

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
	echo "thimsy-session unit: $$total tests, $$failed failed"; \
	if [ -n "$$bad" ]; then echo "thimsy-session: FAILED:$$bad" >&2; exit 1; fi

# test_e2e.py, then each tests/e2e/launch*_e2e.py (SESSION-LAUNCH's launches with a fake stage).
E2E_SCRIPTS := $(SRC)/tests/e2e/test_e2e.py $(sort $(wildcard $(SRC)/tests/e2e/launch*_e2e.py))

e2e: guard $(O)/asan/thimsy-session
	@for t in $(E2E_SCRIPTS); do \
		echo "== $$(basename $$t)"; \
		$(TEST_ENV) THIMSY_SESSION_BIN=$(O)/asan/thimsy-session $(E2E_RUN) $(PYTHON) -B $$t || { \
			if [ $$? = 124 ]; then late=" (timed out after $(E2E_TIMEOUT) s)"; else late=; fi; \
			echo "thimsy-session: FAILED: $$(basename $$t)$$late" >&2; exit 1; }; \
	done

# Everything check runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: guard all $(TEST_BINS) $(O)/asan/thimsy-session

check: guard all unit e2e

# Removes only this Makefile's own output directories.
clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)/rel" "$(O)/asan" "$(O)/test" "$(O)/log" "$(O)/gen"

-include $(wildcard $(O)/*/*.d $(O)/*/*/*.d)
