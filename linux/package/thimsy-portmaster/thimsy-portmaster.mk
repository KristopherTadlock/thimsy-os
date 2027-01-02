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
# So is utils/pmsplash, the splash Thimsy does not show (CU-ARCD-APPS-PM-3): its
# font is for non-commercial use only.
# Builds for other machines (.armhf, .x86_64, libs.x86_64) are left out too.
# What stays is MIT (PortMaster itself, its scripts, sdl_resolution and
# sdl2imgshow under the repository's licence) or permissive (astcenc,
# innoextract, xdelta3, the LÖVE runtime, the Python libraries, the fonts), but
# for the music of its patch screen (utils/patcher, Eternity.ogg), which its
# author allows "for the portmaster project" (TODO.md, for the owner).
# With a new version, run tests/test_portmaster.py with THIMSY_PORTMASTER_ZIP naming its zip: only then
# does the test with the release's own code run (the first start asks the network for nothing).
THIMSY_PORTMASTER_VERSION = 2026.06.23-0015
THIMSY_PORTMASTER_SOURCE = PortMaster.zip
THIMSY_PORTMASTER_SITE = https://github.com/PortsMaster/PortMaster-GUI/releases/download/$(THIMSY_PORTMASTER_VERSION)
# Ready at the first start (CU-PM-READY-1, -3): the two lists of ports that
# PortMaster would fetch first (GitHub's name for both is ports.json; what
# follows the "?" is the name kept here, which GitHub ignores), and the game
# that comes installed, Mr. Rescue by Tangram Games, ported by Kompaan and
# Wark91. It runs on the release's own LÖVE 11.5. Its .love file is its source.
THIMSY_PORTMASTER_PORTS = portmaster-ports-2026-12-19.json
THIMSY_PORTMASTER_MULTIVERSE = portmaster-multiverse-2026-12-14.json
THIMSY_PORTMASTER_GAME = mrrescue.zip
THIMSY_PORTMASTER_EXTRA_DOWNLOADS = \
	https://github.com/PortsMaster/PortMaster-New/releases/download/2026-12-19_2234/ports.json?/$(THIMSY_PORTMASTER_PORTS) \
	https://github.com/PortsMaster-MV/PortMaster-MV-New/releases/download/2026-12-14_0939/ports.json?/$(THIMSY_PORTMASTER_MULTIVERSE) \
	https://github.com/PortsMaster/PortMaster-New/releases/download/2025-08-14_1207/$(THIMSY_PORTMASTER_GAME)
THIMSY_PORTMASTER_LICENSE = MIT, Apache-2.0 (astcenc, xdelta3), Zlib (innoextract, LÖVE), BSD-3-Clause, OFL-1.1 (fonts), Zlib and CC-BY-SA-3.0 (the game Mr. Rescue: its code; its art, sound and text)
# The zip's licence files (PortMaster/licenses/ in PortMaster-GUI's tree at the
# tag, read 2026-12-12; the zip's own layout is checked at the first download).
THIMSY_PORTMASTER_LICENSE_FILES = \
	PortMaster/licenses/LICENSE-port_gui.txt \
	PortMaster/licenses/LICENSE-astcenc.txt \
	PortMaster/licenses/LICENSE-innoextract.txt \
	PortMaster/licenses/LICENSE-xdelta3.txt \
	PortMaster/licenses/LICENSE-love.txt \
	PortMaster/licenses/LICENSE-luajit.txt \
	licenses/LICENSE-PortMaster-GUI.txt \
	licenses/LICENSE-PortMaster-New.txt \
	$(THIMSY_PORTMASTER_GAME_LICENSES)
THIMSY_PORTMASTER_GAME_LICENSES = \
	mrrescue/licenses/LICENSE.mrrescue.txt \
	mrrescue/licenses/LICENSE.love2d.txt \
	mrrescue/licenses/LICENSE.libogg.txt \
	mrrescue/licenses/LICENSE.libtheora.txt
# What the install's library check reads: elf_deps.py runs on host-python3, and
# with per-package directories $(TARGET_DIR) holds only the libraries of the
# packages named here. The programs PortMaster runs (bash, Python, 7za,
# gptokeyb) are selected in Config.in and are not needed to build it.
# unpack-code.py needs xzcat, and makes .pyc files with host-python3, which is
# the image's python3 at the same version: another one's would not be read.
THIMSY_PORTMASTER_DEPENDENCIES = host-python3 $(BR2_XZCAT_HOST_DEPENDENCY) \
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
	cp -r $(THIMSY_PORTMASTER_PKGDIR)/licenses $(@D)/
	$(UNZIP) -q -d $(@D) $(THIMSY_PORTMASTER_DL_DIR)/$(THIMSY_PORTMASTER_GAME) $(THIMSY_PORTMASTER_GAME_LICENSES)
endef

# Counted up when the image's copy of the same release changes: .thimsy-pin has
# it, so a control folder with the old copy gets the new one.
THIMSY_PORTMASTER_CHANGES = -thimsy5

# What the image leaves out of the zip (see above); the find names are globs.
THIMSY_PORTMASTER_LEAVE_OUT = \
	gptokeyb gptokeyb.* gptokeyb2 gptokeyb2.* libinterpose.* 7zzs.* \
	oga_controls retrodeck muos pmsplash *.armhf *.x86_64 libs.x86_64

