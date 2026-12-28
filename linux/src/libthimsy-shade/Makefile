# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# libthimsy-shade's host build (cc and make only).
#
#   make            libthimsy-shade.a (core, io and the GL runner; needs the GLES and EGL headers)
#   make check      check-grid, check-border, check-core and check-crop, in that order (no GL needed):
#   make check-grid   the shared pixel-grid detector (nano/shade/PixelGrid.c) compiled as C++ too, and
#                   held to Android's ThimsyPixelGrid, taken from the Thimsy patch series, on
#                   the same frames (pixel_grid_parity, OA-79 Q16)
#   make check-border the border ring's reader (nano/shade/ThimsyGridBorder.c, the copy of Android's that
#                   tools/nano-tree/tests/test_grid_border_copy.py holds to it byte for byte) under
#                   AddressSanitizer and UBSan, with Android's own tests from the patch series; then what
#                   joins it to the tracker (nano/shade/BorderGrid.c) under Android's tests of its
#                   ThimsyBorderGrid, in step with Android's C++ and required to be the same after every
#                   readback and frame (tests/border/, CU-BORDER59-2, -4, -5), and the two in step
#                   through random sequences (THIMSY_BORDER_STEPS_SEEDS of them, default 24)
#   make check-core   the core's tests with AddressSanitizer and UBSan (since SHADE-CHAIN also the
#                   manifest through the shared nano/shade/ShadeBundle.h, the published bundle value,
#                   the effective target and the shared planner nano/shade/ShadeChainPlan.h), and the
#                   planner and the bundle reader compiled as C++ (tests/shade_chain_cxx.cpp)
#   make check-crop   Android's own crop factors (gammaCropScale in ThimsySurfaceFilter.h, with the
#                   ThimsyShaderTarget.h it includes, both taken from the same patch) against the
#                   table tests/fixtures/crop_scale_cases.txt and against the shared pg_crop_scale
#                   (android_crop_test)
#   make check-gl   the GL tests on Mesa's llvmpipe: the runner's (every built-in compiled as GLSL ES
#                   1.00 and 3.00, the built-ins at every rotation, the crops, Blur Fill, the budget
#                   and S2; bundle format 2 through the shared runner nano/shade/gl/ShadeGlRunner.c,
#                   which src/gl/runner.c compiles in: slang-global-shaders.md 12.4's rules on small
#                   presets, SHADE-CHAIN; and the shared runner compiled as C++), then the pixel grid's passes (grid_gl_test) against Android's C++
#                   reference: tests/fixtures/pixel_grid/dump_reference.cpp, built with the patch's
#                   ThimsyPixelGrid.cpp and run into $(O)/grid-dumps first (surfaceless EGL; needs
#                   libEGL, libGLESv2 and Mesa's software driver, no display or GPU)
#   make bench-grid   the detector's cost per frame (pg_tracker_push) per content type, build 47's
#                   (nano/shade/PixelGrid.c at GRID_BASE_REV, linux-next before GRID) against
#                   today's, on Android's generated frames (tests/grid_bench.cpp; not part of check:
#                   it prints both tables for the no-performance-regressions rule, CU-GRID-6).
#                   GRID_BASE_REV=<commit> compares with that commit's instead
#   make bench-grid-gl  the grid's GPU passes per content type on llvmpipe, build 47's against today's:
#                   Pass A's 4 rows against its 20 (the raw lines), Pass B's two taps against the tap
#                   tables (grid_gl_test with THIMSY_GRID_BENCH=1, built -O2 without sanitizers;
#                   THIMSY_GRID_BENCH_N iterations, default 200; not part of check, CU-GRID-6)
#   make tools      thimsy-shade-settings, which prints the settings the runner reads from a store (the
#                   host scenarios' expect_shader step; THIMSY_SHADE_SETTINGS names it)
#   make clean
#
# Same rules as thimsy-padd/Makefile: out of tree (O, default ~/.cache/thimsy/libthimsy-shade), a
# MemAvailable floor, compilers at nice 19 under a 3 GiB address space limit, tests under a timeout.
# The default O is one folder for every checkout on the PC, and make goes by the files' times alone: from a
# second checkout or worktree pass an O of its own, or its tests may run the first one's programs.
# GitHub runs check (tests/run.sh cxx) and check-gl (a step of host-tests.yml) with every pull request;
# the rest is by hand. Run it as
#   nice -n 19 make -C linux/src/libthimsy-shade -j1 check

