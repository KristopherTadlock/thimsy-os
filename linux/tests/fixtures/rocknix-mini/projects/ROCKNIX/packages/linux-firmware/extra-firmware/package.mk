# SPDX-License-Identifier: GPL-2.0
# Thimsy fixture: written after ROCKNIX's projects/ROCKNIX/packages/linux-firmware/extra-firmware/package.mk
# at tag 20261101, read on GitHub on 2026-11-29 (its lines' shapes; two of its seven families).

PKG_NAME="extra-firmware"
PKG_VERSION="925dfb5efbe5d6c3ca654f81e3e1f367f8492777"
PKG_LICENSE="proprietary"
PKG_SITE="https://github.com/ROCKNIX/extra-firmware"
PKG_URL="https://github.com/ROCKNIX/extra-firmware/archive/${PKG_VERSION}.tar.gz"
PKG_LONGDESC="Extra firmware for ROCKNIX devices"
PKG_TOOLCHAIN="manual"

makeinstall_target() {
  mkdir -p ${INSTALL}/$(get_full_firmware_dir)
  case ${DEVICE} in
    SM8550)
      cp -a SM8550/* ${INSTALL}/$(get_full_firmware_dir)
    ;;
    RK3566)
      cp -a RK3566/* ${INSTALL}/$(get_full_firmware_dir)
    ;;
  esac
}
