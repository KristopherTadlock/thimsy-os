# Pictures, fonts and lists of others that Nano shows, kept here

`nano_tree.py fetch` takes these files from here and not from GammaOS's repository. They are byte for
byte the files Nano's base has, at the same paths, so both images stay as they are. They can't lie in
`nano/`: that folder has only what differs from the base.

| Files | From | Compared with it |
|---|---|---|
| `ps3xmb/icons_retroarch/` (849) | [retroarch-assets](https://github.com/libretro/retroarch-assets) v1.22.0, `xmb/monochrome/png` | all the same |
| `nano_esde_assets/` (111), `ps3xmb/systemstatus/` (8) | [ES-DE](https://gitlab.com/es-de/emulationstation-de) v3.4.0, `resources/graphics` | all the same |
| `ps3xmb/fonts/fontawesome-webfont.ttf` | [Font Awesome](https://github.com/FortAwesome/Font-Awesome) v4.7.0 | the same |
| `ps3xmb/daijishou/` (68) | [Daijishou](https://github.com/TapiocaFox/Daijishou) at `d8e245415cf9c4362a8454d3d715c4ec1c282904` | the same, but `ArcadeVertical.json` is not in that commit |
| `ps3xmb/globe/` (3) | NASA's Blue Marble and City Lights | the exact source files were not found |
| `ps3xmb/icons_ui/` (22) | Android's vector icons, drawn as pictures by GammaOS | no such files elsewhere |
| `ps3xmb/nds/dsvecnum.ttf` | Rounded M+ 1c Medium | the exact source file was not found |

Authors and licences: `ATTRIBUTION.md`, "GammaOS Nano", and `mods/licenses/`.
`tests/unit/test_own_assets.py` checks that each file is still the base's.

Nano's other files that come from GammaOS's repository are the pictures and sounds still to be
replaced, and sources that Linux does not build (`docs/lineage-base.md`, section 5).
