################################################################################
#
# thimsy-sdl3-ttf
#
################################################################################

# SDL3_ttf 3.2.2 against Thimsy's SDL3 (CU-FIRST-IMAGE-10): PPSSPP 2.0 draws
# its text through it and does not configure without it. Buildroot's own recipe
# (the same version) depends on its sdl3, which never goes into an image with
# thimsy-sdl3. FreeType only, as thimsy-sdl2-ttf; the option names are the
# tag's CMakeLists.txt (read 2026-12-22).
THIMSY_SDL3_TTF_VERSION = 3.2.2
THIMSY_SDL3_TTF_SOURCE = SDL3_ttf-$(THIMSY_SDL3_TTF_VERSION).tar.gz
THIMSY_SDL3_TTF_SITE = https://github.com/libsdl-org/SDL_ttf/releases/download/release-$(THIMSY_SDL3_TTF_VERSION)
THIMSY_SDL3_TTF_LICENSE = Zlib
THIMSY_SDL3_TTF_LICENSE_FILES = LICENSE.txt
THIMSY_SDL3_TTF_INSTALL_STAGING = YES
THIMSY_SDL3_TTF_DEPENDENCIES = host-pkgconf thimsy-sdl3 freetype
THIMSY_SDL3_TTF_CONF_OPTS = \
	-DSDLTTF_VENDORED=OFF \
	-DSDLTTF_HARFBUZZ=OFF \
	-DSDLTTF_PLUTOSVG=OFF \
	-DSDLTTF_SAMPLES=OFF \
	-DSDLTTF_INSTALL=ON

$(eval $(cmake-package))
