"""The RK3566's VDPU346 decoder (DECISIONS.md CU-VP9): the patches name their origin, come in an
order that builds, keep H.264 on Hantro unless asked, and the kernel config builds the driver.
That the patches apply is test_kernel_patches.py's (tools/kernel_patches.py check); that the
decoder decodes is a device test (TODO.md, CU-VP9)."""
import re
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
PATCHES = LINUX / "gpl/board/rk3566/linux/patches"


def decoder_patches():
    return sorted(PATCHES.glob("02*.patch"))


def added(text):
    return "\n".join(line[1:] for line in text.split("\n") if line.startswith("+") and not line.startswith("+++"))


def patch(number):
    (path,) = PATCHES.glob(number + "-*.patch")
    return path.read_text(encoding="utf-8")


class DecoderPatchesTest(unittest.TestCase):
    def test_each_names_its_licence_origin_and_author(self):
        self.assertEqual(len(decoder_patches()), 32)
        for p in decoder_patches():
            text = p.read_text(encoding="utf-8")
            head = text.split("\n", 2)
            self.assertRegex(head[0], r"^SPDX-License-Identifier: GPL-2\.0", p.name)
            self.assertRegex(head[1], r"^Thimsy-Provenance: (OpenWrt PR 26704|chewitt/linux|written for Thimsy)", p.name)
            self.assertRegex(text, r"(?m)^From: .+<.+>$", p.name)
            if "written for Thimsy" not in head[1]:
                self.assertRegex(head[1], r"commit/?\s?[0-9a-f]{40}", p.name)

    def test_the_base_comes_before_vp9(self):
        numbers = [int(p.name[:4]) for p in decoder_patches()]
        self.assertEqual(numbers, list(range(200, 215)) + list(range(220, 237)))
        self.assertIn('"rockchip,rk3568-vdec"', added(patch("0201")))
        self.assertIn("V4L2_PIX_FMT_VP9_FRAME", added(patch("0223")))

    def test_the_device_tree_has_the_decoder_its_iommu_and_sram(self):
        nodes = added(patch("0202"))
        for part in ('"rockchip,rk3568-vdec"', "sram = <&vdec_sram>;", "iommus = <&vdec_mmu>;",
                     "vdec_mmu: iommu@fdf80800", "sram@fdcc0000"):
            self.assertIn(part, nodes)

    def test_h264_on_rkvdec_is_off_unless_asked(self):
        text = added(patch("0230"))
        self.assertIn("static bool vdpu346_h264;", text)
        self.assertIn(".num_coded_fmts = ARRAY_SIZE(vdpu346_coded_fmts) - 1,", text)
        self.assertRegex(text, r"(?s)/\* Last: offered only with vdpu346_h264")

    def test_the_decoder_is_on_and_can_be_turned_off(self):
        self.assertIn("static bool vdpu346 = true;", added(patch("0236")))
        text = added(patch("0234"))
        self.assertIn("static bool vdpu346;", text)
        self.assertIn("if ((variant == &vdpu346_variant || variant == &vdpu346_h264_variant) &&", text)

    def test_unbinding_the_decoder_left_off_touches_no_clock(self):
        # Runtime PM resumes a device before it is unbound, and the one left off has no drvdata.
        self.assertEqual(added(patch("0235")).count("if (!rkvdec)"), 2)

    def test_a_failed_or_hung_core_is_reset(self):
        text = added(patch("0231"))
        for part in ("VDPU381_SOFTRST_EN", "reset_control_assert(rkvdec->resets);",
                     ".reset = vdpu381_reset,", "rkvdec->variant->ops->reset(rkvdec);"):
            self.assertIn(part, text)

    def test_the_counts_buffer_holds_the_structure(self):
        self.assertIn("#define RKVDEC_VP9_COUNT_SIZE      sizeof(struct rkvdec_vp9_inter_frame_symbol_counts)",
                      added(patch("0229")))

    def test_the_kernel_config_builds_the_decoder(self):
        fragment = (LINUX / "board/rk3566/linux.d/00-base.fragment").read_text(encoding="utf-8")
        for option in ("CONFIG_VIDEO_ROCKCHIP_VDEC", "CONFIG_ROCKCHIP_IOMMU"):
            self.assertRegex(fragment, r"(?m)^%s=y$" % option)
        config = (LINUX / "gpl/generated/rk3566/linux/config").read_text(encoding="utf-8")
        for option in ("CONFIG_SRAM", "CONFIG_V4L2_VP9"):
            self.assertTrue(re.search(r"(?m)^%s=y$" % option, config), option)


if __name__ == "__main__":
    unittest.main()
