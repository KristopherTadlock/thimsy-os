################################################################################
#
# libretro-picodrive
#
################################################################################

# The picodrive core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.
# Its CPU cores and sound chips are git submodules. gpl/patches/libretro-picodrive
# lets its MP3 decoder build with Buildroot's large-file flags.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_PICODRIVE_VERSION = 1890c2932234c9d30f4cd3851d02228baae8f09e
LIBRETRO_PICODRIVE_SITE = https://github.com/libretro/picodrive.git
LIBRETRO_PICODRIVE_SITE_METHOD = git
LIBRETRO_PICODRIVE_GIT_SUBMODULES = YES
LIBRETRO_PICODRIVE_LICENSE = MAME-style licence (non-commercial)
LIBRETRO_PICODRIVE_LICENSE_FILES = COPYING
LIBRETRO_PICODRIVE_MAKEFILE = Makefile.libretro

$(eval $(libretro-core-package))
