//! First-start preseed (A65, D12): the installer writes
//! `thimsy/install.json` so the first-boot wizard shows the chosen Linux
//! profile preselected instead of asking. The keys are bare
//! (`{"profile": "small"}`): thimsy-prop prefixes each with
//! `ro.thimsy.install.` (G1a-12, libthimsy/tools/thimsy-prop.cpp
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
        return Err(EngineError::new(
            Code::BadInput,
            format!("unknown Linux profile {profile:?}"),
        )
        .into());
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
/// bare keys with string values. A key must survive thimsy-prop's
/// sanitising unchanged (`[A-Za-z0-9_-]+`), and a value must fit a
/// property value (91 bytes, no control characters).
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
        if k.is_empty()
            || !k
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
        {
            bail!("install.json keys are bare names, not {k:?}");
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
    let marker = dir.join("device.json");
    if std::fs::symlink_metadata(&marker).is_ok() {
        let text = std::fs::read_to_string(&marker)
            .context("thimsy/device.json exists but cannot be read; keeping the card as it is")?;
        if let Ok(v) = serde_json::from_str::<serde_json::Value>(&text) {
            if let Some(id) = v.get("id").and_then(|x| x.as_str()) {
                if id != device.id {
                    return Err(EngineError::new(
                        Code::BadInput,
                        format!("that card is for {id}, not {}", device.id),
                    )
                    .into());
                }
            }
        }
    }
    match std::fs::symlink_metadata(&path) {
        Ok(m) if m.is_file() => {
            let existing = std::fs::read_to_string(&path)
                .context("thimsy/install.json exists but cannot be read; keeping it")?;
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
                    Code::BadInput,
                    "thimsy/install.json already exists with different contents; \
                     pass --force to replace it",
                )
                .into());
            }
        }
        Ok(_) => {
            return Err(EngineError::new(
                Code::BadInput,
                "thimsy/install.json is not a regular file; keeping it",
            )
            .into())
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
        Err(e) => return Err(e).context("checking thimsy/install.json"),
    }
    std::fs::create_dir_all(&dir)?;
    // Exclusive temporary, renamed over: a pre-planted link at the
    // temporary name is never followed.
    let tmp = dir.join(format!("install.json.tmp.{}", std::process::id()));
    let mut f = std::fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&tmp)?;
    use std::io::Write;
    let result = (|| -> Result<()> {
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
    if result.is_err() {
        let _ = std::fs::remove_file(&tmp);
    }
    result?;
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
        assert!(write_preseed(root.path(), d, "small", false).is_err());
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
        // force, replaced with it. (Medium is not offered on the ARC.)
        write_preseed(dir.path(), d, "small", false).unwrap();
        std::fs::write(&p, "{}\n").unwrap();
        assert!(write_preseed(dir.path(), d, "small", false).is_err());
        write_preseed(dir.path(), d, "small", true).unwrap();
        let map = check_install_json(&std::fs::read_to_string(&p).unwrap()).unwrap();
        assert_eq!(map["profile"], "small");
    }
}
