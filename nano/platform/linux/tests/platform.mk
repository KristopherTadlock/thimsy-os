# Copyright (C) 2026 The Thimsy OS Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

# The Linux platform's host tests (docs/linux/IMPLEMENTATION.md G9, G7-main, G7-display, G7-launch-b,
# G7-audio, G7-volumes, G7-power, G7-net, W6-boot, W6-caps, W8-EMU): the shell gate, the control keys, the display
# (display/Display.cpp and PanelOrientation.cpp over fakes), the launcher (Launcher.cpp, with real
# children), the platform's createPlatform (with nano/NanoPlatform.cpp), the audio streams' threads
# (AudioPull.cpp), the Volumes (on data/'s files), the power (Power.cpp over a fake sysfs), and the
# system actions and the network (actions/, over a fake wpa_supplicant), against Nano's compat
# shims and libthimsy (nano/test/host/compat/compat.mk), with g++ and make only. The display back end, the EGL wraps
# and the display's KMS binding (display/DisplayKms.cpp) need libdrm, GBM and EGL headers, and
# AudioAlsa.cpp alsa-lib's: they are not built here (CI compiles them with Nano's Linux program); the
# kernel's DRM uapi headers (drm.h, drm_mode.h) are found in PLAT_DRM_UAPI, after the system's own
# include directories. Tests added since the catch-up's registries (CU-REG-NANO) are registered in
# mk.d/<package>.mk, which this file includes.
#
#   nice -n 19 make -f nano/platform/linux/tests/platform.mk -j1 check
#
# The same memory guard, limits and sanitizers as compat.mk; output under PLAT_O.

PLAT_MK := $(abspath $(lastword $(MAKEFILE_LIST)))
PLAT_TEST_DIR := $(patsubst %/,%,$(dir $(PLAT_MK)))
PLAT_DIR := $(abspath $(PLAT_TEST_DIR)/..)
PLAT_NANO_DIR := $(abspath $(PLAT_DIR)/../..)
PLAT_O ?= $(HOME)/.cache/thimsy/nano-host/platform-linux
COMPAT_O ?= $(HOME)/.cache/thimsy/nano-host/compat
COMPAT_WITH_LIBTHIMSY ?= 0

check: check-platform-linux
.DEFAULT_GOAL := check

include $(PLAT_NANO_DIR)/test/host/compat/compat.mk

PLAT_WRAPS := $(shell sed -e 's/\#.*//' $(PLAT_DIR)/linker-wraps.txt)
PLAT_WRAP_LDFLAGS := $(foreach s,$(PLAT_WRAPS),-Wl,--wrap=$(s))
# nano/ for quoted includes only ("NanoPlatform.h"), so no header of nano/ shadows a shim.
# The kernel's DRM uapi headers (linux-libc-dev) for <drm.h> and <drm_mode.h>, as libdrm's include
# directory gives them on the image.
PLAT_DRM_UAPI ?= /usr/include/drm
PLAT_CPPFLAGS := $(COMPAT_TEST_CPPFLAGS) -I$(PLAT_DIR) -iquote $(PLAT_NANO_DIR) -idirafter $(PLAT_DRM_UAPI)

