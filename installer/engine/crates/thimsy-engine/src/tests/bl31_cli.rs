//! `bl31` through `cli::run`: the output guards, the result's hash, check
//! mode's answer and the paired options.
use crate::cli::{self, Command, Global};
use crate::events::{MemorySink, Reporter};
use serde_json::Value;
use std::path::{Path, PathBuf};
use std::sync::Arc;

fn run(cmd: Command) -> (i32, Vec<Value>) {
    let g = Global {
        json: true,
        catalog: None,
        lang: "en".into(),
        host: Some("linux".into()),
    };
    let cap = Arc::new(MemorySink::default());
    let rep = Reporter::new(cap.clone());
    let mut outputs = Vec::new();
    let code = cli::run(&g, cmd, &rep, &mut |v| outputs.push(v));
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

fn error_code(lines: &[Value]) -> String {
    let e = lines
        .iter()
        .find(|v| v["type"] == "error")
        .unwrap_or_else(|| panic!("no error event: {lines:#?}"));
    e["code"].as_str().unwrap().to_string()
}

fn swap(fit: &Path, src: Option<&Path>, out: Option<&Path>) -> Command {
    Command::Bl31 {
        fit: fit.to_path_buf(),
        bl31: src.map(Path::to_path_buf),
        out: out.map(Path::to_path_buf),
    }
}

/// The synthetic release FIT, and a copy of it to read BL31 from.
fn fits(dir: &Path) -> (PathBuf, PathBuf) {
    let fit = dir.join("u-boot.itb");
    let src = dir.join("unit-uboot.bin");
    std::fs::write(&fit, crate::bl31::tests::fit()).unwrap();
    std::fs::write(&src, crate::bl31::tests::fit()).unwrap();
    (fit, src)
}

#[test]
fn out_may_not_overwrite_the_fit_or_the_source() {
    let d = tempfile::tempdir().unwrap();
    let (fit, src) = fits(d.path());
    for out in [&fit, &src] {
        let (code, l) = run(swap(&fit, Some(&src), Some(out)));
        assert_eq!(code, 1);
        assert_eq!(error_code(&l), "bad_input", "{out:?}");
    }
    // Both files are as they were.
    assert_eq!(std::fs::read(&fit).unwrap(), crate::bl31::tests::fit());
}

#[test]
fn out_may_not_land_inside_an_extract_source() {
    let d = tempfile::tempdir().unwrap();
    let (fit, _) = fits(d.path());
    let ext = d.path().join("bl31");
    std::fs::create_dir_all(ext.join("sub")).unwrap();
    for out in [ext.join("atf-1.bin"), ext.join("sub/new.itb")] {
        let (code, l) = run(swap(&fit, Some(&ext), Some(&out)));
        assert_eq!(code, 1);
        assert_eq!(error_code(&l), "bad_input", "{out:?}");
        assert!(!out.exists());
    }
    // A bare file name is in the current folder, not "nowhere": the
    // check this guards against was skipped for it.
    let cwd = std::env::current_dir().unwrap();
    assert!(cli::out_inside(Path::new("atf-1.bin"), &cwd));
    assert!(cli::out_inside(Path::new("atf-1.bin"), Path::new(".")));
    assert!(!cli::out_inside(Path::new("atf-1.bin"), &ext));
    assert!(cli::out_inside(&ext.join("atf-1.bin"), &ext));
}

#[test]
fn a_swap_reports_the_hash_of_the_file_it_wrote() {
    let d = tempfile::tempdir().unwrap();
    let (fit, src) = fits(d.path());
    let out = d.path().join("new.itb");
    let (code, l) = run(swap(&fit, Some(&src), Some(&out)));
    assert_eq!(code, 0, "{l:#?}");
    let r = l.last().unwrap();
    assert_eq!(r["ok"], true);
    assert_eq!(r["segments"], 2);
    let written = std::fs::read(&out).unwrap();
    assert_eq!(r["bytes"], written.len());
    assert_eq!(r["sha256"], crate::util::sha256_hex(&written).as_str());
}

#[test]
fn check_mode_answers_ok_false_for_a_bad_hash_and_exits_0() {
    let d = tempfile::tempdir().unwrap();
    let (fit, _) = fits(d.path());
    let (code, l) = run(swap(&fit, None, None));
    assert_eq!(code, 0, "{l:#?}");
    assert_eq!(l.last().unwrap()["ok"], true);
    let mut blob = crate::bl31::tests::fit();
    let at = blob
        .windows(12)
        .position(|w| w == b"OLD-BL31-ONE")
        .unwrap();
    blob[at] ^= 0xff;
    std::fs::write(&fit, blob).unwrap();
    let (code, l) = run(swap(&fit, None, None));
    assert_eq!(code, 0, "{l:#?}");
    let r = l.last().unwrap();
    assert_eq!(r["ok"], false);
    assert!(!r["hash_problems"].as_array().unwrap().is_empty(), "{r}");
}

#[test]
fn bl31_and_out_go_together() {
    let d = tempfile::tempdir().unwrap();
    let (fit, src) = fits(d.path());
    let (code, l) = run(swap(&fit, Some(&src), None));
    assert_eq!(code, 1);
    assert_eq!(error_code(&l), "bad_input");
    let (code, l) = run(swap(&fit, None, Some(&d.path().join("x.itb"))));
    assert_eq!(code, 1);
    assert_eq!(error_code(&l), "bad_input");
}
