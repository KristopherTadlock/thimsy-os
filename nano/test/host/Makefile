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

# Nano's host build with g++ 9.4 and make, no CMake (docs/linux/IMPLEMENTATION.md C.3, D.1). Reads
# nano/build/sources.txt with its sources.d/*.txt fragments and nano/build/unit-closure.txt (awk
# turns them into make variables) and builds out of tree under O, so nothing is written next to
# the sources. Run it as
#
#   nice -n 19 make -C nano/test/host -j1 check-compat check-unit-0
#
# Targets:
#   check-compat   libthimsy's and compat/'s tests (compat/compat.mk)
#   check-stubs    the layer-2 stubs' checks and the stub generator's self test (compat/stubs/stubs.mk)
#   check-unit-0   every test/unit program whose closure needs no outside library, through the shims,
#                  with libthimsy/testing's GoogleTest stand-in; lists the others with their needs
#   check-unit     every test/unit program; a program whose outside headers are missing prints
#                  "SKIP <program>: missing <header>" (heavy: refused while an Android build may run)
#   syntax-core    g++ -fsyntax-only of every [core] file, no sanitizers (heavy; SKIPs without the
#                  library headers or G4's compat/stubs)
#   headless       nano-headless for the host E2E (heavy; SKIPs without the library headers)
#   check-headless-0  the host platform's small programs (NanoPlatform.cpp, the host platform but
#                  DrmHost.cpp, the GL stub with gen.py's output, NanoLaunchCommit.cpp, the firmware
#                  launcher for launch_commit_test), linked as nano-headless links
#   check-archive, check-archive-fuzz  NanoArchive's tests and fuzz run on libziparchive and the LZMA
#                  SDK (heavy; SKIP without their sources: archive/README.md)
#   check-archive-rar  NanoArchive's tests with Linux's RAR reader on libarchive (CU-PDF-9; heavy, as
#                  check-archive, and SKIP also without libarchive's development files)
#   list-unit      each test program, its production files, its needs and whether check-unit-0 has it
#   clean          removes O's unit, syntax and headless trees (compat-clean removes compat's)
#   check          check-compat, check-stubs, check-unit-0 and check-headless-0 (the default)
#
# Every target first runs linux/tools/build_guard.sh --light --target <the heaviest goal asked>: while
# an Android build may be running only check-compat and check-unit-0 pass (with 6 GB available), and
# nothing passes under the memory floor. The heavy targets probe their headers before the guard, so a
# machine without the libraries prints SKIP and compiles nothing. Compilers run at nice 19 under a
# 3 GiB address-space limit with OOM score 1000; test programs run with randomisation off (setarch -R:
# GCC 9's ASan hangs on WSL2 otherwise) under a timeout. nano/test/host/DEPS.md lists the packages.
#
# Variables: O (default ~/.cache/thimsy/nano-host), GTEST (standin, or system for an installed
# GoogleTest), GUARD (the guard script; empty skips it, leaving compat.mk's memory floor), PROGRAMS
# (limit check-unit-0 and check-unit to these programs), TEST_ARGS (passed to every test program),
# NANO_DATA (a tree holding the base's asset folders, ps3xmb/ and the rest: the output of
# `nano_tree.py compose`; default <repo>/work/nano-composed when it exists).
#
# Test data: the programs read test/fixtures and, some of them, the asset folders. nano/ has only the
# asset files the patch changes, so each run lays out $(O)/unit/data the way Soong installs `data`:
# test/fixtures from nano/, each asset folder from NANO_DATA (linked) overlaid with nano/'s (copied),
# as compose does. A program whose test names an asset folder (@<folder> in unit-closure.txt)
# is skipped, with the reason, when NANO_DATA is not set.

