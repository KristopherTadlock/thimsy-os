################################################################################
#
# thimsy-sdl3
#
################################################################################

# Thimsy's SDL3 (SDL-PATCH; docs/linux/overlay.md 2A.2, 3.3, 10; DECISIONS.md
# CU-SDL-PATCH): SDL 3.4.22 with the KMSDRM video driver and OpenGL ES only,
# patched by linux/gpl/patches/sdl3/3.4.22/ (zlib, like SDL; I9). The patches
# are applied here, not through BR2_GLOBAL_PATCH_DIR's "sdl3/" lookup, because
# this recipe is not Buildroot's sdl3: they sit in a version folder, which
# Buildroot's own sdl3 (another version, if it has one) never reads.
#
# The tarball's sha256 is GitHub's asset digest (thimsy-sdl3.hash).
THIMSY_SDL3_VERSION = 3.4.22
THIMSY_SDL3_SOURCE = SDL3-$(THIMSY_SDL3_VERSION).tar.gz
THIMSY_SDL3_SITE = https://github.com/libsdl-org/SDL/releases/download/release-$(THIMSY_SDL3_VERSION)
THIMSY_SDL3_LICENSE = Zlib
THIMSY_SDL3_LICENSE_FILES = LICENSE.txt
THIMSY_SDL3_CPE_ID_VENDOR = libsdl
THIMSY_SDL3_CPE_ID_PRODUCT = simple_directmedia_layer
THIMSY_SDL3_INSTALL_STAGING = YES
# libthimsy-plane: the hook SDL links (staging's /usr/lib/thimsy/libthimsy-plane.so).
THIMSY_SDL3_DEPENDENCIES = host-pkgconf libdrm libegl libgles libgbm libthimsy-plane \
	$(if $(BR2_PACKAGE_ALSA_LIB),alsa-lib) \
	$(if $(BR2_PACKAGE_HAS_LIBUDEV),libudev)

THIMSY_SDL3_PATCH_DIR = $(BR2_EXTERNAL_THIMSY_PATH)/gpl/patches/sdl3/$(THIMSY_SDL3_VERSION)
define THIMSY_SDL3_APPLY_THIMSY_PATCHES
	$(APPLY_PATCHES) $(@D) $(THIMSY_SDL3_PATCH_DIR) \*.patch
endef
THIMSY_SDL3_POST_PATCH_HOOKS += THIMSY_SDL3_APPLY_THIMSY_PATCHES

# SDL_THIMSY turns the patches on. The hook is linked whether or not SDL calls
# it by name (SDL finds it with dlopen(RTLD_NOLOAD)), so --no-as-needed keeps
# the DT_NEEDED entry; the rpath is where the image has it.
THIMSY_SDL3_THIMSY_CFLAGS = -DSDL_THIMSY=1
THIMSY_SDL3_THIMSY_LDFLAGS = -Wl,--push-state,--no-as-needed -lthimsy-plane -Wl,--pop-state

# KMSDRM only, and dynamically loaded (the hook routing needs SDL's libdrm, GBM
# and EGL to come through SDL_LoadFunction). OpenGL ES only: desktop GL would
# let SDL_Renderer pick its OpenGL renderer, which the patches do not turn.
# Vulkan for a program that asks for a surface itself (SDL_Vulkan_*; Joey64's
# parallel-RDP through sdl2-compat when thimsy-sdl2 is that choice, D11's
# amendment CU-JOEY64-LINUX-9): SDL opens the loader at run time, so nothing
# loads it unless a program asks. No Vulkan renderer and no SDL_GPU, so
# SDL_Renderer still has only its GLES renderer, which the patches turn. No X11, Wayland
# (O7's stage brings those) or HIDAPI (padd owns the pads, SDL_JOYSTICK_HIDAPI=0).
# ALSA is the sound server-free image's audio (dmix). SDL_UNIX_CONSOLE_BUILD:
# SDL 3.4's CMake stops when neither X11 nor Wayland is found unless the build
# says it is for the console (cmake/macros.cmake; found compiling W40-later-
# keyboard, CU-KEYBOARD-9).
# SDL_RPATH off, as Buildroot's own sdl2: on, SDL's pkg-config file tells every
# program linked to SDL to look in the build's staging folder at run time.
THIMSY_SDL3_SDL_OPTS = \
	-DSDL_UNIX_CONSOLE_BUILD=ON \
	-DSDL_SHARED=ON \
	-DSDL_STATIC=OFF \
	-DSDL_TESTS=OFF \
	-DSDL_TEST_LIBRARY=OFF \
	-DSDL_EXAMPLES=OFF \
	-DSDL_INSTALL_TESTS=OFF \
	-DSDL_DEPS_SHARED=ON \
	-DSDL_KMSDRM=ON \
	-DSDL_KMSDRM_SHARED=ON \
	-DSDL_OPENGLES=ON \
	-DSDL_OPENGL=OFF \
	-DSDL_VULKAN=ON \
	-DSDL_RENDER_VULKAN=OFF \
	-DSDL_GPU=OFF \
	-DSDL_RENDER_GPU=OFF \
	-DSDL_X11=OFF \
	-DSDL_WAYLAND=OFF \
	-DSDL_RPI=OFF \
	-DSDL_ROCKCHIP=OFF \
	-DSDL_VIVANTE=OFF \
	-DSDL_HIDAPI=OFF \
	-DSDL_DBUS=OFF \
	-DSDL_IBUS=OFF \
	-DSDL_PULSEAUDIO=OFF \
	-DSDL_PIPEWIRE=OFF \
	-DSDL_JACK=OFF \
	-DSDL_SNDIO=OFF \
	-DSDL_OSS=OFF \
	-DSDL_LIBURING=OFF \
	-DSDL_ALSA=$(if $(BR2_PACKAGE_ALSA_LIB),ON,OFF) \
	-DSDL_RPATH=OFF \
	-DSDL_LIBUDEV=$(if $(BR2_PACKAGE_HAS_LIBUDEV),ON,OFF)
