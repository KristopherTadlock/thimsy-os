# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# nano-fontpack, which makes the fonts' index and pack (nano_fontpack_tool.cpp), for the machine that builds:
# g++ or clang++, make and FreeType, nothing of the target's. A makefile of its own for the reason
# bootscreen/pack.mk has one (linux/package/thimsy-nano/thimsy-nano.mk runs it; tests/unit/test_fontpack.py too).
#
#   make -f nano/fontpack/fontpack.mk O=/tmp/fontpack FREETYPE_CFLAGS="$(pkg-config --cflags freetype2)" \
#        FREETYPE_LIBS="$(pkg-config --libs freetype2)"
#
# Variables: O (the output folder, needed), CXX, CXXFLAGS, LDFLAGS, FREETYPE_CFLAGS, FREETYPE_LIBS.
FONTPACK_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
FONTPACK_NANO := $(abspath $(FONTPACK_DIR)/..)
ifeq ($(O),)
$(error fontpack.mk: O=<output folder> is needed)
endif
CXXFLAGS ?= -O2
FREETYPE_CFLAGS ?= -I/usr/include/freetype2
FREETYPE_LIBS ?= -lfreetype

FONTPACK_OBJS := $(O)/fontpack/nano_fontpack_tool.o $(O)/NanoFontIndex.o $(O)/NanoFontStream.o

.PHONY: all
all: $(O)/nano-fontpack

$(O)/nano-fontpack: $(FONTPACK_OBJS)
	$(CXX) $(LDFLAGS) $^ $(FREETYPE_LIBS) -o $@

$(O)/%.o: $(FONTPACK_NANO)/%.cpp $(wildcard $(FONTPACK_NANO)/NanoFont*.h)
	@mkdir -p $(@D)
	$(CXX) -std=gnu++17 -Wall $(CXXFLAGS) -I$(FONTPACK_NANO) $(FREETYPE_CFLAGS) -c $< -o $@
