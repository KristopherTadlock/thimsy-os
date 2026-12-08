# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# PDF's platform tests (CU-PDF), included by ../platform.mk.
#
# Always built:
#   pdf_test         Linux's PDF renderer (Pdf.cpp) against a stand-in thimsy-pdf-render, a shell
#                    script the test writes: the protocol, a page that fails alone, a helper that
#                    breaks the protocol and is ended, the refusals; and the shared page size
#                    (pdfPageFit)
#
# Built when pkg-config finds libarchive on the host, with NANO_FEATURE_ARCHIVE_RAR (as the image's
# Nano is, cmake/features.d/pdf.cmake):
#   archiverar_test  the RAR reader for .cbr manuals (ArchiveRar.cpp) on test/fixtures/archive/comic.cbr
# Without libarchive's development files it is left out and said so.
PLAT_TESTS += pdf_test
PLAT_SRCS_pdf_test := Pdf.cpp

PLAT_HAVE_LIBARCHIVE := $(shell pkg-config --exists libarchive 2>/dev/null && echo yes)
ifeq ($(PLAT_HAVE_LIBARCHIVE),yes)
PLAT_TESTS += archiverar_test
PLAT_SRCS_archiverar_test := ArchiveRar.cpp
$(PLAT_O)/test/archiverar_test: PLAT_CPPFLAGS += -DNANO_FEATURE_ARCHIVE_RAR \
	-DPDF_TEST_FIXTURES='"$(PLAT_NANO_DIR)/test/fixtures"' $(shell pkg-config --cflags libarchive)
$(PLAT_O)/test/archiverar_test: NANOCOMPAT_ASAN_LIBS += $(shell pkg-config --libs libarchive)
else
$(info nano platform-linux: archiverar_test left out (no libarchive development files: pkg-config libarchive))
endif
