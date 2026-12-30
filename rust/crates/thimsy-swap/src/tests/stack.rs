// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-swap's work (stack.rs; CU-MEMORY) against a kernel in memory (fake.rs). The program is also ended after every
//! single call it makes and run again, and each call fails once. linux/tests/qemu/swap_guest.py does the same with the
//! real kernel.

use std::panic::{AssertUnwindSafe, catch_unwind};

use nano_rules::swap_plan::{AGES, GIB as G, MIB as M};
use thimsy_base::sys::{EIO, ENOSPC};

use super::fake::{FakeKernel, Killed};
use crate::stack::{ROOM, SwapStack, Why, WriteOrder};
use crate::sys::Space;

type Done = Result<(), Why>;

#[derive(Clone, Default)]
struct Rig {
    k: FakeKernel,
    line: String,
}

fn order() -> WriteOrder {
    WriteOrder {
        budget: 2 * G,
        urgent: 4 * G,
        ages: AGES.into(),
        max_ms: 1_000_000_000,
    }
}

impl Rig {
    /// One run of the program. Whether it went well.
    fn run(&mut self, f: impl Fn(&mut SwapStack) -> Done) -> bool {
        let mut stack = SwapStack::new(&mut self.k);
        let outcome = f(&mut stack);
        let line = stack.report(&outcome).line();
        self.line = String::from_utf8(line).expect("a line of text");
        self.k.program_ends();
        outcome.is_ok()
    }

    fn start(&mut self) -> bool {
        self.run(|s| s.start())
    }

    fn place(&mut self) -> bool {
        self.run(|s| s.place(b"/storage/GAMES"))
    }

    fn write(&mut self) -> bool {
        self.run(|s| s.write_old(&order()))
    }

    fn says(&self, what: &str) -> bool {
        self.line.split_whitespace().any(|word| word == what)
    }

    /// The place of the first call that has this in its text.
    fn find(&self, what: &str) -> Option<usize> {
        self.k.log.iter().position(|call| call.contains(what))
    }

    fn note(&self) -> &str {
        self.k.note.as_deref().unwrap_or("")
    }

    fn nothing_broken(&self) {
        assert_eq!(self.k.broken, [""; 0]);
    }
}

/// Compressed memory with a place for the file.
fn placed() -> Rig {
    let mut r = Rig::default();
    assert!(r.start() && r.place());
    r
}

/// One with a full memory of old pages.
fn short_of_memory() -> Rig {
    let mut r = placed();
    r.k.available = 0;
    r.k.touch_pages(200_000, 20_000);
    r
}

// ---- start ----

#[test]
fn start_compressed_memory_as_large_as_the_memory_with_no_file() {
    let mut r = Rig::default();
    assert!(r.start());
    assert!(r.k.swapped);
    assert_eq!(r.k.disksize, 2 * G);
    assert_eq!(r.k.zram["comp_algorithm"], "lz4");
    assert_eq!(r.k.zram["compressed_writeback"], "1");
    assert_eq!(r.k.limit, 0);
    assert!(r.k.limit_on);
    assert_eq!(r.k.file, None);
    assert!(!r.k.header_page); // or it would lie on the card for good
    for word in ["state=memory", "backing=1", "size=2147483648", "file=0"] {
        assert!(r.says(word), "{word}: {}", r.line);
    }
}

#[test]
fn start_the_key_is_named_and_never_shown() {
    let mut r = Rig::default();
    assert!(r.start());
    let at = r
        .find("load thimsy-swap [")
        .expect("a table for the encryption");
    assert_eq!(
        r.k.log[at],
        "load thimsy-swap [0 4194304 crypt aes-xts-plain64 :64:logon:thimsy-swap:pages 0 253:3 0 2 \
         sector_size:4096 iv_large_sectors]"
    );
    assert!(r.k.keys.is_empty());
    assert!(!r.note().contains("key"));
    assert!(!r.line.contains("key"));
}

#[test]
fn start_without_aes_instructions_adiantum() {
    let mut r = Rig::default();
    r.k.cpuinfo = "Features : fp asimd evtstrm crc32\n"; // "aes" must be a word of its own
    assert!(r.start());
    assert!(
        r.find("xchacha12,aes-adiantum-plain64 :32:logon:")
            .is_some()
    );
}

