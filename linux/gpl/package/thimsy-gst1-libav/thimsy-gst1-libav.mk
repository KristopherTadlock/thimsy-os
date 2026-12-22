################################################################################
#
# thimsy-gst1-libav
#
################################################################################

# Buildroot 2026.08.2's gst1-libav recipe (GPL-2.0, linux/gpl/README.md),
# with its ffmpeg dependency thimsy-ffmpeg's (CU-BROWSER). thimsy-ffmpeg
# already builds the decoders web video needs (h264, vp8, vp9, aac, opus,
# vorbis) and installs the same libav* names and pkg-config files.
THIMSY_GST1_LIBAV_VERSION = 1.24.13
THIMSY_GST1_LIBAV_SOURCE = gst-libav-$(THIMSY_GST1_LIBAV_VERSION).tar.xz
THIMSY_GST1_LIBAV_SITE = https://gstreamer.freedesktop.org/src/gst-libav
THIMSY_GST1_LIBAV_LICENSE = LGPL-2.1+
THIMSY_GST1_LIBAV_LICENSE_FILES = COPYING
THIMSY_GST1_LIBAV_DEPENDENCIES = host-pkgconf thimsy-ffmpeg gstreamer1 gst1-plugins-base
THIMSY_GST1_LIBAV_CONF_OPTS = -Ddoc=disabled

$(eval $(meson-package))