HOST_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
NANO := $(abspath $(HOST_DIR)/../..)
REPO := $(abspath $(NANO)/..)
LIBTHIMSY := $(REPO)/libthimsy
O ?= $(HOME)/.cache/thimsy/nano-host
COMPAT_O ?= $(O)/compat
GUARD ?= $(wildcard $(REPO)/linux/tools/build_guard.sh)
GTEST ?= standin
NANO_DATA ?= $(wildcard $(REPO)/work/nano-composed)
CXX ?= g++
SOURCES_TXT := $(NANO)/build/sources.txt
# sources.txt's fragments (CU-REG-NANO): paths added to its hand sections, read after it in name order.
SOURCES_D := $(sort $(wildcard $(NANO)/build/sources.d/*.txt))
CLOSURE_TXT := $(NANO)/build/unit-closure.txt

.PHONY: check-unit-0-programs check-unit-programs check-headless-0-programs check check-unit-0 check-unit syntax-core headless check-headless-0 list-unit clean host-guard check-stubs
.SUFFIXES:
.DEFAULT_GOAL := check

include $(HOST_DIR)/compat/compat.mk
include $(NANO)/compat/stubs/stubs.mk

# --- the lists -------------------------------------------------------------------------------------
# sources.txt: SRC_<section> (dashes become underscores). unit-closure.txt: UNIT_PROGRAMS, UNIT0_PROGRAMS
# (no outside headers), UNIT_SRCS_<program>, UNIT_NEEDS_<program> (headers) and UNIT_ASSETS_<program>
# (asset folders).
$(O)/lists.mk: $(SOURCES_TXT) $(SOURCES_D) $(CLOSURE_TXT) $(HOST_DIR)/Makefile
	@mkdir -p $(@D)
	@awk '/^[ \t]*(#|$$)/ { next } \
	  /^\[[a-z0-9-]+\][ \t]*$$/ { s = $$0; sub(/^\[/, "", s); sub(/\][ \t]*$$/, "", s); gsub(/-/, "_", s); \
	    print "SRC_" s " :="; next } \
	  { gsub(/[ \t]/, ""); print "SRC_" s " += " $$0 }' $(SOURCES_TXT) >$@.new
	@if [ -n "$(SOURCES_D)" ]; then awk 'FNR == 1 { s = "" } \
	  /^[ \t]*(#|$$)/ { next } \
	  /^\[[a-z0-9-]+\][ \t]*$$/ { s = $$0; sub(/^\[/, "", s); sub(/\][ \t]*$$/, "", s); gsub(/-/, "_", s); next } \
	  s != "" { gsub(/[ \t]/, ""); print "SRC_" s " += " $$0 }' $(SOURCES_D) >>$@.new; fi
	@awk -F '\t' '/^#/ || NF < 3 { next } \
	  { srcs = ($$2 == "-") ? "" : $$2; needs = ""; assets = ""; n = split(($$3 == "-") ? "" : $$3, w, " "); \
	    for (i = 1; i <= n; i++) if (w[i] ~ /^@/) assets = assets " " substr(w[i], 2); else needs = needs " " w[i]; \
	    print "UNIT_PROGRAMS += " $$1; print "UNIT_SRCS_" $$1 " := " srcs; print "UNIT_NEEDS_" $$1 " :=" needs; \
	    print "UNIT_ASSETS_" $$1 " :=" assets; if (needs == "") print "UNIT0_PROGRAMS += " $$1 }' $(CLOSURE_TXT) >>$@.new
	@mv -f $@.new $@
-include $(O)/lists.mk

ifneq ($(PROGRAMS),)
UNIT_SELECTED := $(filter $(PROGRAMS),$(UNIT_PROGRAMS))
else
UNIT_SELECTED := $(UNIT_PROGRAMS)
endif
UNIT0_SELECTED := $(filter $(UNIT0_PROGRAMS),$(UNIT_SELECTED))
# The programs that can't run for want of NANO_DATA.
NANO_DATA_ABS := $(if $(NANO_DATA),$(abspath $(NANO_DATA)))
UNIT_NODATA := $(if $(NANO_DATA_ABS),,$(foreach p,$(UNIT_PROGRAMS),$(if $(strip $(UNIT_ASSETS_$(p))),$(p))))

# --- the guard -------------------------------------------------------------------------------------
HEAVY_GOALS := headless syntax-core check-unit check-unit-programs
# (<goal>-programs, which builds a goal's programs, is of the goal's class.)
GUARD_GOAL := $(patsubst %-programs,%,$(firstword $(filter $(HEAVY_GOALS),$(MAKECMDGOALS)) \
	$(filter check-unit-0 check-compat check-unit-0-programs check-compat-programs,$(MAKECMDGOALS)) check-unit-0))
host-guard:
ifneq ($(GUARD),)
	@sh $(GUARD) --light --target $(GUARD_GOAL)
else
	@echo "nano host: no linux/tools/build_guard.sh; only compat.mk's memory floor applies" >&2
endif
# compat.mk's own check (memory floor, tools) runs after ours; everything compat builds waits for it.
compat-guard: host-guard

# --- flags -----------------------------------------------------------------------------------------
# GCC-only warnings Clang does not give, so no Nano file is edited for GCC's sake (C.3). One place.
# -Wdangling-else: GCC warns on "if (c) EXPECT_TRUE(x);" although the macro blocks the else (as
# GoogleTest's does); Clang does not. -Wmisleading-indentation: GCC's -Wall has it and NanoAudio.cpp
# writes "if (a) x; if (b) y;" on one line (found by G4's syntax check against the stubs).
GCC_SUPPRESS := -Wno-class-memaccess -Wno-stringop-truncation -Wno-format-truncation -Wno-dangling-else \
	-Wno-misleading-indentation
# Without GNU's extensions, and Nano's own files with -Wextra, as tests/unit/test_nano_units.py builds them:
# where it reads these programs' results (THIMSY_NANO_UNIT_LOGS), nothing it would refuse gets by.
UNIT_STD := -std=c++17
UNIT_WARN := -Wall -Werror $(GCC_SUPPRESS)
# Android builds NanoDeviceKeys.cpp without -Wextra, and its key tables name only the fields they set.
UNIT_WEXTRA_NanoDeviceKeys := -Wno-missing-field-initializers
unit_wextra = $(if $(filter test/%,$(1)),,-Wextra $(UNIT_WEXTRA_$(1)))
UNIT_FLAGS := $(COMPAT_ASAN_FLAGS)
# compat/include first (NANOCOMPAT_CPPFLAGS), then nano/ and Android.bp's local_include_dirs, then the
# tests' helpers: the order tools/nano-tree/include_census.py resolves includes in.
NANO_CPPFLAGS := $(NANOCOMPAT_CPPFLAGS) -I$(NANO) -I$(NANO)/liba52/include -I$(NANO)/nanosvg
ifeq ($(GTEST),system)
GTEST_CPPFLAGS :=
GTEST_LIBS := -lgtest_main -lgtest
else
GTEST_CPPFLAGS := -I$(LIBTHIMSY)/testing
GTEST_LIBS :=
endif
UNIT_CPPFLAGS := $(NANO_CPPFLAGS) -I$(NANO)/test/unit $(GTEST_CPPFLAGS)
# The libraries behind the outside headers a program needs.
unit_ldlibs = $(strip $(if $(filter zlib.h,$(1)),-lz) $(if $(filter openssl/%,$(1)),-lcrypto) \
	$(if $(filter tinyxml2.h,$(1)),-ltinyxml2) \
	$(if $(filter ft2build.h,$(1)),-lfreetype))

# Header probes, with the include flags the library packages need. A probe runs only for a goal
# that needs it.
LIB_CPPFLAGS := $(or $(shell pkg-config --cflags freetype2 libdrm 2>/dev/null),-I/usr/include/freetype2 -I/usr/include/libdrm)
# A unit program may reach ft2build.h (NanoRescueText_test).
UNIT_CPPFLAGS += $(LIB_CPPFLAGS)
have_header = $(shell printf '\043include <%s>\n' '$(1)' | $(CXX) $(UNIT_STD) $(LIB_CPPFLAGS) -E -x c++ - >/dev/null 2>&1 && echo yes)
probe_headers = $(foreach h,$(1),$(eval HAVE_$(h) := $(call have_header,$(h))))
missing_of = $(strip $(foreach h,$(1),$(if $(HAVE_$(h)),,$(h))))

# --- unit programs ---------------------------------------------------------------------------------
UNIT_O := $(O)/unit
unit_bin = $(UNIT_O)/bin/$(1)
unit_objs = $(UNIT_O)/obj/test/unit/$(1).o $(patsubst %.cpp,$(UNIT_O)/obj/%.o,$(UNIT_SRCS_$(1)))

$(UNIT_O)/obj/%.o: $(NANO)/%.cpp | host-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_STD) $(UNIT_WARN) $(call unit_wextra,$*) $(UNIT_FLAGS) $(UNIT_CPPFLAGS) -MMD -MP -c $< -o $@

define UNIT_RULE
$(call unit_bin,$(1)): $(call unit_objs,$(1)) $(COMPAT_ASAN_LIB) $(COMPAT_LIBTHIMSY_ASAN) | host-guard compat-guard
	@mkdir -p $$(@D)
	$$(COMPAT_CC_RUN) $$(CXX) $$(UNIT_FLAGS) $$(filter %.o,$$^) $$(GTEST_LIBS) $$(call unit_ldlibs,$$(UNIT_NEEDS_$(1))) \
		$$(NANOCOMPAT_ASAN_LIBS) -o $$@
endef
$(foreach p,$(UNIT_PROGRAMS),$(eval $(call UNIT_RULE,$(p))))

# These also run built with the flags Nano has (Android.bp's gammaos_nano_json_fastmath_tests), as
# <program>.fastmath: under -ffast-math a check for NaN written as v == v is always true. Compiled only:
# at the link the flag would change the whole program's rounding of tiny numbers. Without -Werror: the
# optimiser gives GCC warnings the ordinary build, which has it, does not.
FASTMATH_PROGRAMS := NanoFastMath_test NanoJson_test
FASTMATH_FLAGS := -O2 -ffast-math -fno-math-errno -fno-trapping-math
fastmath_of = $(patsubst %,%.fastmath,$(filter $(FASTMATH_PROGRAMS),$(1)))
fastmath_objs = $(UNIT_O)/obj-fastmath/test/unit/$(1).o $(patsubst %.cpp,$(UNIT_O)/obj-fastmath/%.o,$(UNIT_SRCS_$(1)))

$(UNIT_O)/obj-fastmath/%.o: $(NANO)/%.cpp | host-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_STD) $(filter-out -Werror,$(UNIT_WARN)) $(UNIT_FLAGS) $(FASTMATH_FLAGS) \
		$(UNIT_CPPFLAGS) -MMD -MP -c $< -o $@

define FASTMATH_RULE
$(call unit_bin,$(1).fastmath): $(call fastmath_objs,$(1)) $(COMPAT_ASAN_LIB) $(COMPAT_LIBTHIMSY_ASAN) | host-guard compat-guard
	@mkdir -p $$(@D)
	$$(COMPAT_CC_RUN) $$(CXX) $$(UNIT_FLAGS) $$(filter %.o,$$^) $$(GTEST_LIBS) $$(call unit_ldlibs,$$(UNIT_NEEDS_$(1))) \
		$$(NANOCOMPAT_ASAN_LIBS) -o $$@
endef
$(foreach p,$(FASTMATH_PROGRAMS),$(eval $(call FASTMATH_RULE,$(p))))

# Runs the programs $(1) under the name $(2); prints each one's output and a total; fails if any
# program fails, or if there is none to run (a misspelt PROGRAMS=). $(UNIT_O)/log has this run's logs alone
# (tests/run.sh's THIMSY_NANO_UNIT_LOGS reads them). Totals come from the stand-in's
# "N tests, M failed" line, or GoogleTest's own lines.
UNIT_DATA := $(UNIT_O)/data
# THIMSY_TEST_TMP: a folder for the tests' own files, for a checkout or a home on a slow disk (tests/run.sh).
UNIT_TMP := $(if $(THIMSY_TEST_TMP),$(THIMSY_TEST_TMP)/nano-unit,$(UNIT_O)/tmp)
HL_TMP = $(if $(THIMSY_TEST_TMP),$(THIMSY_TEST_TMP)/nano-headless,$(HL_O)/tmp)
# THIMSY_DIR: the repository, whose mods/ lists some tests hold Nano's catalogues to (skipped without it).
UNIT_ENV = NANO_TEST_FIXTURES=$(UNIT_DATA)/test/fixtures NANO_DAIJISHOU_DIR=$(UNIT_DATA)/ps3xmb/daijishou \
	TMPDIR=$(UNIT_TMP) THIMSY_DIR=$(REPO) $(COMPAT_TEST_ENV) \
	$(addprefix THIMSY_MULTITAP_TABLE=,$(wildcard $(REPO)/mods/retroarch-multitap/games.json))
ASSET_DIRS := ps3xmb nano_esde_themes nano_esde_assets
# Real directories, so a test's "fixtures/../../ps3xmb" stays in the data tree. nano/'s files are
# copied (android::base::ReadFileToString refuses a symbolic link, as on Android); the base's asset
# files, tens of MB, are linked (no test reads them that way today).
define UNIT_DATA_SETUP
if [ -n "$(NANO_DATA_ABS)" ] && [ -e "$(NANO_DATA_ABS)/.nano-compose-unfinished" ]; then \
		echo "$(NANO_DATA_ABS) is only half written: run nano_tree.py compose again" >&2; exit 1; fi; \
	rm -rf $(UNIT_DATA) && mkdir -p $(UNIT_DATA)/test && cp -R $(NANO)/test/fixtures $(UNIT_DATA)/test/ && \
	for d in $(ASSET_DIRS); do \
		if [ -n "$(NANO_DATA_ABS)" ] && [ -d "$(NANO_DATA_ABS)/$$d" ]; then cp -Rs "$(NANO_DATA_ABS)/$$d" $(UNIT_DATA)/ || exit 1; fi; \
		if [ -d $(NANO)/$$d ]; then mkdir -p $(UNIT_DATA)/$$d && cp -R --remove-destination $(NANO)/$$d/. $(UNIT_DATA)/$$d/ || exit 1; fi; \
	done
endef
define UNIT_RUN
$(if $(strip $(1)),,echo "nano $(2): nothing to run$(if $(PROGRAMS), (PROGRAMS=$(PROGRAMS)))" >&2; exit 1;) \
	$(UNIT_DATA_SETUP); \
	rm -rf $(UNIT_O)/log; mkdir -p $(UNIT_O)/log $(UNIT_TMP) $(UNIT_O)/run; total=0; failed=0; skipped=0; bad=""; \
	for t in $(1); do \
		echo "== $$t"; \
		log=$(UNIT_O)/log/$$t.log; \
		if (cd $(UNIT_O)/run && $(UNIT_ENV) $(COMPAT_TEST_RUN) $(UNIT_O)/bin/$$t $(TEST_ARGS)) >$$log 2>&1; then ok=1; late=; else \
			if [ $$? = 124 ]; then late="(timed out after $(COMPAT_TEST_TIMEOUT) s)"; else late=; fi; ok=0; fi; \
		cat $$log; \
		line=$$(grep -E '^[0-9]+ tests, [0-9]+ failed$$' $$log | tail -n 1); \
		if [ -n "$$line" ]; then \
			n=$$(echo "$$line" | awk '{print $$1}'); m=$$(echo "$$line" | awk '{print $$3}'); \
		else \
			n=$$(sed -n 's/^\[==========\] \([0-9][0-9]*\) tests\{0,1\} from .* ran\..*/\1/p' $$log | tail -n 1); \
			m=$$(sed -n 's/^\[  FAILED  \] \([0-9][0-9]*\) tests\{0,1\}, listed below:$$/\1/p' $$log | tail -n 1); \
			[ -n "$$n" ] && line=gtest; \
		fi; \
		s=$$(sed -n 's/^\[  SKIPPED \] \([0-9][0-9]*\) tests\{0,1\}, listed below:$$/\1/p' $$log | tail -n 1); \
		total=$$((total + $${n:-0})); failed=$$((failed + $${m:-0})); skipped=$$((skipped + $${s:-0})); \
		if [ $$ok = 0 ] || [ -z "$$line" ]; then bad="$$bad $$t$$late"; fi; \
	done; \
	echo "nano $(2): $$total tests, $$failed failed, $$skipped skipped, in $(words $(1)) programs"; \
	if [ -n "$$bad" ]; then echo "nano $(2): FAILED:$$bad" >&2; exit 1; fi
endef

UNIT0_RUNNABLE := $(filter-out $(UNIT_NODATA),$(UNIT0_SELECTED))
nodata_skips = $(foreach p,$(filter $(UNIT_NODATA),$(1)),echo "SKIP $(p): needs the base's $(UNIT_ASSETS_$(p)) (set NANO_DATA, or run: py -3.12 tools/nano-tree/nano_tree.py compose work/nano-composed)";)

UNIT0_RUN := $(UNIT0_RUNNABLE) $(call fastmath_of,$(UNIT0_RUNNABLE))

# Every program check-unit-0 (check-unit, check-headless-0) runs, built and not run: tests/run.sh cxx builds
# them with several compilers at once (THIMSY_CXX_JOBS), then has the goal run the tests one after another.
check-unit-0-programs: host-guard $(foreach p,$(UNIT0_RUN),$(call unit_bin,$(p)))

check-unit-0: host-guard $(foreach p,$(UNIT0_RUN),$(call unit_bin,$(p)))
	@$(foreach p,$(filter-out $(UNIT0_SELECTED),$(UNIT_SELECTED)),echo "not in check-unit-0: $(p) (needs $(UNIT_NEEDS_$(p)))";)
	@$(call nodata_skips,$(UNIT0_SELECTED))
	@$(call UNIT_RUN,$(UNIT0_RUN),check-unit-0)

ifneq ($(filter check-unit check-unit-programs,$(MAKECMDGOALS)),)
$(call probe_headers,$(sort $(foreach p,$(UNIT_SELECTED),$(UNIT_NEEDS_$(p)))))
endif
UNIT_HEADERS_OK := $(foreach p,$(UNIT_SELECTED),$(if $(call missing_of,$(UNIT_NEEDS_$(p))),,$(p)))
UNIT_RUNNABLE := $(filter-out $(UNIT_NODATA),$(UNIT_HEADERS_OK))

UNIT_RUN_ALL := $(UNIT_RUNNABLE) $(call fastmath_of,$(UNIT_RUNNABLE))

check-unit-programs: host-guard $(foreach p,$(UNIT_RUN_ALL),$(call unit_bin,$(p)))

check-unit: host-guard $(foreach p,$(UNIT_RUN_ALL),$(call unit_bin,$(p)))
	@$(foreach p,$(filter-out $(UNIT_HEADERS_OK),$(UNIT_SELECTED)),echo "SKIP $(p): missing $(call missing_of,$(UNIT_NEEDS_$(p)))";)
	@$(call nodata_skips,$(UNIT_HEADERS_OK))
	@$(call UNIT_RUN,$(UNIT_RUN_ALL),check-unit)

list-unit:
	@$(foreach p,$(UNIT_PROGRAMS),printf '%s\t%s\t%s\t%s\t%s\n' '$(p)' '$(if $(filter $(p),$(UNIT0_PROGRAMS)),check-unit-0,check-unit)' \
		'$(or $(UNIT_SRCS_$(p)),-)' '$(or $(strip $(UNIT_NEEDS_$(p))),-)' '$(or $(strip $(UNIT_ASSETS_$(p))),-)';)

# --- syntax-core (deferred to G10) -----------------------------------------------------------------
# The libraries [core] compiles against (DEPS.md), and G4's layer-2 stubs. Without any of them it
# prints SKIP and compiles nothing; with all of them it runs the guard first.
CORE_HEADERS := zlib.h openssl/md5.h openssl/sha.h tinyxml2.h ft2build.h png.h curl/curl.h EGL/egl.h \
	EGL/eglext.h GLES2/gl2.h GLES2/gl2ext.h GLES3/gl3.h drm.h drm_fourcc.h
STUBS_INCLUDE := $(wildcard $(NANO)/compat/stubs/include)
CORE_CPPFLAGS := $(NANO_CPPFLAGS) $(if $(STUBS_INCLUDE),$(NANOSTUBS_CPPFLAGS)) $(LIB_CPPFLAGS) -DGL_GLEXT_PROTOTYPES -DEGL_EGLEXT_PROTOTYPES
ifneq ($(filter syntax-core headless,$(MAKECMDGOALS)),)
$(call probe_headers,$(CORE_HEADERS))
endif
CORE_MISSING = $(if $(STUBS_INCLUDE),,nano/compat/stubs/include (G4)) $(call missing_of,$(CORE_HEADERS))

syntax-core:
	@if [ -n "$(strip $(CORE_MISSING))" ]; then echo "SKIP syntax-core: missing $(strip $(CORE_MISSING))"; exit 0; fi; \
	$(if $(GUARD),sh $(GUARD) --light --target syntax-core || exit $$?;) \
	mkdir -p $(O)/syntax; bad=""; n=0; \
	for f in $(SRC_core); do \
		n=$$((n + 1)); echo "== $$f"; \
		$(COMPAT_CC_RUN) $(CXX) $(UNIT_STD) -Wall -Werror $(GCC_SUPPRESS) $(CORE_CPPFLAGS) -fsyntax-only $(NANO)/$$f \
			|| bad="$$bad $$f"; \
	done; \
	echo "nano syntax-core: $$n files$${bad:+, failed:$$bad}"; \
	[ -z "$$bad" ]

# --- headless (tests/run.sh scenarios builds it and plays the scenarios on it) -------------------
# nano-headless = [core] + [host] (the host platform, DrmHost.cpp instead of NanoMenuDrm.cpp, and
# main_headless.cpp) + nanosvg (Android.bp's libnanosvg_nano) + the GL stub: glstub/glue.c, plus the generic stubs glstub/gen.py writes from
# the objects' undefined GL and EGL symbols at link time (nothing generated is committed).
HEADLESS_MAIN := $(NANO)/test/host/headless/main_headless.cpp
HEADLESS_O := $(O)/headless
# The [core] files the optional features hold (nano/cmake/features.d), left out and stubbed with
# [dropped-linux]'s as CMake's host build does with every switch at its default, OFF: libziparchive,
# the LZMA SDK and liba52's library are not here (DEPS.md), and Android's OTA check is never built.
FEATURES_D := $(sort $(wildcard $(NANO)/cmake/features.d/*.cmake))
HEADLESS_LEFT_OUT := $(shell sed -n 's/^ *set.NANO_FEATURE_FILES_[A-Z0-9_]* *\([A-Za-z0-9_./ ]*\).*/\1/p' $(FEATURES_D))
HEADLESS_SRCS := $(filter-out $(HEADLESS_LEFT_OUT),$(SRC_core)) $(SRC_host)
HEADLESS_OBJS := $(patsubst %.cpp,$(HEADLESS_O)/obj/%.o,$(filter %.cpp,$(HEADLESS_SRCS))) \
	$(HEADLESS_O)/obj/nanosvg/nanosvg_impl.o
GLSTUB_DIR := $(NANO)/test/host/glstub
GLSTUB_GEN_PY := $(GLSTUB_DIR)/gen.py
PYTHON ?= python3
HEADLESS_GLUE_OBJ := $(HEADLESS_O)/obj/test/host/glstub/glue.o
HEADLESS_GLSTUB_GEN := $(HEADLESS_O)/glstub/glstub_gen.c
GLSTUB_OBJS := $(HEADLESS_GLUE_OBJ) $(HEADLESS_GLSTUB_GEN:.c=.o)
HEADLESS_WRAP := -Wl,--wrap=system,--wrap=popen,--wrap=pclose,--wrap=execv,--wrap=execvp,--wrap=execve,--wrap=ioctl
HEADLESS_LDLIBS := -ltinyxml2 -lcurl -lssl -lcrypto -lz -lfreetype -lpng
# The host platform's files include libthimsy's headers (thimsy/json.h) besides the compat layer's.
HEADLESS_CPPFLAGS := $(CORE_CPPFLAGS) -I$(LIBTHIMSY)/include
HEADLESS_MISSING = $(if $(wildcard $(HEADLESS_MAIN)),,nano/test/host/headless/main_headless.cpp (G5)) \
	$(if $(SRC_host),,sources.txt [host] (G5)) $(CORE_MISSING)

$(HEADLESS_O)/obj/%.o: $(NANO)/%.cpp | host-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_STD) -Wall $(GCC_SUPPRESS) $(UNIT_FLAGS) $(HEADLESS_CPPFLAGS) -MMD -MP -c $< -o $@
$(HEADLESS_O)/obj/%.o: $(NANO)/%.c | host-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CC) $(COMPAT_CSTD) -Wall $(UNIT_FLAGS) -c $< -o $@
$(HEADLESS_GLSTUB_GEN): $(HEADLESS_OBJS) $(HEADLESS_GLUE_OBJ) $(GLSTUB_GEN_PY)
	@mkdir -p $(@D)
	$(PYTHON) $(GLSTUB_GEN_PY) --out $@ --objects $(HEADLESS_OBJS) --defined-objects $(HEADLESS_GLUE_OBJ)
$(HEADLESS_GLSTUB_GEN:.c=.o): $(HEADLESS_GLSTUB_GEN) | host-guard compat-guard
	$(COMPAT_CC_RUN) $(CC) $(COMPAT_CSTD) -Wall $(UNIT_FLAGS) -I$(GLSTUB_DIR) -c $< -o $@
# [dropped-linux]: inert stubs generated from what the link still lacks (stubgen/gen.py, C.1), never
# committed. nm lists every object's symbols; gen.py stubs the missing ones the dropped files define.
# The files the features leave out are stubbed the same way (CMake's NANO_STUBGEN_FROM).
HEADLESS_DROPPED := $(addprefix $(NANO)/,$(SRC_dropped_linux) $(HEADLESS_LEFT_OUT))
$(HEADLESS_O)/link.nm: $(HEADLESS_OBJS) $(GLSTUB_OBJS) $(NANOSTUBS_ASAN_LIB) $(COMPAT_ASAN_LIB) | host-guard
	nm -C $^ >$@.new && mv -f $@.new $@
$(HEADLESS_O)/dropped-stubs.cpp: $(HEADLESS_O)/link.nm $(HEADLESS_DROPPED) $(NANO)/test/host/stubgen/gen.py
	python3 $(NANO)/test/host/stubgen/gen.py --nm $< $(addprefix --from ,$(HEADLESS_DROPPED)) \
		--decls $(NANO) --include-root $(NANO) --out $@
$(HEADLESS_O)/dropped-stubs.o: $(HEADLESS_O)/dropped-stubs.cpp | host-guard compat-guard
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_STD) -Wall $(GCC_SUPPRESS) $(UNIT_FLAGS) $(CORE_CPPFLAGS) -c $< -o $@
$(HEADLESS_O)/nano-headless: $(HEADLESS_OBJS) $(GLSTUB_OBJS) $(HEADLESS_O)/dropped-stubs.o $(NANOSTUBS_ASAN_LIB) \
		$(COMPAT_ASAN_LIB) $(COMPAT_LIBTHIMSY_ASAN) | host-guard compat-guard
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_FLAGS) $(HEADLESS_WRAP) $(filter %.o,$^) $(HEADLESS_LDLIBS) $(NANOSTUBS_ASAN_LIB) \
		$(NANOCOMPAT_ASAN_LIBS) -o $@

