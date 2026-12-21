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

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_DOUBLECHERRYGB_VERSION = a2a90f3486ce9b0d0fcc56f131405285a53cd758
LIBRETRO_DOUBLECHERRYGB_SITE = https://github.com/TimOelrichs/doublecherryGB-libretro.git
LIBRETRO_DOUBLECHERRYGB_SITE_METHOD = git
LIBRETRO_DOUBLECHERRYGB_GIT_SUBMODULES = YES
LIBRETRO_DOUBLECHERRYGB_LICENSE = AGPL-3.0
LIBRETRO_DOUBLECHERRYGB_LICENSE_FILES = LICENSE
LIBRETRO_DOUBLECHERRYGB_CORE = DoubleCherryGB

# The lower-case names its definition uses (mods/emulators/doublecherrygb.json:
# core "doublecherrygb", core_file "{core}_libretro.so") and NanoEmuDefs'
# info lookup (<core>_libretro.info): links to the files with the capitals, so
# both names resolve (CU-CORES-13). retroarch.mk installs the info file; the
# link may be made before it.
define LIBRETRO_DOUBLECHERRYGB_LOWER_CASE_LINKS
	ln -sf DoubleCherryGB_libretro.so $(TARGET_DIR)$(LIBRETRO_INSTALL_DIR)/doublecherrygb_libretro.so
	mkdir -p $(TARGET_DIR)/usr/share/libretro/info
	ln -sf DoubleCherryGB_libretro.info $(TARGET_DIR)/usr/share/libretro/info/doublecherrygb_libretro.info
endef
LIBRETRO_DOUBLECHERRYGB_POST_INSTALL_TARGET_HOOKS += LIBRETRO_DOUBLECHERRYGB_LOWER_CASE_LINKS

$(eval $(libretro-core-package))