THIMSY_SDL3_CONF_OPTS = \
	-DCMAKE_C_FLAGS="$(TARGET_CFLAGS) $(THIMSY_SDL3_THIMSY_CFLAGS)" \
	-DCMAKE_SHARED_LINKER_FLAGS="$(TARGET_LDFLAGS) -L$(STAGING_DIR)/usr/lib/thimsy $(THIMSY_SDL3_THIMSY_LDFLAGS) -Wl,-rpath,/usr/lib/thimsy" \
	$(THIMSY_SDL3_SDL_OPTS)

# The armhf copy for 32-bit ports (overlay.md 3.3, 4.2): the same source and
# patches, configured for armhf with the cross compiler and sysroot
# libthimsy-plane's armhf copy uses, linked to that copy (/usr/lib32/thimsy).
# Off in every image until the image carries a 32-bit userland (TODO.md).
ifeq ($(BR2_PACKAGE_THIMSY_SDL3_ARMHF),y)
THIMSY_SDL3_ARMHF_CROSS = $(LIBTHIMSY_PLANE_ARMHF_CROSS)
THIMSY_SDL3_ARMHF_SYSROOT = $(LIBTHIMSY_PLANE_ARMHF_SYSROOT)
THIMSY_SDL3_ARMHF_BUILD = $(@D)/build-armhf
# pkg-config pointed at the armhf sysroot, as libthimsy-plane's armhf build does.
# The sysroot also needs alsa-lib and libudev when the image has them (the
# options above follow the image's).
THIMSY_SDL3_ARMHF_PKG_ENV = \
	PKG_CONFIG_SYSROOT_DIR=$(THIMSY_SDL3_ARMHF_SYSROOT) \
	PKG_CONFIG_LIBDIR=$(THIMSY_SDL3_ARMHF_SYSROOT)/usr/lib/pkgconfig:$(THIMSY_SDL3_ARMHF_SYSROOT)/usr/share/pkgconfig:$(THIMSY_SDL3_ARMHF_SYSROOT)/usr/lib/arm-linux-gnueabihf/pkgconfig
define THIMSY_SDL3_BUILD_ARMHF
	mkdir -p $(THIMSY_SDL3_ARMHF_BUILD)
	printf '%s\n' \
		'set(CMAKE_SYSTEM_NAME Linux)' \
		'set(CMAKE_SYSTEM_PROCESSOR arm)' \
		'set(CMAKE_C_COMPILER $(THIMSY_SDL3_ARMHF_CROSS)gcc)' \
		'set(CMAKE_SYSROOT $(THIMSY_SDL3_ARMHF_SYSROOT))' \
		'set(CMAKE_FIND_ROOT_PATH $(THIMSY_SDL3_ARMHF_SYSROOT))' \
		'set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)' \
		'set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)' \
		'set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)' \
		'set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)' \
		> $(THIMSY_SDL3_ARMHF_BUILD)/armhf.cmake
	cd $(THIMSY_SDL3_ARMHF_BUILD) && env $(THIMSY_SDL3_ARMHF_PKG_ENV) $(BR2_CMAKE) $(@D) \
		-DCMAKE_TOOLCHAIN_FILE=$(THIMSY_SDL3_ARMHF_BUILD)/armhf.cmake \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_INSTALL_PREFIX=/usr \
		-DPKG_CONFIG_EXECUTABLE=$(HOST_DIR)/bin/pkgconf \
		-DCMAKE_C_FLAGS="-O2 $(THIMSY_SDL3_THIMSY_CFLAGS)" \
		-DCMAKE_SHARED_LINKER_FLAGS="-L$(LIBTHIMSY_PLANE_DIR)/build-armhf/rel $(THIMSY_SDL3_THIMSY_LDFLAGS) -Wl,-rpath,/usr/lib32/thimsy" \
		$(THIMSY_SDL3_SDL_OPTS)
	$(BR2_CMAKE) --build $(THIMSY_SDL3_ARMHF_BUILD) -j$(PARALLEL_JOBS)
endef
THIMSY_SDL3_POST_BUILD_HOOKS += THIMSY_SDL3_BUILD_ARMHF

define THIMSY_SDL3_INSTALL_ARMHF
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/lib32
	cp -a $(THIMSY_SDL3_ARMHF_BUILD)/libSDL3.so.0* $(TARGET_DIR)/usr/lib32/
	$(THIMSY_SDL3_ARMHF_CROSS)strip --strip-unneeded $(TARGET_DIR)/usr/lib32/libSDL3.so.0.*
endef
THIMSY_SDL3_POST_INSTALL_TARGET_HOOKS += THIMSY_SDL3_INSTALL_ARMHF
THIMSY_SDL3_BIN_ARCH_EXCLUDE = /usr/lib32/libSDL3.so.0
endif

$(eval $(cmake-package))
