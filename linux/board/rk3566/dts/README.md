# RK3566 device-tree additions

Thimsy's own device-tree source for the RK3566 family. The ARCs' trees are
mainline's (`arch/arm64/boot/dts/rockchip/rk3566-anbernic-rg-arc-{d,s}.dts`,
with ROCKNIX's patches from `gpl/generated/rk3566/`); a file here reaches the
kernel through a patch in `gpl/board/rk3566/linux/patches/` that adds it to
the kernel tree and includes it. The board file is the source; the patch
carries a copy, and `linux/tests/test_deepsleep.py` fails when they differ.
After editing a file here, regenerate the patch's new-file hunk from it.

| File | Patch | Included from | What |
|---|---|---|---|
| `rk3566-anbernic-rg-arc-suspend.dtsi` | `0900-arm64-dts-rockchip-rg-arc-bl31-suspend.patch` | `rk3566-anbernic-rg-arc.dtsi` (both ARCs) | the `rockchip-suspend` node the pm-config driver (patch 0102) sends to BL31: sleep mode `0x5ec`, GPIO wake `0x10` (catch-up package DEEPSLEEP; `common/README.md`, "Sleep" and "BL31") |

Licence: `(GPL-2.0+ OR MIT)`, as mainline's Anbernic device trees.
