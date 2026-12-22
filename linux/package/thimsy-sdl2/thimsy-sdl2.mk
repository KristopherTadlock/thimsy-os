################################################################################
#
# thimsy-sdl2
#
################################################################################

# Thimsy's libSDL2-2.0.so.0 (SDL-PATCH; docs/linux/overlay.md 3.3, 10;
# DECISIONS.md CU-SDL-PATCH). Two implementations, one chosen in Config.in
# (decision I43's swap, CU-SDL-PATCH-2):
# - SDL 2.32.10 patched by linux/gpl/patches/sdl2/2.32.10/ (zlib, like SDL), the
#   same changes as Thimsy's SDL3: the plane hook linked in and reached, the
#   rotation contract, THIMSY_OUTPUT, the audio under the gate;
# - sdl2-compat 2.32.74 on Thimsy's SDL3, which carries those changes itself.
# The patches are applied here from a version folder, so Buildroot's own sdl2
# (another recipe, never selected with this one) never reads them.
#
# The tarballs' sha256 are GitHub's asset digests, in a hash file per version
# (2.32.10/ and 2.32.74/thimsy-sdl2.hash, DECISIONS.md CU-W40-A4-2).

# Buildroot's SDL2 installs the same libSDL2. Config.in cannot refuse it: a
# "depends on !BR2_PACKAGE_SDL2" there closes a loop through ffplay, FFmpeg,
# Kodi, Python and thimsy-portmaster, which Kconfig reports as a recursive
# dependency (DECISIONS.md CU-SEEDLESS-PIN-4).
ifeq ($(BR2_PACKAGE_THIMSY_SDL2)$(BR2_PACKAGE_SDL2),yy)
$(error thimsy-sdl2 and Buildroot's sdl2 install the same libSDL2: turn BR2_PACKAGE_SDL2 off)
endif

ifeq ($(BR2_PACKAGE_THIMSY_SDL2_COMPAT),y)
THIMSY_SDL2_VERSION = 2.32.74
THIMSY_SDL2_SOURCE = sdl2-compat-$(THIMSY_SDL2_VERSION).tar.gz
THIMSY_SDL2_SITE = https://github.com/libsdl-org/sdl2-compat/releases/download/release-$(THIMSY_SDL2_VERSION)
else
THIMSY_SDL2_VERSION = 2.32.10
THIMSY_SDL2_SOURCE = SDL2-$(THIMSY_SDL2_VERSION).tar.gz
THIMSY_SDL2_SITE = https://github.com/libsdl-org/SDL/releases/download/release-$(THIMSY_SDL2_VERSION)
endif
THIMSY_SDL2_LICENSE = Zlib
THIMSY_SDL2_LICENSE_FILES = LICENSE.txt
THIMSY_SDL2_CPE_ID_VENDOR = libsdl
THIMSY_SDL2_CPE_ID_PRODUCT = simple_directmedia_layer
THIMSY_SDL2_INSTALL_STAGING = YES
# SDL 2's CMakeLists.txt stops an in-tree build, which is Buildroot's default.
THIMSY_SDL2_SUPPORTS_IN_SOURCE_BUILD = NO

ifeq ($(BR2_PACKAGE_THIMSY_SDL2_COMPAT),y)

# sdl2-compat finds SDL3's headers in staging and loads libSDL3.so.0 at run
# time; Thimsy's SDL3 brings the hook and the rotation. Option names from
# sdl2-compat's CMakeLists.txt at the tag.
THIMSY_SDL2_DEPENDENCIES = host-pkgconf thimsy-sdl3
THIMSY_SDL2_SDL_OPTS = \
	-DSDL2COMPAT_TESTS=OFF \
	-DSDL2COMPAT_INSTALL=ON \
	-DSDL2COMPAT_INSTALL_TESTS=OFF \
	-DSDL2COMPAT_STATIC=OFF \
	-DSDL2COMPAT_X11=OFF
THIMSY_SDL2_CONF_OPTS = $(THIMSY_SDL2_SDL_OPTS)
# The armhf copy dlopens the armhf libSDL3.so.0 beside it.
THIMSY_SDL2_ARMHF_LDFLAGS = -Wl,-rpath,/usr/lib32

else

THIMSY_SDL2_DEPENDENCIES = host-pkgconf libdrm libegl libgles libgbm libthimsy-plane \
	$(if $(BR2_PACKAGE_ALSA_LIB),alsa-lib) \
	$(if $(BR2_PACKAGE_HAS_LIBUDEV),libudev)

THIMSY_SDL2_PATCH_DIR = $(BR2_EXTERNAL_THIMSY_PATH)/gpl/patches/sdl2/$(THIMSY_SDL2_VERSION)
define THIMSY_SDL2_APPLY_THIMSY_PATCHES
	$(APPLY_PATCHES) $(@D) $(THIMSY_SDL2_PATCH_DIR) \*.patch
endef
THIMSY_SDL2_POST_PATCH_HOOKS += THIMSY_SDL2_APPLY_THIMSY_PATCHES

# As thimsy-sdl3: SDL_THIMSY turns the patches on, the hook stays a DT_NEEDED
# entry, KMSDRM is loaded dynamically, OpenGL ES only (desktop GL would let
# SDL_Renderer pick the unturned OpenGL renderer), no X11, Wayland or HIDAPI,
# ALSA for sound. Vulkan for a program that makes its own surface
# (SDL_Vulkan_LoadLibrary, SDL_Vulkan_CreateSurface on KMSDRM through
# VK_KHR_display: Joey64's parallel-RDP, D11's amendment CU-JOEY64-LINUX-9).
# SDL 2 has no Vulkan SDL_Renderer, so SDL_Renderer still picks only the GLES
# one the patches turn, and SDL opens the loader at run time: no DT_NEEDED.
# SDL_RPATH off, as Buildroot's own sdl2: on, SDL's pkg-config file tells every
# program linked to SDL to look in the build's staging folder at run time.
THIMSY_SDL2_THIMSY_CFLAGS = -DSDL_THIMSY=1
THIMSY_SDL2_THIMSY_LDFLAGS = -Wl,--push-state,--no-as-needed -lthimsy-plane -Wl,--pop-state
THIMSY_SDL2_SDL_OPTS = \
	-DSDL_SHARED=ON \
	-DSDL_STATIC=OFF \
	-DSDL_TEST=OFF \
	-DSDL_TESTS=OFF \
	-DSDL_INSTALL_TESTS=OFF \
	-DSDL_KMSDRM=ON \
	-DSDL_KMSDRM_SHARED=ON \
	-DSDL_OPENGLES=ON \
	-DSDL_OPENGL=OFF \
	-DSDL_VULKAN=ON \
	-DSDL_X11=OFF \
	-DSDL_WAYLAND=OFF \
	-DSDL_DIRECTFB=OFF \
	-DSDL_RPI=OFF \
	-DSDL_VIVANTE=OFF \
	-DSDL_HIDAPI=OFF \
	-DSDL_DBUS=OFF \
	-DSDL_IBUS=OFF \
	-DSDL_PULSEAUDIO=OFF \
	-DSDL_PIPEWIRE=OFF \
	-DSDL_JACK=OFF \
	-DSDL_SNDIO=OFF \
	-DSDL_OSS=OFF \
	-DSDL_ALSA=$(if $(BR2_PACKAGE_ALSA_LIB),ON,OFF) \
	-DSDL_RPATH=OFF \
	-DSDL_LIBUDEV=$(if $(BR2_PACKAGE_HAS_LIBUDEV),ON,OFF)
THIMSY_SDL2_CONF_OPTS = \
	-DCMAKE_C_FLAGS="$(TARGET_CFLAGS) $(THIMSY_SDL2_THIMSY_CFLAGS)" \
	-DCMAKE_SHARED_LINKER_FLAGS="$(TARGET_LDFLAGS) -L$(STAGING_DIR)/usr/lib/thimsy $(THIMSY_SDL2_THIMSY_LDFLAGS) -Wl,-rpath,/usr/lib/thimsy" \
	$(THIMSY_SDL2_SDL_OPTS)
THIMSY_SDL2_ARMHF_LDFLAGS = -L$(LIBTHIMSY_PLANE_DIR)/build-armhf/rel $(THIMSY_SDL2_THIMSY_LDFLAGS) -Wl,-rpath,/usr/lib32/thimsy

endif

# The armhf copy for 32-bit ports' LD_PRELOAD (overlay.md 3.3, 4.2; session.md's
# "sdl: preload" with "abi: armhf"): /usr/lib32/libSDL2-2.0.so.0, the chosen
# implementation built again for armhf with the cross compiler and sysroot
# libthimsy-plane's armhf copy uses. Off in every image until the image carries
# a 32-bit userland (TODO.md).
ifeq ($(BR2_PACKAGE_THIMSY_SDL2_ARMHF),y)
THIMSY_SDL2_ARMHF_CROSS = $(LIBTHIMSY_PLANE_ARMHF_CROSS)
THIMSY_SDL2_ARMHF_SYSROOT = $(LIBTHIMSY_PLANE_ARMHF_SYSROOT)
THIMSY_SDL2_ARMHF_BUILD = $(@D)/build-armhf
THIMSY_SDL2_ARMHF_PKG_ENV = \
	PKG_CONFIG_SYSROOT_DIR=$(THIMSY_SDL2_ARMHF_SYSROOT) \
	PKG_CONFIG_LIBDIR=$(THIMSY_SDL2_ARMHF_SYSROOT)/usr/lib/pkgconfig:$(THIMSY_SDL2_ARMHF_SYSROOT)/usr/share/pkgconfig:$(THIMSY_SDL2_ARMHF_SYSROOT)/usr/lib/arm-linux-gnueabihf/pkgconfig
# sdl2-compat's armhf build needs SDL3's headers, which are the same for both
# ABIs: staging's.
THIMSY_SDL2_ARMHF_EXTRA = $(if $(BR2_PACKAGE_THIMSY_SDL2_COMPAT),-DSDL3_INCLUDE_DIRS=$(STAGING_DIR)/usr/include)
THIMSY_SDL2_ARMHF_CFLAGS = -O2 $(if $(BR2_PACKAGE_THIMSY_SDL2_REAL),$(THIMSY_SDL2_THIMSY_CFLAGS))
define THIMSY_SDL2_BUILD_ARMHF
	mkdir -p $(THIMSY_SDL2_ARMHF_BUILD)
	printf '%s\n' \
		'set(CMAKE_SYSTEM_NAME Linux)' \
		'set(CMAKE_SYSTEM_PROCESSOR arm)' \
		'set(CMAKE_C_COMPILER $(THIMSY_SDL2_ARMHF_CROSS)gcc)' \
		'set(CMAKE_SYSROOT $(THIMSY_SDL2_ARMHF_SYSROOT))' \
		'set(CMAKE_FIND_ROOT_PATH $(THIMSY_SDL2_ARMHF_SYSROOT))' \
		'set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)' \
		'set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)' \
		'set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)' \
		'set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)' \
		> $(THIMSY_SDL2_ARMHF_BUILD)/armhf.cmake
	cd $(THIMSY_SDL2_ARMHF_BUILD) && env $(THIMSY_SDL2_ARMHF_PKG_ENV) $(BR2_CMAKE) $(@D) \
		-DCMAKE_TOOLCHAIN_FILE=$(THIMSY_SDL2_ARMHF_BUILD)/armhf.cmake \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_INSTALL_PREFIX=/usr \
		-DPKG_CONFIG_EXECUTABLE=$(HOST_DIR)/bin/pkgconf \
		-DCMAKE_C_FLAGS="$(THIMSY_SDL2_ARMHF_CFLAGS)" \
		-DCMAKE_SHARED_LINKER_FLAGS="$(THIMSY_SDL2_ARMHF_LDFLAGS)" \
		$(THIMSY_SDL2_ARMHF_EXTRA) \
		$(THIMSY_SDL2_SDL_OPTS)
	$(BR2_CMAKE) --build $(THIMSY_SDL2_ARMHF_BUILD) -j$(PARALLEL_JOBS)
endef
THIMSY_SDL2_POST_BUILD_HOOKS += THIMSY_SDL2_BUILD_ARMHF

define THIMSY_SDL2_INSTALL_ARMHF
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/lib32
	cp -a $(THIMSY_SDL2_ARMHF_BUILD)/libSDL2-2.0.so* $(TARGET_DIR)/usr/lib32/
	$(THIMSY_SDL2_ARMHF_CROSS)strip --strip-unneeded $(TARGET_DIR)/usr/lib32/libSDL2-2.0.so.0.*
endef
THIMSY_SDL2_POST_INSTALL_TARGET_HOOKS += THIMSY_SDL2_INSTALL_ARMHF
THIMSY_SDL2_BIN_ARCH_EXCLUDE = /usr/lib32/libSDL2-2.0.so
endif

$(eval $(cmake-package))
