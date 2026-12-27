# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# The Linux GPU Lock Test (docs/linux/overlay.md 8.1, check Z12), C11.
#
#   make            gpu-lock-test (needs SDL2 with KMSDRM, EGL and GLES 3 headers and libraries)
#   make check      the core's tests with AddressSanitizer and UBSan (no SDL or GL needed)
#   make install    DESTDIR=... PREFIX=/usr: the program into $(PREFIX)/bin
#   make clean
#
# Buildroot builds it through package/thimsy-devtools (dev images only), with MEM_FLOOR_KB=0.
# tests/run.sh cxx runs check, and compiles the program where SDL2's development files are (as on
# GitHub); running it needs a dev image. By hand:
#   nice -n 19 make -C linux/tools/gpu-lock-test -j1 check

O ?= $(HOME)/.cache/thimsy/gpu-lock-test
MEM_FLOOR_KB ?= 2000000
TEST_TIMEOUT ?= 60
LIMIT_AS ?= 3221225472
PREFIX ?= /usr
DESTDIR ?=

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
CC ?= cc
PKG_CONFIG ?= pkg-config

STD := -std=c11
WARN := -Wall -Wextra -Werror -Wshadow
REL_FLAGS := -O2 -g
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
GL_CFLAGS = $(shell $(PKG_CONFIG) --cflags sdl2 egl glesv2) -DEGL_NO_X11 -DMESA_EGL_NO_X11_HEADERS
GL_LIBS = $(shell $(PKG_CONFIG) --libs sdl2 egl glesv2) -lpthread -lm

# check's compilers and tests, held as libthimsy-shade's Makefile holds its own (Buildroot runs only
# all and install, so those recipes stay plain).
RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) timeout $(TEST_TIMEOUT)

.PHONY: check-programs all check clean install guard
.SUFFIXES:
.SECONDARY:

all: $(O)/gpu-lock-test

guard:
	@if [ "$(MEM_FLOOR_KB)" -gt 0 ]; then \
		avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
		if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
			echo "gpu-lock-test: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
			exit 1; \
		fi; \
	fi

$(O)/rel/glt_core.o: $(SRC)/src/glt_core.c | guard
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARN) $(REL_FLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(O)/rel/gpu_lock_test.o: $(SRC)/src/gpu_lock_test.c | guard
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARN) $(REL_FLAGS) $(CFLAGS) $(GL_CFLAGS) -MMD -MP -c $< -o $@

$(O)/gpu-lock-test: $(O)/rel/gpu_lock_test.o $(O)/rel/glt_core.o
	$(CC) $(LDFLAGS) $^ $(GL_LIBS) -o $@

$(O)/asan/glt_core.o: $(SRC)/src/glt_core.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) -MMD -MP -c $< -o $@

$(O)/test/core_test: $(SRC)/tests/core_test.c $(O)/asan/glt_core.o | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) -I$(SRC)/src $^ -lm -o $@

# Everything check runs, built and not run (tests/run.sh cxx).
check-programs: $(O)/test/core_test

check: $(O)/test/core_test
	$(TEST_RUN) $(O)/test/core_test

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 $(O)/gpu-lock-test $(DESTDIR)$(PREFIX)/bin/gpu-lock-test

clean:
	rm -rf $(O)

-include $(shell find $(O) -name '*.d' 2>/dev/null)
