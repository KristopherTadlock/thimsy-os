# VP9 on the RK3566's VDPU346

Date: 2026-12-31. Status: the study behind DECISIONS.md CU-VP9. The patches it recommends are now in `linux/gpl/board/rk3566/linux/patches/` (0200 to 0234; off unless `rockchip_vdec.vdpu346=1`, DECISIONS.md CU-VP9): every one applies to 7.3.5 as Buildroot applies it, and the driver and device trees compile. Nothing has run on a device. The text below is the state before that work.

## Answer

VP9 for the VDPU346 does not need to be written from nothing. Public GPL-2.0 patches exist: a VP9 back end for the RK3588's VDPU381 (under upstream review, v1) and a 54-line patch that enables it on the VDPU346 (in OpenWrt, never posted upstream). The work is to carry them, fix what review found, and prove them on our devices. Mainline has neither (checked in `torvalds/linux` master, 7.4.0: no `rk3568-vdec`, no VDPU381 VP9).

None of the sources read reports a VP9 decode test on an RK3566 or RK3568. Treat VP9 on this chip as unproven.

`video-decode.md` said that Christian Hewitt's posted series adds VP9. It does not: v3 (January 2026) adds H.264 and HEVC, with VP9 as work in progress.

## Where the code is

All of it is in [OpenWrt PR 26704](https://github.com/openwrt/openwrt/pull/26704), merged 2026-11-27, head `b951b4fcde51fff4648b9e644cf2da7f370c08c3`, under `target/linux/rockchip/patches-6.18/`. Licence: patches to GPL-2.0 kernel files, each with a Signed-off-by; the new VP9 files say `SPDX-License-Identifier: GPL-2.0`. The PR's text says parts of its patches and description were written with an LLM coding agent.

| Patches | Author | Lines added | What | Upstream state |
|---|---|---|---|---|
| 190-01..03 | Christian Hewitt | 2, 103, 49 | VDPU346 binding, variant (H.264, HEVC), device-tree nodes | [v3](https://lore.kernel.org/r/20260110053727.2295260-1-christianshewitt@gmail.com), not merged |
| 191-01..03 | V. A. B. S. Darbha, with I. Paunovic and F. S. Pavone | 5, 159, 1364 | Shared VP9 code, VDPU381 VP9 back end | [v1](https://lore.kernel.org/r/20260726-b4-add-rkvdec2-vp9-vdpu381-v1-0-180fb2d1f10c@gmail.com), not merged; no v2 found |
| 192-01 | Christian Hewitt | 54 | VP9 on the VDPU346 | never posted |
| 193-01 | Alex Kazinsky | 19 | Interrupt with no context (NULL dereference) | posted |
| 194-01 | Igor Velkov | 4 | Clocks left on from probe | posted |
| 195-01..07 | Daniel Golle | under 50 | RPS limits, read caches, register order, 400 MHz clock, VP9 register clearing and watchdog | to be posted |
| 196-01..07 | Daniel Golle | about 80 | HEVC reference-set bounds (one case resets an RK3568) | posted |

045-87 in the same PR is already in 7.3.5.

### Do they apply to our kernel?

Checked with `git apply` on the 7.3.5 `rkvdec` directory, binding and `rk356x-base.dtsi` (after Thimsy's imported and own patches to that file). 190 to 196 all apply in order, except 190-03 (the device tree), which applies only with fuzz 1 and offsets and needs a refresh. No Thimsy or ROCKNIX patch touches `rkvdec`. Applying is not compiling: nothing was compiled.

They would go in `linux/gpl/board/rk3566/linux/patches/` (Thimsy's own series; `gpl/generated/` is written by `thimsy-import` from ROCKNIX), each with its `SPDX-License-Identifier` and a `Thimsy-Provenance` line naming the URL and commit above. `CONFIG_VIDEO_ROCKCHIP_VDEC=y` and `CONFIG_V4L2_VP9=y` are already set.

## The driver as it stands (7.3.5)

`drivers/media/platform/rockchip/rkvdec/`:

- `rkvdec.c` (1913 lines): the V4L2 and media-request frame, one `rkvdec_variant` per compatible (coded formats, controls, RCB sizes, IRQ handler, colmv size), watchdog, IOMMU restore.
- Back ends implement `rkvdec_coded_fmt_ops` (`adjust_fmt`, `start`, `stop`, `run`, `done`, `try_ctrl`, `get_image_fmt`).
- Old core (RK3288, RK3328, RK3399): `rkvdec-h264.c`, `rkvdec-hevc.c`, `rkvdec-vp9.c`, `rkvdec-regs.h`.
- VDPU381 (RK3588): `rkvdec-vdpu381-h264.c` (469 lines), `-hevc.c` (641), `-regs.h`; parsing shared in `rkvdec-h264-common.c` and `rkvdec-hevc-common.c`; row and column buffers in SRAM in `rkvdec-rcb.c`. VDPU383 has its own set.

`rkvdec-vp9.c` (1043 lines):

- `run`: `v4l2_vp9_reset_frame_ctx`, load one of four saved frame contexts, `v4l2_vp9_fw_update_probs` with the compressed-header control, pack the table (`init_probs`), write the registers, start.
- `done`: backward adaptation (`v4l2_vp9_adapt_coef_probs`, `v4l2_vp9_adapt_noncoef_probs`) from the counts the hardware wrote, then save the context.
- The codec logic is in `v4l2-core/v4l2-vp9.c` (1850 lines), shared and already built.

The patch set moves what both cores need into `rkvdec-vp9-common.c/.h` (157 lines) and adds `rkvdec-vdpu381-vp9.c` (1061 lines) and about 230 lines of register structures.

## VDPU346 register interface

Sources: the VDPU381 patch above, and Rockchip's userspace library [MPP](https://github.com/rockchip-linux/mpp) (`mpp/hal/rkdec/vp9d/hal_vp9d_vdpu34x.c`, `hal_vp9d_com.c`, `inc/vdpu34x_com.h`, read at `9b56348cc613`). MPP drives the RK356x and RK3588 with the same VDPU34x code, which is why the VDPU381 back end is expected to fit.

**Licence: those MPP files are Apache-2.0 only, which cannot go into a GPL-2.0 kernel.** Use them to check facts (which register, which value), copy no code or tables. The [vendor kernel](https://github.com/rockchip-linux/kernel/tree/develop-6.1/drivers/video/rockchip/mpp) (`mpp_rkvdec2.c` and `hack/`) is `GPL-2.0+ OR MIT` and may be used with attribution. It has no VP9 register setup: MPP does that in userspace.

Blocks in the device tree: function registers `0xfdf80200`, link `0xfdf80100`, cache `0xfdf80700`, IOMMU `0xfdf80800`, SRAM `0xfdcc0000` (44 KB). Function registers by number (32-bit words):

| Registers | Group | VP9 content |
|---|---|---|
| 8 on | common | mode (VP9), enables, stream length, strides, timeout |
| 64 to 111 | codec parameters | compressed-header offset (64), POC (65), last-frame segmentation and loop-filter deltas (75), probability POC (99), segment-map POC (100), probability enables (103), count enables (105), reference sizes (106 to 111), reference strides and scale factors |
| 128 on | common addresses | stream, output, current colmv, row buffers (RCB) |
| 160 to 197 | codec addresses | delta probabilities (160), previous probabilities (162), three references (164 to 166), counts (167), previous and current segment map (168, 169), reference colmv (170), probability write-back (172), colmv list (181 to 196), probability table (197) |

The decoder reads three caches that the vendor kernel sets and clears before every frame (195-02, 195-07). Output is NV12, or NV15 (packed 10-bit) for profile 2. The variant takes 64x64 to 4096x2304, profiles 0 and 2.

## Against the old core

| | RK3399 `rkvdec-vp9.c` | VDPU34x back end |
|---|---|---|
| Registers | flat `RKVDEC_REG_*` | grouped structures, new map, separate link and cache blocks |
| Row buffers | one private buffer | RCB in SRAM, from `rkvdec-rcb.c` |
| Segment map | 73,728 bytes, two | 524,288 bytes, two |
| Counts buffer | 13,232 bytes | 13,208 bytes, its own C structures |
| Probability table | 4,864 bytes | 4,864 bytes |
| Watchdog | fixed | from the hardware timeout and AXI clock (195-06) |

## Probability and count tables

Two ways exist, and they must not be mixed up.

**The kernel back end (old core and the VDPU381 patch): the CPU keeps the probabilities.** Four frame contexts live in the driver. Per frame the driver applies the forward updates, packs a 4,864-byte table in 128-bit rows (coefficients by `write_coeff_plane`; a different layout for intra-only and inter frames) and passes its address. The hardware writes symbol counts to a second buffer. After the interrupt, `done` points `v4l2_vp9_frame_symbol_counts` at that buffer and adapts. The VDPU381 patch passes the table in register 197 and does not use the hardware's update registers.

**MPP: the hardware updates the probabilities.** It builds a delta-probability buffer and a default table, keeps four per-context buffers that the hardware writes (172) and reads back (162), and enables this in register 103 (`HW_PROB`). Its packed formats are MPP's own.

Carry the kernel way: it is what was tested on the RK3588, and it uses the shared VP9 library. Moving to hardware updates would be a rewrite of this part with no shown need.

Both ways keep two segment maps and swap them, and keep motion vectors (colmv) per frame for the next one. This driver appends colmv to each capture buffer.

## Open problems

From the v1 [review thread](https://ratatoskr.run/linux-rockchip/2026/07/17321148/t) (RK3588, latest reply 2026-12-26):

1. `rkvdec_run_preamble()` ignores a refused control, so a changed bit depth decodes with the old header (seen on hardware).
2. No check of the header's bit depth against the capture format.
3. Setting the output format resets capture to NV12, and the same header sent again does not restore NV15.
4. The segment map is too small above 8192 blocks of 64x64. Not reachable at the VDPU346's 4096x2304 limit.

A downstream [PR](https://github.com/beryllium-org/linux-beryllium/pull/16) (RK3588) fixes 1 to 3; it sits on another tree and was not apply-checked here.

Conformance there is 224 or 225 of 305 vectors of the fluster `VP9-TEST-VECTORS` suite (GStreamer). The failures were not analysed here. Some are probably sizes under the 64x64 minimum, which is a guess. Before VP9 is a default, the failures on our chip need listing against libvpx.

## Risks on the RK3566

- **H.264 routing and a hardware bug.** The variant also offers H.264, next to Hantro. The vendor kernel runs a dummy decode before H.264 frames on the RK356x (`mpp_rkvdec2_hack_rk3568.c`) for a CABAC/CAVLC switching bug; none of the patches above has it. Unless it is ported, take H.264 out of `vdpu346_coded_fmts` and leave H.264 to Hantro (1920x1088 at most). Otherwise FFmpeg or GStreamer may pick `rkvdec` for ordinary H.264 that works today.
- **HEVC comes along.** The variant enables it, with its own crash fixes (196). Take them all, or leave HEVC out too.
- **Clock and voltage.** 195-04 raises the decoder to 400 MHz, which the vendor lists at 900 mV. Check `vdd_logic` on our boards, or keep the lower clock first.
- **4K.** A tester of the v3 series reported trouble with 4K on an RK3566 (from a search summary, not read in full). Our screens are small; cap the offered sizes if 4K fails.
- **10-bit.** `PrimeFrame` lists NV15, but the copy path (`YuvCopy`) has only NV12 and P010, and NV15 import on the Mali-G52 is untested. Either test it or offer VP9 profile 0 only (`HwDecode` allows 10-bit VP9 today).
- **Suspend.** The decoder adds an SRAM, an IOMMU and a power domain: test sleep and wake during and after playback.
- **Carrying cost.** About 1,900 added lines out of tree, against an API still in review. Expect to redo them when v2 or a merge lands.

## Size

| Route | New or carried code | Main work |
|---|---|---|
| Carry the public patches (recommended) | about 1,900 lines carried, almost none new | refresh 190-03, add review fixes 1 to 3 (tens of lines), drop H.264, build, test |
| Write VP9 alone on 190 | about 1,300 to 1,500 lines new | the same as what exists; no reason to |

The patch work is small. The build and above all the device tests decide the schedule, and nothing here says how long they take or that they pass.

## Order of work and checks

1. Add the patches, build, boot. `dmesg` shows `rkvdec` bound with no IOMMU fault; `v4l2-ctl --list-formats-out` lists `VP9F`.
2. Run fluster VP9 and compare frames with libvpx. Watch `dmesg` for timeouts and resets.
3. Decode 480p, 720p and 1080p VP9 in Nano and in the browser (the GStreamer part is on branch `video-fixes`), with sleep and wake, and many opens and closes.
4. Compare VP9 with H.264 before making VP9 the default: the same content at the same quality and size, hardware against hardware (H.264 on Hantro): battery current, CPU load, dropped frames, bytes downloaded. VP9 is expected to need fewer bytes; whether it costs less power on this chip is unknown.
