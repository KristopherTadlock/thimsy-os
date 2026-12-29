################################################################################
#
# retroarch
#
################################################################################

# RetroArch at the Android build's version: mods/10-update-emulators.sh ships
# RetroArch 1.22.2 (the stable APK), so saves, states and core options match
# (IMPLEMENTATION.md E.3). Thimsy's patches go in linux/gpl/patches/retroarch/
# (decision I9), read through BR2_GLOBAL_PATCH_DIR: the plane hook linked
# first (0001), video_rotation kept under a core's rotation (0002), the output
# THIMSY_OUTPUT names (0003) and the shader folder (0004). DECISIONS.md
# CU-RA-PATCH-1 to 10.
RETROARCH_VERSION = 1.22.2
RETROARCH_SITE = $(call github,libretro,RetroArch,v$(RETROARCH_VERSION))
# The shader sets have no licence file of their own: each shader carries its
# licence in its header (GPL-2.0+, MIT, public domain and others). legal-info
# saves their archives with the package's other downloads.
RETROARCH_LICENSE = GPL-3.0+ (RetroArch), per-file licences (glsl-shaders and slang-shaders)
RETROARCH_LICENSE_FILES = COPYING
RETROARCH_DEPENDENCIES = host-python3 \
	host-pkgconf \
	libegl \
	libgles \
	libgbm \
	libdrm \
	alsa-lib \
	libudev \
	zlib \
	libthimsy-plane

# The core info files of the same release (libretro-core-info is tagged with
# RetroArch's versions). Only the enabled cores' files are installed
# (LIBRETRO_CORE_NAMES, from package/libretro/libretro.mk).
RETROARCH_CORE_INFO = libretro-core-info-$(RETROARCH_VERSION).tar.gz

# RetroArch's shaders, installed once as RetroArch's own shader folder
# (OA-75 Q7, CU-RA-PATCH-5): /usr/share/retroarch/shaders, which patch 0004
# makes RetroArch's default and which Nano's global shader browser, shaderc's
# corpus and SHADER-CUSTOM read. glsl-shaders and slang-shaders have no
# release tags; each is pinned at its last commit before RetroArch's v1.22.2
# tag (2025-11-20), the set the 1.22.2 release was made with (CU-RA-PATCH-9).
RETROARCH_SHADER_DIR = $(TARGET_DIR)/usr/share/retroarch/shaders
RETROARCH_GLSL_SHADERS_VERSION = 468f67b6f6788e2719d1dd28dfb2c9b7c3db3cc7
RETROARCH_GLSL_SHADERS = glsl-shaders-$(RETROARCH_GLSL_SHADERS_VERSION).tar.gz
RETROARCH_SLANG_SHADERS_VERSION = 279b031c92c7a376be47ffdec5fe669fb5dcebc0
RETROARCH_SLANG_SHADERS = slang-shaders-$(RETROARCH_SLANG_SHADERS_VERSION).tar.gz

RETROARCH_EXTRA_DOWNLOADS = \
	https://github.com/libretro/libretro-core-info/archive/v$(RETROARCH_VERSION)/$(RETROARCH_CORE_INFO) \
	https://github.com/libretro/glsl-shaders/archive/$(RETROARCH_GLSL_SHADERS_VERSION)/$(RETROARCH_GLSL_SHADERS)

# Thimsy's 4:3 and 8:7 Cropped presets (mods/retroarch-shaders), which
# linux/build.sh packs from HEAD as retroarch-presets-<sha>.tar.gz beside the
# other repository tarballs (CU-RA-PATCH-7).
RETROARCH_PRESETS_TARBALL = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/retroarch-presets-$(THIMSY_GIT_SHA).tar.gz

