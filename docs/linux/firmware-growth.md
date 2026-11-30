# linux-firmware growth and the firmware partition sizes

Research of 2026-11-29 (read from git.kernel.org cgit listings and WHENCE; nothing built). Scripts and data were kept outside the repository. Estimates are marked as such.

linux-firmware growth vs the firmware partition sizes (research only; nothing in the repo was edited or committed)

The big finding: rtw89 (Realtek Wi-Fi 6/7) has taken up almost all of the any.dat headroom since ROCKNIX's pin. RK3588 overflowed 64 MiB at linux-firmware 20260810. The other any.dat families still fit at 20261124, with about 3 MiB left. On Snapdragon, linux-firmware hardly grows. There the risk is ROCKNIX adding a device, which adds about 12 to 33 MiB of blobs at once.

METHOD
- I reproduced the existing model (fwsize/lf.py) at 19+2 tags. It reads cgit tree listings and WHENCE. File and RawFile entries count, and so do Link entries whose target exists, each counted as a full cp -L copy. any.dat's 18 patterns are expanded by shell glob plus find, and brcm/*-pcie.* is removed (17 files, 7.42 MiB at every tag).
- Pure linux-firmware bytes only: no ROCKNIX overlay, no regdb, no FAT overhead. FAT cluster rounding of the growth is under 0.02 MiB.
- Check: at 20260309 the set is 284 files, 43,457,739 B. That matches the linux-firmware rows of fwsize/RK3576.json exactly. The only differences are the two rtl8761b files the ROCKNIX overlay replaces and two names with escaped spaces.
- The Qualcomm per-family linux-firmware sets also match the earlier JSONs: SDM845 32.61, SM8250 33.58, SM4450 4.41, SM6115 14.33, SM8550 0.43 MiB.
- SM8650 reads 0.19 MiB high (2.71 against 2.52). That is the three gen70900 files, which extra-firmware overrides at the same path.
- ROCKNIX pin history (kernel-firmware package.mk):
  - 20250311
  - 20260110, bumped 2026-01-30
  - 20260309, bumped 2026-05-03
  - still 20260309 on 'next' today
- Upstream tags after the pin: 20260410, 20260519, 20260622, 20260810, 20260910, 20260916, 20261019, 20261124.

