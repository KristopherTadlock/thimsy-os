################################################################################
#
# thimsy-wpewebkit
#
################################################################################

# Buildroot 2026.08.2's wpewebkit recipe (GPL-2.0, linux/gpl/README.md),
# with the browser's choices fixed in the options (CU-BROWSER): multimedia
# and GStreamer GL on, the bubblewrap sandbox and WOFF2 on, media stream,
# WebRTC, WebDriver, speech, AVIF, JPEG XL, libbacktrace and sysprof off,
# whatever else the image selects. The middle number is even for stable.
THIMSY_WPEWEBKIT_VERSION = 2.50.5
THIMSY_WPEWEBKIT_SITE = https://wpewebkit.org/releases
THIMSY_WPEWEBKIT_SOURCE = wpewebkit-$(THIMSY_WPEWEBKIT_VERSION).tar.xz
THIMSY_WPEWEBKIT_INSTALL_STAGING = YES
THIMSY_WPEWEBKIT_LICENSE = LGPL-2.1+, BSD-2-Clause
THIMSY_WPEWEBKIT_LICENSE_FILES = \
	Source/WebCore/LICENSE-APPLE \
	Source/WebCore/LICENSE-LGPL-2.1
THIMSY_WPEWEBKIT_CPE_ID_VENDOR = wpewebkit
THIMSY_WPEWEBKIT_CPE_ID_PRODUCT = wpe_webkit
THIMSY_WPEWEBKIT_DEPENDENCIES = host-gperf host-python3 host-ruby host-unifdef \
	harfbuzz icu jpeg libepoxy libgcrypt libgles libsoup3 libtasn1 \
	libpng libxslt wayland-protocols webp wpebackend-fdo libseccomp woff2 \
	gstreamer1 gst1-plugins-base thimsy-gst1-libav

THIMSY_WPEWEBKIT_CMAKE_BACKEND = ninja
THIMSY_WPEWEBKIT_CONF_ENV = WK_USE_CCACHE=NO
THIMSY_WPEWEBKIT_BUILD_ENV = WK_USE_CCACHE=NO

THIMSY_WPEWEBKIT_CONF_OPTS = \
	-DPORT=WPE \
	-DENABLE_API_TESTS=OFF \
	-DENABLE_DOCUMENTATION=OFF \
	-DENABLE_INTROSPECTION=OFF \
	-DENABLE_MINIBROWSER=OFF \
	-DENABLE_WEB_RTC=OFF \
	-DUSE_ATK=OFF \
	-DENABLE_VIDEO=ON \
	-DENABLE_WEB_AUDIO=ON \
	-DENABLE_WEB_CODECS=ON \
	-DUSE_GSTREAMER_GL=ON \
	-DENABLE_MEDIA_STREAM=OFF \
	-DENABLE_WEBDRIVER=OFF \
	-DENABLE_SPEECH_SYNTHESIS=OFF \
	-DUSE_AVIF=OFF \
	-DUSE_JPEGXL=OFF \
	-DUSE_LIBBACKTRACE=OFF \
	-DUSE_SYSPROF_CAPTURE=OFF \
	-DUSE_WOFF2=ON \
	-DENABLE_BUBBLEWRAP_SANDBOX=ON \
	-DBWRAP_EXECUTABLE=/usr/bin/bwrap \
	-DDBUS_PROXY_EXECUTABLE=/usr/bin/xdg-dbus-proxy \
	-DENABLE_JOURNALD_LOG=OFF

# Skia on little-endian, Cairo on big-endian, as Buildroot's recipe.
ifeq ($(BR2_ENDIAN),"BIG")
THIMSY_WPEWEBKIT_DEPENDENCIES += cairo
THIMSY_WPEWEBKIT_CONF_OPTS += -DUSE_SKIA=OFF
else
THIMSY_WPEWEBKIT_DEPENDENCIES += fontconfig freetype
THIMSY_WPEWEBKIT_CONF_OPTS += -DUSE_SKIA=ON
endif

ifeq ($(BR2_PACKAGE_LCMS2),y)
THIMSY_WPEWEBKIT_CONF_OPTS += -DUSE_LCMS=ON
THIMSY_WPEWEBKIT_DEPENDENCIES += lcms2
else
THIMSY_WPEWEBKIT_CONF_OPTS += -DUSE_LCMS=OFF
endif

ifeq ($(BR2_PACKAGE_LIBDRM),y)
THIMSY_WPEWEBKIT_CONF_OPTS += -DUSE_LIBDRM=ON
THIMSY_WPEWEBKIT_DEPENDENCIES += libdrm
else
THIMSY_WPEWEBKIT_CONF_OPTS += -DUSE_LIBDRM=OFF
endif

ifeq ($(BR2_PACKAGE_HAS_LIBGBM),y)
THIMSY_WPEWEBKIT_CONF_OPTS += -DUSE_GBM=ON
THIMSY_WPEWEBKIT_DEPENDENCIES += libgbm
else
THIMSY_WPEWEBKIT_CONF_OPTS += -DUSE_GBM=OFF
endif

# No JIT on ARMv5/v6 and MIPS, as Buildroot's recipe (upstream bug 278559).
ifeq ($(BR2_ARM_CPU_ARMV5)$(BR2_ARM_CPU_ARMV6)$(BR2_mips)$(BR2_mipsel),y)
THIMSY_WPEWEBKIT_CONF_OPTS += \
	-DENABLE_JIT=OFF \
	-DENABLE_C_LOOP=ON \
	-DENABLE_SAMPLING_PROFILER=OFF \
	-DENABLE_WEBASSEMBLY=OFF
endif

# The plugins Config.in selects for WebKit's elements, by file name (libgst<name>.so).
# WebKit only logs an element it cannot make, and Kconfig drops a select of a name
# Buildroot renamed without an error, so the image's final tree is checked: a
# missing plugin stops the build. A finalize hook, as gst1-plugins-good and -bad are
# used at run time only: as build dependencies, WebKit's per-package folder would
# keep copies of them, which win over a rebuilt plugin when the folders are merged.
THIMSY_WPEWEBKIT_GST_PLUGINS = \
	alsa app audioconvert audiofx audioparsers audioresample autodetect \
	coreelements debugutilsbad gio icydemux id3demux interleave isomp4 libav \
	matroska mpegtsdemux ogg opengl opus opusparse playback subenc typefindfunctions \
	v4l2codecs videoconvertscale videoparsersbad volume vorbis vpx
define THIMSY_WPEWEBKIT_CHECK_GST_PLUGINS
	missing=; \
	for p in $(THIMSY_WPEWEBKIT_GST_PLUGINS); do \
		test -e $(TARGET_DIR)/usr/lib/gstreamer-1.0/libgst$$p.so || missing="$$missing $$p"; \
	done; \
	test -z "$$missing" || { \
		echo "thimsy-wpewebkit: GStreamer plugins missing from the image:$$missing"; exit 1; }
endef
THIMSY_WPEWEBKIT_TARGET_FINALIZE_HOOKS += THIMSY_WPEWEBKIT_CHECK_GST_PLUGINS

$(eval $(cmake-package))
