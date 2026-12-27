################################################################################
#
# thimsy-data
#
################################################################################

# Nano's assets: the nano_tree.py export-assets output that linux/build.sh packs
# into $(THIMSY_SRC_DIR) as nano-assets-<sha>.tar.gz (decision G2a-15), with its
# hash file from build.sh. build.sh packs it already filtered through
# assets.list ("assets_allowlist.py filter"), because legal-info saves this
# tarball as the package's source and --publish publishes it: it carries what
# ships, plus .thimsy-left-out.txt, the names of what was left out
# (security-1). There is no licence gate (OA-64 A45, replacing decision I38's
# KEEP-only list): everything committed ships, and the list,
# which linux/tools/assets_allowlist.py generates from ASSETS.md, denies only
# the originals ASSETS.md records a replacement for (its REPLACED table); an
# asset not replaced yet ships as it is until it is (TODO.md).
#
# The export's ES-DE theme is Android's (decision OA-1): build.sh prepares
# Colorful (Simplified) into it with scripts/colorful_theme.sh, the script
# mods/50-nano.sh runs, and removes Slate, before the filter; assets.list keeps
# the prepared theme (THEME_DATA, and this project's quake.webp by its sha256)
# and denies Gilroy, Akrobat and the theme's own quake.webp, whose replacements
# ship (Slate is removed by build.sh, as on Android). It is
# installed where Nano reads bundled themes, nano_esde_themes/ under the
# directory below. build.sh also puts mods/nano-theme.props, the theme
# settings Android's build.prop gets, into .thimsy-defaults/; it is installed
# as /usr/share/thimsy/persist-defaults.props, which S01props passes to
# "thimsy-prop boot --defaults": it stores each setting the user has not
# chosen in persist.props (OA-35).
#
# Nano's two Akrobat files are denied because Barlow replaces them (ASSETS.md;
# Fontfabric's EULA forbids redistribution), but Nano opens them for theme text
# with no fontPath, so, as mods/50-nano.sh
# does on Android, Barlow Semi Condensed Medium and SemiBold (OFL-1.1) are
# installed under their names, with Barlow's OFL text as Barlow-OFL.txt
# (assets_allowlist.py's REPLACEMENTS). The files are 50-nano.sh's, at the same
# commit; their hashes are in extra-downloads.hash, which linux/build.sh adds to
# the hash file it writes for this package.
THIMSY_DATA_VERSION = $(THIMSY_GIT_SHA)
THIMSY_DATA_SITE = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)
THIMSY_DATA_SITE_METHOD = file
THIMSY_DATA_SOURCE = nano-assets-$(THIMSY_DATA_VERSION).tar.gz
THIMSY_DATA_LICENSE = CC-BY-4.0 (RetroArch icons), CC-BY-NC-4.0 (controller drawings), OFL-1.1 (fonts, Barlow Semi Condensed in place of Akrobat, Urbanist in place of Gilroy), MIT (ES-DE icons), Apache-2.0, Public Domain (NASA maps), Pixabay Content License (preview.wav, the ES-DE startup sound esde_boot.mp3), CC-BY-NC-SA-2.0 (the Colorful (Simplified) theme), CC-BY-SA or CC-BY-NC-4.0 (the Thimsy console pictures, per picture), FBNeo licence (the FinalBurn Neo arcade table, non-commercial)
# The arcade cores' tables (nano_xmb/buttonmap/arcade/, which build.sh adds to
# the export from mods/buttonmap-arcade, W37-arcade) carry FinalBurn Neo's
# licence beside fbneo.tsv, as on Android (decision D4).
# The export carries no licence texts except the controllers' LICENSE, so
# build.sh adds the repository's ATTRIBUTION.md and NOTICE and the texts of
# mods/licenses (at HEAD) to the tarball under .thimsy-licences/ ("assets_allowlist.py filter --licence"),
# where legal-info finds them; the install skips .thimsy- files.
THIMSY_DATA_LICENSE_FILES = nano_xmb/controllers/LICENSE .thimsy-barlow/OFL.txt \
	.thimsy-licences/ATTRIBUTION.md .thimsy-licences/NOTICE \
	.thimsy-licences/FontAwesome-OFL.txt .thimsy-licences/RoundedMplus-OFL.txt \
	.thimsy-licences/ES-DE-MIT.txt .thimsy-licences/Daijishou-MIT.txt \
	nano_esde_themes/colorful-simplified-es-de/README.md \
	nano_esde_themes/colorful-simplified-es-de/_inc/fonts/Urbanist-OFL.txt \
	nano_esde_themes/colorful-simplified-es-de/_inc/systems/THIMSY-PICTURES-LICENSE.txt \
	nano_xmb/buttonmap/arcade/LICENSE.fbneo.txt
THIMSY_DATA_DEPENDENCIES = host-python3

THIMSY_DATA_BARLOW_COMMIT = 697600fcece1685b0ba409eb82868546def9a84e
THIMSY_DATA_BARLOW_URL = https://raw.githubusercontent.com/jpt/barlow/$(THIMSY_DATA_BARLOW_COMMIT)
THIMSY_DATA_EXTRA_DOWNLOADS = \
	$(THIMSY_DATA_BARLOW_URL)/fonts/ttf/BarlowSemiCondensed-Medium.ttf \
	$(THIMSY_DATA_BARLOW_URL)/fonts/ttf/BarlowSemiCondensed-SemiBold.ttf \
	$(THIMSY_DATA_BARLOW_URL)/OFL.txt

# The replacements go beside the export, in a folder the install skips (".thimsy-").
define THIMSY_DATA_COPY_REPLACEMENTS
	mkdir -p $(@D)/.thimsy-barlow
	cp $(addprefix $(THIMSY_DATA_DL_DIR)/,$(notdir $(THIMSY_DATA_EXTRA_DOWNLOADS))) $(@D)/.thimsy-barlow/
endef
THIMSY_DATA_POST_EXTRACT_HOOKS += THIMSY_DATA_COPY_REPLACEMENTS

# Read by the install below: the export is laid out as /system/etc is on
# Android, and I14's /system/etc link points at this directory.
THIMSY_DATA_ETC = /usr/share/thimsy/system/etc

define THIMSY_DATA_CHECK_SOURCE
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-data: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the source tarball"; exit 1; }
endef
THIMSY_DATA_PRE_DOWNLOAD_HOOKS += THIMSY_DATA_CHECK_SOURCE

define THIMSY_DATA_INSTALL_TARGET_CMDS
	$(HOST_DIR)/bin/python3 $(BR2_EXTERNAL_THIMSY_PATH)/tools/assets_allowlist.py install \
		--list $(THIMSY_DATA_PKGDIR)/assets.list \
		--report $(@D)/.thimsy-data-report.txt \
		--replacements $(@D)/.thimsy-barlow \
		$(@D) $(TARGET_DIR)$(THIMSY_DATA_ETC)
	$(INSTALL) -D -m 0644 $(@D)/.thimsy-defaults/nano-theme.props \
		$(TARGET_DIR)/usr/share/thimsy/persist-defaults.props
endef

$(eval $(generic-package))
