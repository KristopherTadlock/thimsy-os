//! The command line as the app sees it: JSON Lines shapes, exit codes and
//! error codes.

use serde_json::Value;
use std::process::{Command, Stdio};

fn run(args: &[&str]) -> (bool, Vec<Value>) {
    let out = Command::new(env!("CARGO_BIN_EXE_thimsy-installer"))
        .args(args)
        .output()
        .unwrap();
    let lines = String::from_utf8_lossy(&out.stdout)
        .lines()
        .map(|l| serde_json::from_str(l).unwrap_or_else(|e| panic!("bad JSON line {l:?}: {e}")))
        .collect();
    (out.status.success(), lines)
}

#[test]
fn catalog_lists_devices_profiles_and_host() {
    let (ok, l) = run(&["--json", "catalog"]);
    assert!(ok);
    assert_eq!(l.len(), 1, "one line");
    let c = &l[0];
    assert_eq!(c["type"], "catalog");
    let ids: Vec<&str> = c["devices"]
        .as_array()
        .unwrap()
        .iter()
        .map(|d| d["id"].as_str().unwrap())
        .collect();
    assert!(ids.contains(&"anbernic-rg-cube"));
    let profiles: Vec<&str> = c["profiles"]
        .as_array()
        .unwrap()
        .iter()
        .map(|p| p["id"].as_str().unwrap())
        .collect();
    assert_eq!(profiles, ["light", "medium", "heavy"]);
    assert!(["windows", "macos", "linux", "android"].contains(&c["host"].as_str().unwrap()));
}

#[test]
fn needs_windows_message_on_unsupported_hosts() {
    let (ok, l) = run(&["--json", "--host", "macos", "catalog"]);
    assert!(ok);
    let d = l[0]["devices"]
        .as_array()
        .unwrap()
        .iter()
        .find(|d| d["id"] == "anbernic-rg557")
        .unwrap();
    assert!(d["host_message"].as_str().unwrap().contains("Windows PC"));
    let cube = l[0]["devices"]
        .as_array()
        .unwrap()
        .iter()
        .find(|d| d["id"] == "anbernic-rg-cube")
        .unwrap();
    assert!(cube["host_message"].is_null());
}

#[test]
fn resolve_plan_shape() {
    let (ok, l) = run(&[
        "--json",
        "resolve",
        "--device",
        "anbernic-rg-cube",
        "--profile",
        "heavy",
    ]);
    assert!(ok);
    let p = &l[0];
    assert_eq!(p["type"], "plan");
    assert_eq!(p["available"], true);
    assert!(p["download_bytes"].as_u64().unwrap() > 4_000_000_000);
    for k in [
        "emulators",
        "apps",
        "cores",
        "excluded",
        "settings",
        "partitions",
    ] {
        assert!(p[k].is_array(), "{k}");
    }
    assert_eq!(
        p["journeys"]["returning"]["modes"],
        serde_json::json!(["update", "full"])
    );
    assert_eq!(p["guides"]["unlock"]["route"], "guided");
}

#[test]
fn errors_exit_nonzero_with_a_coded_event_and_result() {
    let ws = tempfile::tempdir().unwrap();
    let (ok, l) = run(&[
        "--json",
        "build",
        "--device",
        "anbernic-rg-cube",
        "--profile",
        "light",
        "--workspace",
        ws.path().to_str().unwrap(),
    ]);
    assert!(!ok);
    let err = l.iter().find(|e| e["type"] == "error").unwrap();
    assert_eq!(err["code"], "profile_unavailable");
    assert_eq!(l.last().unwrap()["type"], "result");
    assert_eq!(l.last().unwrap()["ok"], false);
    let (ok, l) = run(&[
        "--json",
        "resolve",
        "--device",
        "nope",
        "--profile",
        "heavy",
    ]);
    assert!(!ok);
    assert_eq!(l[0]["type"], "error");
}

#[test]
fn space_and_clean_on_an_empty_workspace() {
    let ws = tempfile::tempdir().unwrap();
    let w = ws.path().to_str().unwrap();
    let (ok, l) = run(&[
        "--json",
        "space",
        "--device",
        "anbernic-rg-cube",
        "--profile",
        "heavy",
        "--workspace",
        w,
    ]);
    assert!(ok);
    assert_eq!(l[0]["type"], "space");
    assert!(l[0]["need"].as_u64().unwrap() > 7_000_000_000);
    let (ok, l) = run(&["--json", "clean", "--workspace", w, "--dry-run"]);
    assert!(ok);
    assert_eq!(l[0]["items"], serde_json::json!([]));
}

