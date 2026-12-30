// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

//! nano/NanoSwapPlan.h: the arithmetic of compressed memory and of the swap file on the games drive
//! (docs/linux/DECISIONS.md CU-MEMORY). The session's Swap module decides with it when something is to be done, and
//! thimsy-swap, which does it, how much. Android does not use it yet; its sizes are meant to be the same there.
//!
//! The words used here:
//!   area   the swap area, as large as the memory (MemTotal). A page in it is held compressed in memory or lies on the
//!          card, never both, so the file can never be larger than the memory.
//!   file   the part of the area the file on the games drive has room for now; 0 when there is none.
//!   used   the blocks of 4 KiB in the file that hold a page.
//!   peak   one more than the highest block that may be in use: the file can be cut down to it.
//!   low    the free memory (MemAvailable) below which old pages go to the card.

pub const KIB: i64 = 1024;
pub const MIB: i64 = 1024 * KIB;
pub const GIB: i64 = 1024 * MIB;
pub const PAGE: i64 = 4 * KIB;
/// Written in one go, then a pause.
pub const STEP_BYTES: i64 = 4 * MIB;
pub const STEP_PAGES: i64 = STEP_BYTES / PAGE;
/// Looked through at once when any age will do.
pub const WINDOW_PAGES: i64 = 4 * STEP_PAGES;

fn down_to(value: i64, unit: i64) -> i64 {
    value / unit * unit
}

fn up_to(value: i64, unit: i64) -> i64 {
    down_to(value + unit - 1, unit)
}

// ---- Sizes ----

/// The owner's rule: at most the main memory.
pub fn area_bytes(mem_total: i64) -> i64 {
    down_to(mem_total.max(0), PAGE)
}

/// The owner's rule: 5 % of the drive or 1 GB, whichever is greater, always stays free.
pub fn reserve_bytes(drive_total: i64) -> i64 {
    (drive_total / 20).max(GIB)
}

/// How much the file grows by.
pub fn grow_bytes(area: i64) -> i64 {
    down_to(area / 16, MIB).clamp(64 * MIB, 256 * MIB)
}

/// Below this much free memory, old pages go to the card.
pub fn low_bytes(area: i64) -> i64 {
    (area / 8).clamp(128 * MIB, GIB)
}

/// The file's next size: a whole step more, less when the drive has less to give, and nothing under one write step.
/// None when it cannot grow. `gave_back`: the file was cut because the drive was short, so it grows again only when
/// there is clearly more room (or it would grow and shrink in turn).
pub fn next_file_bytes(
    file: i64,
    area: i64,
    drive_free: i64,
    drive_total: i64,
    gave_back: bool,
) -> Option<i64> {
    let spare = drive_free - reserve_bytes(drive_total);
    let step = grow_bytes(area);
    if file >= area || (gave_back && spare < 2 * step) {
        return None;
    }
    let want = step.min(area - file);
    if spare >= want {
        return Some(file + want);
    }
    let less = down_to(spare, STEP_BYTES);
    (less >= 2 * STEP_BYTES).then_some(file + less)
}

/// The drive has less free than must stay free: the file gives back what it can.
pub fn drive_short(drive_free: i64, drive_total: i64) -> bool {
    drive_free < reserve_bytes(drive_total)
}

// ---- Blocks ----
// The kernel puts a page into the lowest free block, so after a step of `step` pages no block above used + step was
// taken (one more on kernels that never use block 0).

pub fn step_fits(used: i64, step: i64, file: i64, area: i64) -> bool {
    file > 0 && (file >= area || (used + step + 1) * PAGE <= file)
}

pub fn peak_after(peak: i64, used: i64, step: i64, file: i64) -> i64 {
    peak.max(used + step + 1).min(file / PAGE)
}

/// What the file can be cut down to.
pub fn trimmed_bytes(used: i64, peak: i64, file: i64) -> i64 {
    if used == 0 {
        0
    } else {
        up_to(peak * PAGE, MIB).min(file)
    }
}

// ---- When ----

/// How short the free memory is.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Level {
    Fine,
    /// under the mark
    Low,
    /// under half of it
    VeryLow,
    /// under a quarter: a program is about to wait
    Pressing,
}

pub fn level_of(avail: i64, area: i64) -> Level {
    let low = low_bytes(area);
    match avail {
        _ if avail < low / 4 => Level::Pressing,
        _ if avail < low / 2 => Level::VeryLow,
        _ if avail < low => Level::Low,
        _ => Level::Fine,
    }
}

