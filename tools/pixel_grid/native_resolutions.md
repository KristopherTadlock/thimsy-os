# Native resolutions for the pixel-grid detector

Research date: 2026-12-08. The table is in `native_resolutions.csv` (570 rows). Each row is one frame
size that a system or emulator hands to the screen, with its mode, kind, emulator, how common it is
and a source. Most sources are the emulators' own source files on GitHub (master or a pinned commit),
read as web pages. Nothing was downloaded or built.

Systems covered are the ones Thimsy ships or lists (`mods/nano-systems.txt`,
`mods/esde-emulators.txt`, `mods/retroarch-cores.txt`, `BIOS.md`), plus the owner's minimum list:

- **Nintendo:** NES/FDS, SNES, N64, GameCube/Wii, GB/GBC, GBA, NDS, 3DS, Virtual Boy, Pokemon Mini.
- **Sega:** SMS, Game Gear, Genesis/Sega CD, 32X, Saturn, Dreamcast.
- **Sony:** PS1, PS2, PSP, Vita.
- **Others:** Xbox, PCE/PCE-CD, Neo Geo, NGP, WonderSwan, Lynx, 2600/5200/7800, Jaguar, 3DO,
  ColecoVision, Intellivision, MSX, PICO-8, ScummVM/DOS.
- **Arcade:** MAME and FBNeo.

## How to read the sizes

- A row is the **frame**, not the TV picture. With a crop or border option, the frame is the cropped
  or padded size. For example, NES 256x240 becomes 256x224 with FCEUmm's default crop and 240x224
  with 8 px cut on every side.
- Values that only exist after a filter or upscale (`internal-scale`) are true high-resolution
  renders. They have no native-pixel grid at the base size.
- Vertical arcade rows are written as the tally lists them (e.g. 224x256). Every value can appear on
  either axis.

## Counts

Distinct values per kind. A value can belong to several kinds, so the kind rows do not add up to the
total.

| Kind | Widths | Heights | Pairs |
|---|---:|---:|---:|
| native | 27 | 32 | 69 |
| interlaced | 8 | 7 | 26 |
| hires | 10 | 15 | 26 |
| crop-overscan | 14 | 13 | 40 |
| emulator-crop | 11 | 9 | 22 |
| border | 32 | 13 | 56 |
| internal-scale | 44 | 56 | 93 |
| arcade | 25 | 17 | 56 |
| **Total** | **102** | **98** | **297** |
| Base only (native + interlaced + hires + arcade) | 43 | 47 | 146 |
| Rows marked `common` high or medium | 42 | 46 | 110 |
| All values ≤ 720 (the panel) | 74 | 65 | 234 |

Both axes together, values ≤ 720: 102 distinct numbers.

## Distinct widths

The suffixes mark where a value comes from:
- No suffix: a base value (hardware, native, interlaced, hires or arcade).
- **c:** only from a crop, an emulator crop or a border.
- **s:** only from internal scaling or a filter.

96, 102, 112c, 128, 144, 152c, 159, 160, 192, 208, 216, 224, 232c, 240, 248, 256, 272c, 279c, 280c,
281c, 284c, 288, 292, 300c, 304, 320, 324c, 326, 330c, 336, 344, 345, 348c, 349c, 350c, 351c, 352,
360, 365c, 366c, 368, 384, 399c, 400, 401c, 432, 448, 480, 496, 500, 508, 512, 528c, 536c, 544c,
559c, 560c, 562c, 564c, 568s, 576s, 602c, 608, 624c, 638, 640, 660c, 672s, 698c, 700c, 703c, 704,
711c, 720, 768, 800s, 854s, 960, 1024, 1200s, 1280, 1408s, 1440s, 1536s, 1600s, 1792s, 1920, 2048s,
2160s, 2240s, 2400s, 2560s, 2816s, 2880s, 3200s, 3360s, 3520s, 3840s, 4320s, 4800s, 5120s, 5760s

602 is the Blargg NTSC-filter width (NES and SNES). It is flagged `c` only because Nestopia's default
row is a crop row. 528 and 544 are blueMSX 512-wide modes, with and without the border.

## Distinct heights

64, 96, 102, 112c, 120s, 128, 144, 152, 160, 180c, 192, 200, 204c, 208c, 210, 212, 216c, 223, 224,
228, 232, 236c, 237c, 239, 240, 243c, 248, 250, 254, 255, 256, 264, 268c, 272, 274, 280, 288, 320,
336s, 348, 350, 360s, 368, 384, 400, 408, 416, 424, 432c, 448, 456, 472c, 478, 480, 512, 524, 528,
536c, 544, 560s, 576, 600s, 672s, 680s, 720, 768s, 816s, 896s, 960s, 1056s, 1080, 1088s, 1120s,
1200s, 1344s, 1360s, 1440s, 1536s, 1568s, 1584s, 1620s, 1632s, 1680s, 1792s, 1904s, 1920s, 2112s,
2160s, 2176s, 2400s, 2448s, 2640s, 2720s, 2880s, 3168s, 3240s, 3840s, 4320s