TABLE (MiB; any.dat = linux-firmware part of the 18 patterns)
| tag | any.dat MiB (files) | vs 20260309 | rtw89 | brcm | arm/mali | RK3588 iwl+ibt (named 18) | all iwlwifi, one copy | SDM845 | SM4450 | SM6115 | SM8250 | SM8550 | SM8650 | SM8750 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 20230117 | 17.87 (208) | -23.57 | 3.81 | 10.34 | 0 | 16.54 | 257.0 | 26.78 | 4.02 | 0.03 | 24.47 | 0 | 0 | 0 |
| 20230404 | 19.12 (214) | -22.32 | 4.94 | 10.35 | 0 | 16.55 | 142.8 | 26.83 | 4.07 | 0.03 | 24.47 | 0 | 0 | 0 |
| 20230625 | 20.28 (226) | -21.16 | 5.98 | 10.36 | 0 | 16.56 | 142.8 | 32.27 | 4.07 | 0.03 | 24.47 | 0 | 0 | 0 |
| 20231030 | 20.51 (228) | -20.93 | 6.09 | 10.36 | 0 | 16.56 | 162.4 | 32.27 | 4.07 | 14.33 | 29.85 | 0 | 0 | 0 |
| 20240115 | 20.56 (230) | -20.88 | 6.10 | 10.36 | 0 | 16.58 | 175.0 | 32.42 | 4.22 | 14.33 | 29.85 | 0 | 0 | 0 |
| 20240410 | 22.36 (240) | -19.08 | 7.57 | 10.37 | 0.26 | 16.58 | 175.0 | 32.42 | 4.22 | 14.33 | 29.85 | 0 | 0 | 0 |
| 20240709 | 22.40 (241) | -19.05 | 7.57 | 10.37 | 0.26 | 16.56 | 187.7 | 32.42 | 4.22 | 14.33 | 29.85 | 0 | 0 | 0 |
| 20241017 | 28.54 (255) | -12.90 | 13.53 | 10.38 | 0.26 | 16.56 | 195.4 | 32.42 | 4.22 | 14.33 | 31.74 | 0.29 | 0.29 | 0 |
| 20250109 | 28.63 (260) | -12.82 | 13.53 | 10.38 | 0.26 | 16.56 | 198.8 | 32.42 | 4.22 | 14.33 | 31.74 | 0.29 | 0.29 | 0 |
| 20250410 | 30.06 (262) | -11.38 | 14.89 | 10.38 | 0.26 | 16.56 | 211.3 | 32.42 | 4.22 | 14.33 | 33.53 | 0.29 | 0.29 | 0 |
| 20250708 | 33.66 (269) | -7.79 | 18.47 | 10.39 | 0.26 | 16.55 | 219.7 | 32.42 | 4.22 | 14.33 | 33.53 | 0.29 | 0.29 | 0 |
| 20251011 | 35.14 (275) | -6.31 | 18.54 | 10.39 | 1.68 | 16.55 | 228.7 | 32.42 | 4.22 | 14.33 | 33.53 | 0.29 | 2.52 | 0 |
| 20260110 | 37.26 (281) | -4.18 | 20.61 | 10.39 | 1.68 | 16.55 | 245.2 | 32.49 | 4.29 | 14.33 | 33.52 | 0.43 | 2.71 | 0.23 |
| 20260309 (pin) | 41.44 (284) | 0 | 24.80 | 10.39 | 1.68 | 16.55 | 253.8 | 32.61 | 4.41 | 14.33 | 33.58 | 0.43 | 2.71 | 0.23 |
| 20260410 | 41.47 (284) | +0.02 | 24.80 | 10.39 | 1.68 | 16.55 | 266.4 | 32.61 | 4.41 | 14.33 | 33.58 | 0.43 | 2.71 | 0.23 |
| 20260622 | 41.52 (286) | +0.08 | 24.81 | 10.39 | 1.68 | 16.55 | 266.4 | 32.61 | 4.41 | 14.33 | 33.58 | 0.43 | 2.71 | 0.23 |
| 20260810 | 50.57 (289) | +9.12 | 33.82 | 10.39 | 1.68 | 16.55 | 276.6 | 32.63 | 4.44 | 14.33 | 33.58 | 0.43 | 2.71 | 0.23 |
| 20260910 | 50.54 (289) | +9.10 | 33.82 | 10.36 | 1.68 | 16.55 | 286.8 | 32.63 | 4.44 | 14.33 | 33.58 | 0.45 | 2.73 | 0.23 |
| 20261019 | 59.70 (295) | +18.26 | 42.65 | 10.36 | 2.01 | 16.55 | 294.9 | 32.63 | 4.44 | 14.33 | 33.58 | 0.45 | 2.73 | 0.23 |
| 20261124 | 59.96 (297) | +18.51 | 42.90 | 10.37 | 2.01 | 16.56 | 309.6 | 32.63 | 4.44 | 14.33 | 33.58 | 0.45 | 2.73 | 0.23 |

The other any.dat folders barely moved from 20230117 to 20261124:
- top-level files: 0.68 MiB
- rtl_bt: 0.89 to 1.39
- rtlwifi: 1.07 to 1.18
- rtw88: 0.64 to 0.84
- rtl_nic: 0.07 to 0.21
- mediatek 0.18, ath9k_htc 0.12, meson 0.07, ath6k 0.01

GROWTH PER YEAR (any.dat set)
- 2023: +2.7 MiB
- 2024: +8.2 MiB
- 2025: +8.6 MiB
- 20260110 to 20261124: +26.1 MiB/yr
- Rates used for projection:
  - long run (20230117 to 20261124): 10.9 MiB/yr
  - last 2 years: 15.5 MiB/yr
  - last 12 months: 24.1 MiB/yr
  - since the pin: 26.0 MiB/yr
- Growth comes in steps, one per new Realtek chip or firmware format. 20241017 added +6.1 (8852c -1, 8922a -1/-2, 8852bt). 20250708 added +3.6. 20260309 added +4.2. 20260810 added +9.1 (new rtw8922d_fw.bin 5.4 MiB, rtw8922ds_fw.bin 3.6 MiB). 20261019 added +9.2 (rtw8922d_fw-1 5.2, rtw8922ds_fw-1 3.6, board_elm 0.4, mali arch14.8 0.3).

