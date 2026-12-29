################################################################################
#
# flycast
#
################################################################################

# Flycast's SDL2 standalone at the Android app's version: mods/10-update-emulators.sh
# ships Flycast 2.7 (CU-CORES, Q-14). Pinned to the v2.7 tag's commit
# (read 2026-12-20), not the movable tag. Android starts the Flycast app for
# Dreamcast; Linux had only the libretro core (libretro-flycast), which stays
# the light default (OA-67). A git site, because GitHub's release tarballs
# leave out Flycast's submodules (glslang, libchdr, libzip and the rest).
FLYCAST_VERSION = 5aa091fde632fb332c8d8c34e280d62dc951954c
# The tag of that commit, which Flycast calls itself by (FLYCAST_SET_VERSION).
FLYCAST_GIT_TAG = v2.7
FLYCAST_SITE = https://github.com/flyinghead/flycast.git
FLYCAST_SITE_METHOD = git
FLYCAST_GIT_SUBMODULES = YES
FLYCAST_LICENSE = GPL-2.0
FLYCAST_LICENSE_FILES = LICENSE
# SDL is found by find_package(SDL2) with USE_HOST_SDL (off by default on
# Linux, where Flycast would build its own SDL copy): Thimsy's SDL2, or
# sdl2-compat on Thimsy's SDL3 (thimsy-sdl2's choice, SDL-PATCH, I43).
# Its SDL build does not configure without libcurl (its CMakeLists.txt).
FLYCAST_DEPENDENCIES = host-pkgconf host-python3 thimsy-sdl2 libegl libgles zlib alsa-lib libcurl
# The option names are Flycast 2.7's CMakeLists.txt (read 2026-12-08): the
# standalone (LIBRETRO off), OpenGL ES 3 (USE_GLES), no Vulkan on Mali
# (decision D11), the host SDL, the bundled libzip and libchdr, ALSA only (no
# PulseAudio, libao or OSS), no OpenMP, breakpad, Lua or Discord.
# FreeType's copy refuses a build in the source folder; the parts are linked in
# (Buildroot turns BUILD_SHARED_LIBS on).
FLYCAST_SUPPORTS_IN_SOURCE_BUILD = NO
FLYCAST_CONF_OPTS = \
	-DBUILD_SHARED_LIBS=OFF \
	-DCMAKE_BUILD_TYPE=Release \
	-DLIBRETRO=OFF \
	-DUSE_GLES=ON \
	-DUSE_GLES2=OFF \
	-DUSE_OPENGL=ON \
	-DUSE_VULKAN=OFF \
	-DUSE_HOST_SDL=ON \
	-DUSE_HOST_LIBZIP=OFF \
	-DUSE_HOST_LIBCHDR=OFF \
	-DUSE_HOST_GLSLANG=OFF \
	-DUSE_OPENMP=OFF \
	-DUSE_ALSA=ON \
	-DUSE_PULSEAUDIO=OFF \
	-DUSE_LIBAO=OFF \
	-DUSE_OSS=OFF \
	-DUSE_BREAKPAD=OFF \
	-DUSE_LUA=OFF \
	-DUSE_DISCORD=OFF \
	-DUSE_LIBCDIO=OFF \
	-DENABLE_CTEST=OFF

# Flycast takes its version from git, and the tarball has no .git: it called
# itself v0.0.0-0-g000000000 on its About screen and to RetroAchievements
# ("Flycast/0.0.0-0-g000000000"). Its CMake writes core/version.h at every
# configure, so the names it falls back to are changed there (CU-IMAGE-APPS-4).
define FLYCAST_SET_VERSION
	hash=$$(echo $(FLYCAST_VERSION) | cut -c1-9); \
	$(SED) 's/"v0\.0\.0-0-g000000000"/"$(FLYCAST_GIT_TAG)"/' \
		-e "s/\"000000000\"/\"$$hash\"/" $(@D)/CMakeLists.txt
endef
FLYCAST_POST_PATCH_HOOKS += FLYCAST_SET_VERSION

define FLYCAST_CHECK_VERSION
	grep -Eq '^#define GIT_VERSION[[:space:]]+"$(FLYCAST_GIT_TAG)"$$' $(@D)/core/version.h || { \
		echo "flycast: core/version.h does not say $(FLYCAST_GIT_TAG) (CU-IMAGE-APPS-4)"; exit 1; }
endef
FLYCAST_POST_CONFIGURE_HOOKS += FLYCAST_CHECK_VERSION

# Flycast installs its program to CMAKE_INSTALL_BINDIR (install(TARGETS ...)):
# /usr/bin/flycast, mods/emulators/flycast.json's argv[0]. Its settings and
# data follow XDG under the game's HOME (/storage): emu.cfg in
# /storage/.config/flycast, the BIOS, VMUs and states in
# /storage/.local/share/flycast itself (core/linux-dist/main.cpp; no data/
# folder, which is Android's). Nano makes that a link to the card's
# emulator_config/flycast/data (CU-CARD-FILES).

# Flycast's keyboard defaults (Flycast 2.7's KeyboardInputMapping, SDL
# scancodes) with the universal hotkeys' F2, F4 and F6 bound to quick save,
# load state and fast forward (F6 in Space's place: Flycast keeps one key per
# action), as mods/hotkeys/flycast.json binds them on Android (W40-D2c, DECISIONS.md CU-W40-D2-5). Flycast reads mappings/ from
# its user folder first, then /etc/flycast/, so this is the mapping until the
# user saves one of their own; Nano adds the three binds to that one
# (mods/hotkeys/linux/flycast.json).
define FLYCAST_INSTALL_KEYBOARD_MAPPING
	$(INSTALL) -D -m 0644 $(FLYCAST_PKGDIR)/SDL_Keyboard.cfg \
		$(TARGET_DIR)/etc/flycast/mappings/SDL_Keyboard.cfg
endef
FLYCAST_POST_INSTALL_TARGET_HOOKS += FLYCAST_INSTALL_KEYBOARD_MAPPING

# Flycast's own icon for Nano's Applications list (mods/emulators/flycast.json's
# icon; CU-APP-ICONS).
define FLYCAST_INSTALL_APP_ICON
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py \
		$(@D)/shell/linux/flycast.png \
		$(TARGET_DIR)/usr/share/thimsy/app-icons/flycast.png
endef
FLYCAST_POST_INSTALL_TARGET_HOOKS += FLYCAST_INSTALL_APP_ICON

$(eval $(cmake-package))
