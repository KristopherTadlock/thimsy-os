################################################################################
#
# libretro-doublecherrygb
#
################################################################################

# The DoubleCherryGB core (CU-CORES, Q-20), built by package/libretro/libretro.mk:
# Game Boy and Game Boy Color with link cable play over RetroArch netplay, up to
# 16 players, as Android ships it beside sameboy. Its library name keeps the
# capitals the libretro buildbot uses (DoubleCherryGB_libretro.so, and
# DoubleCherryGB_libretro.info in libretro-core-info), so a pick made on
# Android (DoubleCherryGB_libretro_android.so) names the same core here.
# Licence: the repository's LICENSE is the AGPL-3.0 (its core info file says
# GPLv2, tgbdual's); the LICENSE file is what legal-info copies.

# The commit of mods/retroarch-cores.src.lock (decision I10): pending until
# scripts/core_sources.py has read the Android build's core from the build
# cache. tools/lint_packages.py reports it as pending until then, and checks
# it against the lock afterwards (--sync-cores writes it).
LIBRETRO_DOUBLECHERRYGB_VERSION = TODO
LIBRETRO_DOUBLECHERRYGB_SITE = https://github.com/TimOelrichs/doublecherryGB-libretro.git
LIBRETRO_DOUBLECHERRYGB_SITE_METHOD = git
LIBRETRO_DOUBLECHERRYGB_GIT_SUBMODULES = YES
LIBRETRO_DOUBLECHERRYGB_LICENSE = AGPL-3.0
LIBRETRO_DOUBLECHERRYGB_LICENSE_FILES = LICENSE
LIBRETRO_DOUBLECHERRYGB_CORE = DoubleCherryGB

$(eval $(libretro-core-package))
