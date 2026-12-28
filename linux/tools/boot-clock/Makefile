# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# boot-clock: the ARM counter and the kernel's clock at one moment (tools/boot_times.py), C11.
#
#   make            boot-clock (libc only)
#   make check      the core's tests with AddressSanitizer and UBSan
#   make install    DESTDIR=... PREFIX=/usr: the program into $(PREFIX)/bin
#
# Buildroot builds it through package/thimsy-devtools (dev images only), with MEM_FLOOR_KB=0.
# tests/run.sh cxx runs check. By hand:
#   nice -n 19 make -C linux/tools/boot-clock -j1 check

O ?= $(HOME)/.cache/thimsy/boot-clock
MEM_FLOOR_KB ?= 2000000
TEST_TIMEOUT ?= 60
LIMIT_AS ?= 3221225472
PREFIX ?= /usr
DESTDIR ?=

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
CC ?= cc

STD := -std=c11 -D_GNU_SOURCE
WARN := -Wall -Wextra -Werror -Wshadow
REL_FLAGS := -O2 -g
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined

# check's compilers and tests, held as gpu-lock-test's Makefile holds its own (Buildroot runs only
# all and install, so those recipes stay plain).
RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) timeout $(TEST_TIMEOUT)

HDR := $(SRC)/src/boot_clock.h

.PHONY: check-programs all check install guard
.SUFFIXES:

all: $(O)/boot-clock

guard:
	@if [ "$(MEM_FLOOR_KB)" -gt 0 ]; then \
		avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
		if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
			echo "boot-clock: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
			exit 1; \
		fi; \
	fi

$(O)/boot-clock: $(SRC)/src/boot_clock.c $(SRC)/src/bc_core.c $(HDR) | guard
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARN) $(REL_FLAGS) $(CFLAGS) $(LDFLAGS) $(filter %.c,$^) -o $@

$(O)/test/core_test: $(SRC)/tests/core_test.c $(SRC)/src/bc_core.c $(HDR) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) -I$(SRC)/src $(filter %.c,$^) -o $@

# Everything check runs, built and not run (tests/run.sh cxx).
check-programs: $(O)/test/core_test

check: $(O)/test/core_test
	$(TEST_RUN) $(O)/test/core_test

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 $(O)/boot-clock $(DESTDIR)$(PREFIX)/bin/boot-clock
