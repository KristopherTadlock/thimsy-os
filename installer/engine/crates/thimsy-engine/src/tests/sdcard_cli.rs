//! `sdcard-write` through `cli::run`: the refusals the command itself
//! makes before `sdcard.rs` is reached, the dry run's result, and a real
//! write's (card files need the `test-hooks` feature).
use crate::cli::{self, Command, Global};
use crate::events::{MemorySink, Reporter};
use serde_json::Value;
use std::path::{Path, PathBuf};
use std::sync::Arc;

const GIB: u64 = 1 << 30;
const ARC_D: &str = "anbernic-rg-arc-d";

fn run(g: &Global, cmd: Command) -> (i32, Vec<Value>) {
    // A real write keeps a log and prunes old ones: not among those of
    // whoever runs the tests.
    let logs = tempfile::tempdir().unwrap();
    crate::runlog::test::USER_DIR.with(|d| *d.borrow_mut() = Some(logs.path().to_path_buf()));
    let cap = Arc::new(MemorySink::default());
    let rep = Reporter::new(cap.clone());
    let mut outputs = Vec::new();
    let code = cli::run(g, cmd, &rep, &mut |v| outputs.push(v));
    crate::runlog::test::USER_DIR.with(|d| *d.borrow_mut() = None);
    let mut lines: Vec<Value> = cap
        .0
        .lock()
        .unwrap()
        .iter()
        .map(|e| serde_json::to_value(e).unwrap())
        .collect();
    lines.extend(outputs);
    (code, lines)
}

fn global(catalog: Option<&Path>) -> Global {
    Global {
        json: true,
        catalog: catalog.map(Path::to_path_buf),
        lang: "en".into(),
        host: Some("linux".into()),
    }
}

/// The code of the run's error event.
fn error_code(lines: &[Value]) -> String {
    let e = lines
        .iter()
        .find(|v| v["type"] == "error")
        .unwrap_or_else(|| panic!("no error event: {lines:#?}"));
    e["code"].as_str().unwrap().to_string()
}

fn write_cmd(image: &Path, drive: &Path, size: u64, sha: Option<&str>, dry: bool) -> Command {
    Command::SdcardWrite {
        device: ARC_D.into(),
        image: image.to_path_buf(),
        drive: drive.to_path_buf(),
        confirm_size: size,
        expect_sha256: sha.map(str::to_string),
        dry_run: dry,
        confirm_serial: None,
        confirm_seq: None,
    }
}

/// The bundled catalog as files, with the ARC-D's `linux:` block given a
/// published hash.
fn catalog_with_hash(dir: &Path, sha: &str) -> PathBuf {
    let root = dir.join("catalog");
    let cat = crate::catalog::Catalog::bundled().unwrap();
    for (name, text) in &cat.files {
        let text = if name.ends_with(&format!("{ARC_D}.yaml")) {
            let with = format!("linux:\n  image_sha256: \"{sha}\"\n");
            assert!(text.contains("linux:\n"), "{text}");
            text.replacen("linux:\n", &with, 1)
        } else {
            text.clone()
        };
        let p = root.join(name);
        std::fs::create_dir_all(p.parent().unwrap()).unwrap();
        std::fs::write(p, text).unwrap();
    }
    root
}

/// A caller hash that disagrees with the catalog's is bad input, before
/// the drive is even looked at.
#[test]
fn a_caller_hash_that_disagrees_with_the_catalog_is_bad_input() {
    let d = tempfile::tempdir().unwrap();
    let cat = catalog_with_hash(d.path(), &"a".repeat(64));
    let missing = d.path().join("no-such-drive");
    let (code, l) = run(
        &global(Some(&cat)),
        write_cmd(&missing, &missing, GIB, Some(&"b".repeat(64)), true),
    );
    assert_eq!(code, 1);
    assert_eq!(error_code(&l), "bad_input");
    assert_eq!(l.last().unwrap()["ok"], false);
    // The same hash in upper case agrees.
    let (_, l) = run(
        &global(Some(&cat)),
        write_cmd(&missing, &missing, GIB, Some(&"A".repeat(64)), true),
    );
    assert_ne!(error_code(&l), "bad_input", "{l:#?}");
}

#[cfg(feature = "test-hooks")]
mod with_card_files {
    use super::*;
    use std::io::Read;

    const MIB: u64 = 1 << 20;

    /// A sparse card file of `bytes`.
    fn card(dir: &Path, bytes: u64) -> PathBuf {
        let p = dir.join("card.img");
        std::fs::File::create(&p).unwrap().set_len(bytes).unwrap();
        p
    }