FASTEST-GROWING FOLDERS
- rtw89: 3.8 to 42.9 MiB, 87% of all any.dat growth. It is now 72% of the set.
- arm/mali: 0 to 2.0 MiB.
- brcm: flat at 10.4 MiB. New entries are only small board .txt files.
- Snapdragon folders that no family takes whole (a family names only one or two files in them):
  - qcom/vpu: 0 (2024-07) to 45.6 MiB
  - ath11k/WCN6855: 12.7 to 34.8 MiB
  - qcom/sm8550: appeared 20260110, 20.9 MiB
  - qcom/sdm845: 21.7 to 37.7 MiB
  - ath12k/WCN7850: 0 to 14.8 MiB
  - ath10k/WCN3990: 4.0 to 15.4 MiB
  - qca/: 2.1 to 4.2 MiB
  - Adreno a6xx/a7xx/gen7/gen8 GPU files: 0.25 to 2.83 MiB
- The families' named linux-firmware sets have been flat since each file first appeared:
  - SDM845 and SM4450: +0.21 MiB over 2024-01 to 2026-11, from the ath10k board-2.bin growing
  - SM8250: +0.05 since 2025-04
  - SM8550 and SM8650: about +0.02 since 2026-01
  - SM6115 and SM8750: 0

ARE OLD VERSIONS KEPT?
- rtw89: yes, every older format is kept next to the newer ones.
  - At 20261124: rtw8922a has 5 files, rtw8852b and rtw8852c have 3 each, and 8851b, 8852a, 8852bt, 8922d and 8922ds have 2 each.
  - That is 22 files, 42.9 MiB. The newest format alone would be 9 files, 19.1 MiB (saves 23.8 MiB). At 20260309 it would save 14.9 MiB.
  - The kernel loads the highest format it supports, so only formats up to what the shipped kernel knows can be dropped. Estimate: about 15 to 24 MiB saved.
- iwlwifi: yes, but Intel prunes them.
  - 44 chips, 23 of them with more than one API version, up to 13 versions per chip (so-a0-gf-a0: -72 to -89).
  - 20230404 removed old versions: 257 to 143 MiB.
  - Since 20251011 the files also live in intel/iwlwifi/, with root links. Counted with cp -L that doubles them. "One copy" in the table is 309.6 MiB at 20261124.