ifeq ($(strip $(HEADLESS_MISSING)),)
headless: host-guard $(HEADLESS_O)/nano-headless
	@echo "nano headless: built $(HEADLESS_O)/nano-headless"
else
headless:
	@echo "SKIP headless: missing $(strip $(HEADLESS_MISSING))"
endif

# --- check-headless-0: the host platform's small programs (G5) ---------------------------------
# What of nano-headless builds without Nano and without outside headers: NanoPlatform.cpp, the host
# platform minus DrmHost.cpp and FakeDisplayDrm.cpp (which need the EGL, GLES and libdrm headers),
# and the GL stub's glue
# with gen.py's output, each linked the way nano-headless links (the same --wrap set). g++ only,
# so the guard treats it as check-unit-0.
HL_O := $(O)/headless0
HL_TEST_DIR := $(NANO)/test/host/headless/tests
HL_TESTS := seam_test host_control_test fake_evdev_test shell_gate_test host_platform_test glstub_test \
	fake_display_test launch_commit_test fake_launcher_test
HL_TESTS += fake_power_test  # G7-power
HL_PLATFORM_SRCS := NanoPlatform.cpp platform/host/HostControl.cpp platform/host/FakeEvdev.cpp \
	platform/host/ShellGateHost.cpp platform/host/HostConfig.cpp platform/host/HostPlatform.cpp \
	platform/host/FakeDisplay.cpp
