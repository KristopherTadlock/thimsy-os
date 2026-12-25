################################################################################
#
# poppler-data
#
################################################################################

# Poppler's encoding files, which Buildroot does not package (CU-IMAGE-APPS-5):
# the CMaps and the tables from character collections to Unicode. Poppler looks
# in /usr/share/poppler (its POPPLER_DATADIR with no poppler-data.pc at its
# build) each time it runs, so it needs no rebuild and no dependency on this.
# They go in whole: a manual may use any of them.
POPPLER_DATA_VERSION = 0.4.12
POPPLER_DATA_SITE = https://poppler.freedesktop.org
POPPLER_DATA_LICENSE = BSD-3-Clause (cMap), GPL-2.0 or GPL-3.0 (cidToUnicode, nameToUnicode, unicodeMap)
POPPLER_DATA_LICENSE_FILES = COPYING COPYING.adobe COPYING.gpl2

define POPPLER_DATA_INSTALL_TARGET_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) DESTDIR=$(TARGET_DIR) prefix=/usr install
endef

# The release's Makefile goes on after a file it could not install.
define POPPLER_DATA_CHECK_INSTALL
	for f in cMap/Adobe-Japan1/90ms-RKSJ-H cMap/Adobe-GB1/GBK-EUC-H \
		cMap/Adobe-CNS1/ETen-B5-H cMap/Adobe-Korea1/KSCms-UHC-H \
		cidToUnicode/Adobe-Japan1 cidToUnicode/Adobe-GB1 \
		cidToUnicode/Adobe-CNS1 cidToUnicode/Adobe-Korea1; do \
		test -s $(TARGET_DIR)/usr/share/poppler/$$f || { \
			echo "poppler-data: no $$f in /usr/share/poppler (CU-IMAGE-APPS-5)"; exit 1; }; \
	done
endef
POPPLER_DATA_POST_INSTALL_TARGET_HOOKS += POPPLER_DATA_CHECK_INSTALL

$(eval $(generic-package))
