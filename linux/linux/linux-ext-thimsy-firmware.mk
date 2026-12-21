################################################################################
#
# The kernel waits for thimsy-firmware
#
################################################################################
# SPDX-License-Identifier: MIT
#
# Not a kernel extension: Buildroot's linux.mk includes every BR2_EXTERNAL
# tree's linux/linux-ext-*.mk before it evaluates the kernel package, the one
# place an external tree can add to LINUX_DEPENDENCIES (external.mk comes
# after). A family's CONFIG_EXTRA_FIRMWARE may name files thimsy-firmware
# installs (linux-extra-firmware.mk copies them from the pack's /lib/firmware
# into the kernel tree), so the kernel builds after it, as linux.mk makes it
# wait for linux-firmware and wireless-regdb (DECISIONS.md BUILD-14).
LINUX_DEPENDENCIES += $(if $(BR2_PACKAGE_THIMSY_FIRMWARE),thimsy-firmware)
