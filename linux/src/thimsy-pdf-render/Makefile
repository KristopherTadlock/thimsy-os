# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-pdf-render's host build (g++ and make only; CMakeLists.txt is for the image build). The same
# pattern as linux/src/thimsy-btagent/Makefile.
#
#   make            thimsy-pdf-render (-O2; needs poppler-cpp's headers and library, through pkg-config)
#   make check      the tests (AddressSanitizer and UBSan) and runs them: protocol_test always,
#                   render_test (Poppler on tests/data/two-pages.pdf) where pkg-config finds
#                   poppler-cpp, else it is left out and said so
#   make clean
#
# Builds out of tree (O, default ~/.cache/thimsy/thimsy-pdf-render). The machine may be running an
# AOSP build in the same VM, so every target first checks MemAvailable (MEM_FLOOR_KB) and refuses
# below it; compilers run at nice 19 under a 3 GiB address space limit, and compilers and tests ask
# the OOM killer to take them first. Run it as
#   nice -n 19 make -C linux/src/thimsy-pdf-render -j1 check

O ?= $(HOME)/.cache/thimsy/thimsy-pdf-render
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 300
PKG_CONFIG ?= pkg-config

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
LIBTHIMSY ?= $(abspath $(SRC)/../../../libthimsy)
CXX ?= g++

STD := -std=c++17
WARN := -Wall -Wextra -Werror
INC := -I$(SRC)/src
REL_FLAGS := -O2 -g
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
HAVE_POPPLER := $(shell $(PKG_CONFIG) --exists poppler-cpp 2>/dev/null && echo yes)
POPPLER_CFLAGS = $(shell $(PKG_CONFIG) --cflags poppler-cpp)
POPPLER_LIBS = $(shell $(PKG_CONFIG) --libs poppler-cpp)

TESTS := protocol_test
ifeq ($(HAVE_POPPLER),yes)
TESTS += render_test
endif
TEST_BINS := $(TESTS:%=$(O)/test/%)

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
# GCC 9's ASan hangs at random on WSL2's kernel unless address space randomisation is off
# (libthimsy/Makefile has the numbers), so test programs run under setarch -R.
TEST_RUN = $(RUN) setarch $$(uname -m) -R timeout $(TEST_TIMEOUT)
TEST_ENV = ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 TMPDIR=$(O)/tmp

.PHONY: check-programs all check unit clean guard
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/thimsy-pdf-render

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "thimsy-pdf-render: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi
	@for tool in prlimit setarch timeout; do \
		command -v $$tool >/dev/null || { echo "thimsy-pdf-render: $$tool is needed" >&2; exit 1; }; \
	done
ifneq ($(HAVE_POPPLER),yes)
	@echo "thimsy-pdf-render: render_test left out (no poppler-cpp development files: $(PKG_CONFIG) poppler-cpp)"
endif

# --- the binary ----------------------------------------------------------------------------------
$(O)/rel/core/%.o: $(SRC)/src/core/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/rel/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) $(POPPLER_CFLAGS) -MMD -MP -c $< -o $@

$(O)/rel/thimsy-pdf-render: $(O)/rel/core/Protocol.o $(O)/rel/io/PopplerDoc.o $(O)/rel/main.o
	$(CC_RUN) $(CXX) $(REL_FLAGS) $^ $(POPPLER_LIBS) -o $@

# --- the tests -----------------------------------------------------------------------------------
$(O)/asan/core/%.o: $(SRC)/src/core/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/asan/io/%.o: $(SRC)/src/io/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $(POPPLER_CFLAGS) -MMD -MP -c $< -o $@

$(O)/test/protocol_test: $(SRC)/tests/protocol_test.cpp $(O)/asan/core/Protocol.o | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -I$(LIBTHIMSY)/testing -I$(SRC)/tests -MMD -MP \
		$< $(O)/asan/core/Protocol.o -o $@

$(O)/test/render_test: $(SRC)/tests/render_test.cpp $(O)/asan/core/Protocol.o $(O)/asan/io/PopplerDoc.o | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $(POPPLER_CFLAGS) -I$(LIBTHIMSY)/testing -I$(SRC)/tests \
		-DTHIMSY_PDF_TEST_DATA='"$(SRC)/tests/data"' -MMD -MP \
		$< $(O)/asan/core/Protocol.o $(O)/asan/io/PopplerDoc.o $(POPPLER_LIBS) -o $@

# Runs every test program, prints its output and a total; fails if any program fails.
unit: guard $(TEST_BINS)
	@mkdir -p $(O)/log $(O)/tmp; total=0; failed=0; bad=""; \
	for t in $(TESTS); do \
		echo "== $$t"; \
		if $(TEST_ENV) $(TEST_RUN) $(O)/test/$$t >$(O)/log/$$t.log 2>&1; then ok=1; late=; else \
			if [ $$? = 124 ]; then late="(timed out after $(TEST_TIMEOUT) s)"; else late=; fi; ok=0; fi; \
		cat $(O)/log/$$t.log; \
		line=$$(grep -E '^[0-9]+ tests, [0-9]+ failed$$' $(O)/log/$$t.log | tail -n 1); \
		n=$$(echo "$$line" | awk '{print $$1}'); m=$$(echo "$$line" | awk '{print $$3}'); \
		total=$$((total + $${n:-0})); failed=$$((failed + $${m:-0})); \
		if [ $$ok = 0 ] || [ -z "$$line" ]; then bad="$$bad $$t$$late"; fi; \
	done; \
	echo "thimsy-pdf-render unit: $$total tests, $$failed failed"; \
	if [ -n "$$bad" ]; then echo "thimsy-pdf-render: FAILED:$$bad" >&2; exit 1; fi

# Everything check runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: guard $(TEST_BINS)

check: guard unit

# Removes only this Makefile's own output directories.
clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)/rel" "$(O)/asan" "$(O)/test" "$(O)/log" "$(O)/tmp"

-include $(wildcard $(O)/*/*.d $(O)/*/*/*.d $(O)/test/*.d)
