################################################################################
#
# cbios
#
################################################################################

# C-BIOS, the free MSX BIOS (CU-IMAGE-APPS-2): the release and the three
# machines mods/10-update-emulators.sh puts in Android's image, laid out as the
# release's configs/blueMSX/README.txt says. blueMSX falls back to them for
# every game but a disk when the machine it picked has no BIOS here.
#
# They are read-only here, in a folder named after the core. RetroArch has one
# system folder, on the card or in /storage, so Nano copies the files it lacks
# there before a launch of that core (nano/platform/linux/Launcher.h,
# copySystemFiles), and never writes over one that is there.
CBIOS_VERSION = 0.29a
CBIOS_SITE = https://downloads.sourceforge.net/project/cbios/cbios/0.29
CBIOS_SOURCE = cbios-$(CBIOS_VERSION).zip
CBIOS_LICENSE = BSD-2-Clause
CBIOS_LICENSE_FILES = doc/cbios.txt

CBIOS_MACHINES_DIR = /usr/share/thimsy/retroarch-system/bluemsx/Machines

define CBIOS_EXTRACT_CMDS
	$(UNZIP) -o $(CBIOS_DL_DIR)/$(CBIOS_SOURCE) -d $(@D)
	mv $(@D)/cbios-$(CBIOS_VERSION)/* $(@D)/
	rmdir $(@D)/cbios-$(CBIOS_VERSION)
endef

# CBIOS_INSTALL_MACHINE MACHINE,ROMS: "<MACHINE> - C-BIOS" with its config.ini,
# its ROMs (roms/cbios_<ROM>.rom) and the licence. A file the release lacks
# stops the build.
define CBIOS_INSTALL_MACHINE
	$(INSTALL) -d -m 0755 "$(TARGET_DIR)$(CBIOS_MACHINES_DIR)/$(1) - C-BIOS"
	$(INSTALL) -m 0644 "$(@D)/configs/blueMSX/$(1) - C-BIOS/config.ini" \
		$(patsubst %,$(@D)/roms/cbios_%.rom,$(2)) \
		"$(TARGET_DIR)$(CBIOS_MACHINES_DIR)/$(1) - C-BIOS/"
	$(INSTALL) -m 0644 $(@D)/doc/cbios.txt \
		"$(TARGET_DIR)$(CBIOS_MACHINES_DIR)/$(1) - C-BIOS/C-BIOS license.txt"
endef

define CBIOS_INSTALL_TARGET_CMDS
	$(call CBIOS_INSTALL_MACHINE,MSX,main_msx1 logo_msx1)
	$(call CBIOS_INSTALL_MACHINE,MSX2,main_msx2 logo_msx2 sub)
	$(call CBIOS_INSTALL_MACHINE,MSX2+,main_msx2+ logo_msx2+ sub music)
endef

$(eval $(generic-package))