pub fn enough(avail: i64, area: i64) -> bool {
    avail >= low_bytes(area) + low_bytes(area) / 2
}

/// Writing only helps when compressed memory holds something worth moving; [`Level::Pressing`] tries all the same.
pub fn worth_writing(level: Level, zram_mem: i64, area: i64) -> bool {
    level == Level::Pressing || (level > Level::Fine && zram_mem >= low_bytes(area) / 2)
}

/// How long until the next look at the free memory. Nothing looks while the device sleeps.
pub fn look_ms(launch_open: bool, avail: i64, area: i64) -> i64 {
    match launch_open {
        _ if avail < low_bytes(area) / 2 => 1000,
        true => 5000,
        false => 30_000,
    }
}

/// vm.swappiness while there is memory: a game's own data stays where it is.
pub const SWAPPINESS_CALM: i32 = 10;
/// And once there is not.
pub const SWAPPINESS_SHORT: i32 = 100;

/// vm.swappiness, which is `now`. Between the two marks it stays as it is.
pub fn swappiness_for(avail: i64, area: i64, now: i32) -> i32 {
    let low = low_bytes(area);
    if avail < 2 * low || (avail < 2 * low + low / 2 && now == SWAPPINESS_SHORT) {
        SWAPPINESS_SHORT
    } else {
        SWAPPINESS_CALM
    }
}

/// The rest after a step: as long as the step took, so the card is free at least half of the time.
pub fn pause_ms(level: Level, took_ms: i64) -> i64 {
    match level {
        Level::Pressing => 0,
        Level::VeryLow => took_ms.clamp(0, 10_000),
        _ => took_ms.clamp(1000, 10_000),
    }
}

// ---- Ages ----

/// Pages not touched for this long, the oldest first, in seconds the device was awake.
pub const AGES: [i64; 6] = [4 * 3600, 3600, 1800, 600, 120, 10];

/// How many of them a level may use. [`Level::Pressing`] then takes any page.
pub fn ages_for(level: Level) -> usize {
    match level {
        Level::Fine => 0,
        Level::Low => 4,
        Level::VeryLow => 5,
        Level::Pressing => AGES.len(),
    }
}

/// The kernel counts a page's age with the time asleep; the ages above are without it. Told the two clocks at every
/// look (`awake`: CLOCK_MONOTONIC, `boot`: CLOCK_BOOTTIME, in seconds), this knows the sleeps. A sleep counts from the
/// look that saw it, so an age is never too short.
#[derive(Debug, Default)]
pub struct AgeClock {
    /// when a look saw it, and for how long
    sleeps: Vec<(i64, i64)>,
    asleep: i64,
}

impl AgeClock {
    const KEPT: usize = 32;

    pub fn look(&mut self, awake: i64, boot: i64) {
        let asleep = boot - awake;
        if asleep <= self.asleep {
            return;
        }
        if self.sleeps.len() == Self::KEPT {
            // The two oldest become one, at the later time.
            let (_, slept) = self.sleeps.remove(0);
            self.sleeps[0].1 += slept;
        }
        self.sleeps.push((awake, asleep - self.asleep));
        self.asleep = asleep;
    }

    /// The age to ask the kernel for. None: nothing can be that old yet (the kernel would take the question for a wish
    /// to do nothing, so it is not asked).
    pub fn kernel_age(&self, age: i64, awake: i64, boot: i64) -> Option<i64> {
        let since = self.sleeps.iter().filter(|(at, _)| *at > awake - age);
        let in_kernel = age + since.map(|(_, slept)| slept).sum::<i64>();
        (age < awake && in_kernel < boot).then_some(in_kernel)
    }
}

// ---- The card's wear ----

/// At most one area's worth in an hour, and as much again only while a program is about to wait.
#[derive(Debug)]
pub struct HourBudget {
    /// Five minutes each: which, counted from the start, and the bytes written in them.
    slots: [(i64, i64); Self::SLOTS as usize],
}

impl Default for HourBudget {
    fn default() -> Self {
        Self {
            slots: [(-Self::SLOTS, 0); Self::SLOTS as usize],
        }
    }
}

impl HourBudget {
    const SLOT_SECONDS: i64 = 300;
    const SLOTS: i64 = 12;

