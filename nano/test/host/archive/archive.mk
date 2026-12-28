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

# NanoArchive's host tests (the catch-up's ARCHIVE package; docs/linux/DECISIONS.md CU-ARCHIVE-4),
# included by ../Makefile after its flags and helpers. Android's gammaos_nano_archive_tests and
# gammaos_nano_archive_fuzzer (nano/Android.bp) on the host, against the same libziparchive and LZMA
# SDK sources the image's packages build, through the same build files
# (linux/package/thimsy-ziparchive/build/Makefile, linux/package/lzma-sdk/build/Makefile):
#
#   check-archive       nano_archive_test: test/archive/NanoArchive_test.cpp over NanoArchive.cpp and
#                       NanoManual.cpp (zip and 7z round trips, hostile archives, comic pages; the 7z
#                       fixtures in test/fixtures/archive/), and archive_caps_test: Cap::ArchiveBrowsing
#                       from the switch's define (platform/linux/Capabilities.cpp built with
#                       NANO_FEATURE_ARCHIVE, as the image's Nano is)
#   check-archive-fuzz  nano_archive_fuzz: test/fuzz/archive_fuzzer.cpp's LLVMFuzzerTestOneInput driven
#                       by fuzz_replay.cpp (g++ has no libFuzzer): the corpus, a few zips made in memory,
#                       and ARCHIVE_FUZZ_RUNS (default 1000) seeded mutations of each input, for at most
#                       ARCHIVE_FUZZ_SECONDS (default 200), under ASan and UBSan
#   check-archive-rar   nano_archive_rar_test (CU-PDF-9): the same NanoArchive_test.cpp over NanoArchive.cpp
#                       and NanoManual.cpp built with NANO_FEATURE_ARCHIVE_RAR, linked with
#                       platform/linux/ArchiveRar.cpp on the host's libarchive, as the image's Nano is
#                       (cmake/features.d/pdf.cmake): RAR through nanoarc's RAR Source, comic.cbr's
#                       pages through nanomanual::comicPages, and extract()'s RAR refusal. It also needs
#                       libarchive's development files (pkg-config libarchive; libarchive-dev).
#
# All three are heavy (they compile libziparchive and the SDK): they run linux/tools/build_guard.sh as
# check-unit does, so not while an Android build may run. They need, and print
# "SKIP <target>: missing ..." and build nothing without:
#   - the sources, downloads that are not in this repository, at the tag the packages pin:
#     ZIPARCHIVE_SRC (AOSP system/libziparchive; default work/archive-src/libziparchive) and
#     LZMA_SDK_SRC (AOSP external/lzma's C folder; default work/archive-src/lzma/C). README.md here
#     gives the two clone commands.
#   - a C++ compiler with <span> (C++20, GCC 10 or later) for libziparchive. WSL's Ubuntu 20.04 has
#     g++ 9.4: run with CXX=g++-10 CC=gcc-10 and an O of its own, so the compat layer this make also
#     builds uses the same compiler and one ASan runtime is linked.
#   - zlib.h (zlib1g-dev).

.PHONY: check-archive check-archive-fuzz check-archive-rar archive-guard

ARC_O := $(O)/archive
ARCHIVE_SRC ?= $(REPO)/work/archive-src
ZIPARCHIVE_SRC ?= $(ARCHIVE_SRC)/libziparchive
LZMA_SDK_SRC ?= $(ARCHIVE_SRC)/lzma/C
ARCHIVE_FUZZ_RUNS ?= 1000
# The replay stops mutating after this many seconds, well inside compat.mk's test timeout.
ARCHIVE_FUZZ_SECONDS ?= 200
ARC_ZIP_PKG := $(REPO)/linux/package/thimsy-ziparchive
ARC_LZMA_PKG := $(REPO)/linux/package/lzma-sdk

