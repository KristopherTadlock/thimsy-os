// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

//! nano/NanoLaunchGuard.h: how long a start may take.

/// A launch that has drawn no window this long after its start command is given up by itself ("The game did not
/// start"). The session calls an end sooner than this a start that failed.
pub const START_WATCH_MS: i64 = 30_000;