#[test]
fn start_no_encryption_means_no_card() {
    let mut r = Rig::default();
    r.k.dm_crypt_works = false;
    assert!(r.start());
    assert!(r.k.swapped);
    assert!(r.k.backing.is_empty());
    assert!(r.k.dm.is_empty());
    assert_eq!(r.k.zram["comp_algorithm"], "lz4");
    assert!(r.says("backing=0"));
    assert!(r.line.contains("why=the encryption"));
    assert!(!r.write());
}

#[test]
fn start_a_kernel_that_cannot_write_back_still_compresses() {
    let mut r = Rig::default();
    r.k.has_backing = false;
    assert!(r.start());
    assert!(r.k.swapped);
    assert!(r.says("state=memory") && r.says("backing=0"));
}

#[test]
fn start_a_kernel_without_device_mapper_still_compresses() {
    let mut r = Rig::default();
    r.k.has_dm = false;
    assert!(r.start());
    assert!(r.k.swapped);
    assert!(r.says("state=memory") && r.says("backing=0"));
}

#[test]
fn start_a_kernel_without_zram_says_so_and_the_end_is_no_failure() {
    let mut r = Rig::default();
    (r.k.has_zram, r.k.has_dm) = (false, false);
    assert!(!r.start());
    assert!(r.line.contains("error state=off"));
    assert!(r.line.contains("no compressed memory (zram)"));
    assert!(r.run(|s| s.off()), "{}", r.line); // rcK runs it all the same
}

#[test]
fn start_older_kernels_keep_their_algorithm_and_their_way_of_writing() {
    let mut r = Rig::default();
    (r.k.knows_lz4, r.k.has_compressed_writeback) = (false, false);
    assert!(r.start());
    assert!(r.k.swapped && !r.k.backing.is_empty());
}

#[test]
fn start_a_second_start_changes_nothing() {
    let mut r = Rig::default();
    assert!(r.start());
    let calls = r.k.log.len();
    assert!(r.start());
    assert_eq!(r.k.log.len(), calls);
}

// ---- place ----

#[test]
fn place_the_folder_is_covered_and_no_file_made() {
    let r = placed();
    assert!(r.k.folder && r.k.hidden && r.k.covered);
    assert_eq!(r.k.file, None);
}

#[test]
fn place_a_file_a_power_cut_left_is_deleted() {
    let mut r = Rig::default();
    assert!(r.start());
    r.k.folder = true;
    r.k.file = Some(512 * M);
    assert!(r.place());
    assert_eq!(r.k.file, None);
}

#[test]
fn place_only_exfat() {
    let mut r = Rig::default();
    assert!(r.start());
    r.k.exfat = false;
    assert!(!r.place());
    assert!(r.line.contains("is not exFAT"));
    assert!(!r.k.folder);
}

#[test]
fn place_a_read_only_drive_stays_as_it_is() {
    let mut r = Rig::default();
    assert!(r.start());
    r.k.read_only = true;
    assert!(!r.place());
    assert!(r.k.swapped); // compressed memory goes on
}

// ---- write ----

#[test]
fn write_the_file_starts_with_the_first_write_and_grows_with_it() {
    let mut r = placed();
    r.k.available = 0;
    r.k.freed_per_page = 2048;
    r.k.touch_pages(400_000, 20_000); // 1.5 GB, old
    assert!(r.write());
    // It stops at one and a half times the mark, 384 MB.
    assert!((384 * M..=384 * M + 4 * M).contains(&(r.k.on_card() * 2048)));
    let (file, held) = (r.k.file.unwrap_or(-1), r.k.on_card() * 4096);
    assert!((held..=held + 2 * 128 * M).contains(&file));
    assert_eq!(file, r.k.room_bytes());
    assert!(r.says("state=card"));
    r.nothing_broken();
    // The order of growing: the file, the loop device, then the room.
    let order = ["reserve", "loop", "linear 7:6 0"].map(|call| r.find(call).expect(call));
    assert!(order.is_sorted_by(|a, b| a < b), "{order:?}");
}

#[test]
fn write_the_oldest_pages_go_first() {
    let mut r = placed();
    r.k.available = 200 * M;
    r.k.touch_pages(200_000, 700); // eleven minutes
    r.k.touch_pages(100_000, 20_000); // over five hours
    assert!(r.write());
    assert!(r.k.pages[..200_000].iter().all(|page| page.block.is_none()));
    assert!(r.k.on_card() > 90_000);
}

