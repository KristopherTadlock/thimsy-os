// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;
use crate::testing::Folder;

/// Writes down each step, and fails at one of them.
#[derive(Default)]
struct Fake {
    steps: Vec<String>,
    fail: &'static str,
    /// The zip that has a theme in it.
    good: &'static str,
    size: i64,
    list: Vec<u8>,
}

impl Fake {
    fn step(&mut self, name: &'static str, path: &[u8]) -> bool {
        self.steps.push(format!("{name} {}", path.escape_ascii()));
        name != self.fail
    }
}

impl Work for Fake {
    fn download(&mut self, url: &[u8], path: &[u8]) -> i32 {
        self.step("download", path);
        self.size = if url.ends_with(self.good.as_bytes()) {
            1001
        } else {
            1000
        };
        7
    }
    fn extract(&mut self, _: &[u8], folder: &[u8]) -> bool {
        self.step("extract", folder)
    }
    fn make_folders(&mut self, folder: &[u8]) -> bool {
        self.step("make", folder)
    }
    fn remove_tree(&mut self, path: &[u8]) -> bool {
        self.step("remove", path) || !path.ends_with(b"/x")
    }
    fn move_to(&mut self, _: &[u8], to: &[u8]) -> bool {
        self.step("move", to)
    }
    fn fix_ownership(&mut self, path: &[u8]) -> bool {
        self.step("own", path)
    }
    fn remove_file(&mut self, path: &[u8]) -> bool {
        self.step("unlink", path)
    }
    fn file_size(&mut self, _: &[u8]) -> i64 {
        self.size
    }
    fn read_file(&mut self, path: &[u8]) -> Vec<u8> {
        self.step("read", path);
        self.list.clone()
    }
    fn find_theme(&mut self, folder: &[u8]) -> Vec<u8> {
        if self.step("find", folder) {
            b"/t".to_vec()
        } else {
            Vec::new()
        }
    }
    fn progress(&mut self, percent: i32) {
        self.steps.push(percent.to_string());
    }
}

#[test]
fn a_set_is_installed_step_by_step() {
    let mut work = Fake {
        good: "main.zip",
        ..Fake::default()
    };
    assert_eq!(
        install(b"x", b"https://github.com/a/x.git/", b"/r", &mut work),
        Ok(())
    );
    let steps = [
        "remove /r/.dl_stage",
        "make /r/.dl_stage/tree",
        "5",
        "download /r/.dl_stage/theme.zip",
        "download /r/.dl_stage/theme.zip",
        "50",
        "extract /r/.dl_stage/tree",
        "80",
        "find /r/.dl_stage/tree",
        "remove /r/x",
        "move /r/x",
        "remove /r/.dl_stage",
        "own /r/x",
        "100",
    ];
    assert_eq!(work.steps, steps);
}

#[test]
fn a_failure_says_where_and_leaves_no_work_behind() {
    for (fail, good, failure) in [
        ("make", "zip", Failure::Download),
        ("", "none", Failure::Download),
        ("extract", "zip", Failure::Extract),
        ("find", "zip", Failure::NoTheme),
        ("remove", "zip", Failure::Move),
        ("move", "zip", Failure::Move),
    ] {
        let mut work = Fake {
            fail,
            good,
            ..Fake::default()
        };
        assert_eq!(
            install(b"x", b"https://gitlab.com/x", b"/r", &mut work),
            Err(failure)
        );
        assert_eq!(work.steps.last().unwrap(), "remove /r/.dl_stage");
        assert_eq!(
            work.steps.iter().any(|step| step == "remove /r/x"),
            failure == Failure::Move
        );
    }
    let mut work = Fake::default();
    for name in ["", ".x", "../x", "a/b", "a b", "a\0", &"a".repeat(65)] {
        assert_eq!(
            install(name.as_bytes(), b"", b"/r", &mut work),
            Err(Failure::BadName)
        );
    }
    assert!(work.steps.is_empty());
}

#[test]
fn the_zip_is_at_the_repository_s_address() {
    let urls = |git: &str| zip_urls(git.as_bytes()).map(|url| String::from_utf8(url).unwrap());
    assert_eq!(
        urls("https://gitlab.com/a/b.git//")[1],
        "https://gitlab.com/a/b/-/archive/main/b-main.zip"
    );
    assert_eq!(
        urls("https://x.org/b")[0],
        "https://x.org/b/archive/refs/heads/master.zip"
    );
    assert_eq!(urls(".git")[0], ".git/archive/refs/heads/master.zip");
    assert_eq!(urls("//")[0], "/archive/refs/heads/master.zip");
}

#[test]
fn the_list_has_what_can_be_installed() {
    let list = br#"{"themes": [1, {"name": "A", "reponame": "a", "variants": [1, 2], "url": 5},
        {"name": "B", "reponame": "../b"}, {"reponame": "c"}]}"#;
    let mut work = Fake {
        list: list.to_vec(),
        ..Fake::default()
    };
    let fetched = fetch_list(b"url", b"/r", &mut work);
    assert_eq!(
        (fetched.code, fetched.bytes, fetched.themes.len()),
        (7, list.len(), 1)
    );
    let one = &fetched.themes[0];
    assert_eq!(
        (one.name.as_slice(), one.variants, one.url.as_slice()),
        (b"A".as_slice(), 2, b"".as_slice())
    );
    let steps = [
        "remove /r/.dl_stage",
        "make /r",
        "unlink /r/.themes.json",
        "download /r/.themes.json",
        "read /r/.themes.json",
    ];
    assert_eq!(work.steps, steps);
    for text in ["", "[]", "{}", r#"{"themes": {}}"#] {
        assert_eq!(read_list(text.as_bytes()), None, "{text}");
    }
}

#[test]
fn a_theme_is_found_at_the_top_or_one_level_down() {
    let folder = Folder::new();
    let base = folder.at("tree");
    assert_eq!(find_theme(&base), None);
    folder.make("tree/.git");
    folder.make("tree/a/b");
    folder.write("tree/.git/capabilities.xml", b"");
    folder.write("tree/a/b/capabilities.xml", b"");
    assert_eq!(find_theme(&base), None);
    folder.make("tree/c");
    folder.write("tree/c/capabilities.xml", b"");
    assert_eq!(find_theme(&base), Some(folder.at("tree/c")));
    folder.write("tree/capabilities.xml", b"");
    assert_eq!(find_theme(&base), Some(base.clone()));
    assert!(is_installed(b"c", &[b"/none", &base]) && !is_installed(b"a", &[&base]));
}
