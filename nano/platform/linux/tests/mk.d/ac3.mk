# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# Android's AC-3 decoder, included by ../platform.mk: NanoAc3.cpp and the vendored liba52 (GPL-2.0),
# which Linux's Nano never links (FFmpeg decodes there), in this test program only. Here because a unit
# program (nano/test/unit) links no C files. liba52 is built as C, without warnings as in
# cmake/features.d/ac3.cmake, and without the shift checks: it shifts negative numbers left, and by 32
# where it throws the result away.
PLAT_TESTS += ac3decoder_test
PLAT_NANO_SRCS_ac3decoder_test := NanoAc3.cpp NanoAviFile.cpp   # an .avi film's silence for damaged sound
PLAT_A52_DIR := $(PLAT_NANO_DIR)/liba52
PLAT_A52_OBJS := $(patsubst $(PLAT_A52_DIR)/liba52/%.c,$(PLAT_O)/a52-obj/%.o,$(wildcard $(PLAT_A52_DIR)/liba52/*.c))
$(PLAT_O)/test/ac3decoder_test: PLAT_CPPFLAGS += -I$(PLAT_A52_DIR)/include
$(PLAT_O)/test/ac3decoder_test: $(PLAT_A52_OBJS)

$(PLAT_O)/a52-obj/%.o: $(PLAT_A52_DIR)/liba52/%.c $(wildcard $(PLAT_A52_DIR)/*/*.h) | compat-guard
	@mkdir -p $(@D)
	$(COMPAT_CC_RUN) $(CC) $(COMPAT_CSTD) -w $(COMPAT_ASAN_FLAGS) -fno-sanitize=shift \
		-I$(PLAT_A52_DIR)/include -I$(PLAT_A52_DIR)/liba52 -c $< -o $@
