# deps.d/img.mk (IMG, docs/linux/DECISIONS.md CU-IMG): AVIF images in
# Nano's AImageDecoder shim (nano/compat/src/imagedecoder.cpp) on libavif,
# whose AV1 decoder is dav1d (BSD-2-Clause both).
# configs/fragments/features/img.fragment selects libavif in every tier;
# nano/CMakeLists.txt finds it through libavif.pc, and with
# NANO_REQUIRE_IMAGE_LIBS (thimsy-nano.mk) a configuration without it fails
# at configure instead of quietly losing AVIF. HEIF and HEIC need nothing here:
# they decode through thimsy-ffmpeg's HEVC decoder, which deps.d/media.mk
# links (OA-83, OQ-HEIF).
ifeq ($(BR2_PACKAGE_LIBAVIF),y)
THIMSY_NANO_DEPENDENCIES += libavif
endif