#[test]
fn write_what_was_used_in_the_last_ten_minutes_stays_in_memory() {
    let mut r = placed();
    r.k.available = 200 * M;
    r.k.touch_pages(200_000, 300);
    assert!(r.write());
    assert_eq!(r.k.on_card(), 0);
    assert_eq!(r.k.file, None); // nor is a file made for nothing
    assert_eq!(r.find("reserve"), None);
    assert!(r.line.contains("no page is old enough"));
}

#[test]
fn write_when_it_presses_any_page_goes() {
    let mut r = placed();
    r.k.available = 20 * M;
    r.k.touch_pages(200_000, 1);
    assert!(r.write());
    assert!(r.k.on_card() > 0);
    assert!(r.find("page_indexes=0-4095").is_some());
    r.nothing_broken();
}

#[test]
fn write_an_older_kernel_without_ranges_stops_instead() {
    let mut r = placed();
    r.k.knows_ranges = false;
    r.k.available = 20 * M;
    r.k.touch_pages(200_000, 1);
    assert!(r.write());
    assert_eq!(r.k.on_card(), 0);
    assert_eq!(r.k.file, None); // and made no file to find that out
}

#[test]
fn write_an_older_kernel_without_times_marks_all_and_waits() {
    let mut r = placed();
    r.k.knows_ages = false;
    r.k.available = 200 * M;
    r.k.touch_pages(200_000, 1);
    let before = r.k.clock;
    assert!(r.write());
    assert!(r.k.on_card() > 0);
    assert!(r.k.clock - before >= 30_000);
}

#[test]
fn write_little_held_compressed_is_not_worth_it() {
    let mut r = placed();
    r.k.available = 200 * M;
    r.k.touch_pages(1000, 20_000);
    assert!(r.write());
    assert_eq!(r.k.on_card(), 0);
}

#[test]
fn write_never_more_than_the_memory() {
    let mut r = Rig::default();
    r.k.mem_total = G;
    r.k.available = 10 * M;
    r.k.freed_per_page = 0; // writing never helps: it goes on to the end
    assert!(r.start() && r.place());
    r.k.touch_pages((G / 4096) as usize, 20_000);
    let all = WriteOrder {
        budget: 100 * G,
        urgent: 100 * G,
        ..order()
    };
    assert_eq!(SwapStack::new(&mut r.k).write_old(&all), Ok(()));
    assert_eq!(r.k.file, Some(G));
    assert_eq!(r.k.on_card() * 4096, G);
    r.nothing_broken();
}

#[test]
fn write_a_kernel_that_leaves_out_block_zero() {
    let mut r = Rig::default();
    r.k.reserves_block_0 = true;
    r.k.available = 0;
    assert!(r.start() && r.place());
    r.k.touch_pages(300_000, 20_000);
    assert!(r.write());
    assert!(r.k.on_card() > 0);
    r.nothing_broken();
}

#[test]
fn write_the_reserve_of_the_drive_is_never_touched() {
    let mut r = placed();
    r.k.drive = Space {
        total: 100 * G,
        free: 5 * G + 100 * M, // 5 % is 5 GB
    };
    r.k.available = 0;
    r.k.freed_per_page = 10;
    r.k.touch_pages(400_000, 20_000);
    assert!(r.write());
    assert_eq!(r.k.file, Some(100 * M));
    assert!(r.line.contains("why=the games drive has no more to give"));
    r.nothing_broken();
}

#[test]
fn write_a_drive_that_is_nearly_full_gets_no_file() {
    let mut r = placed();
    r.k.drive = Space {
        total: 10 * G,
        free: G - 1,
    };
    r.k.available = 0;
    r.k.touch_pages(100_000, 20_000);
    assert!(r.write());
    assert_eq!(r.k.file, None);
}

#[test]
fn write_the_hours_budget_ends_it() {
    let mut r = placed();
    r.k.available = 100 * M;
    r.k.touch_pages(200_000, 20_000);
    let little = WriteOrder {
        budget: 10 * M,
        ..order()
    };
    assert!(r.run(|s| s.write_old(&little)));
    assert_eq!(r.k.on_card() * 4096, 10 * M);
    assert!(r.says("wrote=10485760"));
}

