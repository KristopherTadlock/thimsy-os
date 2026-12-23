################################################################################
#
# thimsy-sdl2-mixer
#
################################################################################

# SDL2_mixer 2.8.2 against Thimsy's SDL2 (W40-D10, CU-W40-D10-5): PortMaster's
# GUI loads it through pySDL2 (pylibs/pySDL2gui.py imports sdl2.sdlttf,
# sdl2.sdlimage and sdl2.sdlmixer). Buildroot's own recipe depends on its sdl2, which never goes
# into an image with thimsy-sdl2, so Thimsy builds it here. The CMake option
# names are the tag's CMakeLists.txt (read 2026-12-12).
THIMSY_SDL2_MIXER_VERSION = 2.8.2
THIMSY_SDL2_MIXER_SOURCE = SDL2_mixer-$(THIMSY_SDL2_MIXER_VERSION).tar.gz
THIMSY_SDL2_MIXER_SITE = https://github.com/libsdl-org/SDL_mixer/releases/download/release-$(THIMSY_SDL2_MIXER_VERSION)
THIMSY_SDL2_MIXER_LICENSE = Zlib
THIMSY_SDL2_MIXER_LICENSE_FILES = LICENSE.txt
THIMSY_SDL2_MIXER_INSTALL_STAGING = YES
# Its CMakeLists.txt refuses to configure in its own source folder.
THIMSY_SDL2_MIXER_SUPPORTS_IN_SOURCE_BUILD = NO
THIMSY_SDL2_MIXER_DEPENDENCIES = host-pkgconf thimsy-sdl2
THIMSY_SDL2_MIXER_CONF_OPTS = \
	-DSDL2MIXER_VENDORED=OFF \
	-DSDL2MIXER_INSTALL=ON \
	-DSDL2MIXER_SAMPLES=OFF \
	-DSDL2MIXER_CMD=OFF \
	-DSDL2MIXER_FLAC=ON \
	-DSDL2MIXER_FLAC_LIBFLAC=OFF \
	-DSDL2MIXER_FLAC_DRFLAC=ON \
	-DSDL2MIXER_GME=OFF \
	-DSDL2MIXER_MOD=OFF \
	-DSDL2MIXER_MP3=ON \
	-DSDL2MIXER_MP3_MINIMP3=ON \
	-DSDL2MIXER_MP3_MPG123=OFF \
	-DSDL2MIXER_MIDI=OFF \
	-DSDL2MIXER_OPUS=OFF \
	-DSDL2MIXER_VORBIS=STB \
	-DSDL2MIXER_WAVE=ON \
	-DSDL2MIXER_WAVPACK=OFF

$(eval $(cmake-package))
