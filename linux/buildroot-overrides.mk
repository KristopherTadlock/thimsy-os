# Newer versions of Buildroot's own packages (BR2_PACKAGE_OVERRIDE_FILE in
# configs/fragments/common.fragment). Buildroot reads this file before its
# package recipes, so an "override" here wins over the recipe's own line, and
# a br2-external tree may not define a package of the same name again.
#
# Mesa 26.3.3 in place of 2026.08.2's 26.1.8 (DECISIONS.md CU-GPU-LINUX-1).
# 26.1's PanVK reports Vulkan 1.0 on the Mali-G52 of the RK3566; Joey64's
# parallel-RDP needs 1.1, and 26.3's PanVK reports 1.3 there. The recipe is
# Buildroot's, unchanged: its master already builds 26.3.2 with the same one.
# The package folder moves too, because two of 26.1.8's five patches do not
# apply to 26.3: package/mesa3d/26.3.3/ has the tarball's hash and the three
# that do (the first adds the meson option the recipe always passes). A
# Buildroot whose mesa3d is 26.3.3 or newer makes this block unnecessary.
override MESA3D_VERSION = 26.3.3
override MESA3D_PKGDIR = $(BR2_EXTERNAL_THIMSY_PATH)/package/mesa3d/
override HOST_MESA3D_PKGDIR = $(BR2_EXTERNAL_THIMSY_PATH)/package/mesa3d/

# wayland-protocols 1.50 in place of 1.48. The web browser turns Wayland on, Mesa
# then builds its Wayland platform too, and 26.3 stops below 1.49. The recipe is
# Buildroot's here as well (its master has 1.50 with the same one); the folder
# holds the tarball's hash.
override WAYLAND_PROTOCOLS_VERSION = 1.50
override WAYLAND_PROTOCOLS_PKGDIR = $(BR2_EXTERNAL_THIMSY_PATH)/package/wayland-protocols/

# Buildroot's default for the option, still read: a developer's *_OVERRIDE_SRCDIR.
-include $(CONFIG_DIR)/local.mk
