# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# libthimsy-shade's host build (cc and make only).
#
#   make            libthimsy-shade.a (core, io and the GL runner; needs the GLES and EGL headers)
#   make check      the core's tests with AddressSanitizer and UBSan (no GL needed), and Android's own
#                   gammaCropProjection, taken from patches/thimsy/0001-thimsy.patch, against the same
#                   crop table (android_crop_test)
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
# nano/shade: the global shaders' model shared with Nano (GlobalShaderModel.h, through shade_core.h).
INC := -I$(SRC)/include -I$(SRC)/src -I$(SRC)/../../../nano/shade
REL_FLAGS := -O2 -g -fPIC -fvisibility=hidden
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
LIBS := -lm

CORE_NAMES := core/text core/settings core/store core/geometry core/manifest
IO_NAMES := io/bundle_io io/store_io
GL_NAMES := gl/runner

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) timeout $(TEST_TIMEOUT)
TEST_ENV = THIMSY_SHADE_FIXTURES=$(SRC)/tests/fixtures THIMSY_SHADE_BUILTIN=$(SRC)/../thimsy-shaders/builtin \
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

GL_LIBS := -lEGL -lGLESv2
GL_TEST_ENV = THIMSY_SHADE_BUILTIN=$(SRC)/../thimsy-shaders/builtin LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe EGL_PLATFORM=surfaceless ASAN_OPTIONS=detect_leaks=0 \
	UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: all check check-gl clean guard tools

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

$(O)/rel/libthimsy-shade.a: $(CORE_NAMES:%=$(O)/rel/%.o) $(IO_NAMES:%=$(O)/rel/%.o) $(GL_NAMES:%=$(O)/rel/%.o)
	$(AR) rcs $@.new $^ && mv -f $@.new $@

$(O)/test/core_test: $(SRC)/tests/core_test.c $(CORE_NAMES:%=$(O)/asan/%.o) $(IO_NAMES:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $^ $(LIBS) -o $@

check: guard $(O)/test/core_test $(O)/test/android_crop_test
	$(TEST_ENV) $(TEST_RUN) $(O)/test/core_test
	$(TEST_ENV) $(TEST_RUN) $(O)/test/android_crop_test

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
$(O)/test/runner_test: $(SRC)/tests/runner_test.c $(CORE_NAMES:%=$(O)/asan/%.o) $(IO_NAMES:%=$(O)/asan/%.o) \
		$(GL_NAMES:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $^ $(GL_LIBS) $(LIBS) -o $@

check-gl: guard $(O)/test/runner_test
	$(GL_TEST_ENV) $(TEST_RUN) $(O)/test/runner_test

tools: guard $(O)/rel/thimsy-shade-settings

$(O)/rel/thimsy-shade-settings: $(SRC)/tools/thimsy-shade-settings.c $(CORE_NAMES:%=$(O)/rel/%.o) $(IO_NAMES:%=$(O)/rel/%.o) | guard
	$(CC_RUN) $(CC) $(STD) $(WARN) -O2 -g $(INC) $^ $(LIBS) -o $@

clean:
	rm -rf $(O)

-include $(shell find $(O) -name '*.d' 2>/dev/null)
