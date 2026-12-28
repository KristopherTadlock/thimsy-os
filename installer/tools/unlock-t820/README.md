# T820 unlock component (bundled, third-party)

The six binary files in this folder are the payload files the
published `UnlockBootloader` package's unlock sequence loads for
Unisoc T820 devices, bundled with the Windows installer so the
unlock runs with no folder asked for. The tool that loads them is
Thimsy's own native `thimsy-unlock-t820` (built from
`installer/tools/unlock-t820-native/` in CI, copied beside these
payloads when packaging); the package's own `spd_dump.exe` and
Unisoc's `Channel9.dll` are not included and nothing loads them
(the flashing `spd_dump`/`Channel9.dll` are separate). The
engine hash-checks every file against the per-file pins in the catalog
(`installer/catalog/devices/anbernic-rg-cube.yaml`,
`guides.unlock.component.files`) before any unlock step; `SHA256SUMS`
here carries the same pins, and an engine test keeps the two — and the
files themselves — in step. CI verifies `SHA256SUMS` and ships these
files in the Windows artifact's `engine/tools/unlock-t820/`.

## Provenance

Taken unchanged from `UnlockBootloader/` in `UnisocTools.7z` as
GammaOS distributes it:

- Source: https://github.com/TheGammaSqueeze/GammaOSNext/releases/download/v.1.0.0-T820/UnisocTools.7z
- Archive SHA-256: `5caa80610ce86aebfc572815df76b2270d3d3a59ada0e2796eb2e79e7c985e75`
  (the same pin as `UNISOC_TOOLS_SHA256` in
  `.github/workflows/installer.yml`, verified before extraction on
  2026-12-26)
- Only the six payload files below are kept here (the package's
  `spd_dump.exe`/`Channel9.dll` were removed once the native tool
  replaced them; git history retains them); the rest of the package
  (`.bat` files, `nr_fixnv*.img`, `pgpt.bin`, `spd_dump.pdb`,
  `chsize.exe`, `libusb-1.0.dll`, the `-dl`/`-sign` FDL variants) is
  not included, because the unlock sequence the catalog runs loads
  none of it.

| File | Bytes | SHA-256 |
|---|---:|---|
| `custom_exec_no_verify_65012f48.bin` | 96 | `a22242fd44ee4c9139168b92e3d3cb963a1ab21730ae599b5468c29d40b5228e` |
| `fdl1-boot.bin` | 55816 | `e756cd06a373a029f45862c4f0f9a3b9d5bdfedfa0958e3f0aa131aeac8fdae8` |
| `fdl2-cboot.bin` | 1078984 | `eee2924d01d9e20256b4482958355c645079c6725095033d536772bdb3c12c0e` |
| `trustos_a.bin` | 5035672 | `b74f31ddd275ef2fadf9d918d5348c23d99591aa133673c1018b6c64f25f0807` |
| `teecfg_a.bin` | 124568 | `a465bfb2785dadf652504cd04f193e1f955bdca1d0335282048ee4e0f8d3fadc` |
| `sml_a.bin` | 142216 | `f3f2fcfa3a18905f61a77436023d977a3ed0391c4c68fb8e4ca29c20a498e14e` |

## Licence

These files are not Thimsy's and are not covered by Thimsy's licence.
They are proprietary third-party binaries (Unisoc's, as distributed in
GammaOS's UnisocTools) and the upstream carries no redistribution
licence for them. They are committed to this public repository and
shipped in the Windows installer by the project owner's explicit
decision on 2026-12-26, knowing they are proprietary and unlicensed,
so that the unlock works out of the box; that decision grants no
rights in the files to anyone else.

## Updating

Replace the files, `SHA256SUMS`, this table, and the catalog pins
together, from a hash-verified archive, and record the new source
above. The engine test
(`bundled_unlock_component_pins_match_sha256sums`) fails if the
catalog pins, `SHA256SUMS`, and the committed files disagree.
