# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# MEDIA-CORE's platform tests (CU-MEDIA-CORE), included by ../platform.mk.
#
# Always built: the media back end's pure parts, which need no FFmpeg, GL or device:
#   mediamime_test   MIME types, codec names, pcm-encoding, container types (media/MediaMime.cpp)
#   mediacsd_test    csd <-> extradata, ADTS, key frames (media/MediaCsd.cpp)
#   ac3frame_test    AC-3 and E-AC-3 frame headers (media/Ac3Frame.cpp)
#   yuvlayout_test   the copy path's uploads and colour matrices (media/YuvLayout.cpp)
#
# Built when pkg-config finds FFmpeg 6.1 or later (libavcodec 60.31) with libswresample and libswscale on
# the host, with NANO_MEDIA_FFMPEG defined:
#   media_test       software decoding of H.264, AAC, FLAC, MP3, Opus and AC-3 fixtures it encodes
#                    itself, through the NDK calls (compat/src/ndk_media_ffmpeg.cpp,
#                    imagereader_linux.cpp) and the Linux NanoAc3
#   yuvcopy_test     decoded pictures into NanoVideo's texture (media/GlConsumerLinux.cpp, YuvCopy.cpp)
#                    over a stand-in EGL and GLES; needs their headers (libegl-dev, libgles-dev). It has
#                    a policy() of its own, with a decoder, so V4l2Probe.cpp is left out
# Without FFmpeg's development files the two are left out and said so, and with THIMSY_NEED_FFMPEG=1
# (as on GitHub) check fails; the image's build compiles the same files against thimsy-ffmpeg.
PLAT_TESTS += mediamime_test mediacsd_test ac3frame_test yuvlayout_test
PLAT_SRCS_mediamime_test := media/MediaMime.cpp
PLAT_SRCS_mediacsd_test := media/MediaCsd.cpp
PLAT_SRCS_ac3frame_test := media/Ac3Frame.cpp
PLAT_SRCS_yuvlayout_test := media/YuvLayout.cpp

PLAT_MEDIA_PKGS := libavformat libavcodec libavutil libswresample libswscale
PLAT_HAVE_FFMPEG := $(shell pkg-config --exists 'libavcodec >= 60.31' $(PLAT_MEDIA_PKGS) 2>/dev/null && echo yes)
ifeq ($(PLAT_HAVE_FFMPEG),yes)
PLAT_TESTS += media_test yuvcopy_test
PLAT_SRCS_yuvcopy_test := media/GlConsumerLinux.cpp media/YuvCopy.cpp media/YuvLayout.cpp media/MediaSink.cpp \
	media/PrimeImport.cpp media/PrimeFrame.cpp media/HwDecode.cpp media/HwDecodeFfmpeg.cpp
PLAT_SRCS_media_test := media/MediaSink.cpp media/MediaMime.cpp media/MediaCsd.cpp media/Ac3Frame.cpp \
	media/NanoAc3Ffmpeg.cpp media/HwDecode.cpp media/HwDecodeFfmpeg.cpp media/V4l2Probe.cpp media/PrimeFrame.cpp
PLAT_NANO_SRCS_media_test := compat/src/ndk_media_ffmpeg.cpp compat/src/imagereader_linux.cpp
# The stub headers (media/NdkMedia*.h, system/window.h) and FFmpeg's, the back end's define, and
# FFmpeg's libraries; target-specific, so only these two tests' objects see them.
PLAT_MEDIA_CPPFLAGS := -I$(PLAT_NANO_DIR)/compat/stubs/include -DNANO_MEDIA_FFMPEG \
	$(shell pkg-config --cflags $(PLAT_MEDIA_PKGS))
PLAT_MEDIA_LIBS := $(shell pkg-config --libs $(PLAT_MEDIA_PKGS))
$(PLAT_O)/test/media_test $(PLAT_O)/test/yuvcopy_test: PLAT_CPPFLAGS += $(PLAT_MEDIA_CPPFLAGS)
$(PLAT_O)/test/media_test $(PLAT_O)/test/yuvcopy_test: NANOCOMPAT_ASAN_LIBS += $(PLAT_MEDIA_LIBS)
else
PLAT_LEFT_OUT += media_test yuvcopy_test
$(info nano platform-linux: media_test and yuvcopy_test left out (no FFmpeg 6.1 development files: pkg-config $(PLAT_MEDIA_PKGS)))
endif