O ?= $(HOME)/.cache/thimsy/libthimsy-shade
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
# pixel_grid_parity alone takes about 70 s on GitHub and more than two minutes on a laptop.
TEST_TIMEOUT ?= 400

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
CC ?= cc
AR ?= ar

STD := -std=c11
WARN := -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes
# nano/shade: the global shaders' model shared with Nano (GlobalShaderModel.h, through shade_core.h),
# the shared pixel-grid detector (PixelGrid.h and PixelGrid.c, through shade_grid.h), the bundle
# reader and chain planner (ShadeBundle.h, ShadeChainPlan.h) and the GL runner (gl/ShadeGlRunner.c,
# which src/gl/runner.c includes, so no rule here names it).
NANO_SHADE := $(abspath $(SRC)/../../../nano/shade)
INC := -I$(SRC)/include -I$(SRC)/src -I$(NANO_SHADE)
REL_FLAGS := -O2 -g -fPIC -fvisibility=hidden
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
LIBS := -lm

CORE_NAMES := core/text core/settings core/store core/geometry core/manifest core/grid
IO_NAMES := io/bundle_io io/store_io
GL_NAMES := gl/runner gl/grid_gl
# From nano/shade, built into the library with the core.
NANO_NAMES := PixelGrid ThimsyGridBorder BorderGrid

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) timeout $(TEST_TIMEOUT)
TEST_ENV = THIMSY_SHADE_FIXTURES=$(SRC)/tests/fixtures THIMSY_SHADE_BUILTIN=$(SRC)/../thimsy-shaders/builtin \
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

GL_LIBS := -lEGL -lGLESv2
# The call core_test can make fail (its __wrap_open).
CORE_WRAP := -Wl,--wrap=open
# The calls grid_gl_test can make the driver refuse (its __wrap_ functions).
GRID_GL_WRAP := -Wl,--wrap=glTexImage2D,--wrap=glFenceSync,--wrap=glGetError
GL_TEST_ENV = THIMSY_SHADE_BUILTIN=$(SRC)/../thimsy-shaders/builtin LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe EGL_PLATFORM=surfaceless ASAN_OPTIONS=detect_leaks=0 \
	UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: check-programs all check check-grid check-border check-core check-crop check-gl bench-grid bench-grid-gl clean guard tools