# /usr/share/thimsy/portmaster/PortMaster   the release, with .thimsy-pin
# /usr/share/thimsy/portmaster/code         its programs, their Python code and
#                                            fonts, unpacked and compiled
#                                            (unpack-code.py); two small programs
#                                            in the release's tree start them
# /usr/share/thimsy/portmaster/{portmaster-prepare,start,run-port,gamelist-merge.py,theme.py,ports-files.py,7zzs}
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
# /usr/share/thimsy/portmaster/{seed.py,seed/}
#                                            settings, lists and the game for
#                                            the first start (make-seed.py),
#                                            beside the release's tree: what
#                                            portmaster-prepare copies would
#                                            replace the user's
# /usr/share/thimsy/portmaster/licenses/    PortMaster's own licences (its zip
#                                            has none) and its disclaimer
# .../pack-ins/ES-DE/downloaded_media/ports  the game's cover, where Nano looks:
#                                            D60firstboot copies it to the games
#                                            drive with the pack-in games'
# /roms/ports -> /storage/ports             ES-DE's and PortMaster's folder
# /usr/lib/libtheoradec.so.1 -> .so.2       the name the LÖVE runtime was linked
#                                            against. libtheora 1.2.0 raised the
#                                            number because a few th_comment_*
#                                            arguments became const; the
#                                            functions, structures and symbol
#                                            version (libtheoradec_1.0) are 1.1.1's
#
# read-timeout.py changes a few lines of the release's Python (its docstring).
# The last step stops the build when a binary of the release (the LÖVE runtime,
# sdl2imgshow and the rest) needs a library, or a symbol version of one, that
# neither the release nor the image has.
define THIMSY_PORTMASTER_INSTALL_TARGET_CMDS
	rm -rf $(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster $(TARGET_DIR)/usr/share/thimsy/portmaster/code
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/portmaster
	cp -a $(@D)/PortMaster $(TARGET_DIR)/usr/share/thimsy/portmaster/
	$(HOST_DIR)/bin/python3 $(THIMSY_PORTMASTER_PKGDIR)/read-timeout.py \
		$(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster/pylibs.zip
	$(HOST_DIR)/bin/python3 -B -I $(THIMSY_PORTMASTER_PKGDIR)/unpack-code.py \
		$(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster \
		$(TARGET_DIR)/usr/share/thimsy/portmaster/code \
		/usr/share/thimsy/portmaster/code "$(XZCAT)"
	for n in $(THIMSY_PORTMASTER_LEAVE_OUT); do \
		find $(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster -depth -name "$$n" \
			-exec rm -rf {} + || exit 1; \
	done
	echo "$(THIMSY_PORTMASTER_VERSION)$(THIMSY_PORTMASTER_CHANGES)" > $(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster/.thimsy-pin
	rm -rf $(TARGET_DIR)/usr/share/thimsy/portmaster/seed $(TARGET_DIR)/usr/share/thimsy/portmaster/licenses
	$(HOST_DIR)/bin/python3 -B -I $(THIMSY_PORTMASTER_PKGDIR)/make-seed.py \
		$(@D)/PortMaster/pylibs.zip \
		$(THIMSY_PORTMASTER_DL_DIR)/$(THIMSY_PORTMASTER_PORTS) \
		$(THIMSY_PORTMASTER_DL_DIR)/$(THIMSY_PORTMASTER_MULTIVERSE) \
		$(THIMSY_PORTMASTER_DL_DIR)/$(THIMSY_PORTMASTER_GAME) \
		$(THIMSY_PORTMASTER_PKGDIR)/mrrescue.gptk \
		$(TARGET_DIR)/usr/share/thimsy/portmaster/seed
	cp -r $(@D)/licenses $(TARGET_DIR)/usr/share/thimsy/portmaster/
	$(INSTALL) -D -m 0644 $(TARGET_DIR)/usr/share/thimsy/portmaster/seed/ports/mrrescue/cover.png \
		"$(TARGET_DIR)/usr/share/thimsy/pack-ins/ES-DE/downloaded_media/ports/covers/Mr. Rescue.png"
	for f in portmaster-prepare start run-port gamelist-merge.py seed.py theme.py ports-files.py 7zzs; do \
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

# Search by name in PortMaster's lists (CU-PM-SEARCH): port-search.py adds pugsearch.py to the unpacked
# release's pylibs.zip and calls it from the lists. Before the build step, so that whatever is made of
# pylibs.zip afterwards has it. THIMSY_PORTMASTER_CHANGES goes up when either file changes.
define THIMSY_PORTMASTER_ADD_SEARCH
	$(HOST_DIR)/bin/python3 -B -I $(THIMSY_PORTMASTER_PKGDIR)/port-search.py $(@D)/PortMaster/pylibs.zip
endef
THIMSY_PORTMASTER_PRE_BUILD_HOOKS += THIMSY_PORTMASTER_ADD_SEARCH

# PortMaster's own app icon for Nano's Applications list
# (mods/emulators/portmaster-gui.json's icon; CU-APP-ICONS).
define THIMSY_PORTMASTER_INSTALL_APP_ICON
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py \
		$(@D)/PortMaster/trimui/icon.png \
		$(TARGET_DIR)/usr/share/thimsy/app-icons/portmaster-gui.png
endef
THIMSY_PORTMASTER_POST_INSTALL_TARGET_HOOKS += THIMSY_PORTMASTER_INSTALL_APP_ICON

$(eval $(generic-package))
