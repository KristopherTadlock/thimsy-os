################################################################################
#
# thimsy-sdl2-image
#
################################################################################

# SDL2_image 2.8.12 against Thimsy's SDL2 (W40-D10, CU-W40-D10-5): PortMaster's
# GUI loads it through pySDL2 (pylibs/pySDL2gui.py imports sdl2.sdlttf,
# sdl2.sdlimage and sdl2.sdlmixer). Buildroot's own recipe depends on its sdl2, which never goes
# into an image with thimsy-sdl2, so Thimsy builds it here. The CMake option
# names are the tag's CMakeLists.txt (read 2026-12-12).
THIMSY_SDL2_IMAGE_VERSION = 2.8.12
THIMSY_SDL2_IMAGE_SOURCE = SDL2_image-$(THIMSY_SDL2_IMAGE_VERSION).tar.gz
THIMSY_SDL2_IMAGE_SITE = https://github.com/libsdl-org/SDL_image/releases/download/release-$(THIMSY_SDL2_IMAGE_VERSION)
THIMSY_SDL2_IMAGE_LICENSE = Zlib
THIMSY_SDL2_IMAGE_LICENSE_FILES = LICENSE.txt
THIMSY_SDL2_IMAGE_INSTALL_STAGING = YES
# Its CMakeLists.txt refuses to configure in its own source folder.
THIMSY_SDL2_IMAGE_SUPPORTS_IN_SOURCE_BUILD = NO
THIMSY_SDL2_IMAGE_DEPENDENCIES = host-pkgconf thimsy-sdl2
THIMSY_SDL2_IMAGE_CONF_OPTS = \
	-DSDL2IMAGE_VENDORED=OFF \
	-DSDL2IMAGE_INSTALL=ON \
	-DSDL2IMAGE_SAMPLES=OFF \
	-DSDL2IMAGE_TESTS=OFF \
	-DSDL2IMAGE_BACKEND_STB=ON \
	-DSDL2IMAGE_AVIF=OFF \
	-DSDL2IMAGE_JXL=OFF \
	-DSDL2IMAGE_TIF=OFF \
	-DSDL2IMAGE_WEBP=OFF

$(eval $(cmake-package))
