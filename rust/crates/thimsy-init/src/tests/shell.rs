// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! lib.sh, which the scripts source, and this crate on the same files: they say the same.

use std::path::Path;
use std::process::Command;

use super::{Random, World};
use crate::disk::partition_name;

const LIB: &str = concat!(
    env!("CARGO_MANIFEST_DIR"),
    "/../../../linux/board/common/rootfs-overlay/usr/share/thimsy/init/lib.sh"
);

const SCRIPT: &str = r#"
. "$1"
thimsy_persist a none; printf 'persist %s\n' "$PERSIST_OUT"
thimsy_ro a none; printf 'read-only %s\n' "$RO_OUT"
thimsy_build_prop a none; printf 'build %s\n' "$BUILD_PROP_OUT"
if thimsy_load_bootdisk || thimsy_resolve_boot_disk; then
	thimsy_partname "$BOOT_DISK" 6
	thimsy_is_emmc "$BOOT_DISK" && kind=emmc || kind=card
	printf 'disk %s %s %s\n' "$BOOT_DISK" "$PARTNAME_OUT" "$kind"
else
	printf 'disk none\n'
fi
thimsy_log TAG "a message"
thimsy_warn TAG "another"
thimsy_kmsg "a third"
thimsy_mark now
printf 'config %s\n' "${THIMSY_CONFIG#"$R"}"
thimsy_tool FOUND thimsy-readfile; printf 'tool %s\n' "${FOUND#"$THIMSY_TOOLDIR"}"
thimsy_tool FOUND nothing-here; printf 'tool %s\n' "$FOUND"
"#;

/// What this crate says to the same questions.
fn answers(world: &World) -> String {
    let root = world.root();
    let show = |value: Option<Vec<u8>>| {
        String::from_utf8(value.unwrap_or_else(|| b"none".to_vec())).unwrap()
    };
    let mut out = format!(
        "persist {}\nread-only {}\nbuild {}\n",
        show(root.persist("a")),
        show(root.read_only("a")),
        show(root.build_prop("a"))
    );
    out += &match root.boot_disk() {
        Some(disk) => {
            let kind = if root.is_emmc(&disk) { "emmc" } else { "card" };
            format!("disk {disk} {} {kind}\n", partition_name(&disk, 6))
        }
        None => "disk none\n".to_owned(),
    };
    root.log("TAG", "a message");
    root.warn("TAG", "another");
    root.kernel_log("a third");
    root.mark("now");
    let tool = root.tool("thimsy-readfile");
    let tool = tool.strip_prefix(world.tools()).unwrap().display();
    out + &format!(
        "config {}\ntool /{tool}\ntool {}\n",
        crate::root::CONFIG,
        root.tool("nothing-here").display()
    )
}

/// The logs that a run left, which it takes away.
fn logs(world: &World) -> [String; 3] {
    [
        "/run/thimsy/log/boot.log",
        "/dev/kmsg",
        "/run/thimsy/boot/now",
    ]
    .map(|path| {
        let text = world.read(path);
        let _ = std::fs::remove_file(world.path(path));
        text
    })
}

/// Files that a system could have, and some that it should not.
fn fill(world: &World, random: &mut Random) {
    world.folder("/dev");
    for folder in ["/run/thimsy/log", "/run/thimsy/boot"] {
        if random.below(8) > 0 {
            world.folder(folder);
        }
    }
    let ends = ["\n", "\n", "\n", ""];
    let clock = [
        "1.25 0.50",
        "",
        "7",
        " 3.5\t9",
        "12345.67 890.12 x",
        "1.0 2\nmore",
    ];
    if random.below(8) > 0 {
        let text = [random.pick(&clock), random.pick(&ends)].concat();
        world.write("/proc/uptime", text);
    }
    let lines = [
        "a=1", "a=", "a", "a= 2 ", "b=3", "ab=4", " a=5", "a =6", "a=x=y", "=7", "", "#a=8",
        "a=\\n", "a=9 9", "a=\t",
    ];
    for path in [
        "/storage/.config/thimsy/persist.props",
        "/usr/share/thimsy/build.props",
    ] {
        if random.below(8) > 0 {
            let mut text = String::new();
            for _ in 0..random.below(5) {
                text += random.pick(&lines);
                text += "\n";
            }
            text += random.pick(&lines);
            text += random.pick(&ends);
            world.write(path, text);
        }
    }
    if random.below(4) > 0 {
        let text = ["x", " x y ", "", "\n1", "\t"][random.below(5)];
        world.write(
            "/run/thimsy/props/ro/a",
            [text, random.pick(&ends)].concat(),
        );
    }
    disks(world, random);
}

