# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# The overlay's Phase 0 test programs (docs/linux/overlay.md section 12), C11.
#
#   make            ovz-game, ovz-plane and ovz-sdl (needs libdrm, gbm, EGL, GLES 2 and SDL2)
#   make check      the core's tests with AddressSanitizer and UBSan (no libdrm, GL or SDL needed)
#   make install    DESTDIR=... PREFIX=/usr: the programs and the scripts into $(PREFIX)/bin
#   make clean
#
# Buildroot builds it through package/thimsy-devtools (dev images only), with MEM_FLOOR_KB=0.
# tests/run.sh cxx runs check (CU-TOOLS-OVZ-8), and compiles the programs where the development files
# above are (as on GitHub); running them needs a dev image. By hand:
#   nice -n 19 make -C linux/tools/overlay-z -j1 check

O ?= $(HOME)/.cache/thimsy/overlay-z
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
# EGL_NO_X11: Mesa's eglplatform.h without X11's headers (no X11 in the image).
KMS_CFLAGS = $(shell $(PKG_CONFIG) --cflags libdrm gbm egl glesv2) -DEGL_NO_X11 -DMESA_EGL_NO_X11_HEADERS
KMS_LIBS = $(shell $(PKG_CONFIG) --libs libdrm gbm egl glesv2) -lpthread -lm
SDL_CFLAGS = $(shell $(PKG_CONFIG) --cflags sdl2 glesv2) -DEGL_NO_X11 -DMESA_EGL_NO_X11_HEADERS
SDL_LIBS = $(shell $(PKG_CONFIG) --libs sdl2 glesv2) -ldl -lm

PROGRAMS := ovz-game ovz-plane ovz-sdl
SCRIPTS := ovz-sample ovz-run

# check's compilers and tests, held as libthimsy-shade's Makefile holds its own (Buildroot runs only
# all and install, so those recipes stay plain).
RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) timeout $(TEST_TIMEOUT)

.PHONY: check-programs all check clean install guard
.SUFFIXES:
.SECONDARY:

all: $(PROGRAMS:%=$(O)/%)

guard:
	@if [ "$(MEM_FLOOR_KB)" -gt 0 ]; then \
		avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
		if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
			echo "overlay-z: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
			exit 1; \
		fi; \
	fi

$(O)/rel/%.o: $(SRC)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARN) $(REL_FLAGS) $(CFLAGS) $(KMS_CFLAGS) -MMD -MP -c $< -o $@

$(O)/rel/ovz_sdl.o: $(SRC)/src/ovz_sdl.c | guard
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARN) $(REL_FLAGS) $(CFLAGS) $(SDL_CFLAGS) -MMD -MP -c $< -o $@

$(O)/rel/ovz_core.o: $(SRC)/src/ovz_core.c | guard
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARN) $(REL_FLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(O)/ovz-game: $(O)/rel/ovz_game.o $(O)/rel/kms.o $(O)/rel/egl_gbm.o $(O)/rel/ovz_core.o
	$(CC) $(LDFLAGS) $^ $(KMS_LIBS) -o $@

$(O)/ovz-plane: $(O)/rel/ovz_plane.o $(O)/rel/kms.o $(O)/rel/egl_gbm.o $(O)/rel/ovz_core.o
	$(CC) $(LDFLAGS) $^ $(KMS_LIBS) -o $@

$(O)/ovz-sdl: $(O)/rel/ovz_sdl.o $(O)/rel/ovz_core.o
	$(CC) $(LDFLAGS) $^ $(SDL_LIBS) -o $@

$(O)/asan/ovz_core.o: $(SRC)/src/ovz_core.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) -MMD -MP -c $< -o $@

$(O)/test/core_test: $(SRC)/tests/core_test.c $(O)/asan/ovz_core.o | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) -I$(SRC)/src $^ -lm -o $@

# Everything check runs, built and not run (tests/run.sh cxx).
check-programs: $(O)/test/core_test

check: $(O)/test/core_test
	$(TEST_RUN) $(O)/test/core_test

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	for p in $(PROGRAMS); do install -m 0755 $(O)/$$p $(DESTDIR)$(PREFIX)/bin/$$p; done
	for s in $(SCRIPTS); do install -m 0755 $(SRC)/scripts/$$s $(DESTDIR)$(PREFIX)/bin/$$s; done

clean:
	rm -rf $(O)

-include $(shell find $(O) -name '*.d' 2>/dev/null)