#[test]
fn write_it_ends_after_a_minute_for_the_next_look() {
    let mut r = placed();
    r.k.available = 200 * M;
    r.k.freed_per_page = 1500;
    r.k.touch_pages(200_000, 20_000);
    let minute = WriteOrder {
        max_ms: WriteOrder::MAX_MS,
        ..order()
    };
    let before = r.k.clock;
    assert_eq!(SwapStack::new(&mut r.k).write_old(&minute), Ok(()));
    assert!((60_000..=62_000).contains(&(r.k.clock - before)));
}

#[test]
fn write_a_signal_ends_it_after_the_step() {
    let mut r = short_of_memory();
    r.k.stop_after_writes = Some(2);
    assert!(r.write());
    assert_eq!(r.k.on_card(), 2048);
}

#[test]
fn write_no_file_while_something_can_reach_the_folder() {
    let mut r = short_of_memory();
    r.k.uncovered_by = "process 77 has /storage/GAMES without its cover";
    assert!(!r.write());
    assert!(r.line.contains("process 77"));
    assert_eq!(r.k.file, None);
}

#[test]
fn write_without_a_drive_there_is_nothing_to_do() {
    let mut r = Rig::default();
    assert!(r.start());
    r.k.available = 0;
    assert!(!r.write());
    assert!(r.line.contains("no games drive"));
}

#[test]
fn write_a_card_that_fails_is_said_and_the_pages_stay() {
    let mut r = short_of_memory();
    r.k.card_fails = true;
    assert!(!r.write());
    assert!(r.line.contains("writing to the card"));
    assert_eq!(r.k.on_card(), 0);
}

#[test]
fn write_an_interrupted_change_of_the_room_is_tried_again() {
    let mut r = short_of_memory();
    r.k.fail_eintr = 3;
    assert!(r.write());
    assert!(r.k.on_card() > 0);
}

#[test]
fn write_a_room_that_cannot_change_leaves_no_file() {
    let mut r = short_of_memory();
    r.k.fail_eintr = 1000;
    assert!(!r.write());
    assert_eq!(r.k.file, None);
    assert!(r.k.dm[ROOM].waiting.is_none());
    r.nothing_broken();
}

/// The drive said that it had room, and filled up before the file could take it.
#[test]
fn write_a_drive_that_fills_up_meanwhile_keeps_no_file() {
    let mut r = short_of_memory();
    let calls = r.k.log.len();
    assert!(r.write());
    let reserve = r.find("reserve").expect("a file") - calls;
    let mut r = short_of_memory();
    r.k.refuse = Some((reserve as u32, ENOSPC));
    assert!(!r.write());
    assert!(
        r.line
            .contains("why=room for 128 MB on the games drive: No space left on device"),
        "{}",
        r.line
    );
    assert_eq!((r.k.file, r.k.loop_size), (None, None));
    r.nothing_broken();
}

/// exFAT may cut a file back to what was written when another user of it closes it.
#[test]
fn write_a_file_that_came_out_shorter_is_not_used() {
    let mut r = short_of_memory();
    r.k.file_stays_at = Some(128 * M - 4096);
    assert!(!r.write());
    assert!(
        r.line.contains("why=the loop device: Input/output error"),
        "{}",
        r.line
    );
    assert_eq!((r.k.file, r.k.loop_size, r.k.on_card()), (None, None, 0));
    r.nothing_broken();
}

/// The drive was pulled out, or something deleted the file in a computer: nothing here can mend that.
#[test]
fn write_a_file_that_is_gone_while_it_is_in_use_is_said() {
    let mut r = filled();
    r.k.file = None;
    let calls = r.k.log.len();
    assert!(!r.write());
    assert!(
        r.line
            .contains("why=the swap file is gone while it is in use")
    );
    assert_eq!(r.k.log.len(), calls);
}

// ---- Shrinking ----

/// 200 MB on the card.
fn much_on_the_card() -> Rig {
    let mut r = placed();
    r.k.available = 0;
    r.k.freed_per_page = 5000;
    r.k.touch_pages(80_000, 20_000);
    assert!(r.write());
    assert!(r.k.on_card() > 50_000);
    r
}

