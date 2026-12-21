# Thimsy Base (BR2_EXTERNAL name THIMSY): every package recipe under package/
# and gpl/package/.
#
# The libretro cores' shared macro (package/libretro/libretro.mk) comes first:
# $(sort) puts "libretro-<core>/" before "libretro/" ('-' sorts before '/'),
# and each core's recipe expands the macro as it is read.
include $(wildcard $(BR2_EXTERNAL_THIMSY_PATH)/package/libretro/libretro.mk)
include $(filter-out %/package/libretro/libretro.mk,\
	$(sort $(wildcard $(BR2_EXTERNAL_THIMSY_PATH)/package/*/*.mk)))
include $(sort $(wildcard $(BR2_EXTERNAL_THIMSY_PATH)/gpl/package/*/*.mk))

# The kernel's built-in firmware files, copied into the kernel tree before it
# builds (a hook on Buildroot's linux package; Phase 2a).
include $(BR2_EXTERNAL_THIMSY_PATH)/linux-extra-firmware.mk

# linux/build.sh --fetch (BUILD-4): the downloads whose hashes wait for their
# first download (tools/pin_hashes.py --placeholders), so the fetch run takes
# them. Buildroot passes this list to its download wrapper only while
# BR2_DOWNLOAD_FORCE_CHECK_HASHES is off, which the fetch run's own defconfig
# does and every real build's does not; a real build given the list stops here.
ifneq ($(strip $(THIMSY_FETCH_NO_CHECK_HASH_FOR)),)
ifeq ($(BR2_DOWNLOAD_FORCE_CHECK_HASHES),y)
$(error THIMSY_FETCH_NO_CHECK_HASH_FOR is for linux/build.sh --fetch only: this build checks every download's hash)
endif
BR_NO_CHECK_HASH_FOR += $(THIMSY_FETCH_NO_CHECK_HASH_FOR)
endif
