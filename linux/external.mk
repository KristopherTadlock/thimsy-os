# Thimsy Base (BR2_EXTERNAL name THIMSY): every package recipe under package/
# and gpl/package/.
#
# The libretro cores' shared macro (package/libretro/libretro.mk) comes first:
# $(sort) puts "libretro-<core>/" before "libretro/" ('-' sorts before '/'),
# and each core's recipe expands the macro as it is read.
include $(wildcard $(BR2_EXTERNAL_THIMSY_PATH)/package/libretro/libretro.mk)
include $(filter-out %/package/libretro/libretro.mk,\
	$(sort $(wildcard $(BR2_EXTERNAL_THIMSY_PATH)/package/*/*.mk)))
include $(sort $(wildcard $(BR2_EXTERNAL_THIMSY_PATH)/gpl/package/*/*.mk))

# The kernel's built-in firmware files, copied into the kernel tree before it
# builds (a hook on Buildroot's linux package; Phase 2a).
include $(BR2_EXTERNAL_THIMSY_PATH)/linux-extra-firmware.mk

# Buildroot reads BR2_PACKAGE_OVERRIDE_FILE with "-include", which says nothing
# when the file is not there: a build that would take Buildroot's own Mesa, with
# a PanVK Joey64 cannot use, stops here instead (buildroot-overrides.mk).
ifeq ($(BR2_PACKAGE_MESA3D),y)
ifneq ($(origin MESA3D_VERSION):$(MESA3D_PKGDIR),override:$(BR2_EXTERNAL_THIMSY_PATH)/package/mesa3d/)
$(error Mesa $(MESA3D_VERSION) from $(MESA3D_PKGDIR): BR2_PACKAGE_OVERRIDE_FILE does not name linux/buildroot-overrides.mk)
endif
endif

# ICU is the browser's alone (CU-BOOT-1S-NANO): WebKit and HarfBuzz's own library for it link it
# themselves. With ICU in the image Buildroot also gives it to libxml2 and libpsl, and so to everything that
# loads libarchive or libcurl: 35 MB more to map and relocate for Nano, which needs none of it. libxml2 reads
# UTF-8 and UTF-16 itself and the rest through iconv. libpsl has the list of public suffixes in both spellings
# and only needs ICU for psl_str_to_utf8lower on names that are not ASCII, which nothing here calls. Buildroot
# has read both recipes by now, and of an option given twice configure and Meson take the last.
LIBXML2_CONF_OPTS += --without-icu
LIBPSL_CONF_OPTS += -Druntime=no

# v4l2codecs (CU-BROWSER-H264): the SoC's stateless video decoders, registered only where
# /dev/media* has one. Buildroot offers it with udev's libgudev alone, and Thimsy has
# libudev-zero; gpl/patches/gst1-plugins-bad/ takes GUdev out. Buildroot has read its recipe
# by now and set -Dv4l2codecs=disabled, and of an option given twice Meson takes the last.
ifeq ($(BR2_PACKAGE_THIMSY_WPEWEBKIT),y)
GST1_PLUGINS_BAD_CONF_OPTS += -Dv4l2codecs=enabled
endif

# linux/build.sh --fetch (BUILD-4): the downloads whose hashes wait for their
# first download (tools/pin_hashes.py --placeholders), so the fetch run takes
# them. Buildroot passes this list to its download wrapper only while
# BR2_DOWNLOAD_FORCE_CHECK_HASHES is off, which the fetch run's own defconfig
# does and every real build's does not; a real build given the list stops here.
ifneq ($(strip $(THIMSY_FETCH_NO_CHECK_HASH_FOR)),)
ifeq ($(BR2_DOWNLOAD_FORCE_CHECK_HASHES),y)
$(error THIMSY_FETCH_NO_CHECK_HASH_FOR is for linux/build.sh --fetch only: this build checks every download's hash)
endif
BR_NO_CHECK_HASH_FOR += $(THIMSY_FETCH_NO_CHECK_HASH_FOR)
endif