    /// The synthetic 12 MiB Thimsy Linux image `sdcard.rs` tests with.
    fn image(dir: &Path) -> PathBuf {
        let p = dir.join("image.img");
        let img = crate::sdcard::tests::linux_image_sized(12, [1, 2, 4, 2, 1]);
        std::fs::write(&p, img).unwrap();
        p
    }

    #[test]
    fn a_card_below_the_devices_minimum_is_too_small() {
        let d = tempfile::tempdir().unwrap();
        let (img, drive) = (image(d.path()), card(d.path(), 2 * GIB));
        let (code, l) = run(&global(None), write_cmd(&img, &drive, 2 * GIB, None, true));
        assert_eq!(code, 1);
        assert_eq!(error_code(&l), "drive_too_small");
    }

    #[test]
    fn the_image_cannot_be_the_drive() {
        let d = tempfile::tempdir().unwrap();
        let drive = card(d.path(), 4 * GIB);
        let (code, l) = run(
            &global(None),
            write_cmd(&drive, &drive, 4 * GIB, None, true),
        );
        assert_eq!(code, 1);
        assert_eq!(error_code(&l), "bad_input");
    }

    #[test]
    fn a_file_that_is_no_linux_image_is_a_bad_package() {
        let d = tempfile::tempdir().unwrap();
        let drive = card(d.path(), 4 * GIB);
        let iso = d.path().join("some.iso");
        std::fs::write(&iso, vec![0u8; MIB as usize]).unwrap();
        let (code, l) = run(&global(None), write_cmd(&iso, &drive, 4 * GIB, None, true));
        assert_eq!(code, 1);
        assert_eq!(error_code(&l), "bad_package");
    }

    #[test]
    fn a_dry_run_writes_nothing_and_reports_the_games_drive() {
        let d = tempfile::tempdir().unwrap();
        let (img, drive) = (image(d.path()), card(d.path(), 4 * GIB));
        let (code, l) = run(&global(None), write_cmd(&img, &drive, 4 * GIB, None, true));
        assert_eq!(code, 0, "{l:#?}");
        let r = l.last().unwrap();
        assert_eq!(r["type"], "result");
        assert_eq!(r["ok"], true);
        assert_eq!(r["dry_run"], true);
        // The image's hash is always reported (slice 5): the write repeats
        // it as --expect-sha256, so a file swapped since is refused.
        let sha = crate::util::sha256_hex(&std::fs::read(&img).unwrap());
        assert_eq!(r["image_sha256"], sha.as_str(), "{r}");
        // Entries end at 11 MiB; games from 13 MiB to the last usable sector.
        let games = (4 * GIB / 512 - 34 - 13 * MIB / 512 + 1) * 512;
        assert_eq!(r["games_bytes"], games);
        let mut head = vec![0u8; MIB as usize];
        let mut f = std::fs::File::open(&drive).unwrap();
        f.read_exact(&mut head).unwrap();
        assert!(head.iter().all(|&b| b == 0));
        // With a hash expected, the dry run checks and reports it.
        let (code, l) = run(
            &global(None),
            write_cmd(&img, &drive, 4 * GIB, Some(&sha), true),
        );
        assert_eq!(code, 0, "{l:#?}");
        assert_eq!(l.last().unwrap()["image_sha256"], sha.as_str());
    }

    /// A games drive the player formatted as FAT32 is said to be kept, by
    /// the check before anything is erased and by the write.
    #[test]
    fn a_fat32_library_is_reported_as_adopted() {
        use std::io::{Seek, SeekFrom, Write};
        let d = tempfile::tempdir().unwrap();
        let (img, drive) = (image(d.path()), card(d.path(), 4 * GIB));
        let mut f = std::fs::OpenOptions::new()
            .write(true)
            .open(&drive)
            .unwrap();
        f.seek(SeekFrom::Start(13 * MIB)).unwrap();
        f.write_all(&crate::sdcard::tests::fat32_boot()).unwrap();
        drop(f);
        let games = (4 * GIB / 512 - 34 - 13 * MIB / 512 + 1) * 512;
        for dry in [true, false] {
            let (code, l) = run(&global(None), write_cmd(&img, &drive, 4 * GIB, None, dry));
            assert_eq!(code, 0, "{l:#?}");
            let r = l.last().unwrap();
            assert_eq!(r["games_adopted"], true, "{r}");
            assert_eq!(r["games_bytes"], games, "{r}");
        }
    }