# --- what is missing (probed only when an archive goal is asked for) --------------------------------
ifneq ($(filter check-archive check-archive-fuzz check-archive-rar,$(MAKECMDGOALS)),)
ARC_HAVE_SPAN := $(shell printf '\043include <span>\n' | $(CXX) -std=gnu++2a -E -x c++ - >/dev/null 2>&1 && echo yes)
$(call probe_headers,zlib.h)
endif
ARC_MISSING := $(strip \
	$(if $(wildcard $(ZIPARCHIVE_SRC)/zip_archive.cc),,libziparchive sources (ZIPARCHIVE_SRC=$(ZIPARCHIVE_SRC))) \
	$(if $(wildcard $(LZMA_SDK_SRC)/7zArcIn.c),,LZMA SDK sources (LZMA_SDK_SRC=$(LZMA_SDK_SRC))) \
	$(if $(ARC_HAVE_SPAN),,<span> in $(CXX) (C++20: run with CXX=g++-10 or later)) \
	$(call missing_of,zlib.h))
# check-archive-rar also needs libarchive (probed only when that goal is asked for).
ifneq ($(filter check-archive-rar,$(MAKECMDGOALS)),)
ARC_HAVE_LIBARCHIVE := $(shell pkg-config --exists libarchive 2>/dev/null && echo yes)
ARC_LIBARCHIVE_CFLAGS := $(if $(ARC_HAVE_LIBARCHIVE),$(shell pkg-config --cflags libarchive))
ARC_LIBARCHIVE_LIBS := $(if $(ARC_HAVE_LIBARCHIVE),$(shell pkg-config --libs libarchive))
endif
ARC_RAR_MISSING := $(strip $(ARC_MISSING) \
	$(if $(ARC_HAVE_LIBARCHIVE),,libarchive development files (pkg-config libarchive; libarchive-dev)))

# --- the guard: these goals are as heavy as check-unit ----------------------------------------------
archive-guard:
ifneq ($(GUARD),)
	@sh $(GUARD) --light --target check-unit
else
	@echo "nano host: no linux/tools/build_guard.sh; only compat.mk's memory floor applies" >&2
endif

# --- the two libraries, built as the image's packages build them -------------------------------------
# Static here (the packages install shared ones), without sanitizers: the sanitizers watch Nano's
# files, and these are third-party code compiled as Android compiles it.
ARC_LIB_FLAGS := -O1 -g
ARC_ZIP_LIB := $(ARC_O)/ziparchive/libziparchive.a
ARC_LZMA_LIB := $(ARC_O)/lzma-sdk/liblzmasdk.a
ARC_ZIP_INPUTS := $(wildcard $(ZIPARCHIVE_SRC)/*.cc $(ZIPARCHIVE_SRC)/*.cpp $(ZIPARCHIVE_SRC)/*.h \
	$(ZIPARCHIVE_SRC)/include/ziparchive/*.h $(ARC_ZIP_PKG)/build/Makefile $(ARC_ZIP_PKG)/shim/*.cpp \
	$(ARC_ZIP_PKG)/shim/*/*.h $(ARC_ZIP_PKG)/shim/*/*/*.h)
