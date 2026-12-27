# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# libthimsy-audioroute's host build (cc and make only; CMakeLists.txt is for the image build).
#
#   make            libasound_module_pcm_thimsy_route.so and thimsy-btaudio (AUDIO-BT, the
#                   Bluetooth output's forwarder) (need alsa-lib's headers: pkg-config alsa)
#   make check      the core tests (no alsa-lib needed: tests/core_test.c, tests/btaudio_test.c),
#                   and, when alsa-lib's headers are there, the plugin against alsa-lib's null PCM
#                   (tests/ioplug_test.c) and under the image's own "default" (tests/chain_test.c;
#                   EQ_PLUGIN=<thimsy-eq's library> for the EQ itself), and over a card that underruns
#                   when told to (tests/underrun_test.c), all with AddressSanitizer and UBSan
#   make clean
#
# Builds out of tree (O, default ~/.cache/thimsy/libthimsy-audioroute), behind the same memory guard
# as the other Thimsy programs (an AOSP build may be running in the same VM). Builds are paused
# (OA-36): written, not yet run. Run it as
#   nice -n 19 make -C linux/src/libthimsy-audioroute -j1 check

O ?= $(HOME)/.cache/thimsy/libthimsy-audioroute
MEM_FLOOR_KB ?= 6000000
LIMIT_AS ?= 3221225472
TEST_TIMEOUT ?= 120

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
CC ?= cc
PKG_CONFIG ?= pkg-config

STD := -std=c11
WARN := -Wall -Wextra -Werror -Wshadow
INC := -I$(SRC)/src
# -DPIC as libtool gives alsa-plugins: alsa-lib's global.h then makes SND_PCM_PLUGIN_SYMBOL export
# its version symbol, not the static build's constructor over snd_dlsym_start (-fPIC defines only
# __PIC__).
REL_FLAGS := -O2 -g -fPIC -DPIC -fvisibility=hidden
ASAN_FLAGS := -O0 -g -fPIC -DPIC -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
HAVE_ALSA := $(shell $(PKG_CONFIG) --exists alsa 2>/dev/null && echo yes)
ALSA_CFLAGS = $(shell $(PKG_CONFIG) --cflags alsa)
ALSA_LIBS = $(shell $(PKG_CONFIG) --libs alsa)
PLUGIN := libasound_module_pcm_thimsy_route.so
SLEEPER := libasound_module_pcm_thimsy_test_sleeper.so
BTAUDIO := thimsy-btaudio
# tests/chain_test.c: the image's ALSA configuration, and the EQ in it (a stand-in unless given).
CONF_D ?= $(abspath $(SRC)/../../board/common/rootfs-overlay/etc/alsa/conf.d)
EQ_PLUGIN ?= $(O)/test/stub_eq.so

RUN = sh -c 'echo 1000 > /proc/self/oom_score_adj 2>/dev/null; exec "$$@"' run
CC_RUN = $(RUN) prlimit --as=$(LIMIT_AS) -- nice -n 19
# setarch -R: GCC 9's ASan hangs at random on WSL2's kernel with address space randomisation on
# (libthimsy/Makefile).
TEST_RUN = $(RUN) setarch $$(uname -m) -R timeout $(TEST_TIMEOUT)
TEST_ENV = ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1

.PHONY: check-programs all check clean guard
.SUFFIXES:
.SECONDARY:

all: guard $(O)/rel/$(PLUGIN) $(O)/rel/$(BTAUDIO)

guard:
	@avail=$$(awk '/^MemAvailable:/ {print $$2}' /proc/meminfo 2>/dev/null); \
	if [ -z "$$avail" ] || [ "$$avail" -lt $(MEM_FLOOR_KB) ]; then \
		echo "libthimsy-audioroute: refusing to build: MemAvailable $${avail:-unknown} kB is under $(MEM_FLOOR_KB) kB" >&2; \
		exit 1; \
	fi

$(O)/rel/%.o: $(SRC)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(REL_FLAGS) $(INC) $(ALSA_CFLAGS) -MMD -MP -c $< -o $@

$(O)/asan/%.o: $(SRC)/src/%.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $(ALSA_CFLAGS) -MMD -MP -c $< -o $@

# The plugin exports only _snd_pcm_thimsy_route_open (and alsa-lib's version symbol).
$(O)/rel/$(PLUGIN): $(O)/rel/route_core.o $(O)/rel/pcm_thimsy_route.o | guard
	$(CC_RUN) $(CC) -shared -Wl,-soname,$(PLUGIN) -Wl,-z,defs $^ $(ALSA_LIBS) -o $@

