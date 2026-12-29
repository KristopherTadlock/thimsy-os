# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# The libraries thimsy-nano loads at their first use (lazy/LazyLib.h, CU-BOOT-1S-NANO), included by
# ../platform.mk after http.mk, media.mk and pdf.mk, whose tests and flags it uses:
#   lazylibs_test    every use with every library there, and with each one missing on purpose
#   http_test, archiverar_test, media_test   linked through the same wrappers, as the image's Nano is
# It needs what those need: libcurl, OpenSSL, FFmpeg 6.1, libarchive and the picture libraries. Without
# one of them lazylibs_test is left out and said so; with THIMSY_NEED_FFMPEG=1 (as on GitHub) check fails.
PLAT_LAZY_LIBS := curl,crypto,archive,avutil,swresample,swscale,avcodec,avformat,jpeg,webp,webpdemux,gif,avif
PLAT_LAZY_PY := $(PLAT_NANO_DIR)/cmake/lazy_libs.py
PLAT_LAZY_SRCS := $(patsubst $(PLAT_DIR)/%,%,$(sort $(wildcard $(PLAT_DIR)/lazy/*.cpp)))
PLAT_LAZY_HAVE := $(and $(filter yes,$(PLAT_HAVE_FFMPEG)),$(filter yes,$(PLAT_HAVE_LIBARCHIVE)),\
	$(call compat_has_header,curl/curl.h),$(call compat_has_header,openssl/sha.h),$(filter -ljpeg,$(NANOCOMPAT_IMAGE_LDLIBS)),\
	$(filter -lwebpdemux,$(NANOCOMPAT_IMAGE_LDLIBS)),$(filter -lgif,$(NANOCOMPAT_IMAGE_LDLIBS)),\
	$(filter -lavif,$(NANOCOMPAT_IMAGE_LDLIBS)))
ifneq ($(PLAT_LAZY_HAVE),)
PLAT_LAZY_WRAPS := $(shell python3 $(PLAT_LAZY_PY) wraps $(PLAT_LAZY_SRCS:%=$(PLAT_DIR)/%) --libs $(PLAT_LAZY_LIBS))
PLAT_LAZY_LDFLAGS := $(foreach s,$(PLAT_LAZY_WRAPS),-Wl,--wrap=$(s))
PLAT_LAZY_LDLIBS := -lcurl -lcrypto $(shell pkg-config --libs libarchive) $(PLAT_MEDIA_LIBS)
PLAT_TESTS += lazylibs_test
PLAT_SRCS_lazylibs_test := $(PLAT_LAZY_SRCS) Http.cpp ArchiveRar.cpp $(PLAT_SRCS_media_test)
PLAT_NANO_SRCS_lazylibs_test := $(PLAT_NANO_SRCS_media_test)
PLAT_LDLIBS_lazylibs_test := $(PLAT_LAZY_LDFLAGS) -Wl,--wrap=dlopen
PLAT_LAZY_TESTS := http_test archiverar_test media_test
$(foreach t,$(PLAT_LAZY_TESTS),$(eval PLAT_SRCS_$(t) += $(PLAT_LAZY_SRCS))$(eval PLAT_LDLIBS_$(t) += $(PLAT_LAZY_LDFLAGS)))
PLAT_LAZY_BINS := $(foreach t,lazylibs_test $(PLAT_LAZY_TESTS),$(PLAT_O)/test/$(t))
# PLAT_MEDIA_CPPFLAGS here too: whichever test comes first builds the objects they share.
$(PLAT_LAZY_BINS): PLAT_CPPFLAGS += $(PLAT_MEDIA_CPPFLAGS) -DNANO_FEATURE_ARCHIVE_RAR \
	-DPDF_TEST_FIXTURES='"$(PLAT_NANO_DIR)/test/fixtures"'
# Before the libraries on the link line; Ubuntu's compiler leaves it out with the sanitizers.
$(PLAT_LAZY_BINS): PLAT_WRAP_LDFLAGS += -Wl,--as-needed
$(PLAT_LAZY_BINS): NANOCOMPAT_ASAN_LIBS += $(PLAT_LAZY_LDLIBS)
PLAT_LAZY_OBJS := $(PLAT_LAZY_SRCS:%.cpp=$(PLAT_O)/obj/%.o) $(PLAT_O)/test-obj/lazylibs_test.o
$(PLAT_LAZY_OBJS): $(PLAT_O)/lazy/NanoLazySonames.gen.h
$(PLAT_LAZY_OBJS): PLAT_CPPFLAGS += -I$(PLAT_O)/lazy
$(PLAT_O)/lazy/NanoLazySonames.gen.h: $(PLAT_LAZY_PY) $(PLAT_TEST_DIR)/mk.d/startup-libs.mk
	@mkdir -p $(@D)
	echo 'int nano_lazy_probe;' | $(CC) -shared -fPIC -x c - -x none -Wl,--no-as-needed $(PLAT_LAZY_LDLIBS) \
		$(NANOCOMPAT_IMAGE_LDLIBS) -o $(PLAT_O)/lazy/probe.so
	python3 $(PLAT_LAZY_PY) header --objdump objdump --probe $(PLAT_O)/lazy/probe.so --out $@ --libs $(PLAT_LAZY_LIBS)
else
PLAT_LEFT_OUT += lazylibs_test
$(info nano platform-linux: lazylibs_test left out (it needs libcurl, OpenSSL, FFmpeg 6.1, libarchive, JPEG, WebP, GIF and AVIF))
endif
