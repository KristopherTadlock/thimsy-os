// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The two platforms that the ES-DE home shows beside the library's systems, Applications and Recently Played
//! (nano/NanoEsdePlatforms.h). A platform is its place among the library's systems, and these two have numbers of their
//! own far above any place.

pub const APPS: i32 = 1 << 20;
pub const RECENT: i32 = APPS + 1;

/// The two after the library's systems. Never alone: without a system the view says so.
pub fn append(list: &mut Vec<i32>, apps: bool, recent: bool) {
    if list.is_empty() {
        return;
    }
    list.extend(apps.then_some(APPS));
    list.extend(recent.then_some(RECENT));
}

/// The place in the list that is `step` (1 or -1) away from `selected`, around the ends. Without `with_apps`
/// Applications is passed over: it goes from one game list to the next, and it has none. `selected` when there is no
/// other.
pub fn step(list: &[i32], selected: i32, step: i32, with_apps: bool) -> i32 {
    let count = list.len() as i64;
    (1..count)
        .map(|k| (i64::from(selected) + i64::from(step) * k).rem_euclid(count))
        .find(|&at| with_apps || list[at as usize] != APPS)
        .map_or(selected, |at| at as i32)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn applications_and_recently_played_come_last_and_never_alone() {
        let mut list = vec![4, 2];
        append(&mut list, true, true);
        assert_eq!(list, [4, 2, APPS, RECENT]);
        let mut none = vec![];
        append(&mut none, true, true);
        assert!(none.is_empty());
    }

    #[test]
    fn a_step_goes_around_the_ends_and_past_applications() {
        let list = [4, 2, APPS, RECENT];
        assert_eq!(step(&list, 3, 1, true), 0);
        assert_eq!(step(&list, 1, 1, true), 2);
        assert_eq!(step(&list, 1, 1, false), 3);
        assert_eq!(step(&list, 3, -1, false), 1);
        assert_eq!(step(&[4, APPS], 0, 1, false), 0);
        assert_eq!(step(&[], 7, 1, true), 7);
        assert_eq!(step(&list, i32::MAX, 1, true), 0);
    }
}