#[test]
fn trim_what_is_in_use_stays() {
    let mut r = much_on_the_card();
    let was = r.k.file;
    assert!(r.run(|s| s.trim(true)));
    assert!(r.k.file <= was);
    assert!(r.k.file >= Some(r.k.on_card() * 4096));
    assert_eq!(r.k.file, Some(r.k.room_bytes()));
    assert_eq!(r.k.loop_size, r.k.file);
    r.nothing_broken();
    assert!(r.note().contains("gave_back=1"));
}

#[test]
fn trim_after_freed_pages_it_is_cut_only_to_the_highest_block_that_was_taken() {
    let mut r = much_on_the_card();
    // The low blocks are free again; the high ones are still in use.
    r.k.bring_back(40_000);
    assert!(r.run(|s| s.trim(false)));
    let highest = r.k.blocks.last().expect("a block in use");
    assert!(r.k.file >= Some((highest + 1) * 4096));
    r.nothing_broken();
}

#[test]
fn trim_with_nothing_on_the_card_the_file_goes() {
    let mut r = much_on_the_card();
    r.k.free_pages(80_000);
    assert!(r.run(|s| s.trim(false)));
    assert_eq!(r.k.file, None);
    assert_eq!(r.k.loop_size, None);
    assert!(r.k.swapped);
    assert!(r.says("state=memory"));
    r.nothing_broken();
    // And it can begin again.
    r.k.available = -r.k.written * r.k.freed_per_page;
    r.k.touch_pages(80_000, 20_000);
    assert!(r.write());
    assert!(r.k.file > Some(0));
}

#[test]
fn trim_without_the_note_nothing_is_cut_blindly() {
    let mut r = much_on_the_card();
    r.k.bring_back(50_000);
    let was = r.k.file;
    r.k.note = Some("drive=/storage/GAMES\n".into()); // no peak
    assert!(r.run(|s| s.trim(false)));
    assert_eq!(r.k.file, was);
    r.nothing_broken();
}

// ---- Bringing everything back ----

#[test]
fn fold_everything_comes_back_and_the_key_is_new() {
    let mut r = much_on_the_card();
    r.k.log.clear();
    assert!(r.run(|s| s.fold()));
    assert_eq!(r.k.file, None);
    assert!(r.k.swapped);
    assert!(r.find("key thimsy-swap:pages").is_some());
    let (off, gone) = (r.find("swapoff"), r.find("no file"));
    assert!(off.is_some() && off < gone);
    assert!(r.note().contains("drive=/storage/GAMES\n")); // the place stays
    r.nothing_broken();
}

#[test]
fn fold_when_it_does_not_fit_everything_stays() {
    let mut r = much_on_the_card();
    r.k.swap_off_fails = true;
    let on_card = r.k.on_card();
    assert!(!r.run(|s| s.fold()));
    assert!(r.k.swapped);
    assert_eq!(r.k.on_card(), on_card);
    assert!(r.k.file > Some(0));
    assert!(r.find("oom_score_adj -1000").is_some());
}

#[test]
fn release_the_drive_is_let_go_and_compressed_memory_stays() {
    let mut r = much_on_the_card();
    assert!(r.run(|s| s.release()));
    assert!(r.k.swapped);
    assert!(!r.k.covered && !r.k.folder);
    assert_eq!(r.k.file, None);
    assert_eq!(r.k.loop_size, None);
    assert!(r.note().contains("drive=\n"));
    r.nothing_broken();
}

#[test]
fn release_without_a_file_no_swapoff_is_needed() {
    let mut r = placed();
    assert!(r.run(|s| s.release()));
    assert_eq!(r.find("swapoff"), None);
    assert!(!r.k.covered && !r.k.folder);
}

#[test]
fn off_nothing_is_left() {
    let mut r = much_on_the_card();
    assert!(r.run(|s| s.off()));
    assert!(!r.k.swapped && !r.k.covered && !r.k.folder);
    assert!(r.k.dm.is_empty());
    assert_eq!(r.k.file, None);
    assert_eq!(r.k.loop_size, None);
    assert_eq!(r.k.disksize, 0);
    assert!(r.says("state=off"));
    r.nothing_broken();
    assert!(r.run(|s| s.off())); // again: nothing to do
}

