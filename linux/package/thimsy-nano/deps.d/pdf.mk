# deps.d/pdf.mk (PDF, docs/linux/DECISIONS.md CU-PDF): the manual viewer's
# Linux back ends. thimsy-pdf-render draws PDF pages in its own process, so Nano
# does not link Poppler; libarchive reads .cbr comic manuals inside Nano
# (nano/platform/linux/ArchiveRar.cpp). Both packages are selected by
# configs/fragments/features/pdf.fragment; a configuration without them builds
# Nano with the switch off, as before (a PDF manual then says its format is not
# supported, and a .cbr is refused as on Android). nano/cmake/features.d/pdf.cmake
# finds libarchive through pkg-config and defines NANO_FEATURE_PDF, which
# Cap::ManualViewer's Linux rule reads, and NANO_FEATURE_ARCHIVE_RAR.
ifeq ($(BR2_PACKAGE_THIMSY_PDF_RENDER)$(BR2_PACKAGE_LIBARCHIVE),yy)
THIMSY_NANO_DEPENDENCIES += libarchive
THIMSY_NANO_CONF_OPTS += -DNANO_WITH_PDF=ON
endif