    /// An image with its programs behind the partitions, over a library: the
    /// check says before anything is erased that they do not come onto it.
    #[test]
    fn programs_that_do_not_come_onto_the_card_are_reported() {
        use std::io::{Seek, SeekFrom, Write};
        let d = tempfile::tempdir().unwrap();
        let img = d.path().join("image.img");
        std::fs::write(&img, crate::sdcard::tests::linux_image_with_programs()).unwrap();
        for library in [false, true] {
            let drive = card(d.path(), 4 * GIB);
            if library {
                let mut f = std::fs::OpenOptions::new()
                    .write(true)
                    .open(&drive)
                    .unwrap();
                f.seek(SeekFrom::Start(13 * MIB)).unwrap();
                f.write_all(&crate::sdcard::tests::fat32_boot()).unwrap();
            }
            for dry in [true, false] {
                let (code, l) = run(&global(None), write_cmd(&img, &drive, 4 * GIB, None, dry));
                assert_eq!(code, 0, "{l:#?}");
                let r = l.last().unwrap();
                assert_eq!(r["games_adopted"], library, "{r}");
                let want = library.then_some("missing");
                assert_eq!(r["programs"].as_str(), want, "{r}");
            }
        }
    }

    /// A drive the write may not open is drive_protected, as on the dry
    /// run, not an internal error; nothing on it changes.
    #[test]
    fn a_card_that_cannot_be_opened_for_writing_is_drive_protected() {
        let d = tempfile::tempdir().unwrap();
        let (img, drive) = (image(d.path()), card(d.path(), 4 * GIB));
        let writable = std::fs::metadata(&drive).unwrap().permissions();
        let mut read_only = writable.clone();
        read_only.set_readonly(true);
        std::fs::set_permissions(&drive, read_only).unwrap();
        // root opens it all the same: nothing to test then.
        let as_root = std::fs::OpenOptions::new().write(true).open(&drive).is_ok();
        if !as_root {
            let (code, l) = run(&global(None), write_cmd(&img, &drive, 4 * GIB, None, false));
            assert_eq!(code, 1);
            assert_eq!(error_code(&l), "drive_protected", "{l:#?}");
            let mut head = vec![0u8; MIB as usize];
            let mut f = std::fs::File::open(&drive).unwrap();
            f.read_exact(&mut head).unwrap();
            assert!(head.iter().all(|&b| b == 0));
        }
        // Windows removes no read-only file with the temporary folder.
        std::fs::set_permissions(&drive, writable).unwrap();
    }

    /// The write repeats what the check reported of the drive. Another
    /// serial or another sequence number is another card: it stays as it is.
    #[test]
    fn a_write_for_another_card_erases_nothing() {
        let d = tempfile::tempdir().unwrap();
        let (img, drive) = (image(d.path()), card(d.path(), 4 * GIB));
        for (serial, seq) in [(Some("ABC"), None), (None, Some("23"))] {
            let mut cmd = write_cmd(&img, &drive, 4 * GIB, None, false);
            if let Command::SdcardWrite {
                confirm_serial,
                confirm_seq,
                ..
            } = &mut cmd
            {
                *confirm_serial = serial.map(str::to_string);
                *confirm_seq = seq.map(str::to_string);
            }
            let (code, l) = run(&global(None), cmd);
            assert_eq!(code, 1, "{l:#?}");
            assert_eq!(error_code(&l), "drive_changed", "{l:#?}");
            let mut head = vec![0u8; MIB as usize];
            let mut f = std::fs::File::open(&drive).unwrap();
            f.read_exact(&mut head).unwrap();
            assert!(head.iter().all(|&b| b == 0));
        }
    }

    #[test]
    fn a_write_says_the_bl31_swap_is_still_owed() {
        let d = tempfile::tempdir().unwrap();
        let (img, drive) = (image(d.path()), card(d.path(), 4 * GIB));
        let (code, l) = run(&global(None), write_cmd(&img, &drive, 4 * GIB, None, false));
        assert_eq!(code, 0, "{l:#?}");
        let r = l.last().unwrap();
        assert_eq!(r["ok"], true);
        assert_eq!(r["bl31_swap_required"], true);
        assert_eq!(r["image_bytes"], 12 * MIB);
        assert_eq!(r["games_adopted"], false);
        assert!(
            l.iter().any(|v| v["type"] == "log"
                && v["level"] == "warn"
                && v["message"].as_str().unwrap().contains("BL31")),
            "{l:#?}"
        );
    }
}
