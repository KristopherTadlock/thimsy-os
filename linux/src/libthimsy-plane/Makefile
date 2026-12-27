# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# libthimsy-plane's host build (cc and make only).
#
#   make            libthimsy-plane.so (needs libdrm, gbm, EGL and GLES headers and libraries)
#   make check      the core's tests with AddressSanitizer and UBSan (no libdrm or GL needed):
#                   core_test (framebuffers, the shader's decisions, turned and stacked panels, Black
#                   Frame Insertion, the display lease and its re-target), menu_test (overlay.sock's
#                   lines, the plane picker with the docked ARC, the menu's state machine on an
#                   injected clock) and osk_test (Nano's keyboard: the bridge's client over a
#                   temporary store)
#   make check-shell  the hook itself against the fake libdrm, GBM, EGL and GLES of tests/fake/
#                   (needs only their headers): the menu's paths, the gate, the watchdog, the video
#                   reinit with a shader on, and the display extras (the output filter, the colour,
#                   Refresh Rate Lock, the docked menu plane, the target line), and the pixel grid from an
#                   emulator's border ring. UBSan only:
#                   AddressSanitizer would itself call the hook's dlsym before the process is set up.
#                   Skipped, and said so, where pkg-config finds no libdrm, gbm, egl or glesv2; on a
#                   GitHub runner, which installs them, that is a failure
#   make check-vkms  the library itself on vkms, the kernel's virtual display: the turned panels' picture
#                   read back and compared pixel by pixel (tests/vkms/; as root, with vkms loaded)
#   make clean
#
# The hook is C11 with no libstdc++ (overlay.md 10): it is loaded into arbitrary games. It links
# libthimsy-shade's objects in, built with -fvisibility=hidden, so only the interposers and the
# thimsy_plane_* API are exported. Builds are paused (OA-36): written, not yet run. Run it as
#   nice -n 19 make -C linux/src/libthimsy-plane -j1 check

O ?= $(HOME)/.cache/thimsy/libthimsy-plane
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 240

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
SHADE ?= $(abspath $(SRC)/../libthimsy-shade)
CC ?= cc
PKG_CONFIG ?= pkg-config

STD := -std=c11
WARN := -Wall -Wextra -Werror -Wshadow
# nano/shade: the global shaders' model shared with Nano (GlobalShaderModel.h, through shade_core.h)
# and the shared pixel grid (PixelGrid's detector, ThimsyGridBorder's reader of an emulator's border ring
# and BorderGrid, which joins them, through shade_grid.h).
NANO_SHADE := $(abspath $(SRC)/../../../nano/shade)
INC := -I$(SRC)/include -I$(SRC)/src -I$(SHADE)/include -I$(SHADE)/src -I$(NANO_SHADE)
REL_FLAGS := -O2 -g -fPIC -fvisibility=hidden
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
SYS_CFLAGS = $(shell $(PKG_CONFIG) --cflags libdrm gbm egl glesv2)
HAVE_SYS := $(shell $(PKG_CONFIG) --exists libdrm gbm egl glesv2 2>/dev/null && echo yes)
SYS_LIBS = $(shell $(PKG_CONFIG) --libs libdrm gbm egl glesv2) -ldl -lpthread -lm

CORE_NAMES := core/bfi core/fbtable core/shadestate core/turn core/turn_plane core/menu core/menu_proto core/menu_plane core/osk core/lease core/stack core/retarget
SHELL_NAMES := shell/bfi_kms shell/real shell/hook shell/interpose shell/shade_pass shell/seqpacket shell/overlay_link shell/rescue_link shell/grid_worker shell/menu_kms shell/menu_quad shell/sample shell/shot shell/osk shell/lease shell/retarget shell/turn_kms
MENU_CORE := core/menu core/menu_proto core/menu_plane
FAKE_NAMES := fake_kms fake_gbm fake_egl fake_gl
SHADE_NAMES := core/text core/settings core/store core/geometry core/manifest core/grid io/bundle_io io/store_io gl/runner gl/grid_gl
NANO_NAMES := PixelGrid ThimsyGridBorder BorderGrid
SHADE_CORE := core/text core/settings core/store core/geometry core/manifest

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) timeout $(TEST_TIMEOUT)

.PHONY: check-programs check-shell-programs all check check-shell check-vkms vkms-programs clean guard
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