#[test]
fn languages() {
    let (ok, l) = run(&["--json", "--lang", "ja", "catalog"]);
    assert!(ok);
    let heavy = l[0]["profiles"]
        .as_array()
        .unwrap()
        .iter()
        .find(|p| p["id"] == "heavy")
        .unwrap();
    assert_ne!(heavy["summary"].as_str().unwrap(), "", "summary present");
    let (ok, _) = run(&["--json", "--lang", "zh_TW", "catalog"]);
    assert!(ok, "Flutter-style codes are accepted");
    let (ok, _) = run(&["--json", "--lang", "xx", "catalog"]);
    assert!(!ok);
}

#[test]
fn flash_without_a_build_is_an_error() {
    let ws = tempfile::tempdir().unwrap();
    let (ok, l) = run(&[
        "--json",
        "flash",
        "--job",
        ws.path().to_str().unwrap(),
        "--mode",
        "full",
        "--dry-run",
    ]);
    assert!(!ok);
    assert!(l.iter().any(|e| e["type"] == "error"));
}

#[test]
fn flash_mode_is_required() {
    let ws = tempfile::tempdir().unwrap();
    let job = ws.path().to_str().unwrap();
    for args in [
        vec!["--json", "flash", "--job", job, "--dry-run"],
        vec![
            "--json",
            "flash",
            "--job",
            job,
            "--mode",
            "fresh",
            "--dry-run",
        ],
    ] {
        let out = Command::new(env!("CARGO_BIN_EXE_thimsy-installer"))
            .args(&args)
            .output()
            .unwrap();
        assert!(!out.status.success(), "{args:?}");
        let err = String::from_utf8_lossy(&out.stderr);
        assert!(err.contains("--mode"), "{args:?}: {err}");
    }
}

#[test]
fn build_refuses_custom_settings_until_they_can_be_applied() {
    let ws = tempfile::tempdir().unwrap();
    let (ok, l) = run(&[
        "--json",
        "build",
        "--device",
        "anbernic-rg-cube",
        "--profile",
        "heavy",
        "--workspace",
        ws.path().to_str().unwrap(),
        "--set",
        "nano.theme=minima",
    ]);
    assert!(!ok);
    let err = l.iter().find(|e| e["type"] == "error").unwrap();
    assert_eq!(err["code"], "bad_input");
    assert!(err["message"]
        .as_str()
        .unwrap()
        .contains("aren't supported"));
    // resolve still reports them.
    let (ok, l) = run(&[
        "--json",
        "resolve",
        "--device",
        "anbernic-rg-cube",
        "--profile",
        "heavy",
        "--set",
        "nano.theme=minima",
    ]);
    assert!(ok);
    assert!(l[0]["settings"]
        .as_array()
        .unwrap()
        .iter()
        .any(|s| s["key"] == "nano.theme" && s["source"] == "user"));
}

/// "Use a file I already downloaded" with a file that isn't a Thimsy
/// package: refused at once, saying so, and nothing is downloaded instead
/// (the bundled catalog's RG Cube downloads its package otherwise).
#[test]
fn a_picked_file_that_isnt_a_package_is_refused_without_downloading() {
    let ws = tempfile::tempdir().unwrap();
    let dl = tempfile::tempdir().unwrap();
    let picked = dl.path().join("Thimsy-1.0a-anbernic-rg-cube-heavy.tar");
    std::fs::write(&picked, vec![0x5au8; 4096]).unwrap();
    let (ok, l) = run(&[
        "--json",
        "build",
        "--device",
        "anbernic-rg-cube",
        "--profile",
        "heavy",
        "--workspace",
        ws.path().to_str().unwrap(),
        "--import",
        picked.to_str().unwrap(),
    ]);
    assert!(!ok);
    let err = l.iter().find(|e| e["type"] == "error").unwrap();
    assert_eq!(err["code"], "bad_package");
    let msg = err["message"].as_str().unwrap();
    assert!(
        msg.contains("(the file you chose) isn't a Thimsy package")
            && msg.contains("not a tar archive"),
        "{msg}"
    );
    assert!(err["hint"].as_str().unwrap().contains("Thimsy package"));
    assert!(
        !l.iter()
            .any(|e| e["type"] == "stage" && e["stage"] == "fetch"),
        "nothing was fetched"
    );
    let cache = ws.path().join("cache");
    assert!(std::fs::read_dir(&cache).map_or(true, |mut d| d.next().is_none()));
}

