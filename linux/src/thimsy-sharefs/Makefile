# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# thimsy-sharefs's host build (g++ and make only; CMakeLists.txt is for the image build), in the
# pattern of thimsy-session's Makefile.
#
#   make            thimsy-sharefs (-O2; needs libcurl's and libfuse3's headers: pkg-config libcurl fuse3)
#   make check      the unit tests (tests/*_test.cpp: the cores, no libcurl or libfuse needed) with
#                   AddressSanitizer and UBSan, and the program and the test below too when both
#                   libraries are there
#   make servers    tests/servers/servers_test.cpp: the requests against real servers on 127.0.0.1
#                   (Apache and ProFTPD; skipped without them, and with THIMSY_NEED_SHARE_SERVERS=1,
#                   as on GitHub, failed)
#   make clean
#
# Builds out of tree (O, default ~/.cache/thimsy/thimsy-sharefs), behind the same memory floor, nice
# level and address-space limit as thimsy-session's, since an AOSP build may share the machine.
# Builds are paused (OA-36): written, not yet run. Run it as
#   nice -n 19 make -C linux/src/thimsy-sharefs -j1 check

O ?= $(HOME)/.cache/thimsy/thimsy-sharefs
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 300

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
LIBTHIMSY ?= $(abspath $(SRC)/../../../libthimsy)
CXX ?= g++
PKG_CONFIG ?= pkg-config

STD := -std=c++17
WARN := -Wall -Wextra -Werror
INC := -I$(SRC)/src
REL_FLAGS := -O2 -g
ASAN_FLAGS := -O0 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
HAVE_LIBS := $(shell $(PKG_CONFIG) --exists libcurl fuse3 2>/dev/null && echo yes)
LIB_CFLAGS = $(shell $(PKG_CONFIG) --cflags libcurl fuse3)
LIB_LIBS = $(shell $(PKG_CONFIG) --libs libcurl fuse3)

CORE_NAMES := ShareTypes Options Url DavXml FtpList FtpLinks AttrCache StoreBeside FsCore
NET_NAMES := Curl DavBackend FtpBackend
APP_NAMES := main FuseGlue $(NET_NAMES)
TESTS := $(sort $(basename $(notdir $(wildcard $(SRC)/tests/*_test.cpp))))

REL_OBJS := $(CORE_NAMES:%=$(O)/rel/%.o) $(APP_NAMES:%=$(O)/rel/%.o)
ASAN_OBJS := $(CORE_NAMES:%=$(O)/asan/%.o)
NET_OBJS := $(NET_NAMES:%=$(O)/asan/%.o)
TEST_BINS := $(TESTS:%=$(O)/test/%)

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
TEST_RUN = $(RUN) setarch $$(uname -m) -R timeout $(TEST_TIMEOUT)
TEST_ENV = ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: check-programs all check unit servers clean guard
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/thimsy-sharefs

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "thimsy-sharefs: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi
	@for tool in prlimit setarch timeout; do \
		command -v $$tool >/dev/null || { echo "thimsy-sharefs: $$tool is needed" >&2; exit 1; }; \
	done

$(O)/rel/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(REL_FLAGS) $(INC) $(LIB_CFLAGS) -MMD -MP -c $< -o $@

$(O)/asan/%.o: $(SRC)/src/%.cpp | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -MMD -MP -c $< -o $@

$(O)/rel/thimsy-sharefs: $(REL_OBJS)
	$(CC_RUN) $(CXX) $(REL_FLAGS) $^ $(LIB_LIBS) -o $@

$(O)/test/%: $(SRC)/tests/%.cpp $(ASAN_OBJS) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) -I$(LIBTHIMSY)/testing -MMD -MP \
		$< $(ASAN_OBJS) -o $@

unit: guard $(TEST_BINS)
	@mkdir -p $(O)/log; failed=""; \
	for t in $(TESTS); do \
		echo "== $$t"; \
		if $(TEST_ENV) $(TEST_RUN) $(O)/test/$$t >$(O)/log/$$t.log 2>&1; then cat $(O)/log/$$t.log; \
		else cat $(O)/log/$$t.log; failed="$$failed $$t"; fi; \
	done; \
	if [ -n "$$failed" ]; then echo "thimsy-sharefs: FAILED:$$failed" >&2; exit 1; fi

ifeq ($(HAVE_LIBS),yes)
$(NET_OBJS): INC += $(LIB_CFLAGS)

$(O)/test/servers/servers_test: $(SRC)/tests/servers/servers_test.cpp $(ASAN_OBJS) $(NET_OBJS) | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CXX) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $(LIB_CFLAGS) -I$(LIBTHIMSY)/testing -MMD -MP \
		$< $(ASAN_OBJS) $(NET_OBJS) $(LIB_LIBS) -o $@

servers: guard $(O)/test/servers/servers_test
	@echo "== servers_test"
	@$(TEST_ENV) $(TEST_RUN) $(O)/test/servers/servers_test

# Everything check runs, built and not run: tests/run.sh cxx builds it with several compilers at once
# (THIMSY_CXX_JOBS), then has check run the tests one after another.
check-programs: guard all $(TEST_BINS) $(O)/test/servers/servers_test

check: guard all unit servers
else
check-programs: guard $(TEST_BINS)

check: guard unit
	@echo "thimsy-sharefs: no libcurl or libfuse3 headers (pkg-config libcurl fuse3): the program is not built" >&2
	@if [ "$${THIMSY_NEED_SHARE_SERVERS:-}" = 1 ]; then \
		echo "thimsy-sharefs: servers_test left out, but THIMSY_NEED_SHARE_SERVERS=1" >&2; exit 1; fi
endif

clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)/rel" "$(O)/asan" "$(O)/test" "$(O)/log"

-include $(wildcard $(O)/*/*.d $(O)/*/*/*.d)