    /// The sums stop at the largest number: what was written is read from a file.
    pub fn add(&mut self, awake_seconds: i64, bytes: i64) {
        let now = awake_seconds / Self::SLOT_SECONDS;
        let slot = &mut self.slots[now.rem_euclid(Self::SLOTS) as usize];
        if slot.0 != now {
            *slot = (now, 0);
        }
        slot.1 = slot.1.saturating_add(bytes);
    }

    pub fn left(&self, awake_seconds: i64, area: i64, urgent: bool) -> i64 {
        let now = awake_seconds / Self::SLOT_SECONDS;
        let hour = now - Self::SLOTS + 1..=now;
        let recent = self.slots.iter().filter(|(slot, _)| hour.contains(slot));
        let written = recent.fold(0i64, |sum, (_, bytes)| sum.saturating_add(*bytes));
        let most = if urgent { 2 * area } else { area };
        most.saturating_sub(written).max(0)
    }
}

// ---- Bringing everything back ----

pub const FOLD_HOME_MS: i64 = 60 * 1000;
pub const FOLD_AGAIN_MS: i64 = 10 * 60 * 1000;

/// Whether everything on the card and in compressed memory is to be read back and the file to go, with a new key after.
/// Only at home with nothing kept running, when it fits with room to spare, and when it is worth it: the drive is
/// short, or little of the file is in use.
pub fn fold_wanted(
    stored: i64,
    avail: i64,
    used: i64,
    file: i64,
    area: i64,
    short_drive: bool,
) -> bool {
    // A file with nothing in it goes without this.
    let something = file > 0 && used > 0;
    let fits = avail >= stored.saturating_add(low_bytes(area));
    something && fits && (short_drive || used.saturating_mul(PAGE * 4) <= file)
}

// ---- The setting ----

/// "auto", or "0" for off. A size in MB is an older version's, from when the file had a fixed size: it meant "on".
pub const SETTING_KEY: &str = "persist.gammaos.swap.size_mb";
pub const SETTING_AUTO: &str = "auto";

/// An unset value is "".
pub fn setting_on(value: &[u8]) -> bool {
    value.is_empty() || value.iter().any(|c| *c != b'0')
}

#[cfg(test)]
mod tests {
    use super::*;

    const G: i64 = GIB;
    const M: i64 = MIB;

    #[test]
    fn sizes_the_area_is_the_main_memory_and_never_more() {
        assert_eq!(area_bytes(2 * G), 2 * G);
        assert_eq!(area_bytes(2 * G + 4095), 2 * G);
        assert_eq!(area_bytes(0), 0);
        assert_eq!(area_bytes(-1), 0);
    }

    #[test]
    fn sizes_the_drive_keeps_five_percent_or_one_gigabyte_whichever_is_more() {
        assert_eq!(reserve_bytes(8 * G), G); // 5 % is 410 MB
        assert_eq!(reserve_bytes(20 * G), G); // the same either way
        assert_eq!(reserve_bytes(400 * G), 20 * G);
        assert!(!drive_short(20 * G, 400 * G));
        assert!(drive_short(20 * G - 1, 400 * G));
    }

    #[test]
    fn sizes_by_memory() {
        for (ram, low, grow) in [
            (G, 128 * M, 64 * M),
            (2 * G, 256 * M, 128 * M),
            (4 * G, 512 * M, 256 * M),
            (8 * G, G, 256 * M),
            (16 * G, G, 256 * M),
            (512 * M, 128 * M, 64 * M),
        ] {
            assert_eq!(low_bytes(ram), low);
            assert_eq!(grow_bytes(ram), grow);
        }
    }

    #[test]
    fn growth_from_nothing_in_steps_up_to_the_memory() {
        let area = 2 * G + 40 * M;
        let (mut file, mut steps) = (0, 0);
        while let Some(next) = next_file_bytes(file, area, 100 * G, 200 * G, false) {
            file = next;
            steps += 1;
            assert!(file <= area);
            assert!(steps < 40);
        }
        assert_eq!(file, area); // the last step is what was left
        assert_eq!(steps, 17);
    }

    #[test]
    fn growth_stops_at_the_reserve() {
        let (area, drive, keep) = (2 * G, 100 * G, 5 * G);
        let next = |file, free| next_file_bytes(file, area, free, drive, false);
        assert_eq!(next(0, keep + 128 * M), Some(128 * M));
        assert_eq!(next(0, keep + 50 * M), Some(48 * M)); // what there is
        assert_eq!(next(0, keep + 7 * M), None); // not worth it
        assert_eq!(next(0, keep), None);
        assert_eq!(next(64 * M, keep - G), None);
    }

