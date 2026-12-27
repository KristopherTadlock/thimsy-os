################################################################################
#
# thimsy-firmware
#
################################################################################

# The firmware ROCKNIX installs for the hardware pack's family, in the pack's
# /lib/firmware, which post-image.d/10-erofs.sh copies into each card's root
# (docs/linux/DECISIONS.md BUILD-14). Exactly the files the family's
# generated/<family>/firmware.json lists (thimsy-import: ROCKNIX's .dat lists
# expanded against linux-firmware's WHENCE, ROCKNIX's fixes applied, the
# FIRMWARE= packages' files), so the RG ARC-D's RTL8821CS finds its Wi-Fi file
# (rtw88/rtw8821c_fw.bin) and its Bluetooth files (rtl_bt/rtl8821cs_fw.bin and
# rtl8821cs_config.bin) at boot, as on ROCKNIX.
#
# Where the bytes come from is generated/<family>/firmware.mk (thimsy-import,
# from the same document): linux-firmware's tarball at ROCKNIX's kernel-firmware
# PKG_VERSION, from its PKG_URL, and each file of ROCKNIX's own (its
# kernel-firmware overlay, extra-firmware's family folder) from the ROCKNIX
# repositories at the imported commits. tools/fw_install.py installs them by
# thimsy_import/fwinstall.py's plan: a link whose target is listed becomes a
# relative symbolic link, so a link to a file ROCKNIX's overlay replaced
# carries the overlay's bytes, as ROCKNIX's cp -L did. The regulatory database
# is Buildroot's wireless-regdb (hw-<family>.fragment), built into the kernel.
#
# build.sh builds a package again when a path of ours its recipe names has
# changed (tools/tree_changes.py), so the plan's file is named here in full:
# $(BR2_EXTERNAL_THIMSY_PATH)/tools/thimsy-import/thimsy_import/fwinstall.py
#
# A card the installer writes later carries the device's own list on its info
# FAT, which the kernel reads first (DEVICE-CATALOG.md 6.1, 6.2); these files
# stay the fallback. Licences: recorded per file in firmware.json, never used
# to leave a file out (the owner, 2026-11-29); the licence texts are installed
# under LICENCES/ beside the files.
THIMSY_FIRMWARE_FAMILY = $(call qstrip,$(BR2_PACKAGE_THIMSY_FIRMWARE_FAMILY))
THIMSY_FIRMWARE_DOC = $(BR2_EXTERNAL_THIMSY_PATH)/generated/$(THIMSY_FIRMWARE_FAMILY)/firmware.json
ifeq ($(BR2_PACKAGE_THIMSY_FIRMWARE),y)
ifeq ($(wildcard $(BR2_EXTERNAL_THIMSY_PATH)/generated/$(THIMSY_FIRMWARE_FAMILY)/firmware.mk),)
$(error thimsy-firmware: no generated/$(THIMSY_FIRMWARE_FAMILY)/firmware.mk; thimsy-import writes it for a family whose firmware.json can be installed)
endif
# Read with $(file <), not include: generic-package names the package after the folder of
# the last makefile make read (pkg-utils.mk's pkgdir), so an include here would define a
# package "rk3566" (GNU make 4.2 or later; the build's Ubuntu 24.04 has 4.3).
$(eval $(file <$(BR2_EXTERNAL_THIMSY_PATH)/generated/$(THIMSY_FIRMWARE_FAMILY)/firmware.mk))
endif

THIMSY_FIRMWARE_VERSION = $(THIMSY_FIRMWARE_PIN)
THIMSY_FIRMWARE_SITE = $(THIMSY_FIRMWARE_LF_SITE)
THIMSY_FIRMWARE_SOURCE = $(THIMSY_FIRMWARE_LF_SOURCE)
THIMSY_FIRMWARE_EXTRA_DOWNLOADS = $(THIMSY_FIRMWARE_FILE_URLS)
THIMSY_FIRMWARE_LICENSE = linux-firmware per-file licences (WHENCE), ROCKNIX files (no licence stated)
THIMSY_FIRMWARE_LICENSE_FILES = WHENCE $(THIMSY_FIRMWARE_LF_LICENCES)
THIMSY_FIRMWARE_DEPENDENCIES = host-python3

define THIMSY_FIRMWARE_INSTALL_TARGET_CMDS
	$(HOST_DIR)/bin/python3 $(BR2_EXTERNAL_THIMSY_PATH)/tools/fw_install.py install \
		--doc $(THIMSY_FIRMWARE_DOC) --tag $(THIMSY_FIRMWARE_LF_TAG) \
		--tree $(@D) --dl $(THIMSY_FIRMWARE_DL_DIR) --dest $(TARGET_DIR)/lib/firmware
endef

$(eval $(generic-package))
