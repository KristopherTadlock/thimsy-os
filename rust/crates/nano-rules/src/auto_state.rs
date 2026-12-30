// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

//! nano/NanoAutoState.h: Quick Resume, a state at the power off and a resume only after a saved one (DECISIONS.md
//! CU-AUTOSAVE-OFF-1). The header also has what a launch does with RetroArch's own settings, which is Nano's alone.

/// Whether the close at a power off or a restart asks RetroArch for its state: the game was started with Quick Resume
/// on, and it still is (a user who turned it off in the game wants no resume).
pub fn save_at_power_off(launched_with_quick_resume: bool, quick_resume_on_now: bool) -> bool {
    launched_with_quick_resume && quick_resume_on_now
}

/// The record of a power off that saved the game: RetroArch said that its state file is written. Older Linux images
/// recorded "graceful" for any clean exit, whether there was a state or not: no resume from that one.
pub const SAVED_RECORD: &str = "saved";

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_power_off_saves_only_with_quick_resume_on_at_the_launch_and_now() {
        assert!(save_at_power_off(true, true));
        assert!(!save_at_power_off(true, false));
        assert!(!save_at_power_off(false, true));
        assert!(!save_at_power_off(false, false));
    }
}
