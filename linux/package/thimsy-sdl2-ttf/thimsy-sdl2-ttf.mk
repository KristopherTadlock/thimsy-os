################################################################################
#
# thimsy-sdl2-ttf
#
################################################################################

# SDL2_ttf 2.24.0 against Thimsy's SDL2 (W40-D10, CU-W40-D10-5): PortMaster's
# GUI loads it through pySDL2 (pylibs/pySDL2gui.py imports sdl2.sdlttf,
# sdl2.sdlimage and sdl2.sdlmixer). Buildroot's own recipe depends on its sdl2, which never goes
# into an image with thimsy-sdl2, so Thimsy builds it here. The CMake option
# names are the tag's CMakeLists.txt (read 2026-12-12).
THIMSY_SDL2_TTF_VERSION = 2.24.0
THIMSY_SDL2_TTF_SOURCE = SDL2_ttf-$(THIMSY_SDL2_TTF_VERSION).tar.gz
THIMSY_SDL2_TTF_SITE = https://github.com/libsdl-org/SDL_ttf/releases/download/release-$(THIMSY_SDL2_TTF_VERSION)
THIMSY_SDL2_TTF_LICENSE = Zlib
THIMSY_SDL2_TTF_LICENSE_FILES = LICENSE.txt
THIMSY_SDL2_TTF_INSTALL_STAGING = YES
# Its CMakeLists.txt refuses to configure in its own source folder.
THIMSY_SDL2_TTF_SUPPORTS_IN_SOURCE_BUILD = NO
THIMSY_SDL2_TTF_DEPENDENCIES = host-pkgconf thimsy-sdl2 freetype
THIMSY_SDL2_TTF_CONF_OPTS = \
	-DSDL2TTF_VENDORED=OFF \
	-DSDL2TTF_HARFBUZZ=OFF \
	-DSDL2TTF_SAMPLES=OFF \
	-DSDL2TTF_INSTALL=ON

$(eval $(cmake-package))
