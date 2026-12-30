// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Update files that the real tools/mkupdate.py wrote.
//!
//! No test may start a program while another has a card locked. The new process has every open descriptor of this one until
//! its program runs, the locked card among them, so the card stays locked for a moment after its test let go of it, and the
//! next step finds it busy. The updater starts no program, and its descriptors are closed in one. So the tool runs once,
//! before the first device of any test is there.

use std::path::Path;
use std::process::Command;
use std::sync::LazyLock;

use super::*;

pub struct Release {
    pub old: Version,
    pub new: Version,
    pub whole: Vec<u8>,
    pub step: Vec<u8>,
}

/// An error is the tool's, for the one test that needs it.
pub static RELEASE: LazyLock<Result<Release, String>> = LazyLock::new(|| {
    let made = std::env::temp_dir().join(format!("thimsy-update-release-{}", std::process::id()));
    let release = make(&made);
    let _ = fs::remove_dir_all(&made);
    release
});

fn make(made: &Path) -> Result<Release, String> {
    let stays = Prog::new("ppsspp", 3100, 401);
    let core = |length, seed| Prog::new("core-mgba", length, seed).core();
    let old = Version::new("0.1.0", 1, 40).with(vec![stays.clone(), core(3200, 402)]);
    let new = Version::new("0.2.0", 2, 44).with(vec![stays, core(4200, 412)]);
    let python = std::env::var_os("THIMSY_PYTHON").unwrap_or("python3".into());
    let run = |arguments: &[&str]| {
        let mut tool = Command::new(&python);
        tool.arg("-B").arg(source_dir().join("tools/mkupdate.py"));
        let ran = tool.args(arguments).current_dir(made).output();
        let ran = ran.map_err(|e| format!("{}: {e}", python.display()))?;
        if ran.status.success() {
            return Ok(());
        }
        Err(String::from_utf8_lossy(&ran.stderr).into_owned())
    };
    for v in [&old, &new] {
        let name = |what: &str| format!("{}.{what}", v.name);
        let (boot, root) = (name("boot"), name("root"));
        let (programs, out) = (name("programs"), name("update.tar"));
        put(&made.join(&programs).join("programs.json"), v.list());
        for p in &v.programs {
            put(&made.join(&programs).join("opt").join(p.path()), &p.data);
        }
        put(&made.join(&boot), &v.boot);
        put(&made.join(&root), &v.root);
        run(&[
            "whole",
            "--layout",
            LAYOUT,
            "--device",
            DEVICE,
            "--family",
            "rk3566",
            "--version",
            v.name,
            "--boot",
            &boot,
            "--root",
            &root,
            "--programs",
            &programs,
            "--out",
            &out,
        ])?;
    }
    let (from, to, out) = ("0.1.0.update.tar", "0.2.0.update.tar", "step.update.tar");
    run(&["step", "--from", from, "--to", to, "--out", out])?;
    Ok(Release {
        whole: read(&made.join(to)),
        step: read(&made.join(out)),
        old,
        new,
    })
}