HL_PLATFORM_SRCS += platform/host/FakePower.cpp platform/host/FakeActions.cpp  # G7-power
# G7-input: the fake input policy (FakeInput.cpp).
HL_TESTS += fake_input_test
HL_PLATFORM_SRCS += platform/host/FakeInput.cpp  # G7-input
# FakeDisplayDrm.cpp (the fake display's binding to DrmHost.cpp) needs NanoMenuDrm.h: every program
# here links host_drm_fake.cpp's createHostDrm() instead (G7-display).
HL_PLATFORM_SRCS += test/host/headless/tests/host_drm_fake.cpp
# The fake launcher (G7-launch-b), and the [core] commitLaunch it is reached through and shares the
# handshake's key names with (NanoLaunchCommit.cpp, against the property shims).
HL_PLATFORM_SRCS += platform/host/FakeLauncher.cpp NanoLaunchCommit.cpp
# The fake audio (G7-audio).
HL_TESTS += fake_audio_test
HL_PLATFORM_SRCS += platform/host/FakeAudio.cpp
# The sound effects' player (NanoAudio.cpp) on the fake audio (CU-NANO-HEAP), with the media stubs;
# the test defines the music player's own sources, which no sound effect reaches.
HL_TESTS += sfx_player_test
hl_extra_sfx_player_test := $(HL_O)/obj/NanoAudio.o
# The fake volumes (G7-volumes).
HL_TESTS += fake_volumes_test
HL_PLATFORM_SRCS += platform/host/FakeVolumes.cpp
# The fake Wi-Fi and Bluetooth (G7-net).
HL_TESTS += fake_network_test
HL_PLATFORM_SRCS += platform/host/FakeNetwork.cpp
# The fake boot (W6-boot); fake_boot_test also runs the firmware's (hl_extra_fake_boot_test below).
HL_TESTS += fake_boot_test
HL_PLATFORM_SRCS += platform/host/FakeBoot.cpp
# The fake capabilities and settings (W6-caps); fake_settings_test also runs the firmware's
# (hl_extra_fake_settings_test below).
HL_TESTS += fake_settings_test
HL_PLATFORM_SRCS += platform/host/FakeCapabilities.cpp platform/host/FakeSettings.cpp
# The fake emulators (W8-EMU).
HL_TESTS += fake_emulators_test
HL_TESTS += firmware_emulators_test   # the firmware's, which has no table of defaults (PA-313)
hl_extra_firmware_emulators_test := $(HL_O)/obj/platform/firmware/Emulators.o
HL_PLATFORM_SRCS += platform/host/FakeEmulators.cpp
# The fake game pause (W28-android-pause).
HL_PLATFORM_SRCS += platform/host/FakeGamePause.cpp
# The fake external controllers (W31-external-controllers).
HL_PLATFORM_SRCS += platform/host/FakeExternalPads.cpp
# Show Touches / Pointer Location's seam (parity-13): the host's, which HostPlatform sets from the
# config. firmware_touchviz_test links the firmware's instead (it defines the same functions): false,
# whatever is set, as Android's framework draws them.
HL_TESTS += fake_touchviz_test firmware_touchviz_test
HL_PLATFORM_SRCS += platform/host/TouchViz.cpp
hl_objs_firmware_touchviz_test := $(HL_O)/obj/platform/firmware/TouchViz.o
# W40-D3c: the host's menu feed (CU-W40-D3-6); HostPlatform installs it.
HL_TESTS += fake_menufeed_test
HL_PLATFORM_SRCS += platform/host/FakeMenuFeed.cpp
# The firmware's menu feed, which is none (stack review round 2, I5): its own program, as it defines
# the functions FakeMenuFeed.cpp defines for every other one here. hl_objs_<test> replaces the host
# platform's objects for a test that must not link them.
HL_TESTS += firmware_menufeed_test
hl_objs_firmware_menufeed_test := $(HL_O)/obj/platform/firmware/MenuFeed.o
# The system seams (SEAM-SYS, and USB-TRANSFER's UsbTransfer): fake_sys_test links the host's fakes and firmware_sys_test the
# firmware's, which define the same functions, so neither set is in HL_PLATFORM_SRCS; the firmware's
# run their commands through the record-only shell gate (Clock.cpp's with NanoLaunch.cpp's shellQuote).
HL_TESTS += fake_sys_test firmware_sys_test
hl_extra_fake_sys_test := $(patsubst %,$(HL_O)/obj/platform/host/%.o,FakePerfMode FakeFactoryReset FakeRadios FakeClock \
	SystemLocale UsbTransfer)
