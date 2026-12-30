// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoVidContainer.h's calls. The files are C++'s, by their descriptors.

use nano_core::vid_container::{self as container, ChunkRun};

crate::ffi! {
    /// 1 when the buffer was filled from `at` on, else 0.
    fill nano_ffi_vid_read_at(to; fd: i32, at: i64) -> i64 { container::read_at(fd, at, to).into() }
    /// The kind of the box at `at`, the length of its header, and its size.
    fn nano_ffi_vid_box_at(fd: i32, at: i64, end: i64) -> Option<(Vec<u8>, i64, i64)> {
        container::box_at(fd, at, end).map(|b| (b.kind.to_vec(), b.head, b.size))
    }
    /// Place and length of the payloads of the boxes of a kind, at most so many.
    fn nano_ffi_vid_boxes(fd: i32, start: i64, end: i64, kind: &[u8], most: usize) -> Vec<(i64, i64)> {
        container::boxes(fd, start, end, kind).take(most).collect()
    }
    fn nano_ffi_vid_table_entries(count: u32, box_length: i64, head: i64, entry_size: i64) -> u32 {
        container::table_entries(count, box_length, head, entry_size)
    }
    fn nano_ffi_vid_sample_offsets(
        chunks: Vec<u64>, runs: Vec<ChunkRun>, sizes: Vec<u32>, file_size: i64,
    ) -> Vec<i64> {
        container::sample_offsets(&chunks, &runs, &sizes, file_size)
    }
    fn nano_ffi_vid_ticks_to_ns(cluster: i64, block: i64, scale: i64) -> i64 {
        container::ticks_to_ns(cluster, block, scale)
    }
    fn nano_ffi_vid_cut_cue_text(text: &[u8]) -> Vec<u8> { container::cut_cue_text(text).to_vec() }
    fn nano_ffi_vid_starts_number(text: &[u8]) -> bool { container::starts_number(text) }
    fn nano_ffi_vid_style_int(text: &[u8], low: i32, high: i32) -> i32 { container::style_int(text, low, high) }
    fn nano_ffi_vid_style_float(text: &[u8], low: f32, high: f32) -> f32 {
        container::style_float(text, low, high)
    }
}
