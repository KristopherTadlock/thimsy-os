# Thimsy OS: attribution for the art, fonts and sounds it ships

This file credits the images, fonts and sounds in the Thimsy OS images, for Android
and for Linux, with their work, author, source and license. [NOTICE](NOTICE) has the notices for the
code and the downloaded parts of the build. Paths starting `nano/` are in
`frameworks/base/cmds/gammaos-nano/` of the GammaOS source tree, and paths starting
`ps3xmb/` are in `nano/ps3xmb/`. They are installed in `/system/etc/nano_xmb/`.
On Linux `/system/etc` is `/usr/share/thimsy/system/etc`. What only the Linux image has
is under "Linux apps' icons" and "The Linux image's fonts and programs".

Files still to be replaced are not listed here; they are not covered by any license.

## Thimsy OS's own art

| work | where | author | license |
|---|---|---|---|
| The Thimsy logo, an elf in a thimble helmet raising a sword (`nano/bootscreen/thimsy.svg`, `docs/thimsy.png`) | Nano's boot screen (`/system/etc/nano_xmb/boot/logo.svg`), the bootloader's boot picture (`scripts/bootlogo.py`) | the Thimsy OS project | [CC BY-NC 4.0](https://creativecommons.org/licenses/by-nc/4.0/): free to use and redistribute, with credit to the Thimsy OS project; no commercial use |
| Android boot animation: the Thimsy logo fading in on Midnight blue (`mods/bootanimation/bootanimation.zip`, drawn by `tools/bootanimation/make_bootanimation.py`) | `/system/product/media/bootanimation.zip` (`mods/58-bootanimation.sh`) | the Thimsy OS project | as the logo |
| Controller drawings for the button map (`ps3xmb/controllers/svg/*.svg`, `controllers.json`, from `work/controller-art`) | Nano's button map (`/system/etc/nano_xmb/controllers/`, with its `LICENSE`) | the Thimsy OS project | CC BY-NC 4.0, credited as "Controller drawings by the Thimsy OS project, CC BY-NC 4.0" |
| The arcade panel drawings of the button map (`arcade1`..`arcade4`, `twinstick`, `dial`, `trackball`, `lightgun`, `driving`, `flight`: `ps3xmb/controllers/svg/` and their `controllers.json` entries, drawn by `tools/controller-art/arcade_panels.py` in the style of the `arcade6` and `neogeo` panels, build 44) | Nano's button map over an arcade game (`/system/etc/nano_xmb/controllers/`) | the Thimsy OS project | CC BY-NC 4.0, as the other controller drawings; the generator script is MIT, as `ps3xmb/controllers/LICENSE` says of the generator scripts |
| The Wii drawings of the button map (`wii_remote`, `wii_sideways`, `wii_classic`: `ps3xmb/controllers/svg/` and their `controllers.json` entries, drawn by `tools/controller-art/wii_drawings.py`, wiictl53) | Nano's button map over a Wii game (`/system/etc/nano_xmb/controllers/`) | the Thimsy OS project | CC BY-NC 4.0, as the other controller drawings; the generator script is MIT, as `ps3xmb/controllers/LICENSE` says of the generator scripts |
| Thimsy's Wii Remote profiles and per-game table for Dolphin (`mods/dolphin-wii/`, written by `tools/dolphin-wii/wii_layouts.py`, wiictl53) | Dolphin's `Config/Profiles/Wiimote/Thimsy *.ini` and `GameSettings/<id>.ini` (Nano writes them from `/system/etc/nano_dolphin_wii/`) | the Thimsy OS project | Apache 2.0, as the repository |
| Thimsy's sharp-bilinear shaders for the DS and 3DS screen profiles (`mods/ds-layouts/`: `watermelonds/thimsy/sharp-bilinear.slang` and `.slangp`, `azahar/thimsy-sharp-bilinear.glsl`, dslayout53), written for Thimsy after the public "sharp bilinear" technique by TheMaister and rsn8887 (libretro's `sharp-bilinear` shaders, which their authors released into the public domain); no code is copied from them | WatermelonDS's `files/retroarch-shaders/installed/thimsy/` and Azahar's `shaders/` (Nano copies them from `/system/etc/nano_ds_layouts/` while their options are on, `mods/59-ds-layouts.sh`) | The Thimsy OS project | Apache 2.0, as the repository |
| Thimsy's border shader (`mods/shaders/`: `gen_shaders.py` and the `thimsy-border` and `thimsy_border` files it writes), written for Thimsy; its sharp bilinear step follows sharp-bilinear-simple, the next row | As the next row, `/system/etc/nano_emu_shaders/ppsspp/`, and on Linux in RetroArch's and PPSSPP's shader folders | Thimsy; rsn8887 and TheMaister for the technique | Apache-2.0 |
| RetroArch's sharp-bilinear-simple shader (`mods/shaders/thimsy/`: `sharp-bilinear-simple.glslp` and `shaders/sharp-bilinear-simple.glsl` from libretro glsl-shaders `interpolation/` at 69d34290, `sharp-bilinear-simple.slangp` and `shaders/sharp-bilinear-simple.slang` from libretro slang-shaders `pixel-art-scaling/` at 3f4b8a35, unchanged; owner54-6) | `/system/etc/nano_shaders/`, copied by Nano into `/storage/emulated/0/GammaShader/thimsy/` (`mods/54-shaders.sh`) | rsn8887, based on TheMaister's | Public domain, as each file says |
| The metadata of every console picture (`mods/console-pictures/metadata-global`, `metadata-custom`) | the Colorful theme's system view (`/system/etc/nano_esde_themes/colorful-simplified-es-de/_inc/systems/`, `mods/50-nano.sh`) | the Thimsy OS project | CC BY-NC 4.0, credited as "Console pictures by the Thimsy OS project" |
| Box art and title marquees of the pack-in games (`mods/pack-in-art`, drawn by `tools/pack-in-art/make_boxes.py` around each game's own pictures), and the screenshots and title screens captured from the games (`tools/pack-in-art/capture.py`) | `/sdcard/ES-DE` after setup | Thimsy OS, from each game's pictures | each game's license (below) |

The box art's lettering is drawn with Archivo Black, Russo One, Exo 2 and other
Google Fonts faces under the SIL Open Font License 1.1 (`make_boxes.py`, `STYLES`).
Only the pictures ship, not the fonts.

## Console pictures

The pictures Thimsy OS adds to the Colorful (Simplified) theme for the systems
it has no art for (`mods/console-pictures/images/`, installed in
`/system/etc/nano_esde_themes/colorful-simplified-es-de/_inc/systems/images/` by
`scripts/colorful_theme.sh`, on Android and on Linux) are made by the Thimsy OS project from the photos below, all
from Wikimedia Commons: each subject is cut out, scaled and placed on a
transparent background with a floor shadow, and screens show original pixel
scenes. A picture with a CC BY-SA source photo is under that CC BY-SA license;
the others are CC BY-NC 4.0, by the Thimsy OS project, with the photo credits
below. No freely licensed photo of the Elektor TV Games Computer was found, so
elektor shows a home-built microcomputer from an Elektor design of 1977 (an
SC/MP system, per the photo's file name). The pictures for Ports and Applications
(androidapps) have no photo: they are drawn by the Thimsy OS project
(`mods/console-pictures/drawings`), CC BY-NC 4.0. `mods/console-pictures/LICENSE`
(shipped as `_inc/systems/THIMSY-PICTURES-LICENSE.txt`) and
`mods/console-pictures/sources.json` hold the same data.

| picture | picture's license | source photo | author | photo's license | URL |
|---|---|---|---|---|---|
| advision | CC BY-SA 4.0 | Entex-AdventureVision.jpg | Rik1138 | CC BY-SA 4.0 | https://commons.wikimedia.org/wiki/File:Entex-AdventureVision.jpg |
| apf | CC BY-NC 4.0 | APF-M1000-FL.jpg | Evan-Amos | Public domain | https://commons.wikimedia.org/wiki/File:APF-M1000-FL.jpg |
| atom | CC BY-NC 4.0 | Acorn Atom 1981.jpg | Simon Inns | CC BY 2.0 | https://commons.wikimedia.org/wiki/File:Acorn_Atom_1981.jpg |
| cannonball | CC BY-SA 3.0 | Outrun-sit-down-cabinet.jpg | Liftarn | CC BY-SA 3.0 | https://commons.wikimedia.org/wiki/File:Outrun-sit-down-cabinet.jpg |
| cavestory | CC BY-NC 4.0 | ThinkPad X61 Tablet.jpg | Evan-Amos | Public domain | https://commons.wikimedia.org/wiki/File:ThinkPad_X61_Tablet.jpg |
| chip8 | CC BY-NC 4.0 | COSMAC ELF CHM.jpg | Michael Holley (Swtpc6800) | Public domain | https://commons.wikimedia.org/wiki/File:COSMAC_ELF_CHM.jpg |
| ebook | CC BY-NC 4.0 | Amazon-kindle-gen2.jpg | Evan-Amos | Public domain | https://commons.wikimedia.org/wiki/File:Amazon-kindle-gen2.jpg |
| elektor | CC BY-SA 2.0 de | SCMP Computer.jpg | Jörg Behrens | CC BY-SA 2.0 de | https://commons.wikimedia.org/wiki/File:SCMP_Computer.jpg |
| flashback | CC BY-NC 4.0 | Compaq Deskpro 386 16Mhz edit.jpg | Tecnoxarxa | CC0 | https://commons.wikimedia.org/wiki/File:Compaq_Deskpro_386_16Mhz_edit.jpg |
| idtech | CC BY-SA 2.0 | LG L194WT-SF LCD monitor.jpg | florisla | CC BY-SA 2.0 | https://commons.wikimedia.org/wiki/File:LG_L194WT-SF_LCD_monitor.jpg |
| idtech | CC BY-SA 2.0 | DellXPSGen4.png | NerdBoy1392 | Public domain | https://commons.wikimedia.org/wiki/File:DellXPSGen4.png |
| microvision | CC BY-NC 4.0 | Milton-Bradley-Microvision-Handheld-FL.png | Evan-Amos | Public domain | https://commons.wikimedia.org/wiki/File:Milton-Bradley-Microvision-Handheld-FL.png |
| moonlight | CC BY-SA 4.0 | Corsair 780T Gehäuse.jpg | Lucamon97 | CC0 | https://commons.wikimedia.org/wiki/File:Corsair_780T_Geh%C3%A4use.jpg |
| moonlight | CC BY-SA 4.0 | Steam Deck (front).png | Liam Dawe/GamingOnLinux, PNG version by VulcanSphere | CC BY-SA 4.0 | https://commons.wikimedia.org/wiki/File:Steam_Deck_(front).png |
| namcops2 | CC BY-NC 4.0 | Sega astro city candy cab.jpg | The real dog god | Public domain | https://commons.wikimedia.org/wiki/File:Sega_astro_city_candy_cab.jpg |
| pet | CC BY-NC 4.0 | Commodore PET 2001 (1).jpg | Alexander Svensson | CC BY 2.0 | https://commons.wikimedia.org/wiki/File:Commodore_PET_2001_(1).jpg |
| pico | CC BY-SA 4.0 | SEGA Pico folded.png | Tagg the Wolf | CC BY-SA 4.0 | https://commons.wikimedia.org/wiki/File:SEGA_Pico_folded.png |
| quake | CC BY-SA 4.0 | Gateway 2000.jpg | MBlairMartin | CC BY-SA 4.0 | https://commons.wikimedia.org/wiki/File:Gateway_2000.jpg |
| quake2 | CC BY-SA 4.0 | IBM Aptiva 2144-M51.jpg | Ruben de Rijcke | CC BY-SA 4.0 | https://commons.wikimedia.org/wiki/File:IBM_Aptiva_2144-M51.jpg |
| studio2 | CC BY-NC 4.0 | RCA-Studio-II-FL.jpg | Evan-Amos | Public domain | https://commons.wikimedia.org/wiki/File:RCA-Studio-II-FL.jpg |
| switch2 | CC BY-SA 4.0 | Nintendo Switch 2 in Docking Console.jpg | Crisco 1492 | CC BY-SA 4.0 | https://commons.wikimedia.org/wiki/File:Nintendo_Switch_2_in_Docking_Console.jpg |
| varcade | CC BY-SA 2.0 | "Custom" multigame arcade cabinet (2137119547).jpg | Lukas Mathis | CC BY-SA 2.0 | https://commons.wikimedia.org/wiki/File:%22Custom%22_multigame_arcade_cabinet_(2137119547).jpg |
| vc4000 | CC BY-NC 4.0 | Interton-Electronic-VC-4000-Console-01.jpg | Evan-Amos | Public domain | https://commons.wikimedia.org/wiki/File:Interton-Electronic-VC-4000-Console-01.jpg |
| videos | CC BY-NC 4.0 | Projection-screen-home.jpg | Derek Jensen (Tysto) | Public domain | https://commons.wikimedia.org/wiki/File:Projection-screen-home.jpg |
| videos | CC BY-NC 4.0 | 8mm-projector hg.jpg | Hannes Grobe | CC BY 3.0 | https://commons.wikimedia.org/wiki/File:8mm-projector_hg.jpg |
| xcloud | CC BY-SA 4.0 | Google Pixel 8 Rose front.jpg | IXTA9839 | CC BY-SA 4.0 | https://commons.wikimedia.org/wiki/File:Google_Pixel_8_Rose_front.jpg |
| xcloud | CC BY-SA 4.0 | Xbox-360-Controller-Black.jpg | Evan-Amos | Public domain | https://commons.wikimedia.org/wiki/File:Xbox-360-Controller-Black.jpg |

## Pack-in games' pictures

Each game's box art, screenshot, title screen and marquee is under that game's
license. They are either drawn or captured for Thimsy OS (above) or downloaded from
the game's own project. [PACK-IN-GAMES.txt](PACK-IN-GAMES.txt) and
`mods/pack-in-media.txt` give the source and license of each picture, and
`mods/rom-licenses` has each game's license file. The Linux image has them in
`/usr/share/thimsy/pack-ins/`.

| system | game and authors | license | source |
|---|---|---|---|
| Game Boy | Big2Small, by Matthew D. Steele | GPL-3.0; art and music from CC0 and public-domain sources | https://github.com/mdsteele/big2small |
| Game Boy Color | Tobu Tobu Girl Deluxe, by Tangram Games (music by potato-tan) | code MIT; art, text, sound and music CC BY 4.0 | https://github.com/SimonLarsen/tobutobugirl-dx |
| Game Boy Advance | The Hat Chooses the Wizard, by Corwin Kuiper and Gwilym Inzani | MPL-2.0; music "Sylvan Waltz" by Otto Halmén, CC BY 3.0 | https://github.com/agbrs/agb |
| PortMaster (the Linux image only) | Mr. Rescue, by Tangram Games; port by Kompaan and Wark91 | code Zlib; art, music and text CC BY-SA 3.0 | https://github.com/SimonLarsen/mrrescue, https://github.com/PortsMaster/PortMaster-New |
| Nintendo DS | Blimp Chicken DS, by TJ M | CC0 1.0 | https://github.com/My-name-is-TJ/blimp-chicken-ds |
| GameCube (Android; builds with Dolphin only) | Vacpyre, by Martin Holtkamp (Solarscape Games) | MIT | https://github.com/mholtkamp/vacpyre |
| Wii (Android; builds with Dolphin only) | chro.mono, by Thomas Perl (Wii port by Alberto Mardegan) | GPL-2.0 or later; music CC0, sound effects CC BY 3.0 / CC0, font SIL OFL, all credited in the game | https://github.com/mardy/chromono |
| Nintendo 3DS (Android; builds with Azahar only) | Anarch, by Miloslav Číž (drummyfish); 3DS port by blitzdoughnuts | CC0 plus a waiver of all rights | https://gitlab.com/drummyfish/anarch |
| ScummVM | Beneath a Steel Sky, by Revolution Software (backgrounds by Dave Gibbons) | freeware, free redistribution with its readme and notices; content (C) Revolution Software | https://www.scummvm.org/games/#games-sky |
| NES | Lala the Magical, by The Mojon Twins | CC BY-NC-SA 3.0 | https://www.mojontwins.com/juegos_mojonos/lala-the-magical/ |
| SNES | Super Sudoku, by Raphaël Assenat | MIT | https://github.com/raphnet/super_sudoku |
| Virtual Boy | VUEngine Platformer Demo, by Jorge Eremiev and Christian Radke | MIT | https://github.com/VUEngine/VUEngine-Platformer-Demo |
| Master System | Gravity Beam: Master Gaiden, by Mathew Carr | BSD-3-Clause | https://www.smspower.org/Homebrew/GravityBeamMasterGaiden-SMS |
| Game Gear | Waternet, by Willems Davy | MIT | https://github.com/joyrider3774/waternet |
| Genesis / Mega Drive | Miniplanets REMIX, by Javier Degirolmo (Sik) | zlib | https://github.com/sikthehedgehog/miniplanets |
| Sega 32X | Dungeons of Noudar 3D, 32X port by Haroldo O. Pinheiro of Daniel Monteiro's game | BSD-2-Clause | https://github.com/haroldo-ok/noudar-32x |
| Dreamcast | Demon Bazooka, by Rich Stokes | MIT | https://github.com/richstokes/dreamcast-homebrew |
| PC Engine / TurboGrafx-16 | Worm, by Andy McCall | CC BY-NC 4.0 | https://github.com/andymccall/worm |
| Neo Geo Pocket Color | Stargunner, by Tixul | MIT (Copyright (c) 2026 NGPC Template Contributors) | https://github.com/Tixul/Stargunner |
| PSP | KłełeAtoms, by Nightwolf-47 | MIT | https://github.com/Nightwolf-47/KleleAtoms-PSP |
| PICO-8 | Cherry Bomb, by Krystian Majewski (music by Sebastian Haßler) | CC BY-NC-SA 4.0 | https://www.lexaloffle.com/bbs/?pid=cherrybomb |
| Atari 2600 | 2048 2600, by Carlos Duarte do Nascimento (cartridge label by Chester) | MIT | https://github.com/chesterbr/2048-2600 |
| Atari 5200 | Curse of the Lost Miner, by BAHA Software (Michael Kalouš) | public domain | https://github.com/baktragh/culomin_sources |
| Atari 7800 | robotfindskitten, by Thomas Mathys | GPL-2.0 or later | https://robotfindskitten.org/download/Atari7800/ |

## Linux apps' icons

The pictures Nano's Applications list shows on Linux (`/usr/share/thimsy/app-icons/`). None
is in this repository: each program's package takes its project's own icon from the source
it is built from and `linux/tools/app_icon.py` fits it into 256 x 256.

| app | picture | author | source | license |
|---|---|---|---|---|
| PPSSPP | `icons/hicolor/256x256/apps/ppsspp.png` | the PPSSPP project | https://github.com/hrydgard/ppsspp | GPL-2.0 or later |
| Flycast | `shell/linux/flycast.png` | the Flycast project | https://github.com/flyinghead/flycast | GPL-2.0 |
| ScummVM | `dists/snap/snap/gui/scummvm.png` | the ScummVM Team (logo by Jean Marc Gimenez, SVG by David Jensen: its AUTHORS) | https://github.com/scummvm/scummvm | GPL-3.0 or later |
| Joey64 | `branding/joey64/out/joey64-icon-512.png` | Joey64; its letters are traced from Rubik (The Rubik Project Authors) | https://github.com/KristopherTadlock/Joey64 | GPL-3.0 or later; Rubik SIL Open Font License 1.1 |
| hakuX | `android/app/src/main/ic_launcher-playstore.png` | the hakuX project (izzy2lost and Ryan Fandango's repository) | https://github.com/KristopherTadlock/hakuX | GPL-3.0 or later |
| Pocket Native | `engine/icon.png` | Thimsy OS contributors (the fork's own plain icon, not upstream's logo) | https://github.com/KristopherTadlock/pocket-native | MIT |
| RetroArch | `media/ico_src/icon256.png` | the libretro project and the RetroArch contributors | https://github.com/libretro/RetroArch | GPL-3.0 or later |
| PortMaster | `PortMaster/trimui/icon.png` | the PortMaster project | https://github.com/PortsMaster/PortMaster-GUI | MIT |
| Web Browser | `data/cog.png` | Igalia and the Cog contributors | https://github.com/Igalia/cog | MIT |

## The Linux image's fonts and programs

The fonts Nano uses on Linux (`/usr/share/fonts/thimsy/`, `linux/package/thimsy-fonts`):

| font | files | author | source | license |
|---|---|---|---|---|
| Roboto 2.138 | `Roboto-Regular.ttf` (also as `DroidSans.ttf`); `Roboto-Bold.ttf` only in the boot screen's picture, which is drawn when the image is built | Google | https://github.com/googlefonts/roboto | Apache-2.0 |
| Noto Sans CJK 2.004 | `NotoSansCJK-Regular.ttc` | the Noto project | https://github.com/notofonts/noto-cjk | SIL Open Font License 1.1 |
| Noto Naskh Arabic 2.018 | `NotoNaskhArabic-Regular.ttf` | the Noto project | https://github.com/notofonts/arabic | SIL Open Font License 1.1 |
| Noto Sans Thai 2.002 | `NotoSansThai-Regular.ttf` | the Noto project | https://github.com/notofonts/thai | SIL Open Font License 1.1 |
| Noto Sans Hebrew 3.001 | `NotoSansHebrew-Regular.ttf` | the Noto project | https://github.com/notofonts/hebrew | SIL Open Font License 1.1 |
| DejaVu 2.37 | `DejaVuSansMono.ttf` | the DejaVu project, on Bitstream Vera | https://github.com/dejavu-fonts/dejavu-fonts | Bitstream Vera licence; DejaVu's changes are in the public domain |
| Noto Emoji 2.047 | `NotoColorEmoji.ttf` | the Noto project | https://github.com/googlefonts/noto-emoji | SIL Open Font License 1.1 |

On both images `/system/etc/nano_xmb/fontpack/nano-fonts.pack` holds the common Japanese, Korean and Chinese
characters of the image's own `NotoSansCJK-Regular.ttc` (Noto Sans CJK, Copyright 2014-2021 Adobe) and a few
symbols of it and of `dsvecnum.ttf` (Rounded M+ 1c Medium, Copyright 2016 The Rounded M+ Project Authors),
copied out of the fonts unchanged when the image is built (`nano/fontpack`). It is under the SIL Open Font
License 1.1 as they are, with its text beside it (`OFL.txt`); neither font declares a Reserved Font Name.

These programs come with pictures, fonts or sounds of their own, by their projects and
those they took them from. The table has the license each package states
(`linux/package/<package>`); it was not checked file by file. The source and the license
files of every package are kept with the build (`legal-info`).

| program | package | source | license the package states |
|---|---|---|---|
| RetroArch's menu assets (the fonts, `glui`, `ozone`, `pkg` and `rgui` folders and XMB's monochrome theme), in `/usr/share/retroarch/assets/` | `retroarch-assets` | https://github.com/libretro/retroarch-assets | CC BY 4.0 |
| PPSSPP | `ppsspp` | https://github.com/hrydgard/ppsspp | GPL-2.0 or later |
| Flycast | `flycast` | https://github.com/flyinghead/flycast | GPL-2.0 |
| ScummVM, with its themes and its General MIDI sound font | `scummvm` | https://github.com/scummvm/scummvm | GPL-3.0 or later |
| Mupen64Plus | `mupen64plus` | https://github.com/mupen64plus/mupen64plus-core | GPL-2.0 or later |
| hakuX | `hakux` | https://github.com/KristopherTadlock/hakuX | Roboto: SIL Open Font License 1.1; hakuX: GPL-3.0 or later |
| Pocket Native. Multiplayer code from Pocket Native by whovian (https://github.com/whovian64/pocket-native) | `pocket-native` | https://github.com/KristopherTadlock/pocket-native | Pocket Native: MIT, its multiplayer code GPL-3.0 or later; system font and Mii placeholder (from Azahar): GPL-2.0; Montserrat: SIL Open Font License 1.1 |
| Joey64 | `joey64` | https://github.com/KristopherTadlock/Joey64 | Rubik and Noto Sans CJK: SIL Open Font License 1.1; Tabler icons: MIT; Joey64: GPL-3.0 or later |
| SeedlessDS | `seedlessds` | https://github.com/KristopherTadlock/SeedlessDS | Manrope and Space Grotesk: SIL Open Font License 1.1; Dear ImGui's built-in fonts: MIT; SeedlessDS: GPL-3.0 or later |
| YabaSanshiro 2 | `yabasanshiro2` | https://www.yabasanshiro.com/download | Roboto: Apache-2.0; YabaSanshiro 2: GPL-2.0 or later |
| PortMaster | `thimsy-portmaster` | https://github.com/PortsMaster/PortMaster-GUI | its fonts: SIL Open Font License 1.1; PortMaster: MIT (its text and PortMaster's disclaimer: `/usr/share/thimsy/portmaster/licenses/`) |
| PortMaster's lists of ports | `thimsy-portmaster` | https://github.com/PortsMaster/PortMaster-New, https://github.com/PortsMaster-MV/PortMaster-MV-New | MIT |

## GammaOS Nano

| work | files | author | source | license |
|---|---|---|---|---|
| RetroArch "Monochrome" system icons | `ps3xmb/icons_retroarch/*.png` (849), and the copies built into Nano (`nano/xmb_icons.h`) | the libretro project and the retroarch-assets contributors | https://github.com/libretro/retroarch-assets | CC BY 4.0 |
| Earth maps for the Time Zone and music globes (Blue Marble, Earth's City Lights; origin inferred from their content) | `ps3xmb/globe/earth_day.png`, `earth_night.png`, `earth_clouds.png` | NASA Goddard Space Flight Center (Blue Marble: Reto Stöckli; City Lights: data by Marc Imhoff (NASA GSFC) and Christopher Elvidge (NOAA NGDC), image by Craig Mayhew and Robert Simmon) | https://visibleearth.nasa.gov | public domain (NASA asks for credit) |
| Settings and status bar icons, rasterised from Android's vector icons | `ps3xmb/icons_ui/*.png`, `ps3xmb/nds/nds_sb_*.png`, `nano/NanoMenuSbIcons.h` | The Android Open Source Project | https://source.android.com | Apache-2.0 |
| ES-DE's help glyphs, controller, badge and system status icons | `nano_esde_assets/{help,controllers,badges}/*.svg`, `ps3xmb/systemstatus/*.svg` | ES-DE (Copyright Northwestern Software AB, Leon Styhre, Alec Lofquist); the status icons are based on Phosphor Icons | https://gitlab.com/es-de/emulationstation-de, https://phosphoricons.com | MIT |
| Font Awesome 4.7.0 (icon glyphs) | `ps3xmb/fonts/fontawesome-webfont.ttf` | Dave Gandy | https://github.com/FortAwesome/Font-Awesome/tree/v4.7.0 | SIL Open Font License 1.1 |
| Noto Sans Mono, rasterised to an 8x16 bitmap font (the CPU Quick Menu's fallback text) | `nano/NanoBitmapFont.h` (glyph data; made by `nano/tools/gen_bitmap_font.c`) | Copyright 2022 The Noto Project Authors | https://github.com/notofonts/latin-greek-cyrillic | SIL Open Font License 1.1 (the glyph data; the rest of the file is Apache-2.0) |
| Rounded M+ 1c Medium (the DSi theme's digits) | `ps3xmb/nds/dsvecnum.ttf` | Copyright 2016 The Rounded M+ Project Authors | http://jikasei.me/ | SIL Open Font License 1.1 |
| Barlow Semi Condensed Medium and SemiBold, in place of Akrobat (ES-DE's default face) | `/system/etc/nano_xmb/fonts/akrobat-regular.ttf`, `akrobat-semibold.ttf`, with `Barlow-OFL.txt` (`mods/50-nano.sh`) | Copyright 2017 The Barlow Project Authors (Jeremy Tribby) | https://github.com/jpt/barlow/tree/1.422 | SIL Open Font License 1.1 |
| Minima theme sounds | `ps3xmb/audio/minima_{cursor,ok,back,drill,error}.wav` | GammaOS (TheGammaSqueeze) | https://github.com/TheGammaSqueeze/GammaOSNext | Apache-2.0 |
| "Retro Arcade Game Music" (the GammaEQ preview loop) | `ps3xmb/audio/preview.wav`, and `preview_fast.wav` in GammaEQ | original_soundtrack (Viacheslav Starostin) | https://pixabay.com/music/upbeat-retro-arcade-game-music-408074/ | Pixabay Content License |
| "Computer Startup Sound Effect" (the ES-DE home's startup sound) | `/system/etc/nano_xmb/audio/esde_boot.mp3` (`scripts/boot_sound.sh`, for both builds) | Dragon Studio | https://pixabay.com/sound-effects/film-special-effects-computer-startup-sound-effect-312870/ | Pixabay Content License |
| Daijishou platform definitions (data, not art) | `ps3xmb/daijishou/*.json` | Copyright (c) 2022 TapiocaFox (Yves Chen) | https://github.com/TapiocaFox/Daijishou | MIT |

The license texts of Font Awesome, Rounded M+, ES-DE's icons (with Phosphor Icons') and Daijishou are in
`mods/licenses/`; the Android image has them in `/system/etc/thimsy-licenses/`.

The Pixabay Content License allows use in a product such as this one without
credit; it does not allow selling or distributing the sound on its own.

## ES-DE themes

### Colorful (Simplified)

`/system/etc/nano_esde_themes/colorful-simplified-es-de/` (on Linux under
`/usr/share/thimsy/system/etc/`), downloaded and prepared by `scripts/colorful_theme.sh`,
which `mods/50-nano.sh` and `linux/build.sh` run: [Colorful (Simplified)](https://github.com/anthonycaccese/colorful-simplified-es-de)
for ES-DE by ant (anthonycaccese), based on the Colorful theme for LaunchBox by
[viking](https://forums.launchbox-app.com/profile/70421-viking/) and
[faeran](https://forums.launchbox-app.com/profile/76940-faeran/). License:
Creative Commons Attribution-NonCommercial-ShareAlike 2.0
(https://creativecommons.org/licenses/by-nc-sa/2.0/). The theme's own README, with its
credits, is installed with it.

The theme's credits:

- Most artwork originally created by [viking](https://forums.launchbox-app.com/profile/70421-viking/)
  and [faeran](https://forums.launchbox-app.com/files/file/2081-colorful-bigbox-theme). That covers
  the system pictures (`_inc/systems/images/*.webp`), the theme's icons and images (`_inc/images`)
  and its sounds (`_inc/sounds`).
- Systems that did not exist in the Colorful set: some were sourced from the work of
  [g-spawn](https://github.com/g-spawnPL) for the [ckau-book](https://github.com/CkauNui/ckau-book/tree/master)
  theme, edited to add transparency.
- OpenBOR sprites (`openbor.webp`) originally created by [DOA687](https://www.deviantart.com/doa687).
- M.U.G.E.N. sprites (`mugen.webp`) originally created by
  [mpadillathespriter](https://www.deviantart.com/mpadillathespriter).
- EasyRPG artwork (`easyrpg.webp`) originally created by [SeraphCircle](https://twitter.com/SeraphCircle).
- Doom artwork (`doom.webp`) originally created by [azakachi-rd-17](https://www.deviantart.com/azakachi-rd-17).
- LowresNX artwork (`lowresnx.webp`) by
  [Duimon](https://forums.libretro.com/t/duimon-hsm-mega-bezel-graphics-and-presets-feedback-and-updates/28146/1049).
- The base folder image of the All Games, Favorites, Last Played and Custom Collections pictures
  (`auto-allgames.webp`, `auto-favorites.webp`, `auto-lastplayed.webp`, `custom-collections.webp`)
  was sourced from [Rick Patrick](https://www.softicons.com/designers/rick-patrick).
- The icons on those folder pictures were sourced from [FontAwesome](https://fontawesome.com/search?o=r&m=free)
  (Font Awesome Free icons, CC BY 4.0).

The other artists' pictures carry no license of their own; they ship as part of the
theme's release.

The system pictures show consoles, their screens and their makers' marks, which belong
to their respective owners (see Third-party marks below).

`colorful-tiles-es-de/` beside it is Thimsy OS's copy of that tree with the platforms as a grid of tiles
(`scripts/colorful_tiles.py`), under the same license and credits.

Changes in Thimsy OS's copy (also noted at the end of its README):

- The Gilroy font (Radomir Tinkov, commercial) is replaced by
  [Urbanist](https://github.com/coreyhu/Urbanist/releases/tag/1.330) 1.330 (Light, Regular,
  SemiBold, Bold), Copyright 2024 The Urbanist Project Authors, SIL Open Font License 1.1
  (`_inc/fonts/Urbanist-OFL.txt`).
- The help bar's Akrobat Bold (Fontfabric) is replaced by
  [Barlow](https://github.com/jpt/barlow/tree/1.422) Semi Condensed Bold 1.422, Copyright 2017 The
  Barlow Project Authors, SIL Open Font License 1.1 (`_inc/fonts/Barlow-OFL.txt`).
- `quake.webp`, a Quake Champions render credited to noorkabir (imgbin.com), is removed: its
  rights are id Software's. The Quake system shows a Thimsy OS console picture instead (see
  "Console pictures"), as do the catalog systems the theme has no art for.
- `ports.webp`, an IBM PC, and `androidapps.webp`, two phones, are replaced by
  drawings by the Thimsy OS project.

## Android and the GammaOS base

| work | files | author | license |
|---|---|---|---|
| System fonts (Roboto, Noto, Lato, Rubik and others); Roboto also draws the boot screen's text | `/system/fonts/*`, `/system/product/fonts/*` | Google, The Android Open Source Project, LineageOS, and each font's authors | Apache-2.0 or SIL Open Font License 1.1 |
| Ringtones, alarms, notifications and UI sounds | `/system/product/media/audio/**` | The Android Open Source Project, LineageOS | Apache-2.0 |
| Charging sound (Linux) | `linux/board/common/rootfs-overlay/usr/share/thimsy/sounds/charging.wav` | The Android Open Source Project (`android-15.0.0_r1`) | Apache-2.0 |
| Charger images | `/system/etc/res/images/charger/battery_{fail,scale}.png` | The Android Open Source Project | Apache-2.0 |

## Third-party marks

These ship as parts of the themes above and belong to their owners. They are used to
name the systems they stand for:

- the console product photos, screens and marks in Colorful's system pictures (for example
  `ps2.webp` shows a Sony TV, a PlayStation 2 and its boot screen);
- the PlayStation, Xbox and Nintendo face-button glyphs in ES-DE's help icons.

## Logo

The Thimsy logo (`installer/app/tool/thimsy.svg`) is Thimsy's own. It replaces GammaOS's cube "G" in the boot animation, the bootloader's boot picture, Nano's boot screen, the installer's icons and the Settings > Handheld settings icon. Nothing of GammaOS's mark is drawn or shipped in those places.
