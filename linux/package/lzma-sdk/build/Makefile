# SPDX-License-Identifier: MIT
#
# Builds the LZMA SDK's C sources (AOSP external/lzma/C) the way Android builds its liblzma module,
# for the lzma-sdk Buildroot package and for Nano's host archive tests
# (nano/test/host/archive/archive.mk). Thimsy's build file; the SDK itself is public domain.
#
#   make -f build/Makefile SRC=<external/lzma>/C BUILD_DIR=<out> [CC=...] [AR=...] [CFLAGS=...] TARGET
#
# Targets:
#   static       $(BUILD_DIR)/liblzmasdk.a (the host tests link it)
#   shared       $(BUILD_DIR)/liblzmasdk.so.$(SOVERSION)
#   install-lib  the shared library into $(DESTDIR)$(PREFIX)/lib (the image)
#   install-dev  install-lib, the .so link, every header into $(DESTDIR)$(PREFIX)/include/lzma-sdk and
#                lzma-sdk.pc (staging)
#
# The library is liblzmasdk, not liblzma: xz's liblzma has that name and a different API
# (docs/linux/DECISIONS.md CU-ARCHIVE-3).

SRC ?=
BUILD_DIR ?= build
CC ?= cc
AR ?= ar
CFLAGS ?= -O2
LDFLAGS ?=
PREFIX ?= /usr
DESTDIR ?=

LIB := liblzmasdk
# The SDK's version (external/lzma's METADATA: 19.00).
SOVERSION := 19
VERSION := 19.00

# Android's liblzma srcs (external/lzma/C/Android.bp at android-14.0.0_r1), every platform but
# Windows, whose extra files (threads, the multi-threaded coders) Android leaves out too.
LZMA_SDK_SRCS := 7zAlloc.c 7zArcIn.c 7zBuf2.c 7zBuf.c 7zCrc.c 7zCrcOpt.c 7zDec.c 7zFile.c 7zStream.c \
	Aes.c AesOpt.c Alloc.c Bcj2.c Bra86.c Bra.c BraIA64.c CpuArch.c Delta.c LzFind.c Lzma2Dec.c \
	Lzma2Enc.c Lzma86Dec.c Lzma86Enc.c LzmaDec.c LzmaEnc.c LzmaLib.c Ppmd7.c Ppmd7Dec.c Ppmd7Enc.c \
	Sha256.c Sort.c Xz.c XzCrc64.c XzCrc64Opt.c XzDec.c XzEnc.c XzIn.c
# Android's flags: single-threaded (_7ZIP_ST). Its -Wno-* list is Clang's; GCC needs none of it.
LZMA_SDK_CFLAGS := -D_7ZIP_ST -Wall -I$(SRC)

OBJS := $(LZMA_SDK_SRCS:%.c=$(BUILD_DIR)/obj/%.o)
PIC_OBJS := $(LZMA_SDK_SRCS:%.c=$(BUILD_DIR)/pic/%.o)
SHARED := $(BUILD_DIR)/$(LIB).so.$(SOVERSION)

.PHONY: static shared install-lib install-dev check-src
.DEFAULT_GOAL := shared

check-src:
	@test -n "$(SRC)" && test -f "$(SRC)/7zArcIn.c" || \
		{ echo "lzma-sdk: SRC=$(SRC) is not external/lzma's C folder (no 7zArcIn.c)" >&2; exit 1; }

$(BUILD_DIR)/obj/%.o: $(SRC)/%.c | check-src
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LZMA_SDK_CFLAGS) -c $< -o $@

$(BUILD_DIR)/pic/%.o: $(SRC)/%.c | check-src
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LZMA_SDK_CFLAGS) -fPIC -c $< -o $@

$(BUILD_DIR)/$(LIB).a: $(OBJS)
	rm -f $@
	$(AR) rcs $@ $^

# --no-undefined, as Soong links every shared library: a file missing from the list fails here, not
# in Nano's link.
$(SHARED): $(PIC_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -shared -Wl,-soname,$(LIB).so.$(SOVERSION) -Wl,--no-undefined $^ -o $@

static: $(BUILD_DIR)/$(LIB).a
shared: $(SHARED)

install-lib: $(SHARED)
	install -D -m 0755 $(SHARED) $(DESTDIR)$(PREFIX)/lib/$(LIB).so.$(SOVERSION)

install-dev: install-lib
	ln -sf $(LIB).so.$(SOVERSION) $(DESTDIR)$(PREFIX)/lib/$(LIB).so
	install -d $(DESTDIR)$(PREFIX)/include/lzma-sdk
	install -m 0644 $(wildcard $(SRC)/*.h) $(DESTDIR)$(PREFIX)/include/lzma-sdk/
	install -d $(DESTDIR)$(PREFIX)/lib/pkgconfig
	printf '%s\n' \
		'prefix=$(PREFIX)' \
		'libdir=$${prefix}/lib' \
		'includedir=$${prefix}/include' \
		'' \
		'Name: lzma-sdk' \
		'Description: The LZMA SDK C library (7z decoder), as Android builds it' \
		'Version: $(VERSION)' \
		'Libs: -L$${libdir} -llzmasdk' \
		'Cflags: -I$${includedir}/lzma-sdk' \
		>$(DESTDIR)$(PREFIX)/lib/pkgconfig/lzma-sdk.pc
