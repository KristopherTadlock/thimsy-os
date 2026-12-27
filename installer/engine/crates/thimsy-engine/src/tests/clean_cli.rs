//! `clean` through `cli::run`: the preview lists what the same command
//! removes, and a path is never widened to its whole kind.
use crate::cli::{self, Command, Global};
use crate::events::{MemorySink, Reporter};
use crate::job;
use serde_json::Value;
use std::path::{Path, PathBuf};
use std::sync::Arc;

/// Runs `clean` with these kinds (`backup`, `image`...) and paths: the exit
/// code, the error's code ("" without one) and the last line.
fn clean(ws: &Path, kinds: &[&str], paths: &[PathBuf], dry_run: bool) -> (i32, String, Value) {
    let g = Global {
        json: true,
        catalog: None,
        lang: "en".into(),
        host: Some("linux".into()),
    };
    let cmd = Command::Clean {
        workspace: ws.to_path_buf(),
        downloads: kinds.contains(&"downloads"),
        image: kinds.contains(&"image"),
        scratch: kinds.contains(&"scratch"),
        backup: kinds.contains(&"backup"),
        paths: paths.to_vec(),
        dry_run,
    };
    let cap = Arc::new(MemorySink::default());
    let rep = Reporter::new(cap.clone());
    let mut outputs = Vec::new();
    let code = cli::run(&g, cmd, &rep, &mut |v| outputs.push(v));
    let error = cap
        .0
        .lock()
        .unwrap()
        .iter()
        .map(|e| serde_json::to_value(e).unwrap())
        .find(|v| v["type"] == "error")
        .map(|v| v["code"].as_str().unwrap().to_string())
        .unwrap_or_default();
    (code, error, outputs.pop().unwrap())
}

/// A workspace with one RG Cube job: its image, its work folder and two
/// backup runs. Returns the job's folder.
fn workspace(ws: &Path) -> PathBuf {
    let dir = job::job_dir(ws, "anbernic-rg-cube", "heavy");
    for file in [
        "out/x.pac",
        "work/super.img",
        "backup/run-20261112-171443/prodnv.img",
        "backup/run-20261113-080000/prodnv.img",
    ] {
        let p = dir.join(file);
        std::fs::create_dir_all(p.parent().unwrap()).unwrap();
        std::fs::write(p, [7u8; 100]).unwrap();
    }
    dir
}

/// The listed items' paths, relative to the job, sorted.
fn listed(result: &Value, dir: &Path) -> Vec<String> {
    let mut paths: Vec<String> = result["items"]
        .as_array()
        .unwrap()
        .iter()
        .map(|i| {
            let p = Path::new(i["path"].as_str().unwrap());
            let p = p.strip_prefix(dir).unwrap();
            p.to_str().unwrap().replace('\\', "/")
        })
        .collect();
    paths.sort();
    paths
}

/// `--backup --path RUN`, meant as "delete this backup", deleted every
/// backup in the workspace.
#[test]
fn a_path_with_a_kind_is_refused_and_removes_nothing() {
    let d = tempfile::tempdir().unwrap();
    let dir = workspace(d.path());
    let run = dir.join("backup/run-20261112-171443");
    for dry_run in [true, false] {
        let one = std::slice::from_ref(&run);
        let (code, error, last) = clean(d.path(), &["backup"], one, dry_run);
        assert_eq!((code, error.as_str()), (1, "bad_input"));
        assert_eq!(last["ok"], false);
    }
    let other = dir.join("backup/run-20261113-080000");
    assert!(run.join("prodnv.img").exists() && other.join("prodnv.img").exists());
    // The path alone removes that run and no other.
    let (code, _, last) = clean(d.path(), &[], std::slice::from_ref(&run), false);
    assert_eq!(code, 0, "{last}");
    assert_eq!(last["freed"], 100);
    assert!(!run.exists() && other.join("prodnv.img").exists());
}

#[test]
fn a_dry_run_lists_what_the_same_command_removes() {
    let d = tempfile::tempdir().unwrap();
    let dir = workspace(d.path());
    let all = [
        "backup/run-20261112-171443",
        "backup/run-20261113-080000",
        "out",
        "work",
    ];
    // Nothing chosen: everything there is to choose from (the app's list).
    let (code, _, last) = clean(d.path(), &[], &[], true);
    assert_eq!(code, 0, "{last}");
    assert_eq!(listed(&last, &dir), all);
    // Kinds.
    let (_, _, last) = clean(d.path(), &["scratch", "image"], &[], true);
    assert_eq!(listed(&last, &dir), ["out", "work"]);
    assert_eq!(last["freed"], 0);
    // Paths; one that clean would refuse is refused in the preview too.
    let run = dir.join(all[1]);
    let (_, _, last) = clean(d.path(), &[], std::slice::from_ref(&run), true);
    assert_eq!(listed(&last, &dir), [all[1]]);
    let (code, error, _) = clean(d.path(), &[], &[run, d.path().join("mine.txt")], true);
    assert_eq!((code, error.as_str()), (1, "bad_input"));
    // And nothing was removed by any of them.
    let (_, _, last) = clean(d.path(), &[], &[], true);
    assert_eq!(listed(&last, &dir), all);
    let (_, _, last) = clean(d.path(), &["scratch", "image"], &[], false);
    assert_eq!(last["freed"], 200);
    let (_, _, last) = clean(d.path(), &[], &[], true);
    assert_eq!(listed(&last, &dir), all[..2]);
}