PLAT_TESTS := shellgate_test controlkeys_test linuxplatform_test display_test launcher_test audiopull_test volumes_test
PLAT_TESTS += power_test actions_test  # G7-power
# PLAT_SRCS_<test>: files of platform/linux; PLAT_NANO_SRCS_<test>: files of nano/.
PLAT_SRCS_shellgate_test := ShellGate.cpp
PLAT_SRCS_controlkeys_test := ControlKeys.cpp
PLAT_SRCS_linuxplatform_test := LinuxPlatform.cpp display/Display.cpp display/PanelOrientation.cpp Dock.cpp Launcher.cpp ShellGate.cpp AudioPull.cpp Volumes.cpp
PLAT_SRCS_display_test := display/Display.cpp display/PanelOrientation.cpp Dock.cpp
PLAT_SRCS_audiopull_test := AudioPull.cpp
# The take-ownership request (OA-29) goes through the control keys' request sequence.
PLAT_SRCS_volumes_test := Volumes.cpp ControlKeys.cpp
# The launcher (G7-launch-b) runs children: it links the shell gate for its execve (--wrap), and
# commitLaunch (NanoLaunchCommit.cpp) and the control keys for the path from a commit to a child, and the
# shared settings-file writer for a config rotation (NanoProvisionFile.cpp, W40-D2e).
PLAT_SRCS_launcher_test := Launcher.cpp ControlKeys.cpp ShellGate.cpp
PLAT_NANO_SRCS_linuxplatform_test := NanoPlatform.cpp NanoLaunchCommit.cpp NanoProvisionFile.cpp
PLAT_NANO_SRCS_launcher_test := NanoPlatform.cpp NanoLaunchCommit.cpp NanoProvisionFile.cpp
# G7-power: the power (with the control keys' request sequence) and the system actions.
PLAT_POWER_SRCS := Power.cpp ControlKeys.cpp actions/SystemActions.cpp actions/Run.cpp actions/WpaCtrl.cpp
PLAT_SRCS_linuxplatform_test += $(PLAT_POWER_SRCS)
PLAT_SRCS_power_test := Power.cpp ControlKeys.cpp
PLAT_SRCS_actions_test := actions/SystemActions.cpp actions/Run.cpp actions/WpaCtrl.cpp
# G7-input: the input policy (padd's intercept and tap).
PLAT_TESTS += inputpolicy_test
PLAT_SRCS_inputpolicy_test := InputPolicy.cpp MenuFeed.cpp
PLAT_SRCS_linuxplatform_test += InputPolicy.cpp
# G7-net: Wi-Fi over a fake wpa_supplicant socket, Bluetooth through canned bluetoothctl output.
PLAT_TESTS += network_test
PLAT_SRCS_network_test := actions/Network.cpp actions/SystemActions.cpp actions/Run.cpp actions/WpaCtrl.cpp
PLAT_SRCS_linuxplatform_test += actions/Network.cpp
# W6-boot: the boot answers (Nano always owns the screen; nothing waits).
PLAT_TESTS += boot_test
PLAT_SRCS_boot_test := Boot.cpp lazy/LazyLib.cpp
PLAT_NANO_SRCS_boot_test := NanoPlatform.cpp   # parity-07: quickResumeReady asks get().volumes
PLAT_SRCS_linuxplatform_test += Boot.cpp lazy/LazyLib.cpp
# W6-caps: the settings table (Nano's preferences; unknown keys fail closed) and the capabilities.
PLAT_TESTS += settings_test
PLAT_SRCS_settings_test := Settings.cpp Capabilities.cpp
PLAT_SRCS_linuxplatform_test += Settings.cpp Capabilities.cpp
# W8-EMU: the Emulators (a scratch core folder); it names cores as the launcher does (coreName).
PLAT_TESTS += emulators_test
PLAT_SRCS_emulators_test := Emulators.cpp Launcher.cpp ControlKeys.cpp ShellGate.cpp
PLAT_NANO_SRCS_emulators_test := NanoPlatform.cpp NanoLaunchCommit.cpp NanoProvisionFile.cpp
PLAT_SRCS_linuxplatform_test += Emulators.cpp
# W28-android-pause: the game pause (the stage's pause and resume verbs, against a stand-in stage).
PLAT_TESTS += gamepause_test
PLAT_SRCS_gamepause_test := GamePause.cpp
# Parity item 20: the live turn reads launch.json with NanoJson.cpp (every test that links
# GamePause.cpp links it too: mk.d/overlay-seam.mk, mk.d/overlay.mk, mk.d/rescue.mk).
PLAT_NANO_SRCS_gamepause_test := NanoJson.cpp
PLAT_SRCS_linuxplatform_test += GamePause.cpp
# W31-external-controllers: the external controllers (thimsy-padd's keys in a scratch store).
PLAT_TESTS += externalpads_test
PLAT_SRCS_externalpads_test := ExternalPads.cpp
PLAT_SRCS_linuxplatform_test += ExternalPads.cpp
# OA-64 (A59): hardware video decoding's policy and its EGL import attributes; the V4L2 probe,
# the EGL import and the FFmpeg glue (media/V4l2Probe.cpp, PrimeImport.cpp, HwDecodeFfmpeg.cpp)
# need devices, EGL or FFmpeg and are not built here.
PLAT_TESTS += hwdecode_test primeframe_test
PLAT_SRCS_hwdecode_test := media/HwDecode.cpp
PLAT_SRCS_primeframe_test := media/PrimeFrame.cpp
# CU-REG-NANO: each work package's tests, from a file of its own (mk.d/README.md), in name order.
include $(sort $(wildcard $(PLAT_TEST_DIR)/mk.d/*.mk))
# NanoLaunch.cpp, NanoM64Library.cpp and NanoRomSeed.cpp respell through nanoseam::storage::names() (CU-W40-C1-6), so
# every platform test that links one of them links the seam's Linux definition (StorageNames.cpp).
# Derived here, after the fragments, so a new target that links them needs no line of its own.
PLAT_STORAGE_NAMES_USERS := NanoLaunch.cpp NanoM64Library.cpp NanoRomSeed.cpp
$(foreach t,$(PLAT_TESTS),$(if $(filter $(PLAT_STORAGE_NAMES_USERS),$(PLAT_NANO_SRCS_$(t))),\
    $(if $(filter StorageNames.cpp,$(PLAT_SRCS_$(t))),,$(eval PLAT_SRCS_$(t) += StorageNames.cpp))))
# Launcher.cpp finds a game's auto state with NanoDiscs.cpp (CU-AUTOSAVE-OFF-4), which needs zlib: the same way.
$(foreach t,$(PLAT_TESTS),$(if $(filter Launcher.cpp,$(PLAT_SRCS_$(t))),\
    $(eval PLAT_NANO_SRCS_$(t) += $(filter-out $(PLAT_NANO_SRCS_$(t)),NanoDiscs.cpp))\
    $(eval PLAT_LDLIBS_$(t) := -lz)))
# ... and puts the emulators' saves on the card with CardFiles.cpp (CU-CARD-FILES): the same way.
$(foreach t,$(PLAT_TESTS),$(if $(filter Launcher.cpp,$(PLAT_SRCS_$(t))),$(eval PLAT_SRCS_$(t) += CardFiles.cpp)))
# ... and Emulators.cpp and Launcher.cpp ask Programs.cpp what is on the games drive (CU-PROGRAMS): the same way.
$(foreach t,$(PLAT_TESTS),$(if $(filter Emulators.cpp Launcher.cpp,$(PLAT_SRCS_$(t))),\
    $(eval PLAT_SRCS_$(t) += $(filter-out $(PLAT_SRCS_$(t)),Programs.cpp))))
PLAT_TEST_BINS := $(PLAT_TESTS:%=$(PLAT_O)/test/%)
# volumes_test reads thimsy-session's own volumes.json files from data/; emulators_test finds the repository from it.
PLAT_TEST_DEFS := -DPLAT_TEST_DATA_DIR='"$(PLAT_TEST_DIR)/data"'

.PHONY: check-programs check check-platform-linux platform-linux-clean

$(PLAT_O)/obj/%.o: $(PLAT_DIR)/%.cpp | compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(COMPAT_STD) $(COMPAT_WARN) $(COMPAT_ASAN_FLAGS) $(PLAT_CPPFLAGS) -MMD -MP -c $< -o $@

$(PLAT_O)/nano-obj/%.o: $(PLAT_NANO_DIR)/%.cpp | compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(COMPAT_STD) $(COMPAT_WARN) $(COMPAT_ASAN_FLAGS) $(PLAT_CPPFLAGS) -MMD -MP -c $< -o $@

$(PLAT_O)/test-obj/%.o: $(PLAT_TEST_DIR)/%.cpp | compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(COMPAT_STD) $(COMPAT_WARN) $(COMPAT_ASAN_FLAGS) $(PLAT_CPPFLAGS) $(PLAT_TEST_DEFS) -MMD -MP -c $< -o $@

define PLAT_TEST_RULE
$(PLAT_O)/test/$(1): $(PLAT_O)/test-obj/$(1).o $(PLAT_SRCS_$(1):%.cpp=$(PLAT_O)/obj/%.o) \
		$(PLAT_NANO_SRCS_$(1):%.cpp=$(PLAT_O)/nano-obj/%.o) $(PLAT_O)/nano-obj/test/host/UnusedWraps.o \
		$(COMPAT_ASAN_LIB) $(COMPAT_LIBTHIMSY_ASAN) | compat-guard
	@mkdir -p $$(@D)
	$$(COMPAT_CC_RUN) $$(CXX) $$(COMPAT_ASAN_FLAGS) $$(PLAT_WRAP_LDFLAGS) $$(filter %.o,$$^) $$(NANOCOMPAT_ASAN_LIBS) $$(PLAT_LDLIBS_$(1)) -o $$@
endef
$(foreach t,$(PLAT_TESTS),$(eval $(call PLAT_TEST_RULE,$(t))))

# Everything check runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: compat-guard $(PLAT_TEST_BINS)

# Runs every test program; fails if one fails, or runs another number of tests than its source has
# (a GTEST_FILTER in the environment, or tests that no longer register themselves).
check-platform-linux: compat-guard $(PLAT_TEST_BINS)
	@mkdir -p $(PLAT_O)/log; total=0; failed=0; skipped=0; bad=""; \
	if [ "$${THIMSY_NEED_FFMPEG:-}" = 1 ]; then for t in $(PLAT_LEFT_OUT); do \
		echo "$$t: left out, but THIMSY_NEED_FFMPEG=1" >&2; bad="$$bad $$t"; done; fi; \
	for t in $(PLAT_TESTS); do \
		echo "== $$t"; \
		if $(COMPAT_TEST_ENV) $(COMPAT_TEST_RUN) $(PLAT_O)/test/$$t >$(PLAT_O)/log/$$t.log 2>&1; then ok=1; late=; else \
			if [ $$? = 124 ]; then late="(timed out after $(COMPAT_TEST_TIMEOUT) s)"; else late=; fi; ok=0; fi; \
		cat $(PLAT_O)/log/$$t.log; \
		line=$$(grep -E '^[0-9]+ tests, [0-9]+ failed$$' $(PLAT_O)/log/$$t.log | tail -n 1); \
		n=$$(echo "$$line" | awk '{print $$1}'); m=$$(echo "$$line" | awk '{print $$3}'); \
		s=$$(sed -n 's/^\[  SKIPPED \] \([0-9][0-9]*\) tests\{0,1\}, listed below:$$/\1/p' $(PLAT_O)/log/$$t.log | tail -n 1); \
		total=$$((total + $${n:-0})); failed=$$((failed + $${m:-0})); skipped=$$((skipped + $${s:-0})); \
		want=$$(grep -cE '^TEST(_F)?\(' $(PLAT_TEST_DIR)/$$t.cpp); \
		if [ $$ok = 0 ] || [ -z "$$line" ]; then bad="$$bad $$t$$late"; \
		elif [ "$$n" != "$$want" ]; then echo "$$t: ran $$n of the $$want tests in its source" >&2; bad="$$bad $$t"; fi; \
	done; \
	echo "nano platform-linux: $$total tests, $$failed failed, $$skipped skipped"; \
	if [ -n "$$bad" ]; then echo "nano platform-linux: FAILED:$$bad" >&2; exit 1; fi

platform-linux-clean:
	@test -n "$(PLAT_O)" && test "$(PLAT_O)" != "/"
	rm -rf -- "$(PLAT_O)/obj" "$(PLAT_O)/nano-obj" "$(PLAT_O)/test-obj" "$(PLAT_O)/test" "$(PLAT_O)/log"

-include $(wildcard $(PLAT_O)/obj/*.d $(PLAT_O)/obj/*/*.d $(PLAT_O)/nano-obj/*.d $(PLAT_O)/test-obj/*.d)
