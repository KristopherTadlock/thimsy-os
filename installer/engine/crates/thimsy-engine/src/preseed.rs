//! First-start preseed (A65, D12): the installer writes
//! `thimsy/install.json` so the first-boot wizard can show the chosen Linux
//! profile preselected instead of asking (thimsy-prop publishes it; the
//! wizard does not read it yet: TODO.md, D9b). The keys are bare
//! (`{"profile": "small"}`): thimsy-prop prefixes each with
//! `ro.thimsy.install.` (G1a-12, rust/crates/thimsy-tools/src/bin/thimsy-prop
//! installSource), so a full property name here would land as
//! `ro.thimsy.install.ro_thimsy_install_profile` and preselect nothing.
//! This module is the one place that shape is made, and it refuses
//! anything else.
//!
//! Wi-Fi and time zone are deliberately not preseeded: no decision says
//! the installer collects them (Y-4 leaves them to the wizard), so this
//! slice does not invent one. Writing into a freshly written card's data
//! partition (ext4) or its info FAT from the PC is the raw-disk half;
//! here the target is a mounted data root.

use crate::catalog::Device;
use crate::error::EngineError;
use crate::util::{read_small_regular, SmallRead};
use crate::Code;
use anyhow::{bail, Context, Result};
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

/// Linux profiles a device may preselect (DECISIONS: Small, and Medium on
/// 2 GB devices; Large/Ultra not offered on RK3566 and H700). The catalog's
/// `linux.profiles` narrows this per device.
pub const LINUX_PROFILES: [&str; 4] = ["small", "medium", "large", "ultra"];

/// The install.json content for `device` + `profile`: bare keys
/// (thimsy-prop adds the `ro.thimsy.install.` prefix), sorted, one
/// trailing newline.
pub fn install_json(device: &Device, profile: &str) -> Result<String> {
    let linux = device.linux.as_ref().ok_or_else(|| {
        EngineError::new(
            Code::BadInput,
            format!("{} has no Thimsy Linux card image", device.id),
        )
    })?;
    if !LINUX_PROFILES.contains(&profile) {
        return Err(
            EngineError::new(Code::BadInput, format!("unknown Linux profile {profile:?}")).into(),
        );
    }
    if !linux.profiles.iter().any(|p| p == profile) {
        return Err(EngineError::new(
            Code::ProfileUnavailable,
            format!("{profile} is not offered on {}", device.id),
        )
        .into());
    }
    let mut map = BTreeMap::new();
    map.insert("device", device.id.as_str());
    map.insert("installer", crate::INSTALLER_VERSION);
    map.insert("profile", profile);
    Ok(format!("{}\n", serde_json::to_string_pretty(&map)?))
}

/// Validates install.json content someone else wrote: a JSON object of
/// the three keys the installer writes (`device`, `installer`,
/// `profile`), all bare names that thimsy-prop's sanitising leaves
/// unchanged, with string values that fit a property value (91 bytes,
/// no control characters).
pub fn check_install_json(text: &str) -> Result<BTreeMap<String, String>> {
    let map: BTreeMap<String, serde_json::Value> =
        serde_json::from_str(text).context("install.json does not parse")?;
    let mut out = BTreeMap::new();
    for (k, v) in map {
        // Only the three keys the installer writes: anything else
        // would become a ro.thimsy.install.* property nobody vetted.
        if !matches!(k.as_str(), "device" | "installer" | "profile") {
            bail!("install.json has an unexpected key {k:?}");
        }
        let v = v
            .as_str()
            .with_context(|| format!("install.json {k} is not a string"))?;
        if v.len() > 91 || v.chars().any(|c| c.is_control()) {
            bail!("install.json {k} is not a usable property value");
        }
        if k == "profile" && !LINUX_PROFILES.contains(&v) {
            bail!("install.json profile {v:?} is not a Linux profile");
        }
        out.insert(k, v.to_string());
    }
    Ok(out)
}

/// A file on the card that can't be read or written, with the code the
/// app words it by and the system's reason.
fn failed(code: Code, what: &str, e: std::io::Error) -> anyhow::Error {
    EngineError::new(code, format!("{what}: {e}")).into()
}