# menu_test runs a writer thread against tp_sample_read (the shared samples' seqlock).
$(O)/test/menu_test: $(SRC)/tests/menu_test.c $(MENU_CORE:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $^ -lpthread -o $@

# Nano's keyboard: the bridge's client (core and shell) over a temporary store; libc only.
$(O)/test/osk_test: $(SRC)/tests/osk_test.c $(O)/asan/core/osk.o $(O)/asan/shell/osk.o | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $^ -lpthread -o $@

# Everything check (or check-shell) runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: guard $(O)/test/core_test $(O)/test/menu_test $(O)/test/osk_test

check: guard $(O)/test/core_test $(O)/test/menu_test $(O)/test/osk_test
	THIMSY_PLANE_FIXTURES=$(SRC)/tests/fixtures $(TEST_RUN) $(O)/test/core_test
	$(TEST_RUN) $(O)/test/menu_test
	$(TEST_RUN) $(O)/test/osk_test

# ---- check-shell: the hook as a shared library, loaded before the fakes ------------------------------
# The hook links no libdrm, GBM, EGL or GLES here (no -z defs): every such call resolves to
# libtp-fakes.so, which comes after it in the load order, so RTLD_NEXT finds the fakes as it finds the
# real libraries in a game. The hook keeps -fvisibility=hidden, so the test sees its real exports.
SHELL_TEST_FLAGS := -O0 -g -fPIC -fsanitize=undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer
SHELL_DIR := $(O)/shelltest

$(SHELL_DIR)/hook/%.o: $(SRC)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(SHELL_TEST_FLAGS) -fvisibility=hidden $(INC) $(SYS_CFLAGS) -MMD -MP -c $< -o $@

$(SHELL_DIR)/hook/shade/%.o: $(SHADE)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(SHELL_TEST_FLAGS) -fvisibility=hidden -I$(SHADE)/include -I$(SHADE)/src -I$(NANO_SHADE) \
		$(SYS_CFLAGS) -MMD -MP -c $< -o $@

$(SHELL_DIR)/hook/nano/%.o: $(NANO_SHADE)/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(SHELL_TEST_FLAGS) -fvisibility=hidden -I$(NANO_SHADE) -MMD -MP -c $< -o $@

$(SHELL_DIR)/fake/%.o: $(SRC)/tests/fake/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(SHELL_TEST_FLAGS) -I$(SRC)/tests $(SYS_CFLAGS) -MMD -MP -c $< -o $@

$(SHELL_DIR)/libthimsy-plane-test.so: $(CORE_NAMES:%=$(SHELL_DIR)/hook/%.o) $(SHELL_NAMES:%=$(SHELL_DIR)/hook/%.o) \
		$(SHADE_NAMES:%=$(SHELL_DIR)/hook/shade/%.o) $(NANO_NAMES:%=$(SHELL_DIR)/hook/nano/%.o) | guard
	$(CC_RUN) $(CC) -shared -fsanitize=undefined -Wl,-soname,libthimsy-plane-test.so $^ -ldl -lpthread -lm -o $@

$(SHELL_DIR)/libtp-fakes.so: $(FAKE_NAMES:%=$(SHELL_DIR)/fake/%.o) | guard
	$(CC_RUN) $(CC) -shared -fsanitize=undefined -Wl,-soname,libtp-fakes.so $^ -lpthread -o $@

# The test plays the overlay, so it builds its own copy of overlay.sock's lines and the shared samples' reader;
# and an emulator with a border ring, so of the ring's format too (tests/border_frame.h of libthimsy-shade).
SHELL_TEST_SRC := $(SRC)/src/core/menu_proto.c $(NANO_SHADE)/ThimsyGridBorder.c
$(SHELL_DIR)/shell_test: $(SRC)/tests/shell_test.c $(SHELL_TEST_SRC) $(SHADE)/tests/border_frame.h $(SHELL_DIR)/libthimsy-plane-test.so \
		$(SHELL_DIR)/libtp-fakes.so | guard
	$(CC_RUN) $(CC) $(STD) $(WARN) $(SHELL_TEST_FLAGS) -I$(SRC)/tests -I$(SRC)/src -I$(SHADE)/tests -I$(NANO_SHADE) \
		$(SYS_CFLAGS) $< $(SHELL_TEST_SRC) -L$(SHELL_DIR) \
		-Wl,--no-as-needed -lthimsy-plane-test -ltp-fakes -Wl,--as-needed -Wl,-rpath,$(SHELL_DIR) -ldl -lpthread -lm -o $@

ifeq ($(HAVE_SYS),yes)
check-shell-programs: guard $(SHELL_DIR)/shell_test

check-shell: guard $(SHELL_DIR)/shell_test
	THIMSY_SHADERS_DIR=$(abspath $(SRC)/../thimsy-shaders/builtin) $(TEST_RUN) $(SHELL_DIR)/shell_test
else
check-shell-programs: guard

check-shell: guard
	@echo "libthimsy-plane: no libdrm, GBM, EGL or GLES headers (pkg-config libdrm gbm egl glesv2): the shell test is skipped" >&2
	@[ "$$GITHUB_ACTIONS" != true ] || { echo "libthimsy-plane: a CI runner must run it" >&2; exit 1; }
endif

# ---- check-vkms: the library itself, with the real libdrm, GBM and Mesa, on the kernel's virtual display
# (as root, after: modprobe vkms enable_overlay=1 enable_writeback=1); .github/workflows/turned-vkms.yml.
$(O)/rel/turned_vkms: $(SRC)/tests/vkms/turned_vkms.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) -std=gnu11 $(WARN) -O1 -g -I$(SRC)/include $(SYS_CFLAGS) $< -ldrm -ldl -lpthread -o $@

vkms-programs: $(O)/rel/libthimsy-plane.so $(O)/rel/turned_vkms

check-vkms: vkms-programs
	bash $(SRC)/tests/vkms/run.sh $(O)/rel/turned_vkms $(O)/rel/libthimsy-plane.so $(O)/vkms

clean:
	rm -rf $(O)

-include $(shell find $(O) -name '*.d' 2>/dev/null)
