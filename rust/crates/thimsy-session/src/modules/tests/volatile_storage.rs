// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! VolatileStorage: the storage_volatile notice, once, before Nano starts, on a boot whose /storage is S00base's tmpfs,
//! and nothing on any other.

use crate::modules::battery::{TOAST_KEY, notice_json};
use crate::modules::volatile_storage::*;
use crate::testing::{Rig, text};

const TMPFS: &str = "/dev/root / erofs ro 0 0\ntmpfs /storage tmpfs rw,nosuid,nodev 0 0\n";
const TOAST: &str = "/storage/.config/thimsy/data/system/nano_prompt/toast.json";

/// Not started.
fn rig(mounts: &str) -> Rig {
    let rig = Rig::of(make(), "{}");
    rig.write("/proc/mounts", mounts);
    rig
}

/// There before the first Nano, whenever that one looks: nothing is timed from its first frame.
#[test]
fn says_once_that_nothing_is_kept() {
    let rig = rig(TMPFS);
    rig.start();
    assert!(rig.running("VolatileStorage"));
    assert_eq!(rig.value(TOAST_KEY), "1");
    let notice = text(notice_json(1, "storage_volatile", "", 10000));
    assert_eq!(rig.read(TOAST), notice);
    // A Nano that ended after its splash, and the next one: the same notice, not a second.
    for shown in ["1", "0", "1"] {
        rig.set_key(FIRST_FRAME_KEY, shown);
    }
    rig.advance(60000);
    assert_eq!(rig.value(TOAST_KEY), "1");
}

#[test]
fn a_session_started_again_does_not_repeat_it() {
    let rig = rig(TMPFS);
    rig.set(FIRST_FRAME_KEY, "1");
    rig.start();
    assert_eq!(rig.value(TOAST_KEY), "");
}

#[test]
fn nothing_with_the_data_partition_mounted() {
    let rig = rig("/dev/mmcblk1p4 /storage ext4 rw,noatime 0 0\ntmpfs /storage/x tmpfs rw 0 0\n");
    rig.start();
    assert_eq!(rig.value(TOAST_KEY), "");
}
