// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The size of an H.264 picture, from its sequence parameter set.

/// The bits, most significant first. None past the end, or at a number that cannot be one.
struct Bits<'a> {
    bytes: &'a [u8],
    at: usize,
}

impl Bits<'_> {
    fn bit(&mut self) -> Option<bool> {
        let byte = self.bytes.get(self.at / 8)?;
        let bit = byte >> (7 - self.at % 8) & 1;
        self.at += 1;
        Some(bit != 0)
    }

    fn bits(&mut self, count: u32) -> Option<u32> {
        (0..count).try_fold(0, |n, _| Some(n << 1 | u32::from(self.bit()?)))
    }

    /// Exp-Golomb.
    fn unsigned(&mut self) -> Option<u32> {
        let mut zeros = 0;
        while !self.bit()? {
            zeros += 1;
            if zeros > 31 {
                return None;
            }
        }
        Some((1 << zeros) - 1 + self.bits(zeros)?)
    }

    fn signed(&mut self) -> Option<i64> {
        let k = i64::from(self.unsigned()?);
        Some(if k % 2 != 0 { (k + 1) / 2 } else { -(k / 2) })
    }

    fn scaling_list(&mut self, size: usize) -> Option<()> {
        let (mut last, mut next) = (8, 8);
        for _ in 0..size {
            if next != 0 {
                next = (last + self.signed()?) & 0xff;
            }
            if next != 0 {
                last = next;
            }
        }
        Some(())
    }
}

/// `sps` without the bytes that keep a start code out of it.
fn without_emulation(sps: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(sps.len());
    let mut rest = sps;
    while let Some((&first, behind)) = rest.split_first() {
        if let Some(more) = rest.strip_prefix(&[0, 0, 3]) {
            out.extend_from_slice(&[0, 0]);
            rest = more;
        } else {
            out.push(first);
            rest = behind;
        }
    }
    out
}

/// The profiles whose sets say something of the colours.
const WITH_CHROMA: [u32; 13] = [100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135];
const LARGEST: i64 = 8192;

/// Width and height from an SPS (from its NAL header on, without a start code). None when it says none.
pub fn size(sps: &[u8]) -> Option<(i32, i32)> {
    if sps.len() < 4 {
        return None;
    }
    let set = without_emulation(&sps[1..]);
    let mut r = Bits { bytes: &set, at: 0 };
    let profile = r.bits(8)?;
    r.bits(16)?; // constraints, level
    r.unsigned()?; // seq_parameter_set_id
    if WITH_CHROMA.contains(&profile) {
        let chroma = r.unsigned()?;
        if chroma == 3 {
            r.bit()?; // separate_colour_plane_flag
        }
        r.unsigned()?; // bit_depth_luma_minus8
        r.unsigned()?; // bit_depth_chroma_minus8
        r.bit()?; // qpprime_y_zero_transform_bypass
        // seq_scaling_matrix_present
        if r.bit()? {
            for i in 0..if chroma != 3 { 8 } else { 12 } {
                if r.bit()? {
                    r.scaling_list(if i < 6 { 16 } else { 64 })?;
                }
            }
        }
    }
    r.unsigned()?; // log2_max_frame_num_minus4
    match r.unsigned()? {
        0 => {
            r.unsigned()?; // log2_max_pic_order_cnt_lsb_minus4
        }
        1 => {
            r.bit()?;
            r.signed()?;
            r.signed()?;
            let count = r.unsigned()?;
            if count > 255 {
                return None;
            }
            for _ in 0..count {
                r.signed()?;
            }
        }
        _ => {}
    }
    r.unsigned()?; // max_num_ref_frames
    r.bit()?; // gaps_in_frame_num_value_allowed
    let blocks_wide = i64::from(r.unsigned()?) + 1;
    let units_high = i64::from(r.unsigned()?) + 1;
    // frame_mbs_only
    let fields = if r.bit()? { 1 } else { 2 };
    if fields == 2 {
        r.bit()?; // mb_adaptive_frame_field
    }
    r.bit()?; // direct_8x8_inference
    let (mut crop_x, mut crop_y) = (0, 0);
    if r.bit()? {
        // Left, right, top, bottom.
        crop_x = i64::from(r.unsigned()?) + i64::from(r.unsigned()?);
        crop_y = i64::from(r.unsigned()?) + i64::from(r.unsigned()?);
    }
    // 4:2:0, the common case: two pixels a unit across, and down two for a frame, four for fields.
    let width = blocks_wide * 16 - crop_x * 2;
    let height = units_high * 16 * fields - crop_y * 2 * fields;
    let fits = |side: i64| {
        i32::try_from(side)
            .ok()
            .filter(|_| (1..=LARGEST).contains(&side))
    };
    Some((fits(width)?, fits(height)?))
}
