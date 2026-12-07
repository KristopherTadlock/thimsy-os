# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# libthimsy-shade's host build (cc and make only).
#
#   make            libthimsy-shade.a (core, io and the GL runner; needs the GLES and EGL headers)
#   make check      check-grid, check-core and check-crop, in that order (no GL needed):
#   make check-grid   the shared pixel-grid detector (nano/shade/PixelGrid.c) compiled as C++ too, and
#                   held to Android's ThimsyPixelGrid, taken from patches/thimsy/0001-thimsy.patch, on
#                   the same frames (pixel_grid_parity, OA-79 Q16)
#   make check-core   the core's tests with AddressSanitizer and UBSan
#   make check-crop   Android's own crop sizes, taken from the same patch, against the crop table
#                   (android_crop_test). It still tests gammaCropProjection, which nano-144 replaced
#                   with gammaCropScale, so it does not build until it is ported (TODO)
#   make check-gl   the GL runner's tests on Mesa's llvmpipe: every built-in compiled as GLSL ES 1.00
#                   and 3.00, the built-ins at every rotation, the crops, Blur Fill, the budget and S2
#                   (surfaceless EGL; needs libEGL, libGLESv2 and Mesa's software driver, no display
#                   or GPU)
#   make tools      thimsy-shade-settings, which prints the settings the runner reads from a store (the
#                   host scenarios' expect_shader step; THIMSY_SHADE_SETTINGS names it)
#   make clean
#
# Same rules as thimsy-padd/Makefile: out of tree (O, default ~/.cache/thimsy/libthimsy-shade), a
# MemAvailable floor, compilers at nice 19 under a 3 GiB address space limit, tests under a timeout.
# Builds are paused (OA-36): this file is written, not yet run. Run it as
#   nice -n 19 make -C linux/src/libthimsy-shade -j1 check

O ?= $(HOME)/.cache/thimsy/libthimsy-shade
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 120

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
CC ?= cc
AR ?= ar

STD := -std=c11
WARN := -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes
# nano/shade: the global shaders' model shared with Nano (GlobalShaderModel.h, through shade_core.h)
# and the shared pixel-grid detector (PixelGrid.h and PixelGrid.c, through shade_grid.h).
NANO_SHADE := $(abspath $(SRC)/../../../nano/shade)
INC := -I$(SRC)/include -I$(SRC)/src -I$(NANO_SHADE)
REL_FLAGS := -O2 -g -fPIC -fvisibility=hidden
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
LIBS := -lm

CORE_NAMES := core/text core/settings core/store core/geometry core/manifest core/grid
IO_NAMES := io/bundle_io io/store_io
GL_NAMES := gl/runner gl/grid_gl
# From nano/shade, built into the library with the core.
NANO_NAMES := PixelGrid

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) timeout $(TEST_TIMEOUT)
TEST_ENV = THIMSY_SHADE_FIXTURES=$(SRC)/tests/fixtures THIMSY_SHADE_BUILTIN=$(SRC)/../thimsy-shaders/builtin \
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

GL_LIBS := -lEGL -lGLESv2
GL_TEST_ENV = THIMSY_SHADE_BUILTIN=$(SRC)/../thimsy-shaders/builtin LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe EGL_PLATFORM=surfaceless ASAN_OPTIONS=detect_leaks=0 \
	UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: all check check-grid check-core check-crop check-gl clean guard tools

CXX ?= c++
PATCH := $(SRC)/../../../patches/thimsy/0001-thimsy.patch
CXX_WARN := -Wall -Wextra -Werror -Wshadow
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/libthimsy-shade.a

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "libthimsy-shade: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi

$(O)/rel/%.o: $(SRC)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/asan/%.o: $(SRC)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

# The shared detector, from nano/shade (more specific than the rules above, so make prefers these).
$(O)/rel/nano/%.o: $(NANO_SHADE)/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/asan/nano/%.o: $(NANO_SHADE)/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/rel/libthimsy-shade.a: $(CORE_NAMES:%=$(O)/rel/%.o) $(NANO_NAMES:%=$(O)/rel/nano/%.o) $(IO_NAMES:%=$(O)/rel/%.o) \
		$(GL_NAMES:%=$(O)/rel/%.o)
	$(AR) rcs $@.new $^ && mv -f $@.new $@

