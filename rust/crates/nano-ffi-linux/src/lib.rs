// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Nano's Rust on Linux, as one static library: Nano's own (nano/NanoFfi.h) and libthimsy's (libthimsy/src/ffi.h).
//! Two libraries in one program do not link, and Android's Nano has no libthimsy.

pub use nano_ffi::*;
pub use thimsy_ffi::*;