hl_extra_firmware_sys_test := $(patsubst %,$(HL_O)/obj/platform/firmware/%.o,PerfMode FactoryReset Radios Clock \
	UsbTransfer) $(HL_O)/obj/NanoLaunch.o
# System Language (NanoMenuStrings.cpp) against the property shims and the record-only shell gate, with the
# firmware's SystemLocale (its `settings` commands).
HL_TESTS += menu_locale_test
hl_extra_menu_locale_test := $(patsubst %,$(HL_O)/obj/%.o,NanoMenuStrings NanoI18n NanoJson NanoLaunch \
	platform/firmware/SystemLocale)
$(HL_O)/obj/NanoMenuStrings.o $(HL_O)/obj/NanoI18n.o: HL_WARN := $(UNIT_WARN)
# The storage names (CU-W40-C1-6): NanoLaunch.cpp, linked into the firmware tests below, respells
# through the seam, so every program here links the host's names.
HL_PLATFORM_SRCS += platform/host/StorageNames.cpp
# Apps and Keyboards (CU-W40-C1): fake_appskb_test links the host's (they record through
# FakePerfMode.cpp's sysRecord), firmware_appskb_test the firmware's (NanoLaunch.cpp's shellQuote;
# the test defines NanoSdMove.cpp's runArgv).
HL_TESTS += fake_appskb_test firmware_appskb_test
hl_extra_fake_appskb_test := $(patsubst %,$(HL_O)/obj/platform/host/%.o,Apps Keyboards FakePerfMode)
hl_extra_firmware_appskb_test := $(patsubst %,$(HL_O)/obj/platform/firmware/%.o,Apps Keyboards) $(HL_O)/obj/NanoLaunch.o
# WifiConfig (NET-WIFI): fake_wificonfig_test links the host's, firmware_wificonfig_test the firmware's
# (the gammaos-net command, recorded by the test's own runCmd; NanoLaunch.cpp's shellQuote).
HL_TESTS += fake_wificonfig_test firmware_wificonfig_test
hl_extra_fake_wificonfig_test := $(HL_O)/obj/platform/host/WifiConfig.o
hl_extra_firmware_wificonfig_test := $(HL_O)/obj/platform/firmware/WifiConfig.o $(HL_O)/obj/NanoLaunch.o
# PadOpen (CU-W40-D5-9; stack review round 2, M4): fake_padopen_test links the host's (Linux's rule
# over the property shims), firmware_padopen_test the firmware's, which is never asked.
HL_TESTS += fake_padopen_test firmware_padopen_test
hl_extra_fake_padopen_test := $(HL_O)/obj/platform/host/PadOpen.o
hl_extra_firmware_padopen_test := $(HL_O)/obj/platform/firmware/PadOpen.o
# ExternalPads (player_slots_plan.md 7.8, 10.1): the firmware's, gammapad's file and properties. The host's fake
# has another name (HL_PLATFORM_SRCS), so the test links both.
HL_TESTS += firmware_externalpads_test
hl_extra_firmware_externalpads_test := $(HL_O)/obj/platform/firmware/ExternalPads.o
# The fake overlay layer (CU-OVERLAY-SEAM), linked into its own test only: it calls eglSwapBuffers,
# which the test defines (by its ABI, no EGL header).
HL_TESTS += fake_overlaylayer_test
hl_extra_fake_overlaylayer_test := $(HL_O)/obj/platform/host/FakeOverlayLayer.o
# DrmHost.cpp itself with the fake display's binding to it (FakeDisplayDrm.cpp): the panel's flip
# keys and the canvas matrix (PR #93). NanoMenuDrm.h needs the EGL, GLES and libdrm headers, so
# drm_host_test is built only where they are; every GL and EGL call is the GL stub's.
HL_DRM_HEADERS := EGL/egl.h EGL/eglext.h GLES2/gl2.h GLES2/gl2ext.h drm.h drm_mode.h
ifneq ($(filter check check-headless-0 check-headless-0-programs,$(or $(MAKECMDGOALS),check)),)
$(call probe_headers,$(HL_DRM_HEADERS))
HL_DRM_MISSING := $(call missing_of,$(HL_DRM_HEADERS))
ifeq ($(HL_DRM_MISSING),)
HL_TESTS += drm_host_test
endif
endif
HL_DRM_OBJS := $(patsubst %,$(HL_O)/obj/platform/host/%.o,DrmHost FakeDisplayDrm)
hl_objs_drm_host_test := $(HL_DRM_OBJS) $(HL_O)/obj/platform/host/HostControl.o \
	$(HL_O)/obj/test/host/glstub/glue.o $(HL_O)/glstub/drm_host_gen.o