    #[test]
    fn growth_after_giving_back_it_waits_for_clearly_more_room() {
        let (area, drive, keep) = (2 * G, 100 * G, 5 * G);
        let next = |free| next_file_bytes(0, area, free, drive, true);
        assert_eq!(next(keep + 255 * M), None);
        assert_eq!(next(keep + 256 * M), Some(128 * M));
    }

    #[test]
    fn blocks_a_step_fits_only_when_every_block_it_may_take_is_in_the_file() {
        let (file, area) = (64 * M, G);
        let blocks = file / PAGE;
        assert!(!step_fits(0, STEP_PAGES, 0, area)); // no file
        assert!(step_fits(blocks - STEP_PAGES - 1, STEP_PAGES, file, area));
        assert!(!step_fits(blocks - STEP_PAGES, STEP_PAGES, file, area)); // block 0 may be left out
        assert!(step_fits(area / PAGE - 1, STEP_PAGES, area, area)); // as large as the area: always
    }

    #[test]
    fn blocks_the_peak_never_falls_while_blocks_may_be_in_use() {
        assert_eq!(peak_after(0, 0, 1024, 64 * M), 1025);
        // Most were freed: the high ones may still be used.
        assert_eq!(peak_after(5000, 10, 1024, 64 * M), 5000);
        assert_eq!(peak_after(0, 16000, 1024, 64 * M), 64 * M / PAGE);
    }

    #[test]
    fn blocks_the_file_is_cut_to_the_peak_and_goes_when_empty() {
        assert_eq!(trimmed_bytes(0, 9000, 128 * M), 0);
        assert_eq!(trimmed_bytes(1, 1025, 128 * M), 5 * M);
        assert_eq!(trimmed_bytes(1, 128 * M / PAGE, 128 * M), 128 * M);
    }

    #[test]
    fn when_levels() {
        let area = 2 * G; // low 256 MB
        assert_eq!(level_of(256 * M, area), Level::Fine);
        assert_eq!(level_of(256 * M - 1, area), Level::Low);
        assert_eq!(level_of(128 * M - 1, area), Level::VeryLow);
        assert_eq!(level_of(64 * M - 1, area), Level::Pressing);
        assert!(!enough(383 * M, area));
        assert!(enough(384 * M, area));
    }

    #[test]
    fn when_writing_needs_something_worth_moving_unless_it_is_pressing() {
        let area = 2 * G;
        assert!(!worth_writing(Level::Low, 127 * M, area));
        assert!(worth_writing(Level::VeryLow, 128 * M, area));
        assert!(worth_writing(Level::Pressing, 0, area));
        assert!(!worth_writing(Level::Fine, G, area));
    }

    #[test]
    fn when_looks_more_often_the_less_there_is() {
        assert_eq!(look_ms(false, G, 2 * G), 30_000);
        assert_eq!(look_ms(true, G, 2 * G), 5000);
        assert_eq!(look_ms(true, 127 * M, 2 * G), 1000);
        assert_eq!(look_ms(false, 127 * M, 2 * G), 1000);
    }

    #[test]
    fn when_swappiness_has_two_marks_so_it_does_not_flicker() {
        let swappiness = |avail, now| swappiness_for(avail, 2 * G, now);
        assert_eq!(swappiness(G, 60), SWAPPINESS_CALM); // the kernel's own value at the start
        assert_eq!(swappiness(511 * M, SWAPPINESS_CALM), SWAPPINESS_SHORT);
        assert_eq!(swappiness(600 * M, SWAPPINESS_SHORT), SWAPPINESS_SHORT);
        assert_eq!(swappiness(600 * M, SWAPPINESS_CALM), SWAPPINESS_CALM);
        assert_eq!(swappiness(640 * M, SWAPPINESS_SHORT), SWAPPINESS_CALM);
    }

    #[test]
    fn when_the_card_rests_at_least_as_long_as_a_step_took() {
        assert_eq!(pause_ms(Level::Low, 100), 1000);
        assert_eq!(pause_ms(Level::Low, 3000), 3000);
        assert_eq!(pause_ms(Level::VeryLow, 100), 100);
        assert_eq!(pause_ms(Level::Pressing, 3000), 0);
        assert_eq!(pause_ms(Level::Low, 3_600_000), 10_000);
    }