$(O)/asan/$(PLUGIN): $(O)/asan/route_core.o $(O)/asan/pcm_thimsy_route.o | guard
	$(CC_RUN) $(CC) -shared $(ASAN_FLAGS) -Wl,-soname,$(PLUGIN) $^ $(ALSA_LIBS) -o $@

# thimsy-btaudio (AUDIO-BT): a program, linked with alsa-lib.
$(O)/rel/$(BTAUDIO): $(O)/rel/btaudio_core.o $(O)/rel/thimsy_btaudio.o | guard
	$(CC_RUN) $(CC) $^ $(ALSA_LIBS) -o $@

$(O)/test/btaudio_test: $(SRC)/tests/btaudio_test.c $(O)/asan/btaudio_core.o | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $^ -o $@

$(O)/test/core_test: $(SRC)/tests/core_test.c $(O)/asan/route_core.o | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(INC) $^ -o $@

# The card that sleeps, for ioplug_test: an alsa-lib plugin of the tests' own.
$(O)/test/$(SLEEPER): $(SRC)/tests/sleeper_pcm.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(ALSA_CFLAGS) -shared $< $(ALSA_LIBS) -o $@

$(O)/test/ioplug_test: $(SRC)/tests/ioplug_test.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(ALSA_CFLAGS) $< $(ALSA_LIBS) -o $@

$(O)/test/chain_test: $(SRC)/tests/chain_test.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(ALSA_CFLAGS) $< $(ALSA_LIBS) -o $@

$(O)/test/underrun_test: $(SRC)/tests/underrun_test.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) $(STD) $(WARN) $(ASAN_FLAGS) $(ALSA_CFLAGS) $< $(ALSA_LIBS) -ldl -o $@

$(O)/test/stub_card.so: $(SRC)/tests/stub_card.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) -shared $(STD) $(WARN) $(ASAN_FLAGS) $(ALSA_CFLAGS) $< $(ALSA_LIBS) -o $@

$(O)/test/stub_eq.so: $(SRC)/tests/stub_eq.c | guard
	@mkdir -p $(@D)
	$(CC_RUN) $(CC) -shared $(STD) $(WARN) $(ASAN_FLAGS) $(ALSA_CFLAGS) $< $(ALSA_LIBS) -o $@

ifeq ($(HAVE_ALSA),yes)
check: guard $(O)/test/core_test $(O)/test/btaudio_test $(O)/test/ioplug_test $(O)/test/$(SLEEPER) \
		$(O)/test/chain_test $(EQ_PLUGIN) $(O)/test/underrun_test $(O)/test/stub_card.so $(O)/asan/$(PLUGIN) \
		$(O)/rel/$(BTAUDIO)
	$(TEST_ENV) $(TEST_RUN) $(O)/test/core_test
	$(TEST_ENV) THIMSY_BTAUDIO=$(O)/rel/$(BTAUDIO) $(TEST_RUN) $(O)/test/btaudio_test
	$(TEST_ENV) THIMSY_ROUTE_PLUGIN=$(O)/asan/$(PLUGIN) THIMSY_SLEEPER_PLUGIN=$(O)/test/$(SLEEPER) \
		$(TEST_RUN) $(O)/test/ioplug_test
	$(TEST_ENV) THIMSY_ROUTE_PLUGIN=$(O)/asan/$(PLUGIN) THIMSY_EQ_PLUGIN=$(EQ_PLUGIN) THIMSY_CONF_D=$(CONF_D) \
		$(TEST_RUN) $(O)/test/chain_test
	$(TEST_ENV) THIMSY_ROUTE_PLUGIN=$(O)/asan/$(PLUGIN) THIMSY_STUB_CARD=$(O)/test/stub_card.so \
		$(TEST_RUN) $(O)/test/underrun_test
else
check: guard $(O)/test/core_test $(O)/test/btaudio_test
	$(TEST_ENV) $(TEST_RUN) $(O)/test/core_test
	$(TEST_ENV) $(TEST_RUN) $(O)/test/btaudio_test
	@echo "libthimsy-audioroute: no alsa-lib headers (pkg-config alsa): the ioplug test is skipped" >&2
endif

# Programs check runs, built and not run: tests/run.sh cxx builds them with several compilers at once
# (THIMSY_CXX_JOBS), then has check build what is missing here and run the tests one after another.
check-programs: guard $(O)/test/core_test $(O)/test/btaudio_test
ifeq ($(HAVE_ALSA),yes)
check-programs: $(O)/test/ioplug_test $(O)/test/$(SLEEPER) $(O)/asan/$(PLUGIN) $(O)/rel/$(BTAUDIO)
endif

clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)"

-include $(shell find $(O) -name '*.d' 2>/dev/null)
