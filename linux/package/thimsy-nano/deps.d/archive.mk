# deps.d/archive.mk (ARCHIVE, docs/linux/DECISIONS.md CU-ARCHIVE): the File
# Explorer's zip and 7z browsing, extraction and Compress to Zip
# (NanoArchive.cpp) on Android's own libraries, libziparchive
# (thimsy-ziparchive) and the LZMA SDK (lzma-sdk). Both packages are selected by
# configs/fragments/features/archive.fragment; a configuration without them
# builds Nano with the switch off, as before (the rows then fail as
# generated stubs), rather than naming a package Buildroot will not build.
# nano/cmake/features.d/archive.cmake finds them through pkg-config
# (ziparchive.pc, lzma-sdk.pc) and turns on NANO_FEATURE_ARCHIVE, which
# Cap::ArchiveBrowsing's Linux rule reads.
ifeq ($(BR2_PACKAGE_THIMSY_ZIPARCHIVE)$(BR2_PACKAGE_LZMA_SDK),yy)
THIMSY_NANO_DEPENDENCIES += thimsy-ziparchive lzma-sdk
THIMSY_NANO_CONF_OPTS += -DNANO_WITH_ARCHIVE=ON
endif
