# deps.d/bootscreen.mk (docs/init.md, "The boot screen"): what drawing the boot screen's ready-made
# picture needs on the build machine: FreeType, and thimsy-fonts' staging folder (Roboto Bold is only
# there). The recipe is thimsy-nano.mk's THIMSY_NANO_BUILD_BOOTPACK; a configuration without the fonts
# builds no picture, and the start then has none.
ifeq ($(BR2_PACKAGE_THIMSY_FONTS),y)
THIMSY_NANO_DEPENDENCIES += host-freetype thimsy-fonts
endif