HL_PLATFORM_OBJS := $(patsubst %.cpp,$(HL_O)/obj/%.o,$(HL_PLATFORM_SRCS))
HL_CPPFLAGS := $(NANOCOMPAT_CPPFLAGS) -I$(LIBTHIMSY)/include -I$(NANO) -I$(LIBTHIMSY)/testing -I$(HL_TEST_DIR)
HL_WARN := -Wall -Wextra -Werror
hl_bin = $(HL_O)/bin/$(1)
# The fake Http and FileOps (CU-HTTP-SEAM): only fake_http_test links them, with libcurl.
HL_TESTS += fake_http_test
hl_extra_fake_http_test := $(HL_O)/obj/platform/host/Http.o $(HL_O)/obj/platform/host/FileOps.o
$(call hl_bin,fake_http_test): NANOCOMPAT_ASAN_LIBS += -lcurl
# The firmware's Http, alone: the test's own __wrap_execv runs a shell script in place of curl and
# gammaos-net, so the shell gate is not linked.
HL_TESTS += firmware_http_test
hl_objs_firmware_http_test := $(HL_O)/obj/platform/firmware/Http.o
# The fake PDF renderer (CU-PDF), linked into its own test only.
HL_TESTS += fake_pdf_test
hl_extra_fake_pdf_test := $(HL_O)/obj/platform/host/Pdf.o

