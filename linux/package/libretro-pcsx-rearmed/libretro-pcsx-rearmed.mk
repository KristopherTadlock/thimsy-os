################################################################################
#
# libretro-pcsx-rearmed
#
################################################################################

# The pcsx_rearmed core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.
# The arm64 dynarec is picked from the cross compiler's target (plan 6.2);
# lightrec, libchdr and others are git submodules.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_PCSX_REARMED_VERSION = 921faa093e588c892d702b96419af2196f3d08dc
LIBRETRO_PCSX_REARMED_SITE = https://github.com/libretro/pcsx_rearmed.git
LIBRETRO_PCSX_REARMED_SITE_METHOD = git
LIBRETRO_PCSX_REARMED_GIT_SUBMODULES = YES
LIBRETRO_PCSX_REARMED_LICENSE = GPL-2.0
LIBRETRO_PCSX_REARMED_LICENSE_FILES = COPYING
LIBRETRO_PCSX_REARMED_MAKEFILE = Makefile.libretro

$(eval $(libretro-core-package))