- RK3588's Intel files are not affected. They are the 10 named iwlwifi-*.ucode plus 8 intel/ibt-* files from the pinned armbian/firmware@6faef0d7, not linux-firmware. The same names are still in linux-firmware at every tag, at 16.55 MiB and unchanged, so they grow only if those names are bumped.
- RK3588 does grow with any.dat, plus double for rtl_bt/*.bin through the 52 root copies. rtl_bt grew only +0.02 MiB since the pin.

PROJECTION: months until overflow, at the fixed size, from the 20260309 baseline
Headroom is free space at 20260309 from fwsize/synth/fit.json. Months = headroom / rate. The three figures use 10.9 / 15.5 / 24.1 MiB per year. Everything is an estimate except the "measured" points.
| Family (size) | Headroom | What grows | Months (10.9 / 15.5 / 24.1) | Status at 20261124 (measured) |
|---|---|---|---|---|
| RK3326 (64) | 21.5 | any.dat | 24 / 17 / 11 | +18.5 used, 3.0 left (60.8 of 63.9) |
| RK3399 (64) | 21.7 | any.dat | 24 / 17 / 11 | 3.2 left |
| RK3566 (64) | 21.6 | any.dat | 24 / 17 / 11 | 3.1 left |
| RK3576 (64) | 21.7 | any.dat | 24 / 17 / 11 | 3.2 left |
| S922X (64) | 21.7 | any.dat | 24 / 17 / 11 | 3.2 left |
| RK3588 (64) | 1.9 | any.dat + 2x rtl_bt | 2.1 / 1.5 / 0.9 | Overflowed at 20260810 (5 months after the pin). Needs about 80.5 MiB now, so 96. |
| H700 (64) | 63.5 | 15 named files | never (est.) | unchanged |
| SDM845 (64) | 31.1 | lf about 0.075 MiB/yr | over 100 years (est.) | +0.02 |
| SM4450 (64) | 17.0 | lf about 0.075 MiB/yr | over 100 years (est.) | +0.02 |
| SM6115 (64) | 15.4 | lf 0 | never (est.) | 0 |
| SM8250 (64) | 15.2 | lf about 0.03 MiB/yr | never (est.) | 0 |
| SM8550 (192) | about 31 | lf about 0.03 MiB/yr | never (est.) | +0.02 |
| SM8650 (64) | 22.8 | lf about 0.02 MiB/yr | never (est.) | +0.02 |
| SM8750 (64) | 4.3 | lf 0 since 20260110 | never (est.) | 0 |

- What is left for the any.dat families after 20261124: about 3 MiB. That lasts 3.3 / 2.3 / 1.5 months at the three rates. One more Wi-Fi 7 chip or format (+5 to 9 MiB, as in Aug and Oct 2026) overflows them.
- So any.dat families overflow 64 MiB on the first pin to a tag from roughly early 2027 (estimate). A pin to 20261124 itself still fits.
- The real Snapdragon risk is ROCKNIX/extra-firmware adding a device. Blob sets per device:
  - SM8550: AYN devices about 27 MiB each, the AYANEO set 37.5 MiB
  - SM8750: Odin3 26.1, KONKR Pocket FIT Elite 25.6 (added 2026-07-29)
  - SM8650: PS2 about 33.4
  - SM4450: RG55G1 22.2, RP Classic 22.0
  - SM6115: Mangmi about 12.3, SM6125 about 22.9 (SM6125 venus firmware added 2026-11-23, after the 925dfb5 pin of 2026-10-07)
  - SM8250: Thor adsp 15.5
- Against that headroom, one new device overflows SM8750, SM8650, SM4450, SM8250 and probably SM6115. SM8550 fits one AYN-sized device; two would overflow it.

WHAT PER-DEVICE TRIMMING WOULD BUY
OA-61's catalog already sources firmware for each device. If a card holds only its own device's files, the largest single device's needs are (fwsize/synth/table.json, "need"):
- any.dat families: RK3326 0.13, RK3399 0.02, RK3566 0.33, RK3576 1.63, RK3588 2.31 (retro-lite-cm5), S922X 0.08, H700 0.20 MiB. That leaves 61 to 63.8 MiB free at 64. linux-firmware growth stops mattering: only in-place updates of a few named files, under 1 MiB a year (est.).
- Snapdragon: SDM845 23.7, SM4450 22.2, SM6115 26.4, SM8250 33.6, SM8650 37.3, SM8750 34.9 MiB. That leaves 26 to 42 MiB free at 64, and a new device no longer adds to anyone else's card.
- SM8550: 42.9 MiB (ayn-thor). It would fit in 64 with 21 MiB free, instead of needing 192.
- Smaller trims if the whole family list stays on every card:
  - rtw89 formats newer than the shipped kernel loads: about 15 to 24 MiB (est.)
  - brcm/*.txt for other boards: small (70 files)
  - none of these fixes Snapdragon device growth

Notes and data (scratchpad):
- C:/Users/krist/AppData/Local/Temp/claude/a05db0c91d486b22/216a381f-418c-48c8-9542-04375b17814b/scratchpad/fwgrowth/notes.md
- C:/Users/krist/AppData/Local/Temp/claude/a05db0c91d486b22/216a381f-418c-48c8-9542-04375b17814b/scratchpad/fwgrowth/table.md
- C:/Users/krist/AppData/Local/Temp/claude/a05db0c91d486b22/216a381f-418c-48c8-9542-04375b17814b/scratchpad/fwgrowth/growth.json (per tag: patterns, folders, file lists, iwlwifi/rtw89 versions, qcom sets)
- Script: C:/Users/krist/AppData/Local/Temp/claude/a05db0c91d486b22/216a381f-418c-48c8-9542-04375b17814b/scratchpad/fwgrowth/grow.py, cache in fwgrowth/cache/

## Recommendation (research, not yet an owner decision)

*Answered (2026-11-30).* OA-62 put only each device's own firmware on its
card, and OA-63 sizes each family's info partition as the smallest 32 MiB
step that holds its largest single device's list (default packs included,
at linux-firmware 20261124), plus 32 MiB of padding: 64 MiB for most
families, 96 MiB for SM8250, SM8550, SM8650 and SM8750
(firmware-sizes.md 1). The recommendation below is kept as written.

Recommendation: before any family's size is fixed, put only that device's own firmware on the card, and size the partition from the largest single device in the family. The catalog already sources firmware per device (OA-61).

Rule:
- size = the smallest 32 MiB step that holds the largest device's set at the newest upstream linux-firmware tag, plus at least 16 MiB.
- Also leave at least half of the partition free.
- Under this rule every family stays at 64 MiB, including SM8550 (42.9 MiB needed). Headroom is about 21 MiB for SM8550 and 26 MiB or more for the rest. linux-firmware growth and new devices in the family then cannot overflow a card already in use.

If the owner keeps the full family list on every card:
- Measure at the newest upstream tag (20261124 today), not ROCKNIX's pin (20260309). ROCKNIX bumps in jumps: the next bump brings +18.5 MiB at once.
- size = the smallest 32 MiB step that holds that list, plus 3 years of growth at the 2-year rate (15.5 MiB/yr, about 47 MiB) for any.dat families.
- For Snapdragon families, add the largest one-device blob set in the family (about 15 to 37 MiB), since linux-firmware adds under 0.1 MiB/yr there.
- That gives about:
  - 128 MiB for the RK3326/RK3399/RK3566/RK3576/S922X families
  - 160 MiB for RK3588
  - 64 MiB for SDM845
  - 96 MiB for SM4450, SM6115, SM8250, SM8650 and SM8750
  - 224 MiB for SM8550 (192 if only AYN-sized devices are added)
- All of these are estimates.
- Either way: never pin linux-firmware past what the fixed size holds. Check every bump against each shipped family's size before it ships.

## Sources

- https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/refs/tags
- https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/tree/?h=<tag> (and per-directory tree listings: rt*/, brcm, cypress, arm, meson, mediatek, ath9k_htc, ath6k, intel, intel/iwlwifi, qca, qcom and its sdm845/sm8250/sm8550/sm8650/sm8750/qrb4210/vpu/venus-5.2/venus-6.0 subfolders, ath10k/WCN3990, ath11k/QCA6390, ath11k/WCN6855, ath12k/WCN7850) for tags 20230117, 20230404, 20230625, 20231030, 20240115, 20240410, 20240709, 20241017, 20250109, 20250410, 20250708, 20251011, 20260110, 20260309, 20260410, 20260622, 20260810, 20260910, 20260916, 20261019, 20261124
- https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/WHENCE?h=<tag> (same tags)
- https://raw.githubusercontent.com/ROCKNIX/distribution/20261101/projects/ROCKNIX/packages/linux-firmware/kernel-firmware/firmwares/any.dat
- https://raw.githubusercontent.com/ROCKNIX/distribution/20261101/projects/ROCKNIX/devices/{SDM845,SM4450,SM6115,SM8250,SM8550,SM8650,SM8750}/config/kernel-firmware.dat
- https://raw.githubusercontent.com/ROCKNIX/distribution/{20261101,next}/projects/ROCKNIX/packages/linux-firmware/kernel-firmware/package.mk
- https://api.github.com/repos/ROCKNIX/distribution/commits?path=projects/ROCKNIX/packages/linux-firmware/kernel-firmware/package.mk (pin history 20250311 -> 20260110 on 2026-01-30 -> 20260309 on 2026-05-03)
- https://api.github.com/repos/ROCKNIX/extra-firmware/commits?path=<family> and commits 925dfb5 (2026-10-07), 45794934 (2026-11-23)
- Local: scratchpad/fwsize/*.json, fwsize/synth/fit.json and table.json (headroom and per-device need at 20260309), fwsize/lf.py and lfsizes.py (model reproduced)
- C:/Users/krist/code/thimsy-os-linux/docs/linux/DECISIONS.md OA-61 (read only)