fn disks(world: &World, random: &mut Random) {
    let disks = [("mmcblk0", 179), ("mmcblk1", 180), ("sda", 8), ("vda", 254)];
    for (disk, major) in disks {
        if random.below(4) == 0 {
            continue;
        }
        let folder = format!("/sys/class/block/{disk}");
        world.write(&format!("{folder}/dev"), format!("{major}:0\n"));
        world.write(&format!("{folder}/uevent"), format!("DEVNAME={disk}\n"));
        if random.below(3) > 0 {
            let kind = random.pick(&["MMC\n", "SD\n", "MMC", "x\n"]);
            world.write(&format!("{folder}/device/type"), kind);
        }
        for number in 1..=3 {
            let name = partition_name(disk, number);
            world.folder(&format!("{folder}/{name}"));
            let part = format!("/sys/class/block/{name}");
            world.write(&format!("{part}/dev"), format!("{major}:{number}\n"));
            world.write(&format!("{part}/partition"), format!("{number}\n"));
            // Cards written from one image have the same.
            let guid = random.pick(&["AB-1", "ab-2", "Cd-3", ""]);
            let end = random.pick(&ends_of_lines());
            world.write(
                &format!("{part}/uevent"),
                format!("PARTN={number}\nPARTUUID={guid}{end}"),
            );
        }
    }
    if random.below(2) == 0 {
        let number = random.pick(&["179:3", "180:3", "8:0", "9:9"]);
        world.write(
            "/proc/self/mountinfo",
            format!("1 0 0:1 / / rw - rootfs r rw\n22 1 {number} / / ro - erofs x ro\n23 22 0:5 / /dev rw\n"),
        );
    }
    let words = [
        "root=PARTUUID=ab-1",
        "root=PARTUUID=CD-3/PARTNROFF=1",
        "root=PARTUUID=zz",
        "root=PARTUUID=",
        "root=/dev/mmcblk1p3",
        "root=/dev/sda",
        "root=/dev/none",
        "root=",
        "quiet",
        "xroot=/dev/sda1",
    ];
    let line = [random.pick(&words), "  ", random.pick(&words)].concat();
    world.write("/proc/cmdline", line + random.pick(&ends_of_lines()));
    if random.below(4) == 0 {
        let text = random.pick(&[
            "BOOT_DISK=vda\nROOT_PART=vda3\n",
            "ROOT_PART=sda3\nBOOT_DISK=sda",
            "BOOT_DISK=\n",
            "",
        ]);
        world.write("/run/thimsy/bootdisk", text);
    }
}

fn ends_of_lines() -> [&'static str; 3] {
    ["\n", "\n", ""]
}

#[test]
fn lib_sh_says_the_same() {
    let has = |program: &str| {
        let found = Command::new(program).args(["-c", ":"]).output();
        found.is_ok_and(|out| out.status.success())
    };
    let busybox = Command::new("busybox").args(["sh", "-c", ":"]).output();
    let mut shells = vec![vec!["sh"]];
    if has("dash") {
        shells.push(vec!["dash"]);
    }
    if busybox.is_ok_and(|out| out.status.success()) {
        shells.push(vec!["busybox", "sh"]);
    }
    let cases = std::env::var("THIMSY_CASES").map_or(150, |n| n.parse().unwrap());
    let mut random = Random(0x7468_696d_7379);
    for case in 0..cases {
        let world = World::new("shell");
        // As thimsy-readfile reads a file that is neither large nor replaced.
        world.tool("thimsy-readfile", r#"[ -f "$3" ] && cat "$3""#);
        fill(&world, &mut random);
        let want = answers(&world);
        let want_logs = logs(&world);
        for shell in &shells {
            let out = Command::new(shell[0])
                .args(&shell[1..])
                .args(["-c", SCRIPT, "sh"])
                .arg(Path::new(LIB))
                .env("THIMSY_ROOT", world.path("/").as_os_str())
                .env("THIMSY_TOOLDIR", world.tools())
                .env("LC_ALL", "C")
                .output()
                .unwrap();
            let said = String::from_utf8(out.stdout).unwrap();
            assert_eq!(said, want, "case {case}, {shell:?}");
            assert_eq!(logs(&world), want_logs, "case {case}, {shell:?}");
        }
    }
}