#[test]
fn off_a_swapoff_that_fails_leaves_the_file_where_it_is() {
    let mut r = much_on_the_card();
    r.k.swap_off_fails = true;
    assert!(!r.run(|s| s.off()));
    assert!(r.k.file > Some(0));
    assert!(r.k.covered);
    r.nothing_broken();
}

#[test]
fn off_a_zram_that_stays_held_is_said() {
    let mut r = Rig::default();
    assert!(r.start());
    r.k.busy = true;
    assert!(!r.run(|s| s.off()));
    assert!(r.line.contains("resetting zram"));
    assert!(r.k.clock >= 2000); // it tried for a while
}

// ---- Ended at any moment ----

/// Whatever became of a run, what is on the card can still be read, and what a session does next works.
fn goes_on(r: &mut Rig, after: &str) {
    r.k.program_ends();
    r.k.check();
    assert_eq!(r.k.broken, [""; 0], "{after}");
    assert!(r.start(), "{after}: {}", r.line);
    assert!(r.place(), "{after}: {}", r.line);
    assert!(r.k.swapped, "{after}");
    r.k.available = -r.k.written * r.k.freed_per_page;
    r.k.touch_pages(5000, 20_000);
    // A start that failed at a device goes on without a card.
    let card = r.says("backing=1");
    assert_eq!(r.write(), card, "{after}: {}", r.line);
    assert!(r.run(|s| s.off()), "{after}: {}", r.line);
    assert!(r.k.dm.is_empty(), "{after}");
    assert_eq!((r.k.file, r.k.loop_size), (None, None), "{after}");
    assert_eq!(r.k.broken, [""; 0], "{after}");
}

/// Runs `f` again and again, ended after 0, 1, 2... changing calls, each time from the state that `from` is in.
/// Then the same with that call failing alone.
fn cut_short_everywhere(from: Rig, f: impl Fn(&mut SwapStack) -> Done) {
    let mut calls = 0;
    loop {
        assert!(calls < 500);
        let mut r = from.clone();
        r.k.kill_after = Some(calls);
        let end = catch_unwind(AssertUnwindSafe(|| {
            let _ = f(&mut SwapStack::new(&mut r.k));
        }));
        let killed = end.is_err_and(|with| with.is::<Killed>());
        goes_on(&mut r, &format!("ended after {calls} calls"));
        if !killed {
            break;
        }
        calls += 1;
    }
    assert!(calls > 3);
    for calls in 0..calls {
        let mut r = from.clone();
        r.k.refuse = Some((calls, EIO));
        let _ = f(&mut SwapStack::new(&mut r.k));
        goes_on(&mut r, &format!("an error after {calls} calls"));
    }
}

/// A small device, so there are few steps: the file is made and grows once.
fn small() -> Rig {
    let mut r = Rig::default();
    r.k.mem_total = G;
    assert!(r.start() && r.place());
    r.k.available = 0;
    r.k.freed_per_page = 10240;
    r.k.touch_pages(26_000, 20_000);
    r
}

fn filled() -> Rig {
    let mut r = small();
    assert!(r.write());
    assert!(r.k.on_card() > 19_000);
    r
}

fn filled_and_freed(pages: usize) -> Rig {
    let mut r = filled();
    r.k.free_pages(pages);
    r
}

#[test]
fn killed_while_starting() {
    cut_short_everywhere(Rig::default(), |s| s.start());
}

#[test]
fn killed_while_placing() {
    let mut started = Rig::default();
    assert!(started.start());
    cut_short_everywhere(started, |s| s.place(b"/storage/GAMES"));
}

#[test]
fn killed_while_writing_and_growing() {
    cut_short_everywhere(small(), |s| s.write_old(&order()));
}

#[test]
fn killed_while_cutting() {
    cut_short_everywhere(filled_and_freed(18_000), |s| s.trim(true));
}

#[test]
fn killed_while_the_empty_file_goes() {
    cut_short_everywhere(filled_and_freed(26_000), |s| s.trim(false));
}

#[test]
fn killed_while_folding() {
    cut_short_everywhere(filled(), |s| s.fold());
}

#[test]
fn killed_while_letting_the_drive_go() {
    cut_short_everywhere(filled(), |s| s.release());
}

#[test]
fn killed_while_ending() {
    cut_short_everywhere(filled(), |s| s.off());
}
