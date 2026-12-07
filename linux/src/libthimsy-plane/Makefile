# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# libthimsy-plane's host build (cc and make only).
#
#   make            libthimsy-plane.so (needs libdrm, gbm, EGL and GLES headers and libraries)
#   make check      the core's tests with AddressSanitizer and UBSan (no libdrm or GL needed)
#   make clean
#
# The hook is C11 with no libstdc++ (overlay.md 10): it is loaded into arbitrary games. It links
# libthimsy-shade's objects in, built with -fvisibility=hidden, so only the interposers and the
# thimsy_plane_* API are exported. Builds are paused (OA-36): written, not yet run. Run it as
#   nice -n 19 make -C linux/src/libthimsy-plane -j1 check

O ?= $(HOME)/.cache/thimsy/libthimsy-plane
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 120

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
SHADE ?= $(abspath $(SRC)/../libthimsy-shade)
CC ?= cc
PKG_CONFIG ?= pkg-config

STD := -std=c11
WARN := -Wall -Wextra -Werror -Wshadow
# nano/shade: the global shaders' model shared with Nano (GlobalShaderModel.h, through shade_core.h)
# and the shared pixel-grid detector (PixelGrid.h and PixelGrid.c, through shade_grid.h).
NANO_SHADE := $(abspath $(SRC)/../../../nano/shade)
INC := -I$(SRC)/include -I$(SRC)/src -I$(SHADE)/include -I$(SHADE)/src -I$(NANO_SHADE)
REL_FLAGS := -O2 -g -fPIC -fvisibility=hidden
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
SYS_CFLAGS = $(shell $(PKG_CONFIG) --cflags libdrm gbm egl glesv2)
SYS_LIBS = $(shell $(PKG_CONFIG) --libs libdrm gbm egl glesv2) -ldl -lpthread -lm

CORE_NAMES := core/fbtable core/shadestate
SHELL_NAMES := shell/real shell/hook shell/interpose shell/shade_pass shell/overlay_link shell/grid_worker
SHADE_NAMES := core/text core/settings core/store core/geometry core/manifest core/grid io/bundle_io io/store_io gl/runner gl/grid_gl
NANO_NAMES := PixelGrid
SHADE_CORE := core/text core/settings core/store core/geometry core/manifest

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) timeout $(TEST_TIMEOUT)

.PHONY: all check clean guard
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/libthimsy-plane.so

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "libthimsy-plane: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi

$(O)/rel/%.o: $(SRC)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(REL_FLAGS) $(INC) $(SYS_CFLAGS) -MMD -MP -c $< -o $@

$(O)/rel/shade/%.o: $(SHADE)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(REL_FLAGS) -I$(SHADE)/include -I$(SHADE)/src -I$(NANO_SHADE) $(SYS_CFLAGS) -MMD -MP -c $< -o $@

$(O)/rel/nano/%.o: $(NANO_SHADE)/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(REL_FLAGS) -I$(NANO_SHADE) -MMD -MP -c $< -o $@

$(O)/asan/%.o: $(SRC)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/asan/shade/%.o: $(SHADE)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) -I$(SHADE)/include -I$(SHADE)/src -I$(NANO_SHADE) -MMD -MP -c $< -o $@

$(O)/rel/libthimsy-plane.so: $(CORE_NAMES:%=$(O)/rel/%.o) $(SHELL_NAMES:%=$(O)/rel/%.o) $(SHADE_NAMES:%=$(O)/rel/shade/%.o) \
		$(NANO_NAMES:%=$(O)/rel/nano/%.o) | guard
	$(CC_RUN) $(CC) -shared -Wl,-soname,libthimsy-plane.so -Wl,-z,defs $^ $(SYS_LIBS) -o $@

$(O)/test/core_test: $(SRC)/tests/core_test.c $(CORE_NAMES:%=$(O)/asan/%.o) $(SHADE_CORE:%=$(O)/asan/shade/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $^ -lm -o $@

check: guard $(O)/test/core_test
	THIMSY_PLANE_FIXTURES=$(SRC)/tests/fixtures $(TEST_RUN) $(O)/test/core_test

clean:
	rm -rf $(O)

-include $(shell find $(O) -name '*.d' 2>/dev/null)