/// The answer to `newer_package`, as the app gives it.
#[test]
fn build_takes_which_package_to_use() {
    let ws = tempfile::tempdir().unwrap();
    let build = |package: &str| {
        run(&[
            "--json",
            "build",
            "--device",
            "anbernic-rg-cube",
            "--profile",
            "light",
            "--workspace",
            ws.path().to_str().unwrap(),
            "--package",
            package,
        ])
    };
    for package in ["cached", "newest"] {
        let (_, l) = build(package);
        let err = l.iter().find(|e| e["type"] == "error").unwrap();
        assert_eq!(err["code"], "profile_unavailable", "{package}");
    }
    let (ok, l) = build("oldest");
    assert!(!ok && l.is_empty(), "{l:?}");
}

/// The app died without stopping its device watch: the engine ends too,
/// rather than asking for USB devices for ever.
#[cfg(unix)]
#[test]
fn a_device_watch_ends_when_its_app_is_gone() {
    let (tx, rx) = std::sync::mpsc::channel();
    std::thread::spawn(move || {
        // The shell stands in for the app and is gone after 2 s. `output`
        // returns once the watch, too, has let go of stdout.
        let out = Command::new("sh")
            .args(["-c", "\"$0\" --json detect --watch & sleep 2"])
            .arg(env!("CARGO_BIN_EXE_thimsy-installer"))
            .output();
        let _ = tx.send(out.is_ok());
    });
    let ended = rx.recv_timeout(std::time::Duration::from_secs(30));
    assert_eq!(ended, Ok(true), "the watch is still running");
}

/// The same with the closed pipe as the only sign, as on Windows, and no
/// device that comes or goes: the test itself, the watch's parent, lives on.
#[test]
fn a_device_watch_ends_when_nobody_reads_it() {
    use std::io::{BufRead, BufReader};
    use std::time::{Duration, Instant};
    let mut watch = Command::new(env!("CARGO_BIN_EXE_thimsy-installer"))
        .args(["--json", "detect", "--watch"])
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut pipe = BufReader::new(watch.stdout.take().unwrap());
    let mut first = String::new();
    pipe.read_line(&mut first).unwrap();
    drop(pipe);
    let deadline = Instant::now() + Duration::from_secs(30);
    let mut ended = false;
    while !ended && Instant::now() < deadline {
        std::thread::sleep(Duration::from_millis(100));
        ended = watch.try_wait().unwrap().is_some();
    }
    // No effect on one that ended.
    let _ = watch.kill();
    let _ = watch.wait();
    // Not an `error`, which would end the watch by itself.
    let first: Value = serde_json::from_str(&first).unwrap();
    assert_eq!(first["type"], "devices", "{first}");
    assert!(ended, "the watch is still running");
}

/// Started by hand, a run lives on when its shell ends: under `nohup`,
/// `--json` or not, and in the background without it. The device watch
/// stands in for a build, as it goes on until something ends it.
#[cfg(unix)]
#[test]
fn a_run_started_by_hand_outlives_its_shell() {
    use std::io::{BufRead, BufReader};
    use std::time::{Duration, Instant};
    for (hup, args) in [
        // What `nohup` does before it starts a command.
        ("trap '' HUP;", "--json detect --watch"),
        ("trap '' HUP;", "detect --watch"),
        ("", "detect --watch"),
    ] {
        let mut shell = Command::new("sh")
            .args(["-c", &format!("{hup} \"$0\" {args} & sleep 1")])
            .arg(env!("CARGO_BIN_EXE_thimsy-installer"))
            .stdout(Stdio::piped())
            .spawn()
            .unwrap();
        let mut pipe = BufReader::new(shell.stdout.take().unwrap());
        shell.wait().unwrap();
        // It writes about once a second. A new parent is noticed within half
        // a second, and the watch then ends at its next look.
        let ended = Instant::now();
        let mut alive = true;
        while alive && ended.elapsed() < Duration::from_secs(4) {
            alive = pipe.read_line(&mut String::new()).unwrap() > 0;
        }
        // The closed pipe still ends it.
        drop(pipe);
        assert!(alive, "{hup} {args}: ended with its shell");
    }
}

