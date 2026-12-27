# SPDX-License-Identifier: Apache-2.0 OR MIT
# Copyright (C) 2026 The Thimsy OS Project
#
# thimsy-shaderc's host build (c++ and make only), for its tests (docs/linux/slang-global-shaders.md 12).
#
#   make check          check-bundle and check-front (no glslang needed); GitHub runs these
#                       (tests/run.sh cxx), the targets after them are by hand
#   make check-bundle     test 12.3: ShadeBundle.h's writer against its parser, ShadeBundle.h and
#                       GlobalShaderModel.h also compiled as C11; reads the shipped format-1 built-ins.
#                       And test 12.7: the per-preset override file (9.6) in GlobalShaderModel.h,
#                       the bundle cache on a real folder (Cache.cpp), and the fuzz target over a
#                       few thousand damaged copies of real files, the same ones every run
#   make check-front      tests 12.1 and 12.6 and the semantic table, over in-memory files
#   make check-tool     the tool end to end with the host's glslang and SPIRV-Cross (TOOL_LIBS)
#   make check-corpus   test 12.2: CORPUS=<RetroArch's slang shaders> (the list: corpus/expected.tsv)
#   make tool           thimsy-shaderc for the host (the built-ins' bundles are made with it in SA3)
#   make fuzz           the libFuzzer target with clang++; run it as
#                       $(O)/fuzz/shade_bundle_fuzzer -max_total_time=3600 (SL1's "one hour clean")
#   make clean
#
# Same rules as libthimsy-shade's Makefile: out of tree (O, default ~/.cache/thimsy/shaderc), a
# MemAvailable floor, compilers at nice 19 under a 3 GiB address space limit, tests under a timeout.
# Run it as
#   nice -n 19 make -C nano/shaderc -j1 check

O ?= $(HOME)/.cache/thimsy/shaderc
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 300

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
NANO := $(abspath $(SRC)/..)
TESTS := $(NANO)/test/unit/shaderc
GTEST_DIR ?= $(abspath $(NANO)/../libthimsy/testing)
CXX ?= c++
CC ?= cc
CLANGXX ?= clang++

# The host's glslang and SPIRV-Cross (Debian: glslang-dev, libspirv-cross-c-shared-dev or a source
# build). Their versions go into the compiler line, as the Buildroot recipe passes them.
TOOL_CPPFLAGS ?=
TOOL_LIBS ?= -lglslang -lglslang-default-resource-limits -lSPIRV -lspirv-cross-glsl -lspirv-cross-core -lpthread
GLSLANG_VERSION ?= host
SPIRV_CROSS_VERSION ?= host
VERSION_DEFS := -DTHIMSY_GLSLANG_VERSION='"$(GLSLANG_VERSION)"' -DTHIMSY_SPIRV_CROSS_VERSION='"$(SPIRV_CROSS_VERSION)"'

CXXSTD := -std=c++17
WARN := -Wall -Wextra -Werror -Wshadow
INC := -I$(SRC) -I$(NANO) -I$(TESTS)
ASAN := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
REL := -O2 -g

FRONT_NAMES := SourceFs Preset Preprocess Frontend Semantics Legacy
CORE_NAMES := BackendSlang Image Cache Compiler

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) timeout $(TEST_TIMEOUT)
TEST_ENV = THIMSY_SHADE_BUILTIN=$(abspath $(NANO)/../linux/src/thimsy-shaders/builtin) \
	THIMSY_SHADERC_CORPUS_LIST=$(TESTS)/corpus/expected.tsv \
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: check-programs check check-bundle check-front check-tool check-corpus tool fuzz clean guard
.SUFFIXES:
.SECONDARY:

check: check-bundle check-front

# Everything check runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: guard $(O)/bin/shade_bundle_tests $(O)/bin/shaderc_front_tests

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "shaderc: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi

$(O)/asan/%.o: $(SRC)/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(CXXSTD) $(WARN) $(ASAN) $(INC) $(TOOL_CPPFLAGS) $(VERSION_DEFS) -MMD -MP -c $< -o $@

