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

# MEDIA-APPS' host tests (CU-MEDIA-APPS): the music, video, IPTV and radio players' fetches and their
# media back end, with g++ and make only, against Nano's compat shims and libthimsy
# (nano/test/host/compat/compat.mk), the same memory guard, limits and sanitizers:
#
#   nice -n 19 make -f nano/test/unit/media_apps/media_apps.mk -j1 check
#
#   mediafetch_test        NanoMediaFetch.h's rules (no network, no outside library)
#   hlsfetch_test          NanoHls over Linux's Http (libcurl) against a loopback server
#                          (libcurl4-openssl-dev, nano/test/host/DEPS.md)
#   media_apps_ffmpeg_test the back end's tags, cover, audio seek and streaming sources, and
#                          NanoHls feeding it; built only when pkg-config finds FFmpeg 7 or later
#                          (libavcodec 61) with libswresample and libswscale, as mk.d/media.mk's
#                          media_test (NANO_MEDIA_FFMPEG defined, hardware decoding off)
#
# Output under MA_O. Written, not run yet (decision OA-36).

MA_MK := $(abspath $(lastword $(MAKEFILE_LIST)))
MA_DIR := $(patsubst %/,%,$(dir $(MA_MK)))
MA_NANO := $(abspath $(MA_DIR)/../../..)
MA_PLAT := $(MA_NANO)/platform/linux
MA_O ?= $(HOME)/.cache/thimsy/nano-host/media-apps
COMPAT_O ?= $(HOME)/.cache/thimsy/nano-host/compat

check: check-media-apps
.DEFAULT_GOAL := check

include $(MA_NANO)/test/host/compat/compat.mk

# The tests' own folder (route_server.h), Linux's platform folder (its media/ headers), nano/ for
# quoted includes only ("NanoHls.h", "platform/seams/Http.h"), and the layer-2 stub headers for the
# NDK media ones (media/NdkMedia*.h), after the compat layer's.
MA_CPPFLAGS := $(COMPAT_TEST_CPPFLAGS) -iquote $(MA_DIR) -I$(MA_PLAT) -iquote $(MA_NANO) \
	-I$(MA_NANO)/compat/stubs/include
# Nano's own files build with the unit tests' warnings (nano/test/host/Makefile UNIT_WARN), the tests
# and the platform's files with compat.mk's.
MA_NANO_WARN := -Wall -Werror -Wno-class-memaccess -Wno-stringop-truncation -Wno-format-truncation \
	-Wno-dangling-else -Wno-misleading-indentation

MA_TESTS := mediafetch_test hlsfetch_test
# MA_NANO_SRCS_<test>: files of nano/; MA_PLAT_SRCS_<test>: files of nano/platform/linux/.
MA_NANO_SRCS_hlsfetch_test := NanoHls.cpp
MA_PLAT_SRCS_hlsfetch_test := Http.cpp
MA_LIBS_hlsfetch_test := -lcurl

MA_MEDIA_PKGS := libavformat libavcodec libavutil libswresample libswscale
MA_HAVE_FFMPEG := $(shell pkg-config --exists 'libavcodec >= 61' $(MA_MEDIA_PKGS) 2>/dev/null && echo yes)
ifeq ($(MA_HAVE_FFMPEG),yes)
MA_TESTS += media_apps_ffmpeg_test
MA_NANO_SRCS_media_apps_ffmpeg_test := NanoHls.cpp compat/src/ndk_media_ffmpeg.cpp compat/src/imagereader_linux.cpp
MA_PLAT_SRCS_media_apps_ffmpeg_test := Http.cpp media/MediaSink.cpp media/MediaMime.cpp media/MediaCsd.cpp \
	media/Ac3Frame.cpp media/NanoAc3Ffmpeg.cpp media/HwDecode.cpp media/HwDecodeFfmpeg.cpp media/V4l2Probe.cpp \
	media/PrimeFrame.cpp
MA_DEFS_media_apps_ffmpeg_test := -DNANO_MEDIA_FFMPEG $(shell pkg-config --cflags $(MA_MEDIA_PKGS))
MA_LIBS_media_apps_ffmpeg_test := $(shell pkg-config --libs $(MA_MEDIA_PKGS)) -lcurl
else
$(info nano media-apps: media_apps_ffmpeg_test left out (no FFmpeg 7 development files: pkg-config $(MA_MEDIA_PKGS)))
endif

