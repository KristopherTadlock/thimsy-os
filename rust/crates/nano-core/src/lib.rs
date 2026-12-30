// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Nano's shared logic, for Android and Linux: one module here for each of nano/'s that is Rust. Nano's C++ calls it
//! through the header the module always had (crates/nano-ffi, nano/NanoFfi.h).
//!
//! Text from files, the network and the settings is bytes, as it was in C++: a file's name need not be UTF-8.

#![forbid(unsafe_code)]

pub mod json;
pub mod number;
pub mod wire;