/// Writes `<root>/thimsy/install.json` under a mounted data root. An
/// existing different file is kept unless `force`: it may be the user's
/// or an earlier install's record.
pub fn write_preseed(root: &Path, device: &Device, profile: &str, force: bool) -> Result<PathBuf> {
    if !root.is_dir() || root.parent().is_none() {
        return Err(EngineError::new(
            Code::BadInput,
            format!("{} is not a mounted data partition", root.display()),
        )
        .into());
    }
    let text = install_json(device, profile)?;
    let dir = root.join("thimsy");
    let path = dir.join("install.json");
    // Links are never written through: the data partition is
    // user-writable, and a planted link must not redirect the write.
    if let Ok(m) = std::fs::symlink_metadata(&dir) {
        if !m.is_dir() {
            return Err(EngineError::new(
                Code::BadInput,
                "thimsy on the data partition is not a folder",
            )
            .into());
        }
    }
    // Beside device.json (D12): when the card says which device it
    // is, a mismatch means the wrong partition or the wrong card.
    // Read in one open (read_small_regular): a planted link or FIFO
    // at the marker is refused, never followed or blocked on.
    let marker = dir.join("device.json");
    let found = read_small_regular(&marker, 64 * 1024).map_err(|e| {
        failed(
            Code::BadInput,
            "thimsy/device.json exists but cannot be read; keeping the card as it is",
            e,
        )
    })?;
    match found {
        SmallRead::Missing => {}
        SmallRead::NotRegular | SmallRead::TooLarge => {
            return Err(EngineError::new(
                Code::BadInput,
                "thimsy/device.json is not a small regular file; keeping the card as it is",
            )
            .into())
        }
        SmallRead::Text(text) => {
            // The image always writes an id (20-data.sh): a marker that
            // does not parse or names no device is a foreign or damaged
            // card, the same "wrong card" signal, even with --force.
            let id = serde_json::from_str::<serde_json::Value>(&text)
                .ok()
                .and_then(|v| v.get("id")?.as_str().map(str::to_owned))
                .ok_or_else(|| {
                    EngineError::new(
                        Code::BadInput,
                        "thimsy/device.json does not name a device; keeping the card as it is",
                    )
                })?;
            if id != device.id {
                return Err(EngineError::new(
                    Code::BadInput,
                    format!("that card is for {id}, not {}", device.id),
                )
                .into());
            }
        }
    }
    let found = match read_small_regular(&path, 64 * 1024) {
        // It was read, but it is not UTF-8 text (damaged, or saved as
        // UTF-16): different contents, like one too large to be a preseed.
        Err(e) if e.kind() == std::io::ErrorKind::InvalidData => SmallRead::TooLarge,
        other => other.map_err(|e| {
            failed(
                Code::BadInput,
                "thimsy/install.json exists but cannot be read; keeping it",
                e,
            )
        })?,
    };
    match found {
        SmallRead::Missing => {}
        SmallRead::NotRegular => {
            return Err(EngineError::new(
                Code::BadInput,
                "thimsy/install.json is not a regular file; keeping it",
            )
            .into())
        }
        // Too large to be a preseed is different contents: kept
        // without force, replaced with it, like any other difference.
        SmallRead::TooLarge if !force => {
            return Err(EngineError::new(
                Code::PreseedExists,
                "thimsy/install.json already exists with different contents; \
                 pass --force to replace it",
            )
            .into());
        }
        SmallRead::TooLarge => {}
        SmallRead::Text(existing) => {
            if existing == text {
                return Ok(path);
            }
            // Same device and profile from an older installer is the
            // same preseed, not a conflict.
            if let Ok(old) = check_install_json(&existing) {
                if old.get("device").map(String::as_str) == Some(device.id.as_str())
                    && old.get("profile").map(String::as_str) == Some(profile)
                {
                    return Ok(path);
                }
            }
            if !force {
                return Err(EngineError::new(
                    Code::PreseedExists,
                    "thimsy/install.json already exists with different contents; \
                     pass --force to replace it",
                )
                .into());
            }
        }
    }
    // From here on a failure is the card's: its folders belong to root or
    // to the device's user, so a computer's user may not write there, or it
    // is full or read-only.
    std::fs::create_dir_all(&dir)
        .map_err(|e| failed(Code::WriteFailed, "making the thimsy folder", e))?;
    // Re-check after creating: a link swapped in for thimsy/ since
    // the check above must not redirect the write. (Still a race
    // against a swap after this point; closing it needs openat on
    // the directory handle, which the mounted-folder flow does not
    // have yet.)
    match std::fs::symlink_metadata(&dir) {
        Ok(m) if m.is_dir() => {}
        _ => {
            return Err(EngineError::new(
                Code::BadInput,
                "thimsy on the data partition is not a folder",
            )
            .into())
        }
    }
    // Exclusive temporary, renamed over: a pre-planted link at the
    // temporary name is never followed. A stale temporary from a cut
    // run (or a planted one) does not wedge the write: the next name
    // is tried, as write_record and write_atomic do.
    let mut tmp = dir.join(format!("install.json.tmp.{}", std::process::id()));
    let mut f = None;
    for n in 0..16 {
        match std::fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&tmp)
        {
            Ok(file) => {
                f = Some(file);
                break;
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {
                tmp = dir.join(format!("install.json.tmp.{}-{n}", std::process::id()));
            }
            Err(e) => return Err(failed(Code::WriteFailed, "saving thimsy/install.json", e)),
        }
    }
    let mut f = f.context("no free temporary name on the data partition")?;
    use std::io::Write;
    let result = (|| -> std::io::Result<()> {
        f.write_all(text.as_bytes())?;
        f.sync_all()?;
        drop(f);
        std::fs::rename(&tmp, &path)?;
        #[cfg(unix)]
        if let Ok(d) = std::fs::File::open(&dir) {
            let _ = d.sync_all();
        }
        Ok(())
    })();
    if let Err(e) = result {
        let _ = std::fs::remove_file(&tmp);
        return Err(failed(Code::WriteFailed, "saving thimsy/install.json", e));
    }
    Ok(path)
}