$(call hl_bin,sfx_player_test): NANOCOMPAT_ASAN_LIBS := $(NANOSTUBS_ASAN_LIB) $(NANOCOMPAT_ASAN_LIBS)
$(call hl_bin,sfx_player_test): $(NANOSTUBS_ASAN_LIB)
$(HL_O)/obj/NanoAudio.o $(HL_O)/obj/test/host/headless/tests/sfx_player_test.o: HL_CPPFLAGS += $(NANOSTUBS_CPPFLAGS) \
	-I$(NANO)/liba52/include
$(HL_O)/obj/NanoAudio.o: HL_WARN := $(UNIT_WARN)

$(HL_O)/obj/%.o: $(NANO)/%.cpp | host-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CXX) $(UNIT_STD) $(HL_WARN) $(UNIT_FLAGS) $(HL_CPPFLAGS) -MMD -MP -c $< -o $@
$(HL_O)/obj/%.o: $(NANO)/%.c | host-guard compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CC) $(COMPAT_CSTD) $(HL_WARN) $(UNIT_FLAGS) -c $< -o $@
$(HL_O)/glstub/glstub_test_gen.c: $(HL_O)/obj/test/host/headless/tests/glstub_test.o \
		$(HL_O)/obj/test/host/glstub/glue.o $(GLSTUB_GEN_PY)
	@mkdir -p $(@D)
	$(PYTHON) $(GLSTUB_GEN_PY) --out $@ --objects $< --defined-objects $(HL_O)/obj/test/host/glstub/glue.o
$(HL_O)/glstub/drm_host_gen.c: $(HL_DRM_OBJS) $(HL_O)/obj/test/host/headless/tests/drm_host_test.o \
		$(HL_O)/obj/test/host/glstub/glue.o $(GLSTUB_GEN_PY)
	@mkdir -p $(@D)
	$(PYTHON) $(GLSTUB_GEN_PY) --out $@ --objects $(HL_DRM_OBJS) $(HL_O)/obj/test/host/headless/tests/drm_host_test.o \
		--defined-objects $(HL_O)/obj/test/host/glstub/glue.o
$(HL_O)/glstub/%_gen.o: $(HL_O)/glstub/%_gen.c | host-guard compat-guard
	$(COMPAT_CC_RUN) $(CC) $(COMPAT_CSTD) $(HL_WARN) $(UNIT_FLAGS) -I$(GLSTUB_DIR) -c $< -o $@