ARC_LZMA_INPUTS := $(wildcard $(LZMA_SDK_SRC)/*.c $(LZMA_SDK_SRC)/*.h $(ARC_LZMA_PKG)/build/Makefile)

$(ARC_ZIP_LIB): $(ARC_ZIP_INPUTS) | archive-guard
	$(COMPAT_CC_RUN) $(MAKE) --no-print-directory -f $(ARC_ZIP_PKG)/build/Makefile SRC=$(ZIPARCHIVE_SRC) \
		BUILD_DIR=$(ARC_O)/ziparchive CXX="$(CXX)" AR="$(AR)" CXXFLAGS="$(ARC_LIB_FLAGS)" static
$(ARC_LZMA_LIB): $(ARC_LZMA_INPUTS) | archive-guard
	$(COMPAT_CC_RUN) $(MAKE) --no-print-directory -f $(ARC_LZMA_PKG)/build/Makefile SRC=$(LZMA_SDK_SRC) \
		BUILD_DIR=$(ARC_O)/lzma-sdk CC="$(CC)" AR="$(AR)" CFLAGS="$(ARC_LIB_FLAGS)" static

# --- Nano's files, with the unit tests' flags ---------------------------------------------------------
# The unit tests' include path, then libziparchive's public headers, the three stand-ins they include
# (shim/public: never the private ones, whose names Nano's compat headers also use) and the SDK's
# folder: what ziparchive.pc and lzma-sdk.pc give the image's build.
ARC_CPPFLAGS := $(UNIT_CPPFLAGS) -I$(ZIPARCHIVE_SRC)/include -I$(ARC_ZIP_PKG)/shim/public -I$(LZMA_SDK_SRC)
ARC_TEST_OBJS := $(patsubst %.cpp,$(ARC_O)/obj/%.o,test/archive/NanoArchive_test.cpp NanoArchive.cpp NanoManual.cpp)
ARC_FUZZ_OBJS := $(patsubst %.cpp,$(ARC_O)/obj/%.o,test/fuzz/archive_fuzzer.cpp NanoArchive.cpp \
	test/host/archive/fuzz_replay.cpp)
ARC_LIBS = $(ARC_ZIP_LIB) $(ARC_LZMA_LIB) -lz

$(ARC_O)/obj/%.o: $(NANO)/%.cpp | archive-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_STD) $(UNIT_WARN) $(UNIT_FLAGS) $(ARC_CPPFLAGS) -MMD -MP -c $< -o $@

$(ARC_O)/bin/nano_archive_test: $(ARC_TEST_OBJS) $(ARC_ZIP_LIB) $(ARC_LZMA_LIB) $(COMPAT_ASAN_LIB) \
		$(COMPAT_LIBTHIMSY_ASAN) | archive-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_FLAGS) $(filter %.o,$^) $(GTEST_LIBS) $(ARC_LIBS) $(NANOCOMPAT_ASAN_LIBS) -o $@

$(ARC_O)/bin/nano_archive_fuzz: $(ARC_FUZZ_OBJS) $(ARC_ZIP_LIB) $(ARC_LZMA_LIB) $(COMPAT_ASAN_LIB) \
		$(COMPAT_LIBTHIMSY_ASAN) | archive-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_FLAGS) $(filter %.o,$^) $(ARC_LIBS) $(NANOCOMPAT_ASAN_LIBS) -o $@

# --- the RAR reader (CU-PDF-9) -------------------------------------------------------------------------
# NanoArchive.cpp and the test file again, with NANO_FEATURE_ARCHIVE_RAR (so in a folder of their own),
# and Linux's RAR reader, ArchiveRar.cpp, on the host's libarchive: the .cbr path of the image's Nano.
ARC_RAR_CPPFLAGS = $(ARC_CPPFLAGS) -DNANO_FEATURE_ARCHIVE_RAR $(ARC_LIBARCHIVE_CFLAGS)
ARC_RAR_OBJS := $(patsubst %.cpp,$(ARC_O)/rar-obj/%.o,test/archive/NanoArchive_test.cpp NanoArchive.cpp NanoManual.cpp \
	platform/linux/ArchiveRar.cpp)

$(ARC_O)/rar-obj/%.o: $(NANO)/%.cpp | archive-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_STD) $(UNIT_WARN) $(UNIT_FLAGS) $(ARC_RAR_CPPFLAGS) -MMD -MP -c $< -o $@

$(ARC_O)/bin/nano_archive_rar_test: $(ARC_RAR_OBJS) $(ARC_ZIP_LIB) $(ARC_LZMA_LIB) $(COMPAT_ASAN_LIB) \
		$(COMPAT_LIBTHIMSY_ASAN) | archive-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_FLAGS) $(filter %.o,$^) $(GTEST_LIBS) $(ARC_LIBS) $(ARC_LIBARCHIVE_LIBS) \
		$(NANOCOMPAT_ASAN_LIBS) -o $@

# --- Cap::ArchiveBrowsing with the define -------------------------------------------------------------
# The Linux platform's capabilities and settings as nano/platform/linux/tests/platform.mk builds them
# for capabilities_test, plus NANO_FEATURE_ARCHIVE: that test is built without the feature defines,
# so it sees the switch off; this one sees it on.
ARC_CAPS_CPPFLAGS := $(COMPAT_TEST_CPPFLAGS) -I$(NANO)/platform/linux -iquote $(NANO) -idirafter $(HL_DRM_UAPI) \
	-DNANO_FEATURE_ARCHIVE
ARC_CAPS_OBJS := $(patsubst %.cpp,$(ARC_O)/caps-obj/%.o,platform/linux/Capabilities.cpp platform/linux/Settings.cpp \
	test/host/archive/archive_caps_test.cpp)

$(ARC_O)/caps-obj/%.o: $(NANO)/%.cpp | archive-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(COMPAT_STD) $(COMPAT_WARN) $(COMPAT_ASAN_FLAGS) $(ARC_CAPS_CPPFLAGS) -MMD -MP -c $< -o $@

$(ARC_O)/bin/archive_caps_test: $(ARC_CAPS_OBJS) $(COMPAT_ASAN_LIB) $(COMPAT_LIBTHIMSY_ASAN) | archive-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(COMPAT_ASAN_FLAGS) $(filter %.o,$^) $(NANOCOMPAT_ASAN_LIBS) -o $@

# --- the runs -------------------------------------------------------------------------------------
# The 7z fixtures are read in place; every test writes under TMPDIR, which must not be tmpfs for the
# Compress tests (they skip there: Compress refuses a tmpfs folder).
ARC_TEST_ENV = NANO_TEST_FIXTURES=$(NANO)/test/fixtures TMPDIR=$(ARC_O)/tmp $(COMPAT_TEST_ENV)

# Runs the programs $(1); each must exit 0 and print its summary (the stand-in's "N tests, 0 failed",
# GoogleTest's "[  PASSED  ]" or the replay's "archive fuzz replay: ..., no crash").
define ARC_RUN
mkdir -p $(ARC_O)/log $(ARC_O)/tmp; bad=""; \
	for t in $(1); do \
		echo "== $$t"; log=$(ARC_O)/log/$$t.log; \
		if (cd $(ARC_O)/tmp && $(ARC_TEST_ENV) $(COMPAT_TEST_RUN) $(ARC_O)/bin/$$t $(2)) >$$log 2>&1; then ok=1; late=; else \
			if [ $$? = 124 ]; then late="(timed out after $(COMPAT_TEST_TIMEOUT) s)"; else late=; fi; ok=0; fi; \
		cat $$log; \
		if [ $$ok = 0 ] || ! grep -Eq '^[0-9]+ tests, 0 failed$$|^\[  PASSED  \]|^archive fuzz replay: .*no crash$$' $$log; then \
			bad="$$bad $$t$$late"; fi; \
	done; \
	if [ -n "$$bad" ]; then echo "nano $(3): FAILED:$$bad" >&2; exit 1; fi; \
	echo "nano $(3): passed ($(words $(1)) programs)"
endef

ifeq ($(ARC_MISSING),)
check-archive: archive-guard $(ARC_O)/bin/nano_archive_test $(ARC_O)/bin/archive_caps_test
	@$(call ARC_RUN,nano_archive_test archive_caps_test,$(TEST_ARGS),check-archive)

check-archive-fuzz: archive-guard $(ARC_O)/bin/nano_archive_fuzz
	@$(call ARC_RUN,nano_archive_fuzz,-runs=$(ARCHIVE_FUZZ_RUNS) -max_total_time=$(ARCHIVE_FUZZ_SECONDS) $(NANO)/test/fixtures/archive,check-archive-fuzz)
else
check-archive check-archive-fuzz:
	@echo "SKIP $@: missing $(ARC_MISSING)"
endif

ifeq ($(ARC_RAR_MISSING),)
check-archive-rar: archive-guard $(ARC_O)/bin/nano_archive_rar_test
	@$(call ARC_RUN,nano_archive_rar_test,$(TEST_ARGS),check-archive-rar)
else
check-archive-rar:
	@echo "SKIP $@: missing $(ARC_RAR_MISSING)"
endif

.PHONY: archive-clean
clean: archive-clean
archive-clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(ARC_O)"

-include $(wildcard $(ARC_O)/obj/*.d $(ARC_O)/obj/*/*.d $(ARC_O)/obj/*/*/*.d $(ARC_O)/obj/*/*/*/*.d \
	$(ARC_O)/caps-obj/*/*/*.d $(ARC_O)/caps-obj/*/*/*/*.d \
	$(ARC_O)/rar-obj/*.d $(ARC_O)/rar-obj/*/*.d $(ARC_O)/rar-obj/*/*/*.d)
