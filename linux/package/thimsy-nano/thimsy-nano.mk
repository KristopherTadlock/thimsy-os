################################################################################
#
# thimsy-nano
#
################################################################################

# Nano, built with CMake (nano/CMakeLists.txt, step G6) from the git archive of
# the repository's nano/ at HEAD that linux/build.sh writes to $(THIMSY_SRC_DIR)
# as nano-<sha>.tar.gz, with its hash file from build.sh (IMPLEMENTATION.md
# E.1 and E.3, decisions I41 and G2a-14).
THIMSY_NANO_VERSION = $(THIMSY_GIT_SHA)
THIMSY_NANO_SITE = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)
THIMSY_NANO_SITE_METHOD = file
THIMSY_NANO_SOURCE = nano-$(THIMSY_NANO_VERSION).tar.gz
# The Kanji table (NanoOskKanji.h, from SKK-JISYO) makes the binary a
# GPL-compatible combination, published with its full source (decision I41;
# plan 3.3's question stays open for the owner). liba52 (GPL-2.0) is built only
# with NANO_WITH_AC3=ON, which Linux leaves off.
THIMSY_NANO_LICENSE = Apache-2.0, GPL-2.0+ (NanoOskKanji.h, from SKK-JISYO), Zlib (nanosvg), OFL-1.1 (the pack of the fonts, from Noto Sans CJK and Rounded M+)
# nano/LICENSE is the Apache-2.0 text, and nano/NOTICE lists the parts under
# other licences (NanoOskKanji.h, liba52/ with NanoAc3.*, nanosvg/);
# both are fork-only (tools/nano-tree/upstream.json), so the Android patch does
# not carry them.
THIMSY_NANO_LICENSE_FILES = LICENSE NOTICE NanoOskKanji.h nanosvg/nanosvg.h fontpack/OFL.txt
THIMSY_NANO_DEPENDENCIES = \
	host-pkgconf \
	libthimsy \
	thimsy-rust \
	libegl \
	libgles \
	libgbm \
	libdrm \
	freetype \
	libpng \
	jpeg \
	webp \
	giflib \
	zlib \
	tinyxml2 \
	libcurl \
	openssl \
	alsa-lib
# nano/CMakeLists.txt's options (G6; tools/nano-tree/tests/test_nano_cmake.py
# checks that each one passed here exists). The feature switches stay OFF:
# AC-3 (liba52, GPL-2.0), PDF (OFF here; deps.d/pdf.mk turns it on with
# thimsy-pdf-render and libarchive, CU-PDF), zip/7z (Android's
# libziparchive) and a media back end (none yet); what they leave out links as
# generated inert stubs. NANO_REQUIRE_IMAGE_LIBS makes a missing image library
# an error, not a format the photo viewer quietly lacks. The build runs two
# Python 3.8+ generators (standard library only) with the build host's python3,
# which Buildroot requires anyway, and the toolchain's nm.
THIMSY_NANO_CONF_OPTS = \
	-DNANO_PLATFORM=linux \
	-DNANO_WITH_AC3=OFF \
	-DNANO_WITH_PDF=OFF \
	-DNANO_WITH_ARCHIVE=OFF \
	-DNANO_WITH_MEDIA=OFF \
	-DNANO_REQUIRE_IMAGE_LIBS=ON \
	-DNANO_BUILD_TESTS=OFF

ifeq ($(BR2_PACKAGE_THIMSY_NANO_SCRAPE),y)
THIMSY_NANO_CONF_OPTS += -DNANO_BUILD_SCRAPE=ON
else
THIMSY_NANO_CONF_OPTS += -DNANO_BUILD_SCRAPE=OFF
endif

