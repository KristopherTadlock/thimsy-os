################################################################################
#
# ldacbt
#
################################################################################

# LDAC for bluez-alsa (AUDIO-BT; docs/linux/DECISIONS.md CU-AUDIO-BT): OA-83
# chose SBC, aptX and LDAC for Bluetooth audio (OQ-A2DP). Buildroot has no LDAC
# package and its bluez-alsa recipe has no LDAC option, so this one does both:
# it builds the encoder (AOSP's libldac with ldacBT's ABR library and CMake
# files; the release archive carries the libldac submodule) and, with
# bluez-alsa selected, gives bluez-alsa's configure --enable-ldac.
#
# How the bluez-alsa side works: this file is read after Buildroot's own
# recipes (external.mk), so it appends to variables bluez-alsa's recipe already
# set. Its configure options are expanded when the configure step runs, and so
# is the list of packages whose per-package directories its configure step is
# given (prepare-per-package-directory), so both see ldacbt. The build order
# is a rule of its own, because Buildroot made bluez-alsa's order-only
# prerequisites when it read its recipe: bluez-alsa is configured after
# ldacbt is installed. (linux/tools/lint_packages.py allows these two
# variables in this recipe only.)
#
# TODO(G10): the version is the last release when this was written; check it
# for a newer one. The archive was read on 2026-12-11 (W40-A4): its LICENSE is
# Apache-2.0, and libldac has no NOTICE, only a LICENSE with the same text, so
# LDACBT_LICENSE_FILES names the top one.
LDACBT_VERSION = 2.0.2.3
LDACBT_SOURCE = ldacBT-$(LDACBT_VERSION).tar.gz
LDACBT_SITE = https://github.com/EHfive/ldacBT/releases/download/v$(LDACBT_VERSION)
LDACBT_LICENSE = Apache-2.0
LDACBT_LICENSE_FILES = LICENSE
LDACBT_INSTALL_STAGING = YES
# The fixed-point build is upstream's choice for ARM; float stays on (A55 and
# the H700 have an FPU).
LDACBT_CONF_OPTS = -DLDAC_SOFT_FLOAT=OFF

ifeq ($(BR2_PACKAGE_BLUEZ_ALSA),y)
BLUEZ_ALSA_DEPENDENCIES += ldacbt
BLUEZ_ALSA_CONF_OPTS += --enable-ldac
$(BLUEZ_ALSA_TARGET_CONFIGURE): | ldacbt
endif

$(eval $(cmake-package))