$(O)/rel/%.o: $(SRC)/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(CXXSTD) $(WARN) $(REL) $(INC) $(TOOL_CPPFLAGS) $(VERSION_DEFS) -MMD -MP -c $< -o $@

$(O)/test/%.o: $(TESTS)/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(CXXSTD) $(WARN) $(ASAN) $(INC) -isystem $(GTEST_DIR) $(TOOL_CPPFLAGS) \
		-DTHIMSY_SHADERC_TEST_DIR='"$(TESTS)"' -MMD -MP -c $< -o $@

# ShadeBundle.h as C11, as libthimsy-shade compiles it.
$(O)/test/ShadeBundle_c11.o: $(TESTS)/ShadeBundle_c11.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) -std=c11 -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes $(ASAN) -I$(NANO) -MMD -MP -c $< -o $@

$(O)/bin/shade_bundle_tests: $(O)/test/ShadeBundle_test.o $(O)/test/ShaderOverride_test.o \
		$(O)/test/ShaderCache_test.o $(O)/asan/Cache.o $(O)/test/shade_bundle_fuzzer.o \
		$(O)/test/ShadeBundle_c11.o | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(ASAN) $^ -o $@

$(O)/bin/shaderc_front_tests: $(O)/test/ShadercPragma_test.o $(O)/test/ShadercTarget_test.o \
		$(O)/test/ShadercSemantics_test.o $(FRONT_NAMES:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(ASAN) $^ -o $@

$(O)/bin/shaderc_tool_tests: $(O)/test/ShadercTool_test.o $(FRONT_NAMES:%=$(O)/asan/%.o) $(CORE_NAMES:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(ASAN) $^ $(TOOL_LIBS) -o $@

$(O)/bin/shaderc_corpus_tests: $(O)/test/ShadercCorpus_test.o $(FRONT_NAMES:%=$(O)/asan/%.o) $(CORE_NAMES:%=$(O)/asan/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(ASAN) $^ $(TOOL_LIBS) -o $@

$(O)/bin/thimsy-shaderc: $(O)/rel/main.o $(O)/rel/PlatformLinux.o $(FRONT_NAMES:%=$(O)/rel/%.o) $(CORE_NAMES:%=$(O)/rel/%.o) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $^ $(TOOL_LIBS) -o $@

$(O)/fuzz/shade_bundle_fuzzer: $(TESTS)/shade_bundle_fuzzer.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CLANGXX) $(CXXSTD) -g -O1 -fsanitize=fuzzer,address,undefined -I$(NANO) $< -o $@

check-bundle: guard $(O)/bin/shade_bundle_tests
	$(TEST_ENV) $(TEST_RUN) $(O)/bin/shade_bundle_tests

check-front: guard $(O)/bin/shaderc_front_tests
	$(TEST_ENV) $(TEST_RUN) $(O)/bin/shaderc_front_tests

check-tool: guard $(O)/bin/shaderc_tool_tests
	TMPDIR=$(O)/tmp $(TEST_ENV) $(TEST_RUN) sh -c 'mkdir -p "$$TMPDIR" && exec "$$0"' $(O)/bin/shaderc_tool_tests

check-corpus: guard $(O)/bin/shaderc_corpus_tests
	@test -n "$(CORPUS)" || { echo "check-corpus: set CORPUS to RetroArch's slang shader folder" >&2; exit 2; }
	THIMSY_SHADERC_CORPUS=$(CORPUS) $(TEST_ENV) $(TEST_RUN) $(O)/bin/shaderc_corpus_tests

tool: guard $(O)/bin/thimsy-shaderc

fuzz: guard $(O)/fuzz/shade_bundle_fuzzer

clean:
	rm -rf $(O)/asan $(O)/rel $(O)/test $(O)/bin $(O)/fuzz $(O)/tmp

-include $(wildcard $(O)/asan/*.d $(O)/rel/*.d $(O)/test/*.d)
