################################################################################
#
# thimsy-portmaster
#
################################################################################

# PortMaster in the image (W40-D10; docs/linux/DECISIONS.md CU-W40-D10-3 to -5):
# its release zip at a pinned version, which Nano starts from Applications
# (mods/emulators/portmaster-gui.json) and whose ports Nano lists as the
# PortMaster playlist (mods/emulators/portmaster.json). Built in, not fetched at
# first use: the image ships the source of everything copyleft in it, and not
# every device Thimsy runs on has Wi-Fi (the owner, 2026-12-12).
#
# The zip's own builds of copyleft programs are left out of the image, and the
# image's builds from source stand in for the ones PortMaster needs:
# - gptokeyb, gptokeyb2 and libinterpose (GPL-2.0): thimsy-gptokeyb and
#   thimsy-gptokeyb2;
# - 7zzs (7-Zip, LGPL-2.1 with the unRAR restriction): Buildroot's p7zip, its
#   7za (Buildroot 2026.08.2 has no 7zip package; BUILD-10);
# - oga_controls (no licence stated), and retrodeck/ and muos/ (other systems'
#   GPL mount tools): not needed here.
# Builds for other machines (.armhf, .x86_64, libs.x86_64) are left out too.
# What stays is MIT (PortMaster itself, its scripts, sdl_resolution and
# sdl2imgshow under the repository's licence) or permissive (astcenc,
# innoextract, xdelta3, the LÖVE runtime, the Python libraries, the fonts).
THIMSY_PORTMASTER_VERSION = 2026.06.23-0015
THIMSY_PORTMASTER_SOURCE = PortMaster.zip
THIMSY_PORTMASTER_SITE = https://github.com/PortsMaster/PortMaster-GUI/releases/download/$(THIMSY_PORTMASTER_VERSION)
THIMSY_PORTMASTER_LICENSE = MIT, Apache-2.0 (astcenc, xdelta3), Zlib (innoextract, LÖVE), BSD-3-Clause, OFL-1.1 (fonts)
# The zip's licence files (PortMaster/licenses/ in PortMaster-GUI's tree at the
# tag, read 2026-12-12; the zip's own layout is checked at the first download).
THIMSY_PORTMASTER_LICENSE_FILES = \
	PortMaster/licenses/LICENSE-port_gui.txt \
	PortMaster/licenses/LICENSE-astcenc.txt \
	PortMaster/licenses/LICENSE-innoextract.txt \
	PortMaster/licenses/LICENSE-xdelta3.txt \
	PortMaster/licenses/LICENSE-love.txt \
	PortMaster/licenses/LICENSE-luajit.txt
# What the install's library check reads: elf_deps.py runs on host-python3, and
# with per-package directories $(TARGET_DIR) holds only the libraries of the
# packages named here. The programs PortMaster runs (bash, Python, 7za,
# gptokeyb) are selected in Config.in and are not needed to build it.
THIMSY_PORTMASTER_DEPENDENCIES = host-python3 \
	thimsy-sdl2 thimsy-sdl2-image thimsy-sdl2-ttf \
	alsa-lib freetype libtheora libvorbis mpg123 openal zlib \
	bzip2 libmodplug libsndfile physfs

# The libraries that runtimes downloaded on the device take from the image, by the
# names they were linked against (read 2026-12-25 from the archive of 2026-11-24;
# docs/linux/research/portmaster.md, section 2.5): the image has no copy of these
# runtimes to check, so the names are checked.
THIMSY_PORTMASTER_RUNTIME_LIBS = \
	libbz2.so.1.0 libmodplug.so.1 libopenal.so.1 libphysfs.so.1 \
	libsndfile.so.1 libvorbis.so.0 libvorbisfile.so.3

define THIMSY_PORTMASTER_EXTRACT_CMDS
	$(UNZIP) -q -d $(@D) $(THIMSY_PORTMASTER_DL_DIR)/$(THIMSY_PORTMASTER_SOURCE)
	test -f $(@D)/PortMaster/PortMaster.sh || { \
		echo "thimsy-portmaster: no PortMaster/PortMaster.sh in $(THIMSY_PORTMASTER_SOURCE)"; exit 1; }
endef

# Counted up when the image's copy of the same release changes: .thimsy-pin has
# it, so a control folder with the old copy gets the new one.
THIMSY_PORTMASTER_CHANGES = -thimsy1

