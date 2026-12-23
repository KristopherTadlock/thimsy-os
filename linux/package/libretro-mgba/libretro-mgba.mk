################################################################################
#
# libretro-mgba
#
################################################################################

# The mgba core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_MGBA_VERSION = 1cf9aba08f86ce07e855cb255bfc254c56e24cd8
LIBRETRO_MGBA_SITE = $(call github,libretro,mgba,$(LIBRETRO_MGBA_VERSION))
LIBRETRO_MGBA_LICENSE = MPL-2.0
LIBRETRO_MGBA_LICENSE_FILES = LICENSE
# libretro's fork builds with CMake alone since August 2026: its
# Makefile.libretro is gone. These are the options its own CI builds every core
# with, Android's too (.gitlab-ci.yml's CORE_ARGS): the library's sources
# without the desktop programs and their dependencies, and the libretro core.
LIBRETRO_MGBA_CONF_OPTS = \
	-DLIBMGBA_ONLY=ON \
	-DBUILD_LIBRETRO=ON

$(eval $(libretro-cmake-core-package))