hl_extra_glstub_test := $(HL_O)/obj/test/host/glstub/glue.o $(HL_O)/glstub/glstub_test_gen.o
# commitLaunch's sequences (G7-launch-a) through the firmware's launcher, the moved writes
# (G7-launch-b): a [firmware] file, built here against the property shims.
# The launcher reads RetroArch's launch config through NanoRaConfig.cpp (nano-144's romseed49),
# which records its migrations in NanoOwnedFiles.cpp (JSON through NanoJson.cpp).
hl_extra_launch_commit_test := $(HL_O)/obj/platform/firmware/Launcher.o $(HL_O)/obj/NanoRaConfig.o $(HL_O)/obj/NanoOwnedFiles.o $(HL_O)/obj/NanoJson.o
$(HL_O)/obj/NanoRaConfig.o: HL_WARN := $(UNIT_WARN)
$(HL_O)/obj/NanoOwnedFiles.o: HL_WARN := $(UNIT_WARN)
$(HL_O)/obj/NanoJson.o: HL_WARN := $(UNIT_WARN)
# The firmware's boot answers (W6-boot), the moved code: a [firmware] file, built here against the
# property shims, the binder stubs (and their log line) and the kernel's DRM uapi header. Its Quick
# Resume readiness (parity-07) is NanoMenuUtils.h's two gates, whose RetroArch folder check is
# NanoRaConfig.cpp's (with what that links, as for launch_commit_test).
hl_extra_fake_boot_test := $(HL_O)/obj/platform/firmware/Boot.o $(HL_O)/obj/compat/stubs/src/stub_log.o \
	$(HL_O)/obj/NanoRaConfig.o $(HL_O)/obj/NanoOwnedFiles.o $(HL_O)/obj/NanoJson.o
# The firmware's capabilities and settings dispatcher (W6-caps), the moved code: [firmware] files,
# built here against the property shims, with NanoLaunch.cpp's shellQuote (compiled with the unit
# tests' warnings, as check-unit-0 compiles it); the test defines the two Screen Calibration calls.
HL_FIRMWARE_SETTINGS_OBJS := $(HL_O)/obj/platform/firmware/Settings.o $(HL_O)/obj/platform/firmware/Capabilities.o
hl_extra_fake_settings_test := $(HL_FIRMWARE_SETTINGS_OBJS) $(HL_O)/obj/NanoLaunch.o
$(HL_FIRMWARE_SETTINGS_OBJS): HL_WARN := -Wall -Wextra -Werror $(GCC_SUPPRESS)
$(HL_O)/obj/NanoLaunch.o: HL_WARN := $(UNIT_WARN)
$(HL_DRM_OBJS) $(HL_O)/obj/test/host/headless/tests/drm_host_test.o: HL_CPPFLAGS += $(NANOSTUBS_CPPFLAGS) $(LIB_CPPFLAGS) \
	-DGL_GLEXT_PROTOTYPES -DEGL_EGLEXT_PROTOTYPES
$(HL_DRM_OBJS): HL_WARN := $(UNIT_WARN)
HL_DRM_UAPI ?= /usr/include/drm
HL_FIRMWARE_BOOT_OBJS := $(HL_O)/obj/platform/firmware/Boot.o $(HL_O)/obj/compat/stubs/src/stub_log.o
$(HL_FIRMWARE_BOOT_OBJS): HL_CPPFLAGS += -I$(NANO)/compat/stubs/include -idirafter $(HL_DRM_UAPI)
define HL_RULE
$(call hl_bin,$(1)): $(HL_O)/obj/test/host/headless/tests/$(1).o $(or $(hl_objs_$(1)),$(HL_PLATFORM_OBJS)) $(hl_extra_$(1)) \
		$(HL_O)/obj/test/host/UnusedWraps.o $(COMPAT_ASAN_LIB) $(COMPAT_LIBTHIMSY_ASAN) | host-guard compat-guard
	@mkdir -p $$(@D)
	$$(COMPAT_CC_RUN) $$(CXX) $$(UNIT_FLAGS) $$(HEADLESS_WRAP) $$(filter %.o,$$^) $$(NANOCOMPAT_ASAN_LIBS) -o $$@
endef
$(foreach t,$(HL_TESTS),$(eval $(call HL_RULE,$(t))))

check-headless-0-programs: host-guard $(foreach t,$(HL_TESTS),$(call hl_bin,$(t)))

check-headless-0: host-guard $(foreach t,$(HL_TESTS),$(call hl_bin,$(t)))
	@$(if $(HL_DRM_MISSING),echo "SKIP drm_host_test: missing $(HL_DRM_MISSING)";)
	@mkdir -p $(HL_O)/log $(HL_TMP); total=0; failed=0; bad=""; \
	for t in $(HL_TESTS); do \
		echo "== $$t"; log=$(HL_O)/log/$$t.log; \
		if (cd $(HL_TMP) && TMPDIR=$(HL_TMP) GLSTUB_QUIET=1 $(COMPAT_TEST_ENV) $(COMPAT_TEST_RUN) \
			$(HL_O)/bin/$$t $(TEST_ARGS)) >$$log 2>&1; then ok=1; late=; else \
			if [ $$? = 124 ]; then late="(timed out after $(COMPAT_TEST_TIMEOUT) s)"; else late=; fi; ok=0; fi; \
		cat $$log; \
		line=$$(grep -E '^[0-9]+ tests, [0-9]+ failed$$' $$log | tail -n 1); \
		n=$$(echo "$$line" | awk '{print $$1}'); m=$$(echo "$$line" | awk '{print $$3}'); \
		total=$$((total + $${n:-0})); failed=$$((failed + $${m:-0})); \
		if [ $$ok = 0 ] || [ -z "$$line" ]; then bad="$$bad $$t$$late"; fi; \
	done; \
	echo "nano check-headless-0: $$total tests, $$failed failed, in $(words $(HL_TESTS)) programs"; \
	if [ -n "$$bad" ]; then echo "nano check-headless-0: FAILED:$$bad" >&2; exit 1; fi

# NanoArchive's tests and fuzz run (check-archive, check-archive-fuzz; CU-ARCHIVE): archive/archive.mk.
include $(HOST_DIR)/archive/archive.mk

check: check-compat check-stubs check-unit-0 check-headless-0

clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(UNIT_O)" "$(O)/syntax" "$(HEADLESS_O)" "$(HL_O)" "$(O)/lists.mk"

-include $(wildcard $(UNIT_O)/obj/*.d $(UNIT_O)/obj/*/*.d $(UNIT_O)/obj/*/*/*.d \
	$(UNIT_O)/obj-fastmath/*.d $(UNIT_O)/obj-fastmath/*/*/*.d $(HEADLESS_O)/obj/*.d \
	$(HEADLESS_O)/obj/*/*.d $(HEADLESS_O)/obj/*/*/*.d $(HEADLESS_O)/obj/*/*/*/*.d \
	$(HL_O)/obj/*.d $(HL_O)/obj/*/*/*.d $(HL_O)/obj/*/*/*/*.d $(HL_O)/obj/*/*/*/*/*.d)
