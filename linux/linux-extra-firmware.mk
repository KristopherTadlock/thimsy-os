################################################################################
#
# The kernel's built-in firmware (CONFIG_EXTRA_FIRMWARE) for a hardware pack
#
################################################################################
# SPDX-License-Identifier: MIT
#
# A family's generated linux-firmware.fragment (thimsy-import) names the files
# ROCKNIX builds into its kernel: RK3566's regulatory.db and regulatory.db.p7s,
# since ROCKNIX's built-in cfg80211 asks for them before any filesystem is up
# (Thimsy's is a module and the database stays built in). The
# kernel reads them at build time from CONFIG_EXTRA_FIRMWARE_DIR
# ("external-firmware", inside the kernel tree, as ROCKNIX's pre_make_target
# fills it). Buildroot's packages install them into the pack's /lib/firmware
# first (wireless-regdb is a kernel dependency when it is selected, linux.mk;
# thimsy-firmware, the family's listed firmware, through
# linux/linux-ext-thimsy-firmware.mk, BUILD-14), so before the kernel builds
# this copies each named file from there. A file no package installed stops
# the build with its name; never an empty file.
# The release's own built-in files from the firmware lock (DEVICE-CATALOG.md
# 6.3, thimsy-firmware-builtin) replace this when that package exists.

ifeq ($(BR2_LINUX_KERNEL),y)
define THIMSY_LINUX_EXTRA_FIRMWARE
	$(Q)fw="$$(sed -n 's/^CONFIG_EXTRA_FIRMWARE="\(.*\)"$$/\1/p' $(LINUX_DIR)/.config)"; \
	dir="$$(sed -n 's/^CONFIG_EXTRA_FIRMWARE_DIR="\(.*\)"$$/\1/p' $(LINUX_DIR)/.config)"; \
	case "$$dir" in /*) ;; *) dir="$(LINUX_DIR)/$$dir" ;; esac; \
	for f in $$fw; do \
		if [ -f "$(TARGET_DIR)/lib/firmware/$$f" ]; then \
			$(INSTALL) -D -m 0644 "$(TARGET_DIR)/lib/firmware/$$f" "$$dir/$$f" || exit 1; \
		elif [ ! -f "$$dir/$$f" ]; then \
			echo "linux: CONFIG_EXTRA_FIRMWARE names $$f, which no package installed in /lib/firmware" >&2; \
			exit 1; \
		fi; \
	done
endef
LINUX_PRE_BUILD_HOOKS += THIMSY_LINUX_EXTRA_FIRMWARE
endif
