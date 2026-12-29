################################################################################
#
# thimsy-ffmpeg
#
################################################################################

# FFmpeg's libraries for Nano's video and music (decision OA-24) with hardware
# video decoding through the V4L2 request API (decision OA-64, A59;
# docs/linux/video-decode.md). Ported from Buildroot 2026.08.2's
# package/ffmpeg/ffmpeg.mk (GPL-2.0, linux/gpl/README.md), cut down to what
# Nano uses. A package of its own, not Buildroot's ffmpeg: that one is 6.1.5,
# and the v4l2-request series exists for 8.1 and later only.
#
# 9.0 is ROCKNIX's version (projects/ROCKNIX/packages/multimedia/ffmpeg/
# package.mk at ROCKNIX commit 1958e9c97f57e6873c31fbc3518d64843832d270,
# 2026-11-01), so the patch below is known to apply to it there.
THIMSY_FFMPEG_VERSION = 9.0
THIMSY_FFMPEG_SOURCE = ffmpeg-$(THIMSY_FFMPEG_VERSION).tar.xz
THIMSY_FFMPEG_SITE = https://ffmpeg.org/releases
# Jonas Karlman's V4L2 request API hwaccels (13 patches: the v4l2request
# hwdevice, its media-device probe through libudev, the common request code and
# the MPEG-2, H.264, HEVC, VP8, VP9 and AV1 hwaccels, AFBC and SAND128 frame
# formats), as one file in ROCKNIX's tree, which builds FFmpeg 9.0 with it for
# every Rockchip family but RK3588. The same series as Karlman's branch
# v4l2-request-n8.1 (github.com/Kwiboo/FFmpeg) and the draft upstream PR 20847,
# which is not merged (read 2026-11-27). Downloaded at the first build, from
# the pinned commit.
# Two of its hunks in configure name OpenMAX lines around them, which FFmpeg 9.0
# no longer has: ROCKNIX applies it with patch's default fuzz, Buildroot's
# _PATCH allows none. So it is an extra download, applied here with that fuzz.
THIMSY_FFMPEG_REQUEST_PATCH = \
	https://raw.githubusercontent.com/ROCKNIX/distribution/1958e9c97f57e6873c31fbc3518d64843832d270/packages/multimedia/ffmpeg/patches/v4l2-request/0001-v4l2-request.patch
THIMSY_FFMPEG_EXTRA_DOWNLOADS = $(THIMSY_FFMPEG_REQUEST_PATCH)
define THIMSY_FFMPEG_APPLY_REQUEST_PATCH
	patch -d $(@D) -p1 -F2 -E -t -N \
		< $(THIMSY_FFMPEG_DL_DIR)/$(notdir $(THIMSY_FFMPEG_REQUEST_PATCH))
endef
THIMSY_FFMPEG_POST_PATCH_HOOKS += THIMSY_FFMPEG_APPLY_REQUEST_PATCH
THIMSY_FFMPEG_INSTALL_STAGING = YES
# A plain LGPL build: no --enable-gpl, --enable-nonfree or --enable-version3
# (W7-RES-2). The patch is libavcodec and libavutil code under FFmpeg's LGPL
# (guess: check each file's header when its hash is recorded).
THIMSY_FFMPEG_LICENSE = LGPL-2.1+, libjpeg license
THIMSY_FFMPEG_LICENSE_FILES = LICENSE.md COPYING.LGPLv2.1
THIMSY_FFMPEG_CPE_ID_VENDOR = ffmpeg
THIMSY_FFMPEG_CPE_ID_PRODUCT = ffmpeg
# libudev: the v4l2request hwdevice finds its media device through libudev's
# enumeration (libudev-zero on the image, which has no udev daemon).
# dav1d (BSD-2-Clause): AV1 video, which Android decodes on every device.
# FFmpeg's own AV1 decoder is for hardware only. The image has dav1d anyway,
# for libavif (img.fragment).
THIMSY_FFMPEG_DEPENDENCIES = host-pkgconf dav1d libdrm libudev

# The formats ES-DE media and the music player use (OA-24): mp4, mkv, webm,
# avi and MPEG-TS video, mp3, aac, flac, ogg, opus and wav audio. Nano fetches
# over HTTP itself (curl, NanoHls), so the only protocol is file. Each name
# becomes its own --enable-<kind>=<name> option. ac3 and eac3 are Linux's AC-3
# decoder (NanoAc3Ffmpeg.cpp, CU-MEDIA-CORE), where Android uses liba52; mp2 is
# MPEG-TS and MPEG-PS broadcast audio. amrnb and amrwb are FFmpeg's own (LGPL),
# not the opencore libraries: the sound of old phones' .3gp clips.
THIMSY_FFMPEG_DECODERS = \
	h264 hevc vp8 vp9 libdav1d mpeg4 msmpeg4v1 msmpeg4v2 msmpeg4v3 mpeg1video mpeg2video mjpeg \
	aac ac3 eac3 mp3 mp3float mp2 mp2float flac vorbis opus amrnb amrwb \
	pcm_s16le pcm_s16be pcm_s24le pcm_s32le pcm_f32le pcm_u8 pcm_alaw pcm_mulaw
