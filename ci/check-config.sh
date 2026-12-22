# Every package of the batch is still selected. linux/build.sh has already run --verify-config on each make.
. ci/env.sh
T=$1 C="$THIMSY_BUILD_DIR/output-$1/.config" bad=0
python3 linux/tools/defconfig.py --verify-config "$THIMSY_BUILD_DIR/thimsy-defconfig-$T" "$C" && echo "--verify-config: $T passes"
for s in PACKAGE_HAS_LIBUDEV PACKAGE_MESA3D PACKAGE_MESA3D_GALLIUM_DRIVER_PANFROST PACKAGE_MESA3D_VULKAN_DRIVER_PANFROST \
  PACKAGE_VULKAN_LOADER PACKAGE_WAYLAND PACKAGE_THIMSY_SDL2 PACKAGE_THIMSY_SDL2_REAL PACKAGE_THIMSY_SDL3 PACKAGE_THIMSY_SESSION \
  PACKAGE_THIMSY_GPU_PACK PACKAGE_THIMSY_GPU_PACK_PANFROST PACKAGE_THIMSY_WPEWEBKIT PACKAGE_THIMSY_COG PACKAGE_SEEDLESSDS \
  PACKAGE_YABASANSHIRO2 PACKAGE_JOEY64 PACKAGE_RETROARCH PACKAGE_THIMSY_NANO DOWNLOAD_FORCE_CHECK_HASHES; do
  if grep -qx "BR2_$s=y" "$C"; then echo "  BR2_$s=y"; else echo "FAIL: BR2_$s is not set"; bad=1; fi
done
grep -E '^BR2_(cortex|aarch64|ARM_CPU|GCC_TARGET)' "$C" | sort || true
n=$(cat "$REPORT/$T"-*.log | grep -ac 'recursive dependency detected' || true); echo "Kconfig loops reported: $n"; [ "$n" = 0 ] || bad=1
echo "Mesa built: $(ls -d "$THIMSY_BUILD_DIR/output-$T"/build/mesa3d-* "$THIMSY_BUILD_DIR/output-$T"/build/wayland-protocols-* | xargs -n1 basename | tr '\n' ' ')"
exit $bad