# What the image leaves out of the zip (see above); the find names are globs.
THIMSY_PORTMASTER_LEAVE_OUT = \
	gptokeyb gptokeyb.* gptokeyb2 gptokeyb2.* libinterpose.* 7zzs.* \
	oga_controls retrodeck muos *.armhf *.x86_64 libs.x86_64

# /usr/share/thimsy/portmaster/PortMaster   the release, with .thimsy-pin
# /usr/share/thimsy/portmaster/{portmaster-prepare,start,run-port,gamelist-merge.py}
# /usr/share/thimsy/portmaster/mod_Thimsy.txt
#                                            Thimsy's platform file (MIT, this
#                                            package's own): portmaster-prepare
#                                            copies it into the control folder
#                                            at every start, where a port
#                                            sources it as mod_${CFW_NAME}.txt
#                                            (CFW_NAME is Thimsy from
#                                            /etc/os-release; research 3.3)
# /usr/share/thimsy/portmaster/pmsplash.txt  the splash's stand-in, which shows
#                                            nothing: portmaster-prepare puts it
#                                            in utils/ at every start
# /roms/ports -> /storage/ports             ES-DE's and PortMaster's folder
# /usr/lib/libtheoradec.so.1 -> .so.2       the name the LÖVE runtime was linked
#                                            against. libtheora 1.2.0 raised the
#                                            number because a few th_comment_*
#                                            arguments became const; the
#                                            functions, structures and symbol
#                                            version (libtheoradec_1.0) are 1.1.1's
#
# read-timeout.py changes one line of the release's Python (its docstring).
# The last step stops the build when a binary of the release (the LÖVE runtime,
# sdl2imgshow and the rest) needs a library, or a symbol version of one, that
# neither the release nor the image has.
define THIMSY_PORTMASTER_INSTALL_TARGET_CMDS
	rm -rf $(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/portmaster
	cp -a $(@D)/PortMaster $(TARGET_DIR)/usr/share/thimsy/portmaster/
	$(HOST_DIR)/bin/python3 $(THIMSY_PORTMASTER_PKGDIR)/read-timeout.py \
		$(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster/pylibs.zip
	for n in $(THIMSY_PORTMASTER_LEAVE_OUT); do \
		find $(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster -depth -name "$$n" \
			-exec rm -rf {} + || exit 1; \
	done
	echo "$(THIMSY_PORTMASTER_VERSION)$(THIMSY_PORTMASTER_CHANGES)" > $(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster/.thimsy-pin
	for f in portmaster-prepare start run-port gamelist-merge.py; do \
		$(INSTALL) -D -m 0755 $(THIMSY_PORTMASTER_PKGDIR)/$$f \
			$(TARGET_DIR)/usr/share/thimsy/portmaster/$$f || exit 1; \
	done
	for f in mod_Thimsy.txt pmsplash.txt; do \
		$(INSTALL) -D -m 0644 $(THIMSY_PORTMASTER_PKGDIR)/$$f \
			$(TARGET_DIR)/usr/share/thimsy/portmaster/$$f || exit 1; \
	done
	mkdir -p $(TARGET_DIR)/roms
	ln -sfn /storage/ports $(TARGET_DIR)/roms/ports
	test -e $(TARGET_DIR)/usr/lib/libtheoradec.so.2 || { \
		echo "thimsy-portmaster: libtheora has no libtheoradec.so.2: check the libtheoradec.so.1 link"; exit 1; }
	ln -sfn libtheoradec.so.2 $(TARGET_DIR)/usr/lib/libtheoradec.so.1
	$(HOST_DIR)/bin/python3 $(BR2_EXTERNAL_THIMSY_PATH)/tools/elf_deps.py \
		--tree $(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster --target $(TARGET_DIR)
	for l in $(THIMSY_PORTMASTER_RUNTIME_LIBS); do \
		test -e $(TARGET_DIR)/usr/lib/$$l || { \
			echo "thimsy-portmaster: the image has no $$l, which a PortMaster runtime needs"; exit 1; }; \
	done
endef

# PortMaster's own app icon for Nano's Applications list
# (mods/emulators/portmaster-gui.json's icon; CU-APP-ICONS).
define THIMSY_PORTMASTER_INSTALL_APP_ICON
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py \
		$(@D)/PortMaster/trimui/icon.png \
		$(TARGET_DIR)/usr/share/thimsy/app-icons/portmaster-gui.png
endef
THIMSY_PORTMASTER_POST_INSTALL_TARGET_HOOKS += THIMSY_PORTMASTER_INSTALL_APP_ICON

$(eval $(generic-package))