// Kept last: `dev i18n-strings` stops reading a file at its first test-only
// item.

#[cfg(test)]
mod tests {
    use super::*;
    use crate::catalog::Catalog;

    #[test]
    fn preseed_names_the_profile_and_only_install_keys() {
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-arc-d").unwrap();
        let text = install_json(d, "small").unwrap();
        let map = check_install_json(&text).unwrap();
        assert_eq!(map["profile"], "small");
        assert_eq!(map["device"], "anbernic-rg-arc-d");
        // Large is not offered on the ARC (RK3566); medium is, on the 2 GB ARC-D only.
        assert!(install_json(d, "large").is_err());
        assert!(install_json(d, "heavy").is_err());
        // An Android-only device has no Linux preseed.
        let cube = cat.device("anbernic-rg-cube").unwrap();
        assert!(install_json(cube, "small").is_err());
    }

    #[test]
    fn medium_is_arc_d_only_and_the_marker_refuses_the_wrong_card() {
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-arc-d").unwrap();
        let s_dev = cat.device("anbernic-rg-arc-s").unwrap();
        assert!(install_json(d, "medium").is_ok());
        assert!(install_json(s_dev, "medium").is_err());
        let root = tempfile::tempdir().unwrap();
        std::fs::create_dir_all(root.path().join("thimsy")).unwrap();
        std::fs::write(
            root.path().join("thimsy/device.json"),
            r#"{"id":"anbernic-rg-arc-s"}"#,
        )
        .unwrap();
        // Even an identical install.json does not pass the wrong card.
        std::fs::write(
            root.path().join("thimsy/install.json"),
            install_json(d, "small").unwrap(),
        )
        .unwrap();
        // The wrong card is bad_input, which --force does not override:
        // preseed_exists is the only code it does.
        for force in [false, true] {
            let err = write_preseed(root.path(), d, "small", force).unwrap_err();
            assert_eq!(crate::error::code_of(&err).0, Code::BadInput, "{force}");
        }
        assert!(write_preseed(root.path(), s_dev, "small", true).is_ok());
    }