.PHONY: check check-media-apps media-apps-clean

# Each test's objects in a folder of its own, so its defines reach only its files.
define MA_TEST_RULE
$(MA_O)/$(1)/test.o: $(MA_DIR)/$(1).cpp | compat-guard
	@mkdir -p $$(@D)
	$$(COMPAT_CC_RUN) $$(CXX) $$(COMPAT_STD) $$(COMPAT_WARN) $$(COMPAT_ASAN_FLAGS) $$(MA_CPPFLAGS) $$(MA_DEFS_$(1)) \
		-MMD -MP -c $$< -o $$@
$(MA_O)/$(1)/nano/%.o: $(MA_NANO)/%.cpp | compat-guard
	@mkdir -p $$(@D)
	$$(COMPAT_CC_RUN) $$(CXX) $$(COMPAT_STD) $$(MA_NANO_WARN) $$(COMPAT_ASAN_FLAGS) $$(MA_CPPFLAGS) $$(MA_DEFS_$(1)) \
		-MMD -MP -c $$< -o $$@
$(MA_O)/$(1)/plat/%.o: $(MA_PLAT)/%.cpp | compat-guard
	@mkdir -p $$(@D)
	$$(COMPAT_CC_RUN) $$(CXX) $$(COMPAT_STD) $$(COMPAT_WARN) $$(COMPAT_ASAN_FLAGS) $$(MA_CPPFLAGS) $$(MA_DEFS_$(1)) \
		-MMD -MP -c $$< -o $$@
$(MA_O)/bin/$(1): $(MA_O)/$(1)/test.o $(MA_NANO_SRCS_$(1):%.cpp=$(MA_O)/$(1)/nano/%.o) \
		$(MA_PLAT_SRCS_$(1):%.cpp=$(MA_O)/$(1)/plat/%.o) $(COMPAT_ASAN_LIB) $(COMPAT_LIBTHIMSY_ASAN) | compat-guard
	@mkdir -p $$(@D)
	$$(COMPAT_CC_RUN) $$(CXX) $$(COMPAT_ASAN_FLAGS) $$(filter %.o,$$^) $$(MA_LIBS_$(1)) $$(NANOCOMPAT_ASAN_LIBS) -o $$@
endef
$(foreach t,$(MA_TESTS),$(eval $(call MA_TEST_RULE,$(t))))

check-media-apps: compat-guard $(MA_TESTS:%=$(MA_O)/bin/%)
	@mkdir -p $(MA_O)/log $(MA_O)/tmp; total=0; failed=0; bad=""; \
	for t in $(MA_TESTS); do \
		echo "== $$t"; \
		if TMPDIR=$(MA_O)/tmp $(COMPAT_TEST_ENV) $(COMPAT_TEST_RUN) $(MA_O)/bin/$$t >$(MA_O)/log/$$t.log 2>&1; then ok=1; else ok=0; fi; \
		cat $(MA_O)/log/$$t.log; \
		line=$$(grep -E '^[0-9]+ tests, [0-9]+ failed$$' $(MA_O)/log/$$t.log | tail -n 1); \
		n=$$(echo "$$line" | awk '{print $$1}'); m=$$(echo "$$line" | awk '{print $$3}'); \
		total=$$((total + $${n:-0})); failed=$$((failed + $${m:-0})); \
		if [ $$ok = 0 ] || [ -z "$$line" ]; then bad="$$bad $$t"; fi; \
	done; \
	echo "nano media-apps: $$total tests, $$failed failed"; \
	if [ -n "$$bad" ]; then echo "nano media-apps: FAILED:$$bad" >&2; exit 1; fi

media-apps-clean:
	@test -n "$(MA_O)" && test "$(MA_O)" != "/"
	rm -rf -- "$(MA_O)"

-include $(wildcard $(MA_O)/*/*.d $(MA_O)/*/*/*.d $(MA_O)/*/*/*/*.d $(MA_O)/*/*/*/*/*.d)