**224 is the most important crop result.** It is a base value (Genesis, SNES, arcade), but it is also
what these defaults produce:
- NES: FCEUmm and Nestopia.
- SNES: Snes9x and bsnes.
- PS1: DuckStation's default "Only Overscan Area" (NTSC; 448 when interlaced, 268/536 on PAL).

## Crop-overscan findings per emulator

Defaults come first, since those are the frames the detector will see most.

| Emulator | Default frame | Crop / border options and the frames they give | Symmetric? |
|---|---|---|---|
| **Mesen** (NES default) | 256x240 (no crop) | L/R 0-16, T/B 0-24 per side, **4 px steps**. Blargg filter 602x240; Bisqwit 2x/4x/8x = 512/1024/2048 x 240 | Per side |
| **FCEUmm** | **256x224** (T8/B8) | L/R 0-16, T/B 0-24 per side, **4 px steps** | Per side |
| **Nestopia** | **602x224** (T8/B8 + composite filter on by default) | L/R 0-16, T/B 0-24 per side, **1 px steps**. With the filter, the horizontal crop is ×7/3 in filter px (8+8 → 564) | Per side |
| **Snes9x** (SNES default) | **256x224** (crop "~8 px"; 239-line games cropped to 224) | 12 px → 216 (432 interlaced); 16 px → 208 (416); disabled → 239 (478), with 224-line games padded to 239; auto → the game's height. Width 256, 512 hi-res (Merge blend halves to 256), Blargg 602 | Top/bottom |
| **bsnes** | **256x224** (Show Overscan off cuts 16×(h/240) lines) | On: 256/512 x 240/480. HD Mode 7 n×: 256n x 224n (off) or 256n x 240n (on) | Top/bottom |
| **Genesis Plus GX** (MD/SMS/GG/CD default) | 320/256 x 224/240, SMS 256x192, GG 160x144 | Borders adds 14 px per side horizontally and pads vertically to 240 (NTSC) or 288 (PAL): T/B, L/R and Full give 240/288, 284/348 and 284x240 … 348x288. Hide SMS side borders → 248 or 240 wide. GG extended → 256x192. Double-field interlace → 448/480 | Yes |
| **PicoDrive** (32X) | 320x224/240; H32 256 (no border); SMS 248 when the game blanks column 0 | No crop options | n/a |
| **Beetle PSX HW** (PS1 default) | **Smart crop**: 256/320/366/512/640, following the game's display window, so widths vary per game; game's line count (240 typ.) | Off: 280/350/400/560/700 x 240/288. "Additional cropping" 1-20 px off the width. Scanlines NTSC 0-40 / 210-239, PAL 0-40 / 230-287 (1 px). BIOS logo fix 239→236 (478→472). Internal 1/2/4/8/16x | Width centred; scanlines per edge |
| **SwanStation** | **All Borders** (the game's own display area) | Overscan: 256/320/365/512/640 x 224 (PAL 268). None: 280/350/400/560/700 x 240; PAL 279/349/399/559/698 x 288. Internal 1-16x | Yes |
| **DuckStation** | **Only Overscan Area**: 256/320/365/512/640 x 224 (448i; PAL 268/536) | None: NTSC 280/350/400/560/700 x 240, PAL 281/351/401/562/703 x 288. Borders: the game's area. Fine crop: arbitrary per side, in video, internal or window px. Line/active start/end offsets are also arbitrary | Preset yes; fine crop per side |
| **PCSX ReARMed** | The game's display size (256-640 x 224-256/480) | "Hi-Res Downscaling" → 320x240. Horizontal overscan Auto/Hack gives "unusual" wider widths (not quantified). Manual height adjust -64…0 | n/a |
| **mupen64plus_next / GLideN64** | 640x480 render viewport | Overscan crop per side 0-50, **1 px steps**, in render px. Native res factor 1-8x | Per side |
| **M64Plus FZ** (N64 default) | 640x480 | 160x120 … 5760x4320, or "Native" (= screen) | n/a |
| **PPSSPP** | 480x272 × render multiple (Auto = output size) | 1x-10x. The Android HW scaler sets the surface to 1x-5x PSP | n/a |
| **ARMSX2** (PS2) | The game's display size (e.g. 640x448, 512x448) × upscale | Per-side crop 0-128 native px, **1 px steps**; Display Zoom 100-150% (symmetric); Show Overscan 711x480/576; upscale 0.25x-8x, including 1.25/1.5/1.75/2.25/2.5/2.75/3.5 | Crop per side; zoom symmetric |
| **Dolphin** (GC/Wii) | 640x528 EFB; the XFB is what is shown (640x480/448/528/576) | Internal 1x-6x on Android. Crop to aspect ratio; Custom crop L/R 0-640, T/B 0-528, 1 native px × scale | Per side |
| **Flycast** (DC) | 640x480 | Half, x1.25 … x20 (agent list). Widescreen hack 854x480. 240-line content → 640x240 at Native | n/a |
| **Beetle PCE Fast** | 256 / 352 / 512 canvas x 240 (lines 3-242) | hoverscan 300-352, step 2, symmetric (7 MHz only); first line 0-40, last 208-242 (1 px) | Yes / per edge |
| **Beetle Saturn** | 330 (320 + bars) / 352 / 660 / 704 x 224 (PAL 256) | Horizontal overscan mask 0-60, step 2, symmetric; scanlines NTSC 0-40/210-239, PAL 0-60/230-287 | Yes / per edge |
| **Stella** (2600) | 160x228 NTSC / 160x274 PAL | Vertical crop 0-24, 1 px, symmetric; horizontal crop = left 8 only (32 with filter) | V yes, H left only |
| **Gearcoleco** | 256x192 | Borders T/B → 256x240/288; Full → 284 or 320 wide | Yes |
| **blueMSX** | 272x240 (border shown by default) | Crop → 256x192 or 256x212 (528 in 512-wide modes) | Yes |
| **fake08** (PICO-8) | 128x128 | Per side 0-16, **4 px steps**; 2x scale doubles everything | Per side |
| **FBNeo** | Neo Geo 304x224 (540 sets) or 320x224 (168 sets) | No crop | n/a |

## Emulators with arbitrary crops

| Emulator | Per side? | Step | Range | Units |
|---|---|---:|---|---|
| Nestopia | yes | 1 | H 0-16, V 0-24 | NES px (×7/3 when filtered) |
| FCEUmm | yes | 4 | H 0-16, V 0-24 | NES px |
| Mesen | yes | 4 | H 0-16, V 0-24 | NES px |
| GLideN64 (mupen64plus_next) | yes | 1 | 0-50 | render px |
| DuckStation fine crop | yes | 1 | free | video, internal or window px |
| Beetle PSX | width (centred) + top/bottom lines | 1 | 0-20 px width; lines 0-40 / 210-239 | PSX px / lines |
| Beetle PCE Fast | width symmetric; lines per edge | 2 / 1 | 300-352; lines 0-40 / 208-242 | px / lines |
| Beetle Saturn | width symmetric; lines per edge | 2 / 1 | 0-60 mask; lines | px / lines |
| Stella | vertical symmetric | 1 | 0-24 per edge | lines |
| ARMSX2 / PCSX2 | yes | 1 | 0-128 | native PS2 px |
| ARMSX2 Display Zoom | symmetric | 1 % | 100-150 % | — |
| Dolphin Custom crop | yes | 1 | L/R 0-640, T/B 0-528 | native px × EFB scale |
| fake08 | yes | 4 | 0-16 | PICO-8 px |
| Beetle VB side-by-side separation | — | 4 | 0-256 | px added to 768 |

The table only lists default and commonly used points of these ranges. A detector that must cover them
all should treat a 1-px-step crop as "any integer within [base − max crop, base]" on that axis, not
as a list.

## Missing or unverified

These 14 CSV rows are marked `unverified`:
- N64 PAL 320x288.
- GameCube 608x448 and 640x456.
- PS2 704x480.
- Xbox PAL 720x576.
- PCE hardware active widths 320/336/344 (the core output is verified, but no game-by-game source was
  found).
- Jaguar "game-programmed 320x240".
- MSX2 512x424 interlaced.

Not captured:
- **The complete arcade tail.** The arcade rows are the pcbjunkie tally (MAME listxml, resolutions
  with 10 or more games) plus a few Wikipedia board entries. MAME has hundreds of rarer sizes (odd
  widths such as 248, 292, 638, 508 and 500 already show up). The full set needs MAME's `-listxml`
  output, which needs a download that was not approved.
- **PCSX ReARMed** horizontal-overscan widths and NEON 2x enhancement frame sizes.
- **Snes9x** HD Mode 7 H+V heights.
- **Mesen** HD-pack frame sizes, and **bsnes** whether HD Mode 7 applies only on mode-7 frames.
- **DraStic** layout sizes; **WatermelonDS / MelonDualDS** (no public source found; melonDS and
  melonDS Android are used as a proxy).
- **Standalone YabaSanshiro** (the libretro branch was read) and the standalone ScummVM Android
  scalers.
- **ConsoleMods** "PS2 alternative display modes" and the shmups 240p PS2 list (HTTP 403), so the
  640x224/512x224 PS2 games are known from PCSX2 code and forum mentions only.
- **The EmuGen wiki** resolution page refused automated fetches.

## Recommendation

1. **Snap table = base values plus default-on crops, capped at the panel.**
   - Use every width and height ≤ 720 from the `native`, `interlaced`, `hires`, `arcade`,
     `crop-overscan` and `border` kinds, and from `emulator-crop` rows marked high or medium.
   - Merge widths and heights into one value list, because vertical games swap axes.
   - That is about 100 numbers. Store them as a sorted `uint16` array of about 200 bytes and match
     each axis on its own.
   - Keep the pair list (about 230 pairs ≤ 720) only as a tie-breaker when both axes are ambiguous.
2. **Model internal scaling as multiples, not as entries.**
   - Values above 720 are 3D renders at n× base: Dolphin 640x528·n, PPSSPP 480x272·n, Azahar
     400x240·n, PS1 n×, Flycast 640x480·s, ARMSX2 fractional.
   - On a 720x720 panel these are downscaled and have no recoverable grid.
   - For external displays, accept `base × n` for n ∈ {2, 3, 4} and fractional n only for ARMSX2 and
     Vita3K.
3. **Treat 1-px-step crops as ranges.**
   - For Nestopia, DuckStation fine crop, ARMSX2, Dolphin custom crop and GLideN64, snap to
     `[base − 2·maxcrop, base]` with step 1 (step 4 for FCEUmm, Mesen and fake08), anchored on the
     base values 256, 240, 320, 640 and 448.
   - Prefer the listed default points (224, 240, 232, 216, 208) when the fit is equally good.
4. **Odd widths are real.**
   - 365/366 (PS1 368 mode cropped), 330/660 (Beetle Saturn bars), 352 (PCE canvas), 159
     (Intellivision), 711 (PCSX2 overscan), 602 (NTSC filters).
   - The detector must not assume even or multiple-of-8 values.
5. **The arcade part:** done with MAME 0.289's listxml (below). Every display size used by 3 or more sets is to be
   added from it.

## MAME 0.289, every machine's screens (2026-12-08)

Source: `mame0289lx.zip` (SHA-256 d5d8f402...d2817, the file `tools/arcade-inputs/fetch_sources.sh` pins), read as data
with `mame_tally.py` (raster, LCD and SVG screens of every runnable machine; vector screens are left out). Rotated
machines are counted as shown (width and height swapped).

- 42,970 runnable machines; 19,610 of them have no screen of these types (not checked what they are)
  23,479 screens in all, of 929 distinct sizes, 350 distinct widths and 264 distinct heights.
- Computers, handhelds and LCD games are included, so this is wider than arcade: 640x480 (2,799) tops it, then 320x240,
  256x224, 320x224 and 384x224. The pcbjunkie tally above is the arcade-heavy subset.
- Coverage of all screens, by size: the top 10 sizes cover 46.5%, the top 30 70.4%, the top 100 87.2%, the top 300
  95.9%, the top 500 98.0%. 398 sizes are used by one screen only.
- By axis (widths, heights): the top 20 cover 86% and 88%, the top 40 94% and 95%, the top 100 98% and 99%.
  Values above 720 are 5.0% of widths and 2.9% of heights.
- 74 widths and 81 heights are used by 10 or more screens; 105 widths and 113 heights by 5 or more.
- The table above (102 widths, 98 heights) covers 89.4% of MAME's screens by width and 86.0% by height. What it
  lacks and MAME uses a lot (screens, values of 720 or less): widths 504 (400), 543 (242), 416 (146), 464 (86), 97 (73),
  455, 372, 410; heights 296 (484), 292 (305), 465 (183), 260 (141), 300 (123), 262 (97), 567 (87), 640, 483, 225,
  312. Heights 32 and 16 (526 and 84 screens) are probably small LCD panels (128x32 is on 502 machines), not arcade video; not checked.
- **Recommendation:** add the widths and heights used by 10 or more screens that the table lacks (25 widths and 42 heights,
  some of them tiny LCD panels), which makes about 127 widths and 140 heights; keep the long tail out and let
  the measured fit (the current estimator) handle it.

Files: `mame0289_screens.csv` (size as shown, screens), `mame0289_widths.txt`, `mame0289_heights.txt` (value, screens).