    #[test]
    fn foreign_keys_are_refused() {
        // Full property names are not the schema: thimsy-prop prefixes
        // bare keys, so these would preselect nothing.
        assert!(check_install_json(r#"{"ro.thimsy.family":"rk3566"}"#).is_err());
        assert!(check_install_json(r#"{"ro.thimsy.install.profile":"small"}"#).is_err());
        assert!(check_install_json(r#"{"profile":3}"#).is_err());
        assert!(check_install_json("not json").is_err());
        // The consumer's own fixture shape (thimsy_prop_test.cpp).
        let map = check_install_json(r#"{"profile": "small"}"#).unwrap();
        assert_eq!(map["profile"], "small");
    }

    #[test]
    fn writing_keeps_an_existing_different_file() {
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-arc-s").unwrap();
        let dir = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let p = write_preseed(dir.path(), d, "small", false).unwrap();
        assert!(p.ends_with("thimsy/install.json"));
        // Same again: fine. A different existing file: refused without
        // force, replaced with it. (Medium is not offered on the ARC-S.)
        write_preseed(dir.path(), d, "small", false).unwrap();
        std::fs::write(&p, "{}\n").unwrap();
        let err = write_preseed(dir.path(), d, "small", false).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::PreseedExists);
        write_preseed(dir.path(), d, "small", true).unwrap();
        let map = check_install_json(&std::fs::read_to_string(&p).unwrap()).unwrap();
        assert_eq!(map["profile"], "small");
    }

    /// A linked or FIFO marker/install.json is refused in the open
    /// itself: never followed (even to a valid file) and never
    /// blocked on. An oversized install.json is different contents:
    /// kept without force, replaced with it.
    #[cfg(unix)]
    #[test]
    fn linked_or_fifo_preseed_files_are_refused_not_followed() {
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-arc-d").unwrap();
        let root = tempfile::tempdir().unwrap();
        let dir = root.path().join("thimsy");
        std::fs::create_dir_all(&dir).unwrap();
        let elsewhere = root.path().join("elsewhere.json");
        std::fs::write(&elsewhere, r#"{"id":"anbernic-rg-arc-d"}"#).unwrap();
        std::os::unix::fs::symlink(&elsewhere, dir.join("device.json")).unwrap();
        assert!(write_preseed(root.path(), d, "small", false).is_err());
        std::fs::remove_file(dir.join("device.json")).unwrap();
        let fifo = |p: &Path| {
            let c = std::ffi::CString::new(p.as_os_str().as_encoded_bytes()).unwrap();
            // SAFETY: c is NUL-terminated; mkfifo only creates the node.
            assert_eq!(unsafe { libc::mkfifo(c.as_ptr(), 0o600) }, 0);
        };
        fifo(&dir.join("device.json"));
        assert!(write_preseed(root.path(), d, "small", false).is_err());
        std::fs::remove_file(dir.join("device.json")).unwrap();
        fifo(&dir.join("install.json"));
        assert!(write_preseed(root.path(), d, "small", true).is_err());
        std::fs::remove_file(dir.join("install.json")).unwrap();
        std::fs::write(dir.join("install.json"), "x".repeat(64 * 1024 + 1)).unwrap();
        let err = write_preseed(root.path(), d, "small", false).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::PreseedExists);
        write_preseed(root.path(), d, "small", true).unwrap();
    }

    /// The same device and profile saved by an older installer is the same
    /// choice: kept as it is, with or without force. Another profile, or
    /// the same profile for another device, is a different one.
    #[test]
    fn an_older_installers_same_preseed_is_kept_not_a_conflict() {
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-arc-d").unwrap();
        let root = tempfile::tempdir().unwrap();
        let path = root.path().join("thimsy/install.json");
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        let old = r#"{"device":"anbernic-rg-arc-d","installer":"0.0.1-old","profile":"small"}"#;
        std::fs::write(&path, old).unwrap();
        for force in [false, true] {
            write_preseed(root.path(), d, "small", force).unwrap();
            assert_eq!(std::fs::read_to_string(&path).unwrap(), old, "{force}");
        }
        let err = write_preseed(root.path(), d, "medium", false).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::PreseedExists);
        assert_eq!(std::fs::read_to_string(&path).unwrap(), old);
        write_preseed(root.path(), d, "medium", true).unwrap();
        let map = check_install_json(&std::fs::read_to_string(&path).unwrap()).unwrap();
        assert_eq!(map["profile"], "medium");
        assert_eq!(map["installer"], crate::INSTALLER_VERSION);

        std::fs::write(&path, old.replace("arc-d", "arc-s")).unwrap();
        let err = write_preseed(root.path(), d, "small", false).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::PreseedExists);
    }

    #[test]
    fn a_stale_temporary_does_not_wedge_the_preseed() {
        // A temporary left by a cut run at this pid's name: the write
        // takes the next name instead of failing, and leaves the stale
        // file alone.
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-arc-s").unwrap();
        let root = tempfile::tempdir().unwrap();
        let dir = root.path().join("thimsy");
        std::fs::create_dir_all(&dir).unwrap();
        let stale = dir.join(format!("install.json.tmp.{}", std::process::id()));
        std::fs::write(&stale, b"stale").unwrap();
        let p = write_preseed(root.path(), d, "small", false).unwrap();
        let map = check_install_json(&std::fs::read_to_string(&p).unwrap()).unwrap();
        assert_eq!(map["profile"], "small");
        assert_eq!(std::fs::read(&stale).unwrap(), b"stale");
    }

    #[test]
    fn a_marker_that_names_no_device_refuses_even_with_force() {
        // The image always writes device.json with an id: a marker that
        // does not parse, or names no device, is a foreign or damaged
        // card, not "no marker".
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-arc-s").unwrap();
        let root = tempfile::tempdir().unwrap();
        let dir = root.path().join("thimsy");
        std::fs::create_dir_all(&dir).unwrap();
        for marker in ["not json", r#"{"model":"x"}"#, r#"{"id":5}"#] {
            std::fs::write(dir.join("device.json"), marker).unwrap();
            for force in [false, true] {
                let err = write_preseed(root.path(), d, "small", force).unwrap_err();
                assert_eq!(crate::error::code_of(&err).0, Code::BadInput, "{marker}");
            }
            assert!(!dir.join("install.json").exists(), "{marker}");
        }
        std::fs::write(dir.join("device.json"), r#"{"id":"anbernic-rg-arc-s"}"#).unwrap();
        write_preseed(root.path(), d, "small", false).unwrap();
    }

    /// A marker that is no text, or far too large, is the same damaged or
    /// foreign card, and says so with the same code.
    #[test]
    fn a_marker_that_is_no_small_text_file_is_bad_input() {
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-arc-s").unwrap();
        let root = tempfile::tempdir().unwrap();
        let dir = root.path().join("thimsy");
        std::fs::create_dir_all(&dir).unwrap();
        for marker in [vec![0xff, 0xfe, b'{', 0], vec![b' '; 64 * 1024 + 1]] {
            std::fs::write(dir.join("device.json"), &marker).unwrap();
            for force in [false, true] {
                let err = write_preseed(root.path(), d, "small", force).unwrap_err();
                assert_eq!(crate::error::code_of(&err).0, Code::BadInput, "{err:#}");
            }
            assert!(!dir.join("install.json").exists());
        }
    }

    /// An install.json that is not UTF-8 text is different contents like any
    /// other: kept without force, replaced with it.
    #[test]
    fn an_install_json_that_is_not_text_can_be_replaced() {
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-arc-s").unwrap();
        let root = tempfile::tempdir().unwrap();
        let path = root.path().join("thimsy/install.json");
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        // "{}" as UTF-16 with its byte order mark.
        let utf16 = [0xff, 0xfe, b'{', 0, b'}', 0];
        std::fs::write(&path, utf16).unwrap();
        let err = write_preseed(root.path(), d, "small", false).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::PreseedExists);
        assert_eq!(std::fs::read(&path).unwrap(), utf16);
        write_preseed(root.path(), d, "small", true).unwrap();
        let map = check_install_json(&std::fs::read_to_string(&path).unwrap()).unwrap();
        assert_eq!(map["profile"], "small");
    }

    /// The data partition's folders are root's on a fresh card, and the
    /// device's user's later: a computer's user who may not write there is
    /// told that writing failed and why, not that the installer is broken.
    #[cfg(unix)]
    #[test]
    fn a_data_partition_that_cannot_be_written_is_write_failed() {
        use std::os::unix::fs::PermissionsExt;
        let cat = Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-arc-s").unwrap();
        let root = tempfile::tempdir().unwrap();
        let dir = root.path().join("thimsy");
        let mode = |p: &Path, m| {
            std::fs::set_permissions(p, std::fs::Permissions::from_mode(m)).unwrap();
        };
        // Without a thimsy folder, then with one: the folder can't be made,
        // then the file in it can't.
        for locked in [root.path(), dir.as_path()] {
            std::fs::create_dir_all(locked).unwrap();
            mode(locked, 0o555);
            let writable = std::fs::write(locked.join("probe"), b"").is_ok();
            let result = write_preseed(root.path(), d, "small", false);
            mode(locked, 0o755);
            if writable {
                return; // root writes everywhere
            }
            let err = result.unwrap_err();
            assert_eq!(crate::error::code_of(&err).0, Code::WriteFailed, "{err:#}");
            assert!(!dir.join("install.json").exists());
        }
    }
}