# Thimsy's shaders for the emulators (owner54-6, CU-BORDER-DEFAULT;
# mods/shaders/thimsy): its border shader and RetroArch's sharp-bilinear-simple
# (public domain), as Android ships them (mods/54-shaders.sh), packed by linux/build.sh as emulator-shaders-<sha>.tar.gz.
# The hotkey profiles' Linux rules select the GLSL preset once
# (mods/hotkeys/linux/retroarch.json; CU-SYNC56-7).
RETROARCH_SHADERS_TARBALL = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/emulator-shaders-$(THIMSY_GIT_SHA).tar.gz

# RetroArch's configure is its own (qb/), not autoconf. KMS/DRM with EGL and
# OpenGL ES 3.x, ALSA and libudev; no X11, Wayland, Qt, PulseAudio, SDL or
# Vulkan (its cores and shaders are OpenGL ES's here, decision D11). The option names are
# qb/config.params.sh's at v1.22.2. The stdin command interface has no option:
# qb/config.libs.sh turns HAVE_STDIN_CMD on when the C library has fcntl, and
# HAVE_COMMAND with it; RETROARCH_CHECK_CONFIG holds both (CU-RA-PATCH-4).
RETROARCH_CONF_OPTS = \
	--prefix=/usr \
	--enable-kms \
	--enable-egl \
	--enable-opengles \
	--enable-opengles3 \
	--enable-opengles3_1 \
	--disable-opengl1 \
	--disable-vulkan \
	--enable-alsa \
	--enable-udev \
	--enable-zlib \
	--enable-networking \
	--disable-x11 \
	--disable-wayland \
	--disable-qt \
	--disable-pulse \
	--disable-jack \
	--disable-oss \
	--disable-sdl \
	--disable-sdl2 \
	--disable-ffmpeg \
	--disable-discord \
	--disable-update_assets \
	--disable-update_cores

# The glcore driver loads .slangp presets on GLES 3 through RetroArch's own
# glslang and SPIRV-Cross (deps/). Whether it does on Panfrost is device check
# RA-3; the option holds the slang half until then (CU-RA-PATCH-6).
# --enable-glslang is left out: it means the system's glslang to configure,
# which then stops without its headers. The bundled copy turns glslang on by
# itself, and RETROARCH_CHECK_SLANG_CONFIG holds the result.
ifeq ($(BR2_PACKAGE_RETROARCH_SLANG),y)
RETROARCH_CONF_OPTS += \
	--enable-opengl_core \
	--enable-slang \
	--enable-builtinglslang \
	--enable-spirv_cross
RETROARCH_EXTRA_DOWNLOADS += \
	https://github.com/libretro/slang-shaders/archive/$(RETROARCH_SLANG_SHADERS_VERSION)/$(RETROARCH_SLANG_SHADERS)
else
RETROARCH_CONF_OPTS += \
	--disable-opengl_core \
	--disable-slang \
	--disable-glslang \
	--disable-spirv_cross
endif

# Patch 0001's link line: the plane hook right after the objects, kept in
# DT_NEEDED even if a later flag turns --as-needed on, found at run time in
# /usr/lib/thimsy (CU-RA-PATCH-1).
RETROARCH_MAKE_OPTS = \
	THIMSY_PLANE_LIBS="-L$(STAGING_DIR)/usr/lib/thimsy -Wl,-rpath,/usr/lib/thimsy -Wl,--push-state,--no-as-needed -lthimsy-plane -Wl,--pop-state"

# RetroArch answers a stdin GET_STATUS on its stdout ("GET_STATUS PLAYING
# <system>,<content>,crc32=<hex>" or "GET_STATUS PAUSED ..."), which thimsy-stage
# reads (CU-STAGE-CORE-3). Read from command.c at v1.22.2; held here so a
# version bump that changes it stops the build.
define RETROARCH_CHECK_STDIN_REPLY
	grep -q 'stdin_command_reply' $(@D)/command.c && \
		grep -q '"GET_STATUS "' $(@D)/command.c || { \
		echo "retroarch: command.c no longer answers GET_STATUS on stdout (CU-RA-PATCH-4)"; exit 1; }