CXX ?= c++
# The Thimsy patch is a series (CU-SYNC54-18): the parts patches/thimsy/series
# lists concatenate to the logical patch, materialised here for the awk extractions.
PATCH_DIR := $(SRC)/../../../patches/thimsy
PATCH := $(O)/thimsy.patch
$(PATCH): $(PATCH_DIR)/series $(wildcard $(PATCH_DIR)/*.patch) | guard
	@mkdir -p $(@D)
	. $(SRC)/../../../tools/nano-tree/patch_series.sh; thimsy_patch_cat $(SRC)/../../.. > $@.new
	test -s $@.new && mv -f $@.new $@
CXX_WARN := -Wall -Wextra -Werror -Wshadow
.SUFFIXES:
.SECONDARY:
# A file whose rule failed is made again: a reference dump that stopped half way would pass for whole.
.DELETE_ON_ERROR:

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

$(O)/test/core_test: $(SRC)/tests/core_test.c $(SRC)/tests/border_frame.h $(CORE_NAMES:%=$(O)/asan/%.o) $(NANO_NAMES:%=$(O)/asan/nano/%.o) \
		$(IO_NAMES:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $(filter %.c %.o,$^) $(CORE_WRAP) $(LIBS) -o $@

# Each part has its own target, in this order, so a part that fails to build does not stop the ones
# before it. make -k check runs every part.
check: check-grid check-border check-core check-crop

# Everything check runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: guard $(O)/test/PixelGrid_cxx.o $(O)/test/pixel_grid_parity $(O)/test/ThimsyGridBorder_cxx.o \
		$(O)/test/BorderGrid_cxx.o $(O)/test/grid_border_test $(O)/test/border_grid_test $(O)/test/border_steps_test \
		$(O)/test/core_test $(O)/test/shade_chain_cxx.o $(O)/test/android_crop_test

check-grid: guard $(O)/test/PixelGrid_cxx.o $(O)/test/pixel_grid_parity
	$(TEST_RUN) $(O)/test/pixel_grid_parity

check-border: guard $(O)/test/ThimsyGridBorder_cxx.o $(O)/test/BorderGrid_cxx.o $(O)/test/grid_border_test $(O)/test/border_grid_test \
		$(O)/test/border_steps_test
	$(BORDER_ENV) $(TEST_RUN) $(O)/test/grid_border_test
	$(BORDER_ENV) $(TEST_RUN) $(O)/test/border_grid_test
	$(BORDER_ENV) $(TEST_RUN) $(O)/test/border_steps_test

check-core: guard $(O)/test/core_test $(O)/test/shade_chain_cxx.o
	$(TEST_ENV) $(TEST_RUN) $(O)/test/core_test

# SHADE-CHAIN: the shared planner and bundle reader are C11 that also compiles as C++ (Android's bundle
# runner includes them from C++ at SA1), as PixelGrid_cxx.o holds the detector to.
$(O)/test/shade_chain_cxx.o: $(SRC)/tests/shade_chain_cxx.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -std=c++17 $(CXX_WARN) -O2 -I$(NANO_SHADE) -MMD -MP -c $< -o $@

# The shared GL runner as C++ too (it needs the GLES headers, as check-gl does).
$(O)/test/ShadeGlRunner_cxx.o: $(NANO_SHADE)/gl/ShadeGlRunner.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -x c++ -std=c++17 $(CXX_WARN) -O2 -I$(NANO_SHADE) -MMD -MP -c $< -o $@

check-crop: guard $(O)/test/android_crop_test
	$(TEST_ENV) $(TEST_RUN) $(O)/test/android_crop_test

# OA-79 Q16: the shared detector is C11 that also compiles as C++ (Android will include it from C++).
$(O)/test/PixelGrid_cxx.o: $(NANO_SHADE)/PixelGrid.c $(NANO_SHADE)/PixelGrid.h | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -x c++ -std=c++17 $(CXX_WARN) -O2 -I$(NANO_SHADE) -c $< -o $@

# Android's detector and its tests' frame generator, new files in the patch, as the AOSP tree has
# them. Its tests become unused functions (as tests/unit/test_thimsy_pixel_grid.py does for its
# reference dump): only the generator is used. The border ring's files are read the same way, but for
# the reader itself, which is nano/shade's (the same bytes).
GRID_ANDROID := frameworks\/native\/libs\/renderengine\/skia\/filters
GRID_FILES := ThimsyPixelGrid.h ThimsyPixelGrid.cpp ThimsyPixelGrid_test.cpp ThimsyGridBorder_test.cpp \
	ThimsyBorderGrid.h ThimsyBorderGrid.cpp ThimsyBorderGrid_test.cpp ThimsyGridRecord.h
$(GRID_FILES:%=$(O)/android/pixelgrid/%): $(PATCH) | guard
	@mkdir -p $(@D)
	awk '/^\+\+\+ b\/$(GRID_ANDROID)\/$(notdir $@)$$/ {on = 1; next} \
	     on && /^diff --git / {exit} on && /^@@/ {next} on {print substr($$0, 2)}' $< > $@.new
	test -s $@.new && mv -f $@.new $@

$(O)/android/pixelgrid/pixel_grid_body.cpp: $(O)/android/pixelgrid/ThimsyPixelGrid_test.cpp
	sed -E 's/\bTEST\(ThimsyPixelGrid, ([A-Za-z0-9_]+)\)/[[maybe_unused]] static void unused\1()/' $< > $@.new
	test -s $@.new && mv -f $@.new $@

# Both copies with the same flags and no contraction into fused multiply-adds, so the same arithmetic
# gives the same bits. AddressSanitizer would be too slow for the test's frames (720x720, over a
# thousand of them), so the parity build has only the port's fixed arrays' bounds checked; the
# benchmark's object has no sanitizer.
GRID_FLAGS := -O2 -g -ffp-contract=off
GRID_BOUNDS := -fsanitize=bounds -fno-sanitize-recover=bounds
GTEST_DIR := $(abspath $(SRC)/../../../tests/fixtures/nano_gtest)
GTEST_H := $(GTEST_DIR)/gtest/gtest.h

$(O)/test/PixelGrid_c.o: $(NANO_SHADE)/PixelGrid.c $(NANO_SHADE)/PixelGrid.h | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(GRID_FLAGS) -I$(NANO_SHADE) -c $< -o $@

# (-Werror stays with the objects without a sanitizer: its checks can set off warnings of their own.)
$(O)/test/PixelGrid_bounds.o: $(NANO_SHADE)/PixelGrid.c $(NANO_SHADE)/PixelGrid.h | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(filter-out -Werror,$(WARN)) $(GRID_FLAGS) $(GRID_BOUNDS) -I$(NANO_SHADE) -c $< -o $@

$(O)/test/pixel_grid_parity: $(SRC)/tests/pixel_grid_parity.cpp $(SRC)/tests/pixel_grid_convert.h $(O)/test/PixelGrid_bounds.o \
		$(O)/android/pixelgrid/ThimsyPixelGrid.h $(O)/android/pixelgrid/ThimsyPixelGrid.cpp \
		$(O)/android/pixelgrid/pixel_grid_body.cpp $(GTEST_H) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -std=c++17 $(GRID_FLAGS) $(GRID_BOUNDS) -I$(GTEST_DIR) -I$(O)/android/pixelgrid \
		-I$(NANO_SHADE) $(SRC)/tests/pixel_grid_parity.cpp $(O)/android/pixelgrid/ThimsyPixelGrid.cpp \
		$(O)/test/PixelGrid_bounds.o -o $@

# The border ring's reader: C11 that also compiles as C++, as the detector.
$(O)/test/ThimsyGridBorder_cxx.o: $(NANO_SHADE)/ThimsyGridBorder.c $(NANO_SHADE)/ThimsyGridBorder.h | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -x c++ -std=c++17 $(CXX_WARN) -O2 -I$(NANO_SHADE) -c $< -o $@

# Android's tests, unchanged, run on nano/shade's reader; the variables lengthen the fuzz test by hand.
BORDER_ENV = env THIMSY_BORDER_FUZZ= THIMSY_BORDER_SEED= TMPDIR=$(O)/test

$(O)/test/grid_border_test: $(O)/android/pixelgrid/ThimsyGridBorder_test.cpp $(O)/asan/nano/ThimsyGridBorder.o \
		$(NANO_SHADE)/ThimsyGridBorder.h $(GTEST_H) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -std=c++17 -Wall -Wextra -Werror $(ASAN_FLAGS) -O1 -I$(GTEST_DIR) -I$(NANO_SHADE) \
		$< $(O)/asan/nano/ThimsyGridBorder.o -o $@

# What joins the reader to the tracker (nano/shade/BorderGrid.c) held to Android's ThimsyBorderGrid.cpp:
# Android's tests, unchanged, include tests/border/ThimsyBorderGrid.h, which runs both in step, compares
# them after every step and gives the tests the C port's answers. The test file is copied, or its
# include would find Android's header beside it.
$(O)/test/border/ThimsyBorderGrid_test.cpp: $(O)/android/pixelgrid/ThimsyBorderGrid_test.cpp
	@mkdir -p $(@D)
	cp $< $@.new && mv -f $@.new $@

$(O)/test/BorderGrid_cxx.o: $(NANO_SHADE)/BorderGrid.c $(NANO_SHADE)/BorderGrid.h $(NANO_SHADE)/PixelGrid.h \
		$(NANO_SHADE)/ThimsyGridBorder.h | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -x c++ -std=c++17 $(CXX_WARN) -O2 -I$(NANO_SHADE) -c $< -o $@

$(O)/test/BorderGrid_c.o: $(NANO_SHADE)/BorderGrid.c $(NANO_SHADE)/BorderGrid.h $(NANO_SHADE)/PixelGrid.h \
		$(NANO_SHADE)/ThimsyGridBorder.h | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(GRID_FLAGS) -I$(NANO_SHADE) -c $< -o $@

$(O)/test/border_grid_test: $(O)/test/border/ThimsyBorderGrid_test.cpp $(SRC)/tests/border/android_border_grid.cpp \
		$(O)/android/pixelgrid/ThimsyPixelGrid.cpp $(O)/test/PixelGrid_c.o $(O)/test/BorderGrid_c.o \
		$(O)/rel/nano/ThimsyGridBorder.o $(SRC)/tests/border/ThimsyBorderGrid.h \
		$(SRC)/tests/border/android_border_names.h $(SRC)/tests/pixel_grid_convert.h \
		$(O)/android/pixelgrid/ThimsyBorderGrid.cpp $(O)/android/pixelgrid/ThimsyBorderGrid.h \
		$(O)/android/pixelgrid/ThimsyGridRecord.h $(O)/android/pixelgrid/ThimsyPixelGrid.h $(GTEST_H) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -std=c++17 $(GRID_FLAGS) -I$(SRC)/tests/border -I$(GTEST_DIR) -I$(SRC)/tests -I$(O)/android \
		-I$(O)/android/pixelgrid -I$(NANO_SHADE) $(wordlist 1,6,$^) -o $@

# The two in step through random sequences too: the rules that no scripted test reaches.
$(O)/test/border_steps_test: $(SRC)/tests/border/random_steps_test.cpp $(SRC)/tests/border/android_border_grid.cpp \
		$(O)/android/pixelgrid/ThimsyPixelGrid.cpp $(O)/test/PixelGrid_c.o $(O)/test/BorderGrid_c.o \
		$(O)/rel/nano/ThimsyGridBorder.o $(O)/test/border_grid_test $(GTEST_H)
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -std=c++17 $(GRID_FLAGS) -I$(SRC)/tests/border -I$(O)/test/border -I$(GTEST_DIR) -I$(SRC)/tests \
		-I$(O)/android -I$(O)/android/pixelgrid -I$(NANO_SHADE) $(wordlist 1,6,$^) -o $@

# Android's ThimsySurfaceFilter.h and the ThimsyShaderTarget.h it includes, new files in the patch, as
# the AOSP tree has them.
RE_INCLUDE := frameworks\/native\/libs\/renderengine\/include\/renderengine
$(O)/android/renderengine/ThimsySurfaceFilter.h $(O)/android/renderengine/ThimsyShaderTarget.h: $(PATCH) | guard
	@mkdir -p $(@D)
	awk '/^\+\+\+ b\/$(RE_INCLUDE)\/$(notdir $@)$$/ {on = 1; next} \
	     on && /^diff --git / {exit} on && /^@@/ {next} on {print substr($$0, 2)}' $< > $@.new
	test -s $@.new && mv -f $@.new $@

$(O)/test/android_crop_test: $(SRC)/tests/android_crop_test.cpp $(O)/android/renderengine/ThimsySurfaceFilter.h \
		$(O)/android/renderengine/ThimsyShaderTarget.h $(NANO_NAMES:%=$(O)/asan/nano/%.o) \
		$(SRC)/tests/android_stub/android-base/properties.h | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -std=c++17 $(CXX_WARN) $(ASAN_FLAGS) -I$(O)/android -I$(SRC)/tests/android_stub -I$(NANO_SHADE) \
		$< $(NANO_NAMES:%=$(O)/asan/nano/%.o) $(LIBS) -o $@

# Leaks are not checked here: Mesa's driver keeps allocations past eglTerminate.
$(O)/test/runner_test: $(SRC)/tests/runner_test.c $(CORE_NAMES:%=$(O)/asan/%.o) $(NANO_NAMES:%=$(O)/asan/nano/%.o) \
		$(IO_NAMES:%=$(O)/asan/%.o) $(GL_NAMES:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $^ $(GL_LIBS) $(LIBS) -o $@

$(O)/test/grid_gl_test: $(SRC)/tests/grid_gl_test.c $(SRC)/tests/border_frame.h $(CORE_NAMES:%=$(O)/asan/%.o) $(NANO_NAMES:%=$(O)/asan/nano/%.o) \
		$(IO_NAMES:%=$(O)/asan/%.o) $(GL_NAMES:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $(filter %.c %.o,$^) $(GRID_GL_WRAP) $(GL_LIBS) $(LIBS) -o $@

# Android's reference for the grid's GPU passes (tests/fixtures/pixel_grid/dump_reference.cpp, as
# tests/unit/test_thimsy_pixel_grid.py builds it): five cases' frames, profiles, raw lines, plans and
# native images, written into $(O)/grid-dumps.
DUMP_SRC := $(abspath $(SRC)/../../../tests/fixtures/pixel_grid/dump_reference.cpp)
$(O)/test/dump_reference: $(DUMP_SRC) $(O)/android/pixelgrid/ThimsyPixelGrid.h $(O)/android/pixelgrid/ThimsyPixelGrid.cpp \
		$(O)/android/pixelgrid/pixel_grid_body.cpp $(GTEST_H) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -std=c++17 -O2 -I$(GTEST_DIR) -I$(O)/android/pixelgrid $(O)/android/pixelgrid/ThimsyPixelGrid.cpp \
		$(DUMP_SRC) -o $@

$(O)/grid-dumps/case_vonly/plan.json: $(O)/test/dump_reference | guard
	@mkdir -p $(O)/grid-dumps
	cd $(O)/grid-dumps && $(TEST_RUN) $(O)/test/dump_reference

check-gl: guard $(O)/test/runner_test $(O)/test/ShadeGlRunner_cxx.o $(O)/test/grid_gl_test $(O)/grid-dumps/case_vonly/plan.json
	$(GL_TEST_ENV) $(TEST_RUN) $(O)/test/runner_test
	$(GL_TEST_ENV) THIMSY_GRID_DUMPS=$(O)/grid-dumps $(TEST_RUN) $(O)/test/grid_gl_test

# The cost bench: one binary per detector, the same driver. Build 47's detector is read from git.
REPO := $(abspath $(SRC)/../../..)
# Read again each time: GRID_BASE_REV may name another commit than the last time, or a branch that moved.
GRID_BASE_REV ?= 6848095b
.PHONY: FORCE
$(O)/bench/old/PixelGrid.h $(O)/bench/old/PixelGrid.c: FORCE | guard
	@mkdir -p $(@D)
	git -C $(REPO) show $(GRID_BASE_REV):nano/shade/$(notdir $@) > $@.new && mv -f $@.new $@

$(O)/bench/old/PixelGrid.o: $(O)/bench/old/PixelGrid.c $(O)/bench/old/PixelGrid.h | guard
	$(CC_RUN) $(CC) $(STD) $(GRID_FLAGS) -I$(O)/bench/old -c $< -o $@

$(O)/bench/grid_bench_old: $(SRC)/tests/grid_bench.cpp $(O)/bench/old/PixelGrid.o $(O)/android/pixelgrid/ThimsyPixelGrid.cpp \
		$(O)/android/pixelgrid/pixel_grid_body.cpp $(GTEST_H) | guard
	$(CC_RUN) $(CXX) -std=c++17 $(GRID_FLAGS) -I$(GTEST_DIR) -I$(O)/android/pixelgrid -I$(O)/bench/old \
		$(SRC)/tests/grid_bench.cpp $(O)/android/pixelgrid/ThimsyPixelGrid.cpp $(O)/bench/old/PixelGrid.o -o $@

$(O)/bench/grid_bench_new: $(SRC)/tests/grid_bench.cpp $(O)/test/PixelGrid_c.o $(O)/android/pixelgrid/ThimsyPixelGrid.cpp \
		$(O)/android/pixelgrid/pixel_grid_body.cpp $(GTEST_H) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) -std=c++17 $(GRID_FLAGS) -I$(GTEST_DIR) -I$(O)/android/pixelgrid -I$(NANO_SHADE) \
		$(SRC)/tests/grid_bench.cpp $(O)/android/pixelgrid/ThimsyPixelGrid.cpp $(O)/test/PixelGrid_c.o -o $@

bench-grid: guard $(O)/bench/grid_bench_old $(O)/bench/grid_bench_new
	@git -C $(REPO) --no-pager log -1 --format='first the detector of %h (%s), then the one here' $(GRID_BASE_REV) --
	$(TEST_RUN) $(O)/bench/grid_bench_old
	$(TEST_RUN) $(O)/bench/grid_bench_new

# The GPU passes' timing: grid_gl_test's bench mode, from the release objects (no sanitizer cost in
# the times), on the same reference frames as check-gl.
$(O)/bench/grid_gl_bench: $(SRC)/tests/grid_gl_test.c $(SRC)/tests/border_frame.h $(CORE_NAMES:%=$(O)/rel/%.o) $(NANO_NAMES:%=$(O)/rel/nano/%.o) 		$(IO_NAMES:%=$(O)/rel/%.o) $(GL_NAMES:%=$(O)/rel/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) -O2 -g $(INC) $(filter %.c %.o,$^) $(GRID_GL_WRAP) $(GL_LIBS) $(LIBS) -o $@

bench-grid-gl: guard $(O)/bench/grid_gl_bench $(O)/grid-dumps/case_vonly/plan.json
	$(GL_TEST_ENV) THIMSY_GRID_DUMPS=$(O)/grid-dumps THIMSY_GRID_BENCH=1 $(RUN) timeout 600 $(O)/bench/grid_gl_bench

tools: guard $(O)/rel/thimsy-shade-settings

$(O)/rel/thimsy-shade-settings: $(SRC)/tools/thimsy-shade-settings.c $(CORE_NAMES:%=$(O)/rel/%.o) \
		$(NANO_NAMES:%=$(O)/rel/nano/%.o) $(IO_NAMES:%=$(O)/rel/%.o) | guard
	$(CC_RUN) $(CC) $(STD) $(WARN) -O2 -g $(INC) $^ $(LIBS) -o $@

clean:
	rm -rf $(O)

-include $(shell find $(O) -name '*.d' 2>/dev/null)