$(O)/test/core_test: $(SRC)/tests/core_test.c $(CORE_NAMES:%=$(O)/asan/%.o) $(NANO_NAMES:%=$(O)/asan/nano/%.o) \
		$(IO_NAMES:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $^ $(LIBS) -o $@

# Each part has its own target, in this order, so a part that fails to build does not stop the ones
# before it: the parity gate (OA-79 Q16) runs even while android_crop_test waits for its port to
# gammaCropScale (TODO, "Pixel grid, left from W37-shade"). make -k check runs every part.
check: check-grid check-core check-crop

check-grid: guard $(O)/test/PixelGrid_cxx.o $(O)/test/pixel_grid_parity
	$(TEST_RUN) $(O)/test/pixel_grid_parity

check-core: guard $(O)/test/core_test
	$(TEST_ENV) $(TEST_RUN) $(O)/test/core_test

check-crop: guard $(O)/test/android_crop_test
	$(TEST_ENV) $(TEST_RUN) $(O)/test/android_crop_test

# OA-79 Q16: the shared detector is C11 that also compiles as C++ (Android will include it from C++).
$(O)/test/PixelGrid_cxx.o: $(NANO_SHADE)/PixelGrid.c $(NANO_SHADE)/PixelGrid.h | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -x c++ -std=c++17 $(CXX_WARN) -O2 -I$(NANO_SHADE) -c $< -o $@

# Android's detector and its tests' frame generator, new files in the patch, as the AOSP tree has
# them. Its tests become unused functions (as tests/unit/test_thimsy_pixel_grid.py does for its
# reference dump): only the generator is used.
GRID_ANDROID := frameworks\/native\/libs\/renderengine\/skia\/filters
$(O)/android/pixelgrid/ThimsyPixelGrid.h $(O)/android/pixelgrid/ThimsyPixelGrid.cpp $(O)/android/pixelgrid/ThimsyPixelGrid_test.cpp: $(PATCH) | guard
	@mkdir -p $(@D)
	awk '/^\+\+\+ b\/$(GRID_ANDROID)\/$(notdir $@)$$/ {on = 1; next} \
	     on && /^diff --git / {exit} on && /^@@/ {next} on {print substr($$0, 2)}' $< > $@.new
	test -s $@.new && mv -f $@.new $@

$(O)/android/pixelgrid/pixel_grid_body.cpp: $(O)/android/pixelgrid/ThimsyPixelGrid_test.cpp
	sed -E 's/\bTEST\(ThimsyPixelGrid, ([A-Za-z0-9_]+)\)/[[maybe_unused]] static void unused\1()/' $< > $@.new
	test -s $@.new && mv -f $@.new $@

# Both copies with the same flags, no sanitizer (the frames are 720x720) and no contraction into
# fused multiply-adds, so the same arithmetic gives the same bits.
GRID_FLAGS := -O2 -g -ffp-contract=off
GTEST_DIR := $(abspath $(SRC)/../../../tests/fixtures/nano_gtest)

$(O)/test/PixelGrid_c.o: $(NANO_SHADE)/PixelGrid.c $(NANO_SHADE)/PixelGrid.h | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(GRID_FLAGS) -I$(NANO_SHADE) -c $< -o $@

$(O)/test/pixel_grid_parity: $(SRC)/tests/pixel_grid_parity.cpp $(O)/test/PixelGrid_c.o \
		$(O)/android/pixelgrid/ThimsyPixelGrid.h $(O)/android/pixelgrid/ThimsyPixelGrid.cpp \
		$(O)/android/pixelgrid/pixel_grid_body.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -std=c++17 $(GRID_FLAGS) -I$(GTEST_DIR) -I$(O)/android/pixelgrid -I$(NANO_SHADE) \
		$(SRC)/tests/pixel_grid_parity.cpp $(O)/android/pixelgrid/ThimsyPixelGrid.cpp $(O)/test/PixelGrid_c.o -o $@

# Android's ThimsySurfaceFilter.h, a new file in the patch, as the AOSP tree has it.
$(O)/android/renderengine/ThimsySurfaceFilter.h: $(PATCH) | guard
	@mkdir -p $(@D)
	awk '/^\+\+\+ b\/frameworks\/native\/libs\/renderengine\/include\/renderengine\/ThimsySurfaceFilter\.h$$/ {on = 1; next} \
	     on && /^diff --git / {exit} on && /^@@/ {next} on {print substr($$0, 2)}' $< > $@.new
	test -s $@.new && mv -f $@.new $@

$(O)/test/android_crop_test: $(SRC)/tests/android_crop_test.cpp $(O)/android/renderengine/ThimsySurfaceFilter.h | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -std=c++17 $(CXX_WARN) $(ASAN_FLAGS) -I$(O)/android -I$(SRC)/tests/android_stub $< -o $@

# Leaks are not checked here: Mesa's driver keeps allocations past eglTerminate.
$(O)/test/runner_test: $(SRC)/tests/runner_test.c $(CORE_NAMES:%=$(O)/asan/%.o) $(NANO_NAMES:%=$(O)/asan/nano/%.o) \
		$(IO_NAMES:%=$(O)/asan/%.o) $(GL_NAMES:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $^ $(GL_LIBS) $(LIBS) -o $@

check-gl: guard $(O)/test/runner_test
	$(GL_TEST_ENV) $(TEST_RUN) $(O)/test/runner_test

tools: guard $(O)/rel/thimsy-shade-settings

$(O)/rel/thimsy-shade-settings: $(SRC)/tools/thimsy-shade-settings.c $(CORE_NAMES:%=$(O)/rel/%.o) \
		$(NANO_NAMES:%=$(O)/rel/nano/%.o) $(IO_NAMES:%=$(O)/rel/%.o) | guard
	$(CC_RUN) $(CC) $(STD) $(WARN) -O2 -g $(INC) $^ $(LIBS) -o $@

clean:
	rm -rf $(O)

-include $(shell find $(O) -name '*.d' 2>/dev/null)