endef
RETROARCH_POST_PATCH_HOOKS += RETROARCH_CHECK_STDIN_REPLY

define RETROARCH_CONFIGURE_CMDS
	cd $(@D) && $(TARGET_CONFIGURE_OPTS) \
		CROSS_COMPILE="$(TARGET_CROSS)" \
		PKG_CONF_PATH="$(PKG_CONFIG_HOST_BINARY)" \
		./configure $(RETROARCH_CONF_OPTS)
endef

# The stage drives RetroArch on stdin (QUIT, PAUSE_TOGGLE, GET_STATUS); a build
# without the stdin interface would leave every close to SIGTERM and lose the
# player's own pause, so it fails here instead.
define RETROARCH_CHECK_CONFIG
	grep -Eq '^HAVE_STDIN_CMD[[:space:]]*=[[:space:]]*1' $(@D)/config.mk || { \
		echo "retroarch: configure left HAVE_STDIN_CMD off (CU-RA-PATCH-4)"; exit 1; }
	grep -Eq '^HAVE_COMMAND[[:space:]]*=[[:space:]]*1' $(@D)/config.mk || { \
		echo "retroarch: configure left HAVE_COMMAND off (CU-RA-PATCH-4)"; exit 1; }
endef
RETROARCH_POST_CONFIGURE_HOOKS += RETROARCH_CHECK_CONFIG

ifeq ($(BR2_PACKAGE_RETROARCH_SLANG),y)
define RETROARCH_CHECK_SLANG_CONFIG
	for v in OPENGL_CORE SLANG GLSLANG BUILTINGLSLANG SPIRV_CROSS; do \
		grep -Eq "^HAVE_$$v[[:space:]]*=[[:space:]]*1" $(@D)/config.mk || { \
			echo "retroarch: configure left HAVE_$$v off (CU-RA-PATCH-6)"; exit 1; }; \
	done
endef
RETROARCH_POST_CONFIGURE_HOOKS += RETROARCH_CHECK_SLANG_CONFIG
endif

define RETROARCH_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) $(RETROARCH_MAKE_OPTS)
endef

# The hook's interposers win only ahead of libdrm, libgbm and libEGL in the
# program's DT_NEEDED list (patch 0001): checked on the built binary.
define RETROARCH_CHECK_HOOK_FIRST
	$(TARGET_READELF) -d $(@D)/retroarch | \
		sed -n 's/.*(NEEDED).*\[\(.*\)\].*/\1/p' >$(@D)/thimsy-needed.txt
	hook=$$(grep -n -x 'libthimsy-plane.so' $(@D)/thimsy-needed.txt | cut -d: -f1 | head -n 1); \
	first=$$(grep -n -E '^lib(drm|gbm|EGL)\.so' $(@D)/thimsy-needed.txt | cut -d: -f1 | head -n 1); \
	test -n "$$hook" && test -n "$$first" && test "$$hook" -lt "$$first" || { \
		echo "retroarch: libthimsy-plane.so is not ahead of libdrm, libgbm and libEGL (CU-RA-PATCH-1):"; \
		cat $(@D)/thimsy-needed.txt; exit 1; }
endef
RETROARCH_POST_BUILD_HOOKS += RETROARCH_CHECK_HOOK_FIRST

# $(1): a shader set's archive in the download folder; $(2): its folder under
# the shader folder (shaders_glsl, shaders_slang, as RetroArch's own downloads
# name them). The repositories' build files are left out.
define RETROARCH_INSTALL_SHADER_SET
	rm -rf $(@D)/thimsy-$(2) $(RETROARCH_SHADER_DIR)/$(2)
	mkdir -p $(@D)/thimsy-$(2) $(RETROARCH_SHADER_DIR)/$(2)
	$(call suitable-extractor,$(1)) $(RETROARCH_DL_DIR)/$(1) | \
		$(TAR) --strip-components=1 -C $(@D)/thimsy-$(2) $(TAR_OPTIONS) -
	rm -rf $(@D)/thimsy-$(2)/.git* $(@D)/thimsy-$(2)/.github \
		$(@D)/thimsy-$(2)/Makefile $(@D)/thimsy-$(2)/configure
	cp -dR --no-preserve=ownership $(@D)/thimsy-$(2)/. $(RETROARCH_SHADER_DIR)/$(2)/
