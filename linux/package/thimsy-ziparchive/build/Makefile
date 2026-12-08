# SPDX-License-Identifier: MIT
#
# Builds AOSP's libziparchive outside Android, for the thimsy-ziparchive Buildroot package and for
# Nano's host archive tests (nano/test/host/archive/archive.mk). Thimsy's build file; libziparchive
# itself is Apache-2.0.
#
#   make -f build/Makefile SRC=<system/libziparchive> BUILD_DIR=<out> [CXX=...] [AR=...] [CXXFLAGS=...] TARGET
#
# Targets:
#   static       $(BUILD_DIR)/libziparchive.a (the host tests link it)
#   shared       $(BUILD_DIR)/libziparchive.so.$(SOVERSION)
#   install-lib  the shared library into $(DESTDIR)$(PREFIX)/lib (the image)
#   install-dev  install-lib, the .so link, the public headers, the stand-ins they include and
#                ziparchive.pc (staging)
#
# libziparchive includes a few headers of libbase and liblog. ../shim/ has Thimsy's stand-ins for
# them, written from their documented behaviour (docs/linux/DECISIONS.md CU-ARCHIVE-2):
#   shim/public   the three its public headers include (android-base/macros.h,
#                 android-base/off64_t.h, gtest/gtest_prod.h): installed, and on Nano's include path
#   shim/private  the rest (android-base/file.h, logging.h, mapped_file.h, memory.h, strings.h,
#                 utf8.h, log/log.h): the library's build only, never on Nano's include path, where
#                 Nano's own compat headers of the same names are
#   shim/zipshim.cpp  what they declare: the log sink, MappedFile, the read and write loops
# Every name the stand-ins define is in the inline namespace android::base::thimsy_zipshim_v1 or in
# thimsy_zipshim, or (the two extern "C" log functions and arraysize's helper) carries a
# thimsy_zipshim/ThimsyZipshim prefix, so none can meet a symbol of Nano's compat layer in one program.

SRC ?=
BUILD_DIR ?= build
CXX ?= c++
AR ?= ar
CXXFLAGS ?= -O2
LDFLAGS ?=
PREFIX ?= /usr
DESTDIR ?=
VERSION ?= android-14.0.0_r1

SHIM := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../shim)
LIB := libziparchive
SOVERSION := 0

# libziparchive's Android.bp (android-14.0.0_r1): libziparchive_defaults' srcs.
ZIP_SRCS := zip_archive.cc zip_archive_stream_entry.cc zip_cd_entry_map.cc zip_error.cpp zip_writer.cc
# Its flags: libziparchive_flags (ZLIB_CONST, 64-bit offsets, C++2a), the library's own
# INCFS_SUPPORT_DISABLED (the incremental-fs SIGBUS guard is Android's), and NDEBUG as Android's
# release builds have it (DCHECK off). -Werror and Clang's -Wconversion set are left out: GCC warns
# differently, and this is not Thimsy's code to fix.
ZIP_CPPFLAGS := -I$(SHIM)/private -I$(SHIM)/public -I$(SRC)/include -I$(SRC) -I$(SRC)/incfs_support/include \
	-include $(SHIM)/private/thimsy_zipshim_prelude.h \
	-DZLIB_CONST -D_FILE_OFFSET_BITS=64 -DINCFS_SUPPORT_DISABLED=1 -DNDEBUG
ZIP_CXXSTD := -std=gnu++2a
ZIP_WARN := -Wall -Wno-missing-field-initializers

OBJ_NAMES := $(basename $(ZIP_SRCS)) zipshim
OBJS := $(OBJ_NAMES:%=$(BUILD_DIR)/obj/%.o)
PIC_OBJS := $(OBJ_NAMES:%=$(BUILD_DIR)/pic/%.o)
SHARED := $(BUILD_DIR)/$(LIB).so.$(SOVERSION)
PUBLIC_SHIMS := android-base/macros.h android-base/off64_t.h gtest/gtest_prod.h

.PHONY: static shared install-lib install-dev check-src
.DEFAULT_GOAL := shared

check-src:
	@test -n "$(SRC)" && test -f "$(SRC)/zip_archive.cc" || \
		{ echo "thimsy-ziparchive: SRC=$(SRC) is not system/libziparchive (no zip_archive.cc)" >&2; exit 1; }

define ZIP_COMPILE
$(BUILD_DIR)/obj/$(1).o: $(2) | check-src
	@mkdir -p $$(@D)
	$$(CXX) $$(ZIP_CXXSTD) $$(CXXFLAGS) $$(ZIP_WARN) $$(ZIP_CPPFLAGS) -c $$< -o $$@
$(BUILD_DIR)/pic/$(1).o: $(2) | check-src
	@mkdir -p $$(@D)
	$$(CXX) $$(ZIP_CXXSTD) $$(CXXFLAGS) $$(ZIP_WARN) $$(ZIP_CPPFLAGS) -fPIC -c $$< -o $$@
endef
$(foreach s,$(ZIP_SRCS),$(eval $(call ZIP_COMPILE,$(basename $(s)),$(SRC)/$(s))))
$(eval $(call ZIP_COMPILE,zipshim,$(SHIM)/zipshim.cpp))

$(BUILD_DIR)/$(LIB).a: $(OBJS)
	rm -f $@
	$(AR) rcs $@ $^

# --no-undefined, as Soong links every shared library: a stand-in that is missing fails here.
$(SHARED): $(PIC_OBJS)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -shared -Wl,-soname,$(LIB).so.$(SOVERSION) -Wl,--no-undefined $^ -lz -o $@

static: $(BUILD_DIR)/$(LIB).a
shared: $(SHARED)

install-lib: $(SHARED)
	install -D -m 0755 $(SHARED) $(DESTDIR)$(PREFIX)/lib/$(LIB).so.$(SOVERSION)

install-dev: install-lib
	ln -sf $(LIB).so.$(SOVERSION) $(DESTDIR)$(PREFIX)/lib/$(LIB).so
	install -d $(DESTDIR)$(PREFIX)/include/ziparchive
	install -m 0644 $(wildcard $(SRC)/include/ziparchive/*.h) $(DESTDIR)$(PREFIX)/include/ziparchive/
	for h in $(PUBLIC_SHIMS); do \
		install -D -m 0644 $(SHIM)/public/$$h $(DESTDIR)$(PREFIX)/include/thimsy-ziparchive/$$h || exit 1; \
	done
	install -d $(DESTDIR)$(PREFIX)/lib/pkgconfig
	printf '%s\n' \
		'prefix=$(PREFIX)' \
		'libdir=$${prefix}/lib' \
		'includedir=$${prefix}/include' \
		'' \
		'Name: ziparchive' \
		'Description: AOSP libziparchive, built outside Android (thimsy-ziparchive)' \
		'Version: $(VERSION)' \
		'Requires.private: zlib' \
		'Libs: -L$${libdir} -lziparchive' \
		'Cflags: -I$${includedir} -I$${includedir}/thimsy-ziparchive' \
		>$(DESTDIR)$(PREFIX)/lib/pkgconfig/ziparchive.pc
