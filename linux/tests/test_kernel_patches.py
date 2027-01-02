"""Tests of linux/tools/kernel_patches.py: a hardware target's kernel and U-Boot patches apply
as Buildroot applies them, at zero fuzz (BUILD-12).

The whole-series check needs the pinned tarballs and GNU patch: set THIMSY_KERNEL_TARBALL to
linux-7.3.5.tar.xz and THIMSY_UBOOT_TARBALL to u-boot-2026.10.tar.bz2 (for example from
$THIMSY_WORK/dl/linux/ and dl/uboot/); without them those tests are skipped.
"""
from __future__ import annotations

import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

LINUX = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(LINUX / "tools"))

import kernel_patches  # noqa: E402

HAVE_PATCH = shutil.which("patch") is not None


def run(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = kernel_patches.main(list(argv))
    return code, out.getvalue(), err.getvalue()


class SeriesTest(unittest.TestCase):
    def test_rk3566_kernel_series_in_buildroots_order(self):
        version, patches = kernel_patches.series("thimsy_rk3566_hw", "linux")
        self.assertEqual(version, "7.3.5")
        rel = [p.relative_to(LINUX).as_posix() for p in patches]
        gen = LINUX / "gpl" / "generated" / "rk3566" / "linux"
        want = ["gpl/generated/rk3566/linux/patches/" + n
                for n in (gen / "series").read_text(encoding="utf-8").split()]
        board = sorted(p.name for p in (LINUX / "gpl" / "board" / "rk3566" / "linux" / "patches").glob("*.patch"))
        want += ["gpl/board/rk3566/linux/patches/" + n for n in board]
        # The generated series is scripts/unpack's order, which is BR2_LINUX_KERNEL_PATCH's
        # folders in order and each folder in C-locale order; Thimsy's patches come last.
        self.assertEqual(rel, want)
        self.assertEqual(board, ["0046-mmc-core-shorten-tuning-data-timeout.patch",
                                 "0102-soc-rockchip-pm-config.patch",
                                 "0103-drm-rockchip-vop2-turn-planes-counter-clockwise.patch",
                                 "0104-arm64-dts-rockchip-rg-arc-d-touch-in-the-picture.patch",
                                 "0106-drm-fbdev-client-commit-at-bind.patch",
                                 "0107-arm64-dts-rockchip-rk356x-usb2-host-phy-clock.patch",
                                 "0108-input-rk805-pwrkey-press-ends-a-suspend.patch",
                                 "0109-phy-rockchip-inno-usb2-a-second-run-keeps-charger-detection.patch",
                                 "0120-mmc-dw_mmc-rockchip-first-tuning-waits-for-the-pads.patch",
                                 "0121-mmc-dw_mmc-rockchip-quick-sweep-before-the-full-one.patch",
                                 "0122-i2c-rk3x-a-bus-speed-from-the-command-line.patch",
                                 "0123-arm64-dts-rockchip-rgxx3-boot-slot-in-one-pass.patch",
                                 "0124-drm-panel-st7701-rg-arc-short-waits.patch",
                                 "0125-drm-panel-st7701-rg-arc-short-switch-off-at-a-restart.patch",
                                 "0200-media-dt-bindings-rockchip-rk3568-vdec.patch",
                                 "0201-media-rkvdec-add-the-vdpu346-variant.patch",
                                 "0202-arm64-dts-rockchip-rk356x-vdpu346-nodes.patch",
                                 "0203-arm64-dts-rockchip-rk356x-vdec-reg-order.patch",
                                 "0204-media-rkvdec-irq-without-a-context.patch",
                                 "0205-media-rkvdec-clocks-not-kept-from-probe.patch",
                                 "0206-media-rkvdec-vdpu346-hevc-rps-dimensions.patch",
                                 "0207-media-rkvdec-vdpu381-read-caches.patch",
                                 "0208-media-rkvdec-hevc-controls-first.patch",
                                 "0209-media-rkvdec-vdpu383-hevc-complete-refused.patch",
                                 "0210-media-rkvdec-hevc-bound-rps-reads.patch",
                                 "0211-media-rkvdec-hevc-bound-predicted-rps.patch",
                                 "0212-media-rkvdec-vdpu381-hevc-refuse-without-rps.patch",
                                 "0213-media-rkvdec-hevc-cache-every-rps-set.patch",
                                 "0214-media-rkvdec-hevc-check-rps-allocation.patch",
                                 "0220-media-rkvdec-vp9-rename-get-ref-buf.patch",
                                 "0221-media-rkvdec-vp9-common-file.patch",
                                 "0222-media-rkvdec-vdpu381-vp9.patch",
                                 "0223-media-rkvdec-vdpu346-vp9.patch",
                                 "0224-media-rkvdec-vdpu381-vp9-clear-registers.patch",
                                 "0225-media-rkvdec-vdpu381-vp9-watchdog.patch",
                                 "0226-media-rkvdec-vdpu381-vp9-read-caches.patch",
                                 "0227-media-rkvdec-vdpu381-vp9-colmv-offset.patch",
                                 "0228-media-rkvdec-check-the-vp9-profile.patch",
                                 "0229-media-rkvdec-vdpu381-vp9-refused-controls-and-bit-depth.patch",
                                 "0230-media-rkvdec-vdpu346-h264-only-on-request.patch",
                                 "0231-media-rkvdec-vdpu381-reset-the-core-after-an-error.patch",
                                 "0232-media-rkvdec-size-the-rcb-for-the-picture-decoded.patch",
                                 "0233-media-rkvdec-vdpu381-fail-a-refused-h264-or-hevc-job.patch",
                                 "0234-media-rkvdec-vdpu346-off-unless-asked.patch",
                                 "0235-media-rkvdec-vdpu346-no-clock-work-when-left-off.patch",
                                 "0236-media-rkvdec-vdpu346-on-by-default.patch",
                                 "0900-arm64-dts-rockchip-rg-arc-bl31-suspend.patch"])

    def test_uboot_series(self):
        version, patches = kernel_patches.series("thimsy_rk3566_hw", "uboot")
        self.assertEqual(version, "2026.10")
        # 0007 needs 0003 before it. 0004 and 0005 stand alone, so they can be taken out again
        # (their headers).
        self.assertEqual([p.name for p in patches], ["0002-bootstage-grow-fdt-before-report.patch",
                                                     "0003-decompressors-allow-unaligned-access.patch",
                                                     "0004-clk-rk3568-sdmmc-internal-divider.patch",
                                                     "0005-rockchip-rk3568-dcache-before-relocation.patch",
                                                     "0007-zstd-build-at-O2.patch",
                                                     "0900-rockchip-export-the-boot-mode-and-power-on-source.patch",
                                                     "0901-rgxx3-buzz-beside-the-card-read.patch",
                                                     "0902-rgxx3-i2c0-faster.patch",
                                                     "0903-rgxx3-silent-console.patch"])

    def test_flipbase_patches_name_their_origin(self):
        # linux/gpl/README.md: a licence line first, then where the file is from. FlipBase is MIT, whose
        # notice goes with every copy (LICENSE.FlipBase).
        seen = 0
        for p in sorted((LINUX / "gpl" / "board" / "rk3566").glob("*/patches/*.patch")):
            head = p.read_text(encoding="utf-8").split("\n", 2)
            self.assertTrue(head[0].startswith("SPDX-License-Identifier: "), p.name)
            self.assertTrue(head[1].startswith("Thimsy-Provenance: "), p.name)
            if head[1].startswith("Thimsy-Provenance: FlipBase "):
                seen += 1
                self.assertIn("%s (https://github.com/apommel/FlipBase at 42cd8557, MIT" % p.name, head[1])
        self.assertEqual(seen, 7)
        notice = (LINUX / "LICENSE.FlipBase").read_text(encoding="utf-8")
        self.assertIn("MIT License", notice)
        self.assertIn("Aur\u00e9lien Pommel", notice)

    def test_list_and_usage(self):
        code, out, _err = run("list", "thimsy_qemu_aarch64_hw")
        self.assertEqual((code, out), (0, ""))
        code, _out, err = run("check", "nope")
        self.assertEqual(code, 2)
        self.assertIn("unknown target", err)
        code, _out, err = run("check", "thimsy_rk3566_hw", "--tarball", str(LINUX / "README.md"))
        self.assertEqual(code, 2)
        self.assertIn("is not linux-7.3.5.tar.xz", err)

    def test_a_patch_that_cannot_be_read_is_no_failed_patch(self):
        # Exit status 1 says that patches do not apply.
        with mock.patch.object(kernel_patches, "pinned_sha256", return_value=None), \
                mock.patch.object(kernel_patches.refresh, "check_series",
                                  side_effect=kernel_patches.refresh.ImportError_("x.patch: unreadable")), \
                tempfile.TemporaryDirectory() as tmp:
            tarball = Path(tmp) / "linux-7.3.5.tar.xz"
            tarball.write_bytes(b"")
            code, _out, err = run("check", "thimsy_rk3566_hw", "--tarball", str(tarball))
        self.assertEqual((code, err), (2, "kernel_patches: x.patch: unreadable\n"))

    def test_refreshed_patches_say_so(self):
        # rocknix.json's "refreshed" list and the patches' provenance lines agree.
        rj = json.loads((LINUX / "generated" / "rk3566" / "rocknix.json").read_text(encoding="utf-8"))
        listed = set(rj["linux"].get("refreshed", {}).get("patches", {}))
        root = LINUX / "gpl" / "generated" / "rk3566" / "linux" / "patches"
        said = {p.relative_to(root).as_posix() for p in root.glob("*/*.patch")
                if p.read_text(encoding="utf-8").split("\n", 1)[0].endswith("refreshed to zero fuzz on linux-7.3.5")}
        self.assertEqual(listed, said)
        self.assertTrue(said, "the 20261202 import has ten refreshed patches")


@unittest.skipUnless(HAVE_PATCH, "GNU patch is not on PATH")
class WholeSeriesTest(unittest.TestCase):
    def check(self, env, package):
        tarball = os.environ.get(env)
        if not tarball:
            self.skipTest("%s is not set" % env)
        code, out, err = run("check", "thimsy_rk3566_hw", "--package", package, "--tarball", tarball)
        self.assertEqual(code, 0, out + err)
        self.assertIn(" 0 fail at -F0 -g0 -p1 -t -N", out)

    def test_rk3566_kernel_series_applies_at_zero_fuzz(self):
        self.check("THIMSY_KERNEL_TARBALL", "linux")

    def test_rk3566_uboot_series_applies_at_zero_fuzz(self):
        self.check("THIMSY_UBOOT_TARBALL", "uboot")


if __name__ == "__main__":
    unittest.main()
