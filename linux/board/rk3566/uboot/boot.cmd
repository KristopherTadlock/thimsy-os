# boot.cmd: the RK3566 family's boot script (U-Boot hush).
# SPDX-License-Identifier: MIT
#
# Finds the partition named "boot" on the SD card, reads the 512-byte
# header tools/fit.py writes (decision G2b-6: the magic "THIMSFIT" as two
# u32 words at +0 and +4, the FIT's length in sectors as a u32 at +8), reads
# exactly that many sectors of FIT from the next sector, takes the static
# bootargs from the FIT's default configuration (fdt get value; bootm itself
# ignores that property, G2b-5), appends root=PARTUUID= of entry 3 of the
# same card (what S00base resolves the boot disk from, E.5) and runs bootm.
# Addresses are fit.py's FAMILIES["rk3566"] (G2b-7): header at 0x0c000000,
# FIT at 0x0a000000; the FIT decompresses the kernel to 0x02000000.
#
# Every line is one whole command (an "if" is closed on its line) and lines
# starting with "#" are comments, so the file also works as one bootcmd:
# drop the comments and join the lines with "; " (tests/test_post_image.py
# checks this). U-Boot gets it that way: board/rk3566/uboot/uboot.fragment's
# CONFIG_BOOTCOMMAND is this file joined, written by
# tools/uboot_bootcmd.py write rk3566 after every change here (Phase 2a;
# tests/test_post_image.py fails while the two differ).
#
# Needs CMD_MMC, CMD_PART, PARTITION_UUIDS, CMD_SETEXPR, CMD_FDT, FIT,
# CMD_POWEROFF, CMD_BLOCK_CACHE.
# "blkcache" comes before the card is first looked at: each "part" reads the
# 128-entry partition table (32 blocks), and U-Boot's cache keeps reads of up to
# 8 blocks only, so the table came from the card again every time (FlipBase
# measured 0.15 s for its script). A block write empties the cache, so the update
# record's write is not affected.
# Charging while off (below) also needs gpl/board/rk3566/uboot/patches/0900-*
# and ROCKCHIP_RK8XX_DISABLE_BOOT_ON_POWERON unset: mainline's rgxx3 defconfig
# sets it, and the PMIC then switches the device off at once on a charger's
# power-on (uboot.fragment unsets it).
# Guesses, to check on the ARC-D and ARC-S:
#   - (guess) the SD slot is mmc 1 and the eMMC mmc 0 on the rgxx3 board;
#     the script never reads mmc 0 (the SD-only principle, plan 1), and on
#     Android's eMMC the magic check would refuse its "boot" anyway;
#   - (guess) "part start" and "setexpr" print hexadecimal without "0x",
#     which "mmc read" and "setexpr" read back as hexadecimal;
#   - (guess) setexpr's one-operand form with "*ADDR" loads a u32 (".l").
# Not checked here: the sector count against the 32 MiB FIT limit (U-Boot's
# "test" compares decimal only); fit.py refuses a larger FIT when it writes
# boot.img, and the 40 MiB partition bounds what can be read.
#
# System Update (linux/docs/update.md; DECISIONS.md CU-UPDATER): thimsy-update
# writes a new system into the spare halves, names them in entries 8
# (boot_next) and 9 (root_next), and writes the update record into sector
# 16383 (0x3fff; thimsy-update's Record.h, kRecordOffset): little-endian u32
# words, "THIM" "UPDT" at +0 and +4, the state at +8 (1 trial, 2 failed),
# the boots left at +12, and at +24 a check word, state ^ tries ^ a5a5a5a5.
# On a trial with boots left the script takes one (writes tries - 1 back
# before it boots), then boots boot_next with root=PARTUUID= of entry 9 and
# thimsy.slot=next (and panic=5, so a kernel that panics restarts into the
# next try); the session commits at Nano's first frame. With none
# left it marks the record failed and boots entries 2 and 3 as always, so
# three boots that never reach Nano fall back to the system the card had.
# A record it cannot write back is not tried (it could never run out).
# Guesses, to check on the ARC-D (linux/docs/update.md, U2 and U3):
#   - (guess) nothing else reads or writes sector 0x3fff, and "mmc write"
#     works on the SD slot (CONFIG_MMC_WRITE, CMD_MEMORY's mw);
#   - (guess) U-Boot's GPT reader sees entries 8 and 9 (it reads all 128).
#
# The board check (DEVICE-CATALOG.md 7; DECISIONS.md CU-W40-D16-3): a FIT
# made for a device whose identity is known carries a /thimsy node (fit.py
# --board-id: device, model, fdtfile, enforced). Mainline U-Boot's rgxx3
# board sets ${fdtfile} from its own detection (the SARADC value and the
# eMMC). When it differs from the node's fdtfile, or is empty, the script
# prints "This card is for <model>"; where the family enforces the check
# (enforced "1", catalog/families.json) it runs poweroff and never bootm.
# Not enforced, it only prints and boots, as S04board only warns. A FIT
# without the node (an identity not known yet) is not checked.
# Guesses, to check on the ARC-D and ARC-S (TEST-PLAN.md, W40-D16c):
#   - (guess) U-Boot's ${fdtfile} on each is the catalog's uboot_fdtfile;
#   - (guess) CMD_POWEROFF is built and switches the RK817 off.
#
# Charging while off (FEATURE-GAPS Y-10; DECISIONS.md CU-CHARGE-SCREEN;
# linux/docs/init.md, "The charge screen"): patch 0900 sets boot_mode_raw (the
# boot-mode register before U-Boot clears it: 0 only on the first boot since
# the power came on) and pmic_on_source (the RK817's ON_SOURCE; bit 6, 0x40,
# is a charger plug-in). Both together: the command line gets
# thimsy.boot_reason=charger, S00base records it, and thimsy-session shows the
# charge screen instead of starting Nano. A restart with a charger in is no
# charger power-on, and neither is a variable left unset (an older U-Boot, a
# failed read): the device boots as always. Bit 6 is taken with "/ 40" and
# "% 2" (setexpr reads hexadecimal), not with an and. A charger's power-on
# takes no try of an update on trial (thimsy_try 3): it boots boot_next
# without counting, so charge screens never use up the three tries; a panic
# there restarts with boot_mode_raw set, and that boot counts as usual.
# Guesses, to check on the ARC-D (TODO.md, "Catch-up CHARGE-SCREEN"):
#   - (guess) a charger plugged into a switched-off ARC powers the SoC on;
#   - (guess) nothing before U-Boot proper writes the boot-mode register on a
#     cold boot, and Linux's restart leaves it non-zero.