/// Nor does an app read a file.
#[cfg(unix)]
#[test]
fn a_run_that_writes_to_a_file_outlives_its_shell() {
    use std::time::Duration;
    let d = tempfile::tempdir().unwrap();
    let file = d.path().join("out.jsonl");
    let shell = Command::new("sh")
        .args([
            "-c",
            "\"$0\" --json detect --watch > \"$1\" 2>&1 & echo $!; sleep 1",
        ])
        .arg(env!("CARGO_BIN_EXE_thimsy-installer"))
        .arg(&file)
        .output()
        .unwrap();
    let pid = String::from_utf8(shell.stdout).unwrap();
    let written = || std::fs::metadata(&file).unwrap().len();
    std::thread::sleep(Duration::from_secs(3));
    let before = written();
    std::thread::sleep(Duration::from_secs(3));
    let after = written();
    let _ = Command::new("kill").arg(pid.trim()).status();
    assert!(before > 0 && after > before, "{before}, then {after}");
}

/// Without --json, nobody reading the messages any more (a terminal that was
/// closed) is no app that went away: every game still lands on the card.
#[test]
fn storage_by_hand_goes_on_when_nobody_reads_its_messages() {
    let d = tempfile::Builder::new()
        .tempdir_in(env!("CARGO_MANIFEST_DIR"))
        .unwrap();
    let (card, roms) = (d.path().join("card"), d.path().join("roms/nes"));
    let home = d.path().join("home");
    for folder in [&card, &roms, &home] {
        std::fs::create_dir_all(folder).unwrap();
    }
    for name in ["a.nes", "b.nes", "c.nes"] {
        std::fs::write(roms.join(name), name).unwrap();
    }
    let mut run = Command::new(env!("CARGO_BIN_EXE_thimsy-installer"))
        .arg("storage")
        .arg("--root")
        .arg(&card)
        .arg("--roms")
        .arg(d.path().join("roms"))
        // Its log goes there.
        .env("HOME", &home)
        .env("XDG_STATE_HOME", &home)
        .env("LOCALAPPDATA", &home)
        .stdout(Stdio::null())
        .stderr(Stdio::piped())
        .spawn()
        .unwrap();
    drop(run.stderr.take());
    assert!(run.wait().unwrap().success());
    for name in ["a.nes", "b.nes", "c.nes"] {
        assert!(card.join("ROMs/nes").join(name).exists(), "{name}");
    }
}

/// `flash` erases and writes, `prepare` touches no device: the help must not
/// give one the other's description.
#[test]
fn help_describes_prepare_and_flash_as_what_they_are() {
    let help = |cmd: &str| {
        let out = Command::new(env!("CARGO_BIN_EXE_thimsy-installer"))
            .args([cmd, "--help"])
            .output()
            .unwrap();
        String::from_utf8_lossy(&out.stdout).into_owned()
    };
    let install = "Install a finished build on the device";
    assert!(help("flash").starts_with(install), "{}", help("flash"));
    let prepare = help("prepare");
    assert!(prepare.starts_with("Get a finished build"), "{prepare}");
    assert!(!prepare.contains(install), "{prepare}");
}

/// `dev pack` with other firmware than the catalog's: refused before the
/// output folder is even made, so nothing is left that could be published.
#[test]
fn dev_pack_refuses_other_firmware_before_writing_anything() {
    let d = tempfile::tempdir().unwrap();
    let source = d.path().join("other.pac");
    std::fs::write(&source, b"not the official firmware").unwrap();
    let out = d.path().join("pack");
    let (ok, l) = run(&[
        "--json",
        "dev",
        "pack",
        "--source",
        source.to_str().unwrap(),
        "--reference",
        source.to_str().unwrap(),
        "--out",
        out.to_str().unwrap(),
        "--device",
        "anbernic-rg-cube",
        "--profile",
        "heavy",
        "--system-name",
        "thimsy-system",
    ]);
    assert!(!ok);
    let err = l.iter().find(|e| e["type"] == "error").unwrap();
    let msg = err["message"].as_str().unwrap();
    assert!(msg.contains("isn't the official firmware"), "{msg}");
    assert!(!out.exists());
}

/// A part size of 0 would write empty parts until the drive is full, and a
/// package of no files is none. (Without `--max-asset`, so that a build that
/// took the 0 would still end.)
#[test]
fn dev_bundle_refuses_a_part_size_of_0_and_no_files() {
    let d = tempfile::tempdir().unwrap();
    let file = d.path().join("pack.json");
    std::fs::write(&file, b"{}").unwrap();
    let out = d.path().join("x.tar");
    let (file, tar) = (file.to_str().unwrap(), out.to_str().unwrap());
    for args in [
        vec!["dev", "bundle", "--out", tar, "--part-size", "0", file],
        vec!["dev", "bundle", "--out", tar],
    ] {
        let (ok, _) = run(&args);
        assert!(!ok, "{args:?}");
        assert!(!out.exists(), "{args:?}");
    }
}