endef

# Thimsy's presets (CU-RA-PATCH-7): thimsy_4_3_cropped and thimsy_8_7_cropped,
# the names multi_device_plan.md question 20 gives, as GLSL ports in
# shaders_glsl, and in shaders_slang as .slangp with the build-47 names kept
# as aliases (rg_cube_*.slangp, and the shader file both name).
define RETROARCH_INSTALL_THIMSY_PRESETS
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "retroarch: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the presets tarball"; exit 1; }
	rm -rf $(@D)/thimsy-presets
	mkdir -p $(@D)/thimsy-presets
	$(TAR) -xzf $(RETROARCH_PRESETS_TARBALL) -C $(@D)/thimsy-presets --strip-components=1
	for f in thimsy_4_3_cropped.glsl thimsy_4_3_cropped.glslp \
		thimsy_8_7_cropped.glsl thimsy_8_7_cropped.glslp; do \
		$(INSTALL) -D -m 0644 $(@D)/thimsy-presets/$$f $(RETROARCH_SHADER_DIR)/shaders_glsl/$$f || exit 1; \
	done
endef

# Thimsy's shaders for the emulators in their own folder, thimsy/, under each
# shader set (as GammaShader/thimsy on Android), so RetroArch's shader menu lists
# them and the provisioning rules name one fixed path:
# /usr/share/retroarch/shaders/shaders_glsl/thimsy/sharp-bilinear-simple.glslp.
define RETROARCH_INSTALL_THIMSY_SHADERS
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "retroarch: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the emulator shaders tarball"; exit 1; }
	rm -rf $(@D)/thimsy-shaders
	mkdir -p $(@D)/thimsy-shaders
	$(TAR) -xzf $(RETROARCH_SHADERS_TARBALL) -C $(@D)/thimsy-shaders --strip-components=1
	$(INSTALL) -D -m 0644 $(@D)/thimsy-shaders/sharp-bilinear-simple.glslp \
		$(RETROARCH_SHADER_DIR)/shaders_glsl/thimsy/sharp-bilinear-simple.glslp
	$(INSTALL) -D -m 0644 $(@D)/thimsy-shaders/shaders/sharp-bilinear-simple.glsl \
		$(RETROARCH_SHADER_DIR)/shaders_glsl/thimsy/shaders/sharp-bilinear-simple.glsl
	$(INSTALL) -D -m 0644 $(@D)/thimsy-shaders/thimsy-border.glslp \
		$(RETROARCH_SHADER_DIR)/shaders_glsl/thimsy/thimsy-border.glslp
	$(INSTALL) -D -m 0644 $(@D)/thimsy-shaders/shaders/thimsy-border.glsl \
		$(RETROARCH_SHADER_DIR)/shaders_glsl/thimsy/shaders/thimsy-border.glsl
endef