setenv thimsy_dev 1
setenv thimsy_hdr 0x0c000000
setenv thimsy_fit 0x0a000000
blkcache configure 32 32
if mmc dev ${thimsy_dev}; then echo "thimsy: mmc ${thimsy_dev}"; else echo "thimsy: no SD card at mmc ${thimsy_dev}"; exit; fi
setenv thimsy_chg 0
if test "${boot_mode_raw}" = "0" && test -n "${pmic_on_source}"; then setexpr thimsy_x ${pmic_on_source} / 40; setexpr thimsy_x ${thimsy_x} % 2; if test "${thimsy_x}" = "1"; then setenv thimsy_chg 1; fi; fi
setenv thimsy_rb 0x0c001000
setenv thimsy_slot current
setenv thimsy_try 0
setenv thimsy_ok 0
if mmc read ${thimsy_rb} 3fff 1; then setenv thimsy_ok 1; fi
setexpr.l thimsy_r0 *${thimsy_rb}
setexpr thimsy_a ${thimsy_rb} + 4
setexpr.l thimsy_r1 *${thimsy_a}
setexpr thimsy_a ${thimsy_rb} + 8
setexpr.l thimsy_st *${thimsy_a}
setexpr thimsy_a ${thimsy_rb} + c
setexpr.l thimsy_tr *${thimsy_a}
setexpr thimsy_a ${thimsy_rb} + 18
setexpr.l thimsy_ck *${thimsy_a}
setexpr thimsy_x ${thimsy_st} ^ ${thimsy_tr}
setexpr thimsy_x ${thimsy_x} ^ a5a5a5a5
if test "${thimsy_ok}${thimsy_r0}${thimsy_r1}${thimsy_st}" = "14d494854544450551" && test "${thimsy_ck}" = "${thimsy_x}"; then setenv thimsy_try 1; fi
if test "${thimsy_try}" = "1"; then if part start mmc ${thimsy_dev} boot_next thimsy_x; then echo "thimsy: update on trial"; else setenv thimsy_try 0; fi; fi
if test "${thimsy_try}${thimsy_tr}" = "10"; then setenv thimsy_try 2; fi
if test "${thimsy_try}${thimsy_chg}" = "11"; then setenv thimsy_try 3; setenv thimsy_slot next; echo "thimsy: charger power-on, trial not counted"; fi
if test "${thimsy_try}" = "1"; then setexpr thimsy_tr ${thimsy_tr} - 1; setexpr thimsy_x ${thimsy_tr} ^ a5a5a5a4; mw.l ${thimsy_a} ${thimsy_x}; setexpr thimsy_a ${thimsy_rb} + c; mw.l ${thimsy_a} ${thimsy_tr}; fi
if test "${thimsy_try}" = "1"; then if mmc write ${thimsy_rb} 3fff 1; then setenv thimsy_slot next; fi; fi
if test "${thimsy_try}" = "2"; then echo "thimsy: three boots of the update failed"; setexpr thimsy_a ${thimsy_rb} + 8; mw.l ${thimsy_a} 2; setexpr thimsy_a ${thimsy_rb} + 18; mw.l ${thimsy_a} a5a5a5a7; mmc write ${thimsy_rb} 3fff 1; fi
if part start mmc ${thimsy_dev} boot thimsy_bs; then echo "thimsy: boot at sector ${thimsy_bs}"; else echo "thimsy: no partition named boot"; exit; fi
if test "${thimsy_slot}" = "next"; then part start mmc ${thimsy_dev} boot_next thimsy_bs; echo "thimsy: boot_next at sector ${thimsy_bs}"; fi
mmc read ${thimsy_hdr} ${thimsy_bs} 1
setexpr.l thimsy_m0 *${thimsy_hdr}
setexpr thimsy_a ${thimsy_hdr} + 4
setexpr.l thimsy_m1 *${thimsy_a}
if test "${thimsy_m0}" = "4d494854" && test "${thimsy_m1}" = "54494653"; then echo "thimsy: FIT header found"; else echo "thimsy: boot holds no Thimsy FIT header"; exit; fi
setexpr thimsy_a ${thimsy_hdr} + 8
setexpr.l thimsy_n *${thimsy_a}
setexpr thimsy_fs ${thimsy_bs} + 1
if mmc read ${thimsy_fit} ${thimsy_fs} ${thimsy_n}; then echo "thimsy: FIT read"; else echo "thimsy: reading the FIT failed"; exit; fi
fdt addr ${thimsy_fit}
if fdt get value thimsy_bf /thimsy fdtfile; then fdt get value thimsy_bm /thimsy model; fdt get value thimsy_be /thimsy enforced; if test "${fdtfile}" != "${thimsy_bf}"; then echo "thimsy: This card is for ${thimsy_bm} (${fdtfile})"; if test "${thimsy_be}" = "1"; then poweroff; exit; fi; fi; fi
fdt get value thimsy_conf /configurations default
fdt get value thimsy_args /configurations/${thimsy_conf} bootargs
if part uuid mmc ${thimsy_dev}:3 thimsy_root; then echo "thimsy: root ${thimsy_root}"; else echo "thimsy: no entry 3"; exit; fi
if test "${thimsy_slot}" = "next"; then if part uuid mmc ${thimsy_dev}:9 thimsy_root; then echo "thimsy: root_next ${thimsy_root}"; else echo "thimsy: no entry 9"; exit; fi; fi
setenv bootargs "${thimsy_args} root=PARTUUID=${thimsy_root}"
if test "${thimsy_slot}" = "next"; then setenv bootargs "${bootargs} thimsy.slot=next panic=5"; fi
if test "${thimsy_chg}" = "1"; then echo "thimsy: charger power-on"; setenv bootargs "${bootargs} thimsy.boot_reason=charger"; fi
bootm ${thimsy_fit}
