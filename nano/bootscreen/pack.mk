# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# nano-bootpack, the Linux boot screen's pack writer (nano_bootpack_tool.cpp), for the machine that
# builds: g++ or clang++, make and FreeType, nothing of the target's. A makefile of its own because
# nano/CMakeLists.txt configures for the target and needs its libraries
# (linux/package/thimsy-nano/thimsy-nano.mk runs it; so does anyone who wants to see the picture).
#
#   make -f nano/bootscreen/pack.mk O=/tmp/bootpack FREETYPE_CFLAGS="$(pkg-config --cflags freetype2)" \
#        FREETYPE_LIBS="$(pkg-config --libs freetype2)"
#
# Variables: O (the output folder, needed), CC, CXX, CFLAGS, CXXFLAGS, LDFLAGS, FREETYPE_CFLAGS,
# FREETYPE_LIBS, NANO_FFI (Nano's Rust for the machine that builds, a libnano_ffi.a; without it rust/build.sh, which
# downloads its compiler the first time, makes it beside O's other files).
PACK_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
PACK_NANO := $(abspath $(PACK_DIR)/..)
ifeq ($(O),)
$(error pack.mk: O=<output folder> is needed)
endif
CFLAGS ?= -O2
CXXFLAGS ?= -O2
FREETYPE_CFLAGS ?= -I/usr/include/freetype2
FREETYPE_LIBS ?= -lfreetype

.DEFAULT_GOAL := all
ifeq ($(NANO_FFI),)
NANO_FFI := $(O)/rust/libnano_ffi_host.a
$(NANO_FFI):
	bash $(PACK_NANO)/../rust/build.sh x86_64-unknown-linux-gnu $(@D) $(@F)
endif

PACK_CXX_SRCS := bootscreen/nano_bootpack_tool.cpp bootscreen/NanoBootArt.cpp \
                 platform/linux/splash/NanoBootPack.cpp platform/linux/splash/StartScreen.cpp NanoBidi.cpp NanoI18n.cpp NanoJson.cpp
PACK_C_SRCS := nanosvg/nanosvg_impl.c
PACK_OBJS := $(PACK_CXX_SRCS:%.cpp=$(O)/%.o) $(PACK_C_SRCS:%.c=$(O)/%.o)
PACK_INCLUDES := -I$(PACK_NANO) -I$(PACK_NANO)/platform/linux -I$(PACK_NANO)/bootscreen -I$(PACK_NANO)/nanosvg

.PHONY: all
all: $(O)/nano-bootpack

$(O)/nano-bootpack: $(PACK_OBJS) $(NANO_FFI)
	$(CXX) $(LDFLAGS) -Wl,--gc-sections $^ $(FREETYPE_LIBS) -lm -lpthread -ldl -Wl,--as-needed -lz -o $@

$(O)/%.o: $(PACK_NANO)/%.cpp
	@mkdir -p $(@D)
	$(CXX) -std=gnu++17 -Wall $(CXXFLAGS) $(PACK_INCLUDES) $(FREETYPE_CFLAGS) -c $< -o $@

$(O)/%.o: $(PACK_NANO)/%.c
	@mkdir -p $(@D)
	$(CC) -std=gnu11 -w $(CFLAGS) $(PACK_INCLUDES) -c $< -o $@
