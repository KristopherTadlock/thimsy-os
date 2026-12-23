################################################################################
#
# libretro-fbneo
#
################################################################################

# The fbneo core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10), read from Android's
# own core: its library_version ends in "GIT20b5525". The arcade tables
# (mods/buttonmap-arcade/fbneo.tsv) are made from the same commit. Upstream
# FinalBurn Neo's commits, which are in this repository too, have no
# src/burner/libretro.
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_FBNEO_VERSION = 20b552525a5f7993d5257f36d55e55f3f09a5dde
LIBRETRO_FBNEO_SITE = $(call github,libretro,FBNeo,$(LIBRETRO_FBNEO_VERSION))
LIBRETRO_FBNEO_LICENSE = FBNeo licence (non-commercial)
LIBRETRO_FBNEO_LICENSE_FILES = src/license.txt
LIBRETRO_FBNEO_DEPENDENCIES = zlib
LIBRETRO_FBNEO_SUBDIR = src/burner/libretro

$(eval $(libretro-core-package))
