# deps.d/fonts.mk: what making the fonts' pack needs (thimsy-nano.mk's THIMSY_NANO_INSTALL_FONTPACK): FreeType
# on the build machine, and the image's own fonts, which thimsy-fonts and thimsy-data install. A configuration
# without them has no pack, and Nano reads whatever fonts it finds by themselves.
ifeq ($(BR2_PACKAGE_THIMSY_FONTS)$(BR2_PACKAGE_THIMSY_DATA),yy)
THIMSY_NANO_DEPENDENCIES += host-freetype thimsy-fonts thimsy-data
endif