ifeq ($(BR2_PACKAGE_RETROARCH_SLANG),y)
define RETROARCH_INSTALL_THIMSY_SLANG_SHADERS
	$(INSTALL) -D -m 0644 $(@D)/thimsy-shaders/sharp-bilinear-simple.slangp \
		$(RETROARCH_SHADER_DIR)/shaders_slang/thimsy/sharp-bilinear-simple.slangp
	$(INSTALL) -D -m 0644 $(@D)/thimsy-shaders/shaders/sharp-bilinear-simple.slang \
		$(RETROARCH_SHADER_DIR)/shaders_slang/thimsy/shaders/sharp-bilinear-simple.slang
	$(INSTALL) -D -m 0644 $(@D)/thimsy-shaders/thimsy-border.slangp \
		$(RETROARCH_SHADER_DIR)/shaders_slang/thimsy/thimsy-border.slangp
	$(INSTALL) -D -m 0644 $(@D)/thimsy-shaders/shaders/thimsy-border.slang \
		$(RETROARCH_SHADER_DIR)/shaders_slang/thimsy/shaders/thimsy-border.slang
endef
endif

ifeq ($(BR2_PACKAGE_RETROARCH_SLANG),y)
define RETROARCH_INSTALL_THIMSY_SLANG_PRESETS
	for f in thimsy_4_3_cropped.slangp thimsy_8_7_cropped.slangp \
		rg_cube_4_3_cropped.slangp rg_cube_8_7_cropped.slangp \
		rg_cube_4_3_cropped.slang rg_cube_8_7_cropped.slang; do \
		$(INSTALL) -D -m 0644 $(@D)/thimsy-presets/$$f $(RETROARCH_SHADER_DIR)/shaders_slang/$$f || exit 1; \
	done
endef
endif

define RETROARCH_INSTALL_TARGET_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) $(RETROARCH_MAKE_OPTS) DESTDIR=$(TARGET_DIR) install
	mkdir -p $(@D)/core-info $(TARGET_DIR)/usr/share/libretro/info
	$(call suitable-extractor,$(RETROARCH_CORE_INFO)) $(RETROARCH_DL_DIR)/$(RETROARCH_CORE_INFO) | \
		$(TAR) --strip-components=1 -C $(@D)/core-info $(TAR_OPTIONS) -
	for c in $(sort $(LIBRETRO_CORE_NAMES)); do \
		test -f $(@D)/core-info/$${c}_libretro.info || { \
			echo "retroarch: no core info for $$c in $(RETROARCH_CORE_INFO)"; exit 1; }; \
		$(INSTALL) -m 0644 $(@D)/core-info/$${c}_libretro.info \
			$(TARGET_DIR)/usr/share/libretro/info/; \
	done
	$(call RETROARCH_INSTALL_SHADER_SET,$(RETROARCH_GLSL_SHADERS),shaders_glsl)
	$(if $(BR2_PACKAGE_RETROARCH_SLANG),$(call RETROARCH_INSTALL_SHADER_SET,$(RETROARCH_SLANG_SHADERS),shaders_slang))
	$(RETROARCH_INSTALL_THIMSY_PRESETS)
	$(RETROARCH_INSTALL_THIMSY_SLANG_PRESETS)
	# Quick Resume (parity-07): Cap::QuickResume's marker, with RetroArch, so an image without
	# RetroArch never primes or resumes (nano/platform/linux/Capabilities.cpp).
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/quick-resume
	$(RETROARCH_INSTALL_THIMSY_SHADERS)
	$(RETROARCH_INSTALL_THIMSY_SLANG_SHADERS)
	# The first settings file, which S00base copies where there is none (CU-FIRST-IMAGE-3).
	$(INSTALL) -D -m 0644 $(RETROARCH_PKGDIR)/retroarch-default.cfg \
		$(TARGET_DIR)/usr/share/thimsy/retroarch.cfg
endef

# RetroArch's icon in Nano's Applications list (CU-APP-ICONS, CU-ARCD-RA-MENU). Not one of media/icons:
# those are under a licence for non-commercial use.
define RETROARCH_INSTALL_APP_ICON
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py \
		$(@D)/media/ico_src/icon256.png \
		$(TARGET_DIR)/usr/share/thimsy/app-icons/retroarch.png
endef
RETROARCH_POST_INSTALL_TARGET_HOOKS += RETROARCH_INSTALL_APP_ICON

$(eval $(generic-package))