    #[test]
    fn ages_oldest_first_and_more_of_them_the_more_it_presses() {
        assert!(AGES.is_sorted_by(|a, b| a > b));
        assert_eq!(AGES[ages_for(Level::Low) - 1], 600);
        assert_eq!(AGES[ages_for(Level::VeryLow) - 1], 120);
        assert_eq!(ages_for(Level::Pressing), AGES.len());
        assert_eq!(ages_for(Level::Fine), 0);
    }

    #[test]
    fn ages_without_a_sleep_the_kernels_age_is_the_same() {
        let mut clock = AgeClock::default();
        clock.look(5000, 5000);
        assert_eq!(clock.kernel_age(600, 5000, 5000), Some(600));
        assert_eq!(clock.kernel_age(5000, 5000, 5000), None); // nothing is as old as the start
    }

    #[test]
    fn ages_a_night_asleep_does_not_make_the_pages_old() {
        let mut clock = AgeClock::default();
        clock.look(3000, 3000);
        clock.look(3010, 3010 + 28800); // eight hours in between
        // Ten minutes awake, asked right after: the pages used before the sleep are not ten minutes old.
        assert_eq!(clock.kernel_age(600, 3010, 31810), Some(29400));
        // An hour later the sleep is no longer inside the ten minutes.
        assert_eq!(clock.kernel_age(600, 6700, 6700 + 28800), Some(600));
        assert_eq!(clock.kernel_age(3600, 6500, 6500 + 28800), Some(32400));
    }

    #[test]
    fn ages_after_a_restart_of_the_session_every_sleep_counts_as_just_now() {
        let mut clock = AgeClock::default();
        clock.look(9000, 9000 + 50000);
        assert_eq!(clock.kernel_age(600, 9000, 59000), Some(50600));
    }

    #[test]
    fn ages_many_sleeps_are_kept_on_the_safe_side() {
        let mut clock = AgeClock::default();
        for i in 1..=100 {
            clock.look(1000 + i, 1000 + i + i * 100);
        }
        let asleep = 100 * 100;
        assert_eq!(
            clock.kernel_age(600, 1100, 1100 + asleep),
            Some(600 + asleep)
        );
    }

    #[test]
    fn budget_one_area_an_hour_and_as_much_again_when_it_presses() {
        let mut budget = HourBudget::default();
        assert_eq!(budget.left(0, G, false), G);
        budget.add(10, 700 * M);
        budget.add(900, 300 * M);
        assert_eq!(budget.left(1000, G, false), 24 * M);
        assert_eq!(budget.left(1000, G, true), G + 24 * M);
        budget.add(1000, 2 * G);
        assert_eq!(budget.left(1000, G, true), 0);
        assert_eq!(budget.left(3600 + 600, G, false), 0); // the first has passed, the other two not
        assert_eq!(budget.left(3600 + 1500, G, false), G);
    }

    #[test]
    fn fold_only_when_it_fits_and_is_worth_it() {
        let (area, file) = (2 * G, 256 * M);
        let quarter = file / PAGE / 4;
        assert!(fold_wanted(300 * M, 600 * M, quarter, file, area, false));
        assert!(!fold_wanted(
            300 * M,
            600 * M,
            quarter + 1,
            file,
            area,
            false
        ));
        assert!(fold_wanted(300 * M, 600 * M, quarter + 1, file, area, true)); // the drive is short
        assert!(!fold_wanted(300 * M, 555 * M, quarter, file, area, true)); // no room to spare
        assert!(!fold_wanted(300 * M, G, 0, file, area, true)); // an empty file just goes
        assert!(!fold_wanted(300 * M, G, 0, 0, area, true));
    }

    /// Numbers from a file end a sum at the largest one, not the program.
    #[test]
    fn numbers_past_the_largest_end_nothing() {
        let mut budget = HourBudget::default();
        budget.add(0, i64::MAX);
        budget.add(0, i64::MAX);
        budget.add(400, i64::MAX);
        assert_eq!(budget.left(500, G, true), 0);
        assert!(!fold_wanted(i64::MAX, G, 1, G, G, true));
        assert!(!fold_wanted(0, G, i64::MAX, G, G, false));
    }

    #[test]
    fn setting_automatic_unless_off() {
        for value in ["", "auto", "256", "4096", "1"] {
            assert!(setting_on(value.as_bytes()), "{value:?}");
        }
        assert!(!setting_on(b"0"));
    }
}