THIMSY_FFMPEG_DEMUXERS = mov matroska avi mpegts mpegps ogg flac mp3 aac wav
THIMSY_FFMPEG_PARSERS = \
	h264 hevc vp8 vp9 av1 mpeg4video mpegvideo mpegaudio aac ac3 flac vorbis opus mjpeg
# Nano's extractor gives H.264 and HEVC samples in Annex B, as Android's does
# (compat/src/ndk_media_ffmpeg.cpp): MP4 and Matroska store them length-prefixed.
# --disable-everything leaves every bitstream filter out, so these are named.
THIMSY_FFMPEG_BSFS = h264_mp4toannexb hevc_mp4toannexb
# The request-API hwaccels for every codec a Rockchip stateless decoder has:
# RK3566's Hantro does MPEG-2, H.264 and VP8; its VDPU346 (not in mainline yet)
# HEVC, H.264 and VP9. AV1's is left out: no RK3566 block decodes it, so dav1d
# does it on the CPU.
THIMSY_FFMPEG_HWACCELS = \
	h264_v4l2request hevc_v4l2request vp8_v4l2request vp9_v4l2request mpeg2_v4l2request

THIMSY_FFMPEG_CONF_OPTS = \
	--prefix=/usr \
	--disable-gpl \
	--disable-nonfree \
	--disable-version3 \
	--disable-doc \
	--disable-everything \
	--disable-avdevice \
	--disable-network \
	--enable-avcodec \
	--enable-avformat \
	--enable-avutil \
	--enable-swresample \
	--enable-swscale \
	--enable-pic \
	--enable-logging \
	--enable-optimizations \
	--disable-extra-warnings \
	--enable-runtime-cpudetect \
	--disable-symver \
	--enable-neon \
	--enable-libdav1d \
	--enable-libdrm \
	--enable-libudev \
	--enable-v4l2-request \
	--disable-v4l2-m2m \
	$(addprefix --enable-hwaccel=,$(THIMSY_FFMPEG_HWACCELS)) \
	$(addprefix --enable-decoder=,$(THIMSY_FFMPEG_DECODERS)) \
	$(addprefix --enable-demuxer=,$(THIMSY_FFMPEG_DEMUXERS)) \
	$(addprefix --enable-parser=,$(THIMSY_FFMPEG_PARSERS)) \
	$(addprefix --enable-bsf=,$(THIMSY_FFMPEG_BSFS)) \
	--enable-protocol=file

# The ffmpeg and ffprobe programs, for dev images only (dev.fragment): the
# on-device checks of docs/linux/video-decode.md run
# "ffmpeg -hwaccel v4l2request ... -f null -". The ffmpeg program needs
# libavfilter and a few filters, a null muxer and an encoder for it (guess at
# the exact list; checked at the first build).
ifeq ($(BR2_PACKAGE_THIMSY_FFMPEG_TOOLS),y)
THIMSY_FFMPEG_CONF_OPTS += \
	--disable-programs \
	--enable-ffmpeg \
	--enable-ffprobe \
	--enable-avfilter \
	$(addprefix --enable-filter=,null anull format aformat scale aresample hwdownload copy) \
	--enable-muxer=null \
	$(addprefix --enable-encoder=,wrapped_avframe pcm_s16le) \
	--enable-protocol=pipe
else ifeq ($(BR2_PACKAGE_THIMSY_GST1_LIBAV),y)
# The browser's gst-libav does not configure without libavfilter.
THIMSY_FFMPEG_CONF_OPTS += --disable-programs --enable-avfilter
else
THIMSY_FFMPEG_CONF_OPTS += --disable-programs --disable-avfilter
endif

ifneq ($(GCC_TARGET_CPU),)
THIMSY_FFMPEG_CONF_OPTS += --cpu="$(GCC_TARGET_CPU)"
else ifneq ($(GCC_TARGET_ARCH),)
THIMSY_FFMPEG_CONF_OPTS += --cpu="$(GCC_TARGET_ARCH)"
endif

# FFmpeg's configure is its own, not autoconf's: no --target and the rest
# (as Buildroot's ffmpeg.mk).
define THIMSY_FFMPEG_CONFIGURE_CMDS
	(cd $(THIMSY_FFMPEG_SRCDIR) && rm -rf config.cache && \
	$(TARGET_CONFIGURE_OPTS) \
	$(TARGET_CONFIGURE_ARGS) \
	./configure \
		--enable-cross-compile \
		--cross-prefix=$(TARGET_CROSS) \
		--sysroot=$(STAGING_DIR) \
		--host-cc="$(HOSTCC)" \
		--arch=$(BR2_ARCH) \
		--target-os="linux" \
		--disable-stripping \
		--pkg-config="$(PKG_CONFIG_HOST_BINARY)" \
		$(SHARED_STATIC_LIBS_OPTS) \
		$(THIMSY_FFMPEG_CONF_OPTS) \
	)
endef

define THIMSY_FFMPEG_REMOVE_EXAMPLE_SRC_FILES
	rm -rf $(TARGET_DIR)/usr/share/ffmpeg/examples
endef
THIMSY_FFMPEG_POST_INSTALL_TARGET_HOOKS += THIMSY_FFMPEG_REMOVE_EXAMPLE_SRC_FILES

$(eval $(autotools-package))