# Packages add Nano's dependencies and CMake options as deps.d/<name>.mk
# (CU-REG-BUILD), never here: "THIMSY_NANO_DEPENDENCIES += ffmpeg" and
# "THIMSY_NANO_CONF_OPTS += -DNANO_WITH_MEDIA=ON". CMake takes the last -D of a
# name, so a switch turned on there wins over its OFF above. The package a
# dependency names is selected by the feature's
# configs/fragments/features/<name>.fragment, not by thimsy-nano's Config.in.
# Read with $(file <), not include: cmake-package names the package after the folder of the
# last makefile make read (pkg-utils.mk's pkgdir), so an include would define "deps.d".
$(foreach f,$(sort $(wildcard $(BR2_EXTERNAL_THIMSY_PATH)/package/thimsy-nano/deps.d/*.mk)),$(eval $(file <$(f))))

define THIMSY_NANO_CHECK_SOURCE
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-nano: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the source tarball"; exit 1; }
endef
THIMSY_NANO_PRE_DOWNLOAD_HOOKS += THIMSY_NANO_CHECK_SOURCE

# The ScreenScraper developer credentials (decision OA-59): linux/build.sh
# passes THIMSY_NANO_SS_CREDS_H, the obfuscated NanoScraperDevCreds.gen.h that
# linux/tools/ss_creds.py made with nano/gen_ss_creds.py, when the build has the
# credentials file. It goes into the extracted source only, next to
# NanoScraperDevCreds.h, whose __has_include picks it up; the source tarball
# (and so legal-info) never holds it, and nothing installs it. Without it any
# earlier copy is removed and Nano builds without built-in credentials. The
# consumers are touched, as gen_ss_creds.py does, because a header found by
# __has_include is not in their recorded dependencies until it exists. ccache
# has the same gap: it would answer with the object of an earlier build without
# credentials, whose recorded files are all unchanged. So NanoScraperDevCreds.h
# itself gets one more line when there is a header, in the extracted source.
define THIMSY_NANO_SS_CREDS
	rm -f $(@D)/NanoScraperDevCreds.gen.h
	sed -i '/^\/\/ Built with NanoScraperDevCreds/d' $(@D)/NanoScraperDevCreds.h
	$(if $(THIMSY_NANO_SS_CREDS_H),install -m 0600 $(THIMSY_NANO_SS_CREDS_H) $(@D)/NanoScraperDevCreds.gen.h)
	$(if $(THIMSY_NANO_SS_CREDS_H),echo '// Built with NanoScraperDevCreds.gen.h' >>$(@D)/NanoScraperDevCreds.h)
	grep -l 'NanoScraperDevCreds\.h' $(@D)/*.cpp | xargs -r touch
endef
THIMSY_NANO_PRE_CONFIGURE_HOOKS += THIMSY_NANO_SS_CREDS

# The libraries Nano loads at their first use (nano/platform/linux/lazy, NANO_LAZY_LIBS) are not in its list of
# needed ones, where a missing one stops it at once: that each is in the image is checked here.
define THIMSY_NANO_CHECK_LAZY_LIBS
	@names=`sed -n 's/^.define NANO_LAZY_SONAME_[A-Z]* "\(.*\)"$$/\1/p' $(@D)/lazy/NanoLazySonames.gen.h`; \
	test -n "$$names" || { echo "thimsy-nano: lazy/NanoLazySonames.gen.h names no library"; exit 1; }; \
	for n in $$names; do \
		test -e $(TARGET_DIR)/usr/lib/$$n || { echo "thimsy-nano: $$n, which Nano loads at its first use, is not in the image"; exit 1; }; \
	done
endef
THIMSY_NANO_POST_INSTALL_TARGET_HOOKS += THIMSY_NANO_CHECK_LAZY_LIBS

# Follow Screen's sampler at the home is Nano's own since W40-D12 (NanoMenuRgbFollow.cpp with the
# shared NanoRgbFollow.h; DECISIONS.md CU-W40-D12): its led-follow marker
# (nano/platform/linux/Capabilities.h: /usr/share/thimsy/features/<name>) shows the sampler's rows.
# Cap::LedFollow also needs the device's RGB LEDs (ro.thimsy.device.leds), so elsewhere they stay hidden.
define THIMSY_NANO_LED_FOLLOW_MARKER
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/led-follow
endef
THIMSY_NANO_POST_INSTALL_TARGET_HOOKS += THIMSY_NANO_LED_FOLLOW_MARKER

# MonitorModes.cpp is part of Nano, so thimsy-nano installs its marker (parity-12). No row reads
# Cap::MonitorModes: the External Display rows follow Cap::ExternalDisplay and the held mode.
define THIMSY_NANO_MONITOR_MODES_MARKER
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/monitor-modes
endef
THIMSY_NANO_POST_INSTALL_TARGET_HOOKS += THIMSY_NANO_MONITOR_MODES_MARKER

# Stay Awake While Charging, Show Touches and Pointer Location are Nano's own (parity-13:
# NanoIdlePolicy.h, NanoTouchViz.h), so thimsy-nano installs their markers. Cap::TouchViz also
# needs the device's touch flag, so the touch rows hide where there is no touchscreen.
define THIMSY_NANO_DEVELOPER_OPTIONS_MARKERS
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/stay-awake
	touch $(TARGET_DIR)/usr/share/thimsy/features/touch-viz
endef
THIMSY_NANO_POST_INSTALL_TARGET_HOOKS += THIMSY_NANO_DEVELOPER_OPTIONS_MARKERS

# Per-app Screen Orientation (parity item 20): Nano's Launcher turns a launch by the stored token
# and its overlay turns a running program, so thimsy-nano installs the app-orientation marker
# Cap::AppOrientation asks for (nano/platform/linux/Capabilities.cpp).
define THIMSY_NANO_APP_ORIENTATION_MARKER
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/app-orientation
endef
THIMSY_NANO_POST_INSTALL_TARGET_HOOKS += THIMSY_NANO_APP_ORIENTATION_MARKER

# The boot screen's ready-made picture (docs/init.md, "The boot screen"):
# /usr/share/thimsy/boot/<width>x<height>.pack, which thimsy-splash and Nano's first buffer paint. The
# program that draws it (nano/bootscreen/nano_bootpack_tool.cpp: Android's own drawing functions, the
# logo, and the status lines in every language of nano/ps3xmb/i18n) is built for the build machine
# (deps.d/bootscreen.mk names what it needs) and runs here once: nothing of it is in the image.
#
# One size is enough today: both RK3566 devices' panels are 640x480 once turned, and so is QEMU's
# window. default.pack is what a display of another size shows, centred. A new device with another
# panel adds its size (linux/tests/test_boot_screen.py checks every device.json).
ifeq ($(BR2_PACKAGE_THIMSY_FONTS),y)
THIMSY_NANO_BOOT_SIZES = 640x480
THIMSY_NANO_BOOT_DEFAULT = 640x480
THIMSY_NANO_BOOT_FONTS = $(STAGING_DIR)/usr/share/fonts/thimsy
# The start system's packs (its own texts: linux/docs/update.md) are drawn by the same program and go to
# images/start/, not into the image: 25-boot-img.sh puts them into each card's boot image.

define THIMSY_NANO_BUILD_BOOTPACK
	$(MAKE) -f $(@D)/bootscreen/pack.mk O=$(@D)/bootpack-host \
		CC="$(HOSTCC)" CXX="$(HOSTCXX)" CFLAGS="$(HOST_CFLAGS)" CXXFLAGS="$(HOST_CXXFLAGS)" \
		LDFLAGS="$(HOST_LDFLAGS)" NANO_FFI="$(HOST_DIR)/lib/libnano_ffi.a" \
		FREETYPE_CFLAGS="-I$(HOST_DIR)/include/freetype2" FREETYPE_LIBS="-lfreetype"
	$(foreach s,$(THIMSY_NANO_BOOT_SIZES),$(foreach k,boot start, \
		$(@D)/bootpack-host/nano-bootpack --size $(s) $(if $(filter start,$(k)),--start) \
			--svg $(@D)/bootscreen/thimsy.svg --i18n $(@D)/ps3xmb/i18n \
			--title-font $(THIMSY_NANO_BOOT_FONTS)/Roboto-Bold.ttf \
			--font $(THIMSY_NANO_BOOT_FONTS)/Roboto-Regular.ttf \
			--fallback $(THIMSY_NANO_BOOT_FONTS)/NotoSansCJK-Regular.ttc \
			--fallback $(THIMSY_NANO_BOOT_FONTS)/NotoNaskhArabic-Regular.ttf \
			--fallback $(THIMSY_NANO_BOOT_FONTS)/NotoSansThai-Regular.ttf \
			--fallback $(THIMSY_NANO_BOOT_FONTS)/NotoSansHebrew-Regular.ttf \
			$(@D)/bootpack-host/$(k)-$(s).pack$(sep)))
endef
THIMSY_NANO_POST_BUILD_HOOKS += THIMSY_NANO_BUILD_BOOTPACK

define THIMSY_NANO_INSTALL_BOOTPACK
	$(foreach s,$(THIMSY_NANO_BOOT_SIZES), \
		$(INSTALL) -D -m 0644 $(@D)/bootpack-host/boot-$(s).pack \
			$(TARGET_DIR)/usr/share/thimsy/boot/$(s).pack$(sep) \
		$(INSTALL) -D -m 0644 $(@D)/bootpack-host/start-$(s).pack \
			$(BINARIES_DIR)/start/$(s).pack$(sep))
	ln -sf $(THIMSY_NANO_BOOT_DEFAULT).pack $(TARGET_DIR)/usr/share/thimsy/boot/default.pack
endef
THIMSY_NANO_POST_INSTALL_TARGET_HOOKS += THIMSY_NANO_INSTALL_BOOTPACK
endif

# The fonts' index and pack (nano/fontpack): what Nano reads of the fonts that English does not need, in place of
# whole files. Made for the image from the fonts that are in it (deps.d/fonts.mk: thimsy-fonts and thimsy-data
# have installed them by now), by a program built for the build machine; nothing of that program is in the image.
# Without them, or with a font the index does not know, Nano reads the font's own file.
ifeq ($(BR2_PACKAGE_THIMSY_FONTS)$(BR2_PACKAGE_THIMSY_DATA),yy)
define THIMSY_NANO_INSTALL_FONTPACK
	$(MAKE) -f $(@D)/fontpack/fontpack.mk O=$(@D)/fontpack-host \
		CXX="$(HOSTCXX)" CXXFLAGS="$(HOST_CXXFLAGS)" LDFLAGS="$(HOST_LDFLAGS)" \
		NANO_FFI="$(HOST_DIR)/lib/libnano_ffi.a" \
		FREETYPE_CFLAGS="-I$(HOST_DIR)/include/freetype2" FREETYPE_LIBS="-lfreetype"
	sh $(@D)/fontpack/make_pack.sh $(@D)/fontpack-host/nano-fontpack \
		$(TARGET_DIR)/usr/share/fonts/thimsy $(TARGET_DIR)/usr/share/thimsy/system/etc/nano_xmb \
		$(@D)/fontpack-host/out
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/system/etc/nano_xmb/fontpack
	$(INSTALL) -m 0644 $(@D)/fontpack-host/out/* $(TARGET_DIR)/usr/share/thimsy/system/etc/nano_xmb/fontpack/
endef
THIMSY_NANO_POST_INSTALL_TARGET_HOOKS += THIMSY_NANO_INSTALL_FONTPACK
endif

$(eval $(cmake-package))
