use crate::catalog::{Catalog, InstallSupport};
use crate::host::Host;

const ROOT: &str = "version: t\nrelease: R\n";
const PROFILE: &str = "id: heavy\nname: Heavy\nsummary: s\n";
const DEV: &str = r#"id: d
name: D
maker: M
soc: S
display: "1x1"
status: candidate
hardware: { android_api: 34, armv82: true, vulkan: true, ram_gb: 8, gpu: g }
support: { build: candidate, boot: candidate, install: { windows: untested } }
guides: { unlock: { route: none } }
"#;

fn files(extra: &[(&str, &str)]) -> Vec<(String, String)> {
    let mut v = vec![
        ("catalog.yaml".into(), ROOT.into()),
        ("profiles/heavy.yaml".into(), PROFILE.into()),
    ];
    v.extend(extra.iter().map(|(a, b)| (a.to_string(), b.to_string())));
    v
}

#[test]
fn bundled_catalog_is_consistent() {
    let c = Catalog::bundled().unwrap();
    let mut names = std::collections::HashSet::new();
    let mut models = std::collections::HashSet::new();
    let mut usb = std::collections::HashMap::new();
    for d in &c.devices {
        // The app's device list tells them apart by name only. Two revisions
        // of a model (Linux's list has an XU10 A and B) must say which.
        assert!(
            names.insert(d.name.to_lowercase()),
            "{} has another's name",
            d.id
        );
        // Every device names every host explicitly or defaults to none.
        for h in [Host::Windows, Host::Macos, Host::Linux, Host::Android] {
            let _ = d.install_on(h);
        }
        // Android hosts can't flash in this version.
        assert_eq!(
            d.install_on(Host::Android),
            InstallSupport::None,
            "{}",
            d.id
        );
        // Buildable devices have a flash recipe and guides.
        if d.buildable() {
            // Another method than spd would be refused only once it's built.
            let method = d.flash.as_ref().map(|f| f.method.as_str());
            assert_eq!(method, Some("spd"), "{} can't be flashed", d.id);
            assert!(
                !d.guides.download_mode.is_empty(),
                "{} lacks download-mode steps",
                d.id
            );
            assert!(!d.guides.backup.is_empty(), "{} lacks backup steps", d.id);
            let unlock = &d.guides.unlock;
            assert!(
                unlock.route == "none" || !unlock.steps.is_empty(),
                "{} lacks unlock steps",
                d.id
            );
        }
        // What a build needs can be downloaded, or the user is told where
        // it is.
        for a in d.source.iter().flat_map(|s| &s.parts) {
            assert!(!a.urls.is_empty() || a.note.is_some(), "{}", a.file);
        }
        for pkg in d.packages.values() {
            let whole = !pkg.urls.is_empty();
            let pieces = !pkg.parts.is_empty() && pkg.parts.iter().all(|p| !p.urls.is_empty());
            assert!(whole || pieces || pkg.note.is_some(), "{}", pkg.file);
            // Too small an estimate refuses the real package.
            assert!(pkg.approx_size > 100 << 20, "{}", pkg.file);
        }
        // A device file copied from another's: `detect` names the first
        // device with the model, and an ID's first mode and label.
        if let Some(m) = &d.identify.adb_model {
            assert!(models.insert(m), "{} has another's adb_model", d.id);
        }
        for u in &d.identify.usb {
            let this = (&u.mode, &u.label);
            let first = *usb.entry((u.vid, u.pid)).or_insert(this);
            assert_eq!(first, this, "{}", d.id);
        }
        // Devices this version can't flash somewhere must explain why on that host.
        if d.install_on(Host::Macos) == InstallSupport::None {
            let on = match d.install_on(Host::Windows) {
                InstallSupport::None => "Linux",
                _ => "Windows",
            };
            assert!(
                crate::resolve::host_text(d, Host::Macos).contains(on),
                "{}",
                d.id
            );
        }
    }
    // Heavy is published (the RG Cube has a package for it); light isn't.
    assert!(c.profile_published("heavy"));
    assert!(!c.profile_published("light"));
}

#[test]
fn rejects_malformed_catalogs() {
    // Missing root.
    assert!(Catalog::from_files(vec![("profiles/heavy.yaml".into(), PROFILE.into())]).is_err());
    // Unknown field (typo protection).
    assert!(
        Catalog::from_files(files(&[("devices/d.yaml", &format!("{DEV}colour: red\n"))])).is_err()
    );
    // Duplicate device ids.
    assert!(
        Catalog::from_files(files(&[("devices/a.yaml", DEV), ("devices/b.yaml", DEV)])).is_err()
    );
    let src = "source: { id: s, name: S, kind: file, parts: [], contains: f.pac, container: { format: pac, size: 1, sha256: \"0000000000000000000000000000000000000000000000000000000000000000\" } }\n";
    let pkg = "packages: { heavy: { file: Thimsy-1.0a-d-heavy.tar, approx_size: 1 } }\n";
    Catalog::from_files(files(&[("devices/d.yaml", &format!("{DEV}{src}{pkg}"))])).unwrap();
    // Packages need the official firmware they're built from.
    let err = Catalog::from_files(files(&[("devices/d.yaml", &format!("{DEV}{pkg}"))]))
        .unwrap_err()
        .to_string();
    assert!(err.contains("no source firmware"), "{err}");
    // A package for an unknown profile, or with a path for a name.
    let light = "packages: { light: { file: x.tar, approx_size: 1 } }\n";
    assert!(
        Catalog::from_files(files(&[("devices/d.yaml", &format!("{DEV}{src}{light}"))])).is_err()
    );
    let path = "packages: { heavy: { file: ../x.tar, approx_size: 1 } }\n";
    assert!(
        Catalog::from_files(files(&[("devices/d.yaml", &format!("{DEV}{src}{path}"))])).is_err()
    );
    // Malformed sha256 of the official firmware.
    let bad_src = src.replace(&"0".repeat(64), "xyz");
    assert!(Catalog::from_files(files(&[(
        "devices/d.yaml",
        &format!("{DEV}{bad_src}{pkg}")
    )]))
    .is_err());
    // Builds aren't pinned in the catalog any more: the old fields are
    // refused like any unknown field.
    for old in [
        "build: [{ op: pac_fix_crc }]\n",
        "expect: { heavy: abc }\n",
        "artifacts: []\n",
        "bundles: {}\n",
    ] {
        assert!(
            Catalog::from_files(files(&[("devices/d.yaml", &format!("{DEV}{src}{old}"))])).is_err(),
            "{old}"
        );
    }
    // An update writes an entry or checks it on the device, never both.
    let flash = "flash: { method: spd, update: [Super, DTBO], update_check: [BOOT, DTBO] }\n";
    let err = Catalog::from_files(files(&[("devices/d.yaml", &format!("{DEV}{flash}"))]))
        .unwrap_err()
        .to_string();
    assert!(
        err.contains("DTBO is in both update (written) and update_check"),
        "{err}"
    );
    let flash = "flash: { method: spd, update: [Super, DTBO], update_check: [BOOT, dtbo] }\n";
    assert!(
        Catalog::from_files(files(&[("devices/d.yaml", &format!("{DEV}{flash}"))])).is_err(),
        "names compared ignoring case"
    );
    let flash = "flash: { method: spd, update: [Super, DTBO], update_check: [BOOT] }\n";
    Catalog::from_files(files(&[("devices/d.yaml", &format!("{DEV}{flash}"))])).unwrap();
    // Nor is a partition written and then erased.
    let flash = "flash: { method: spd, writes_full: [boot_a, super], erase_full: [Super] }\n";
    let err = Catalog::from_files(files(&[("devices/d.yaml", &format!("{DEV}{flash}"))]))
        .unwrap_err()
        .to_string();
    assert!(
        err.contains("Super is in both writes_full and erase_full"),
        "{err}"
    );
    let old_root = "version: t\nrelease: R\nsystems: { heavy: x }\n";
    assert!(Catalog::from_files(vec![("catalog.yaml".into(), old_root.into())]).is_err());
}

/// A typo in a field the engine matches on, or a file put in the wrong
/// place, is refused when the catalog loads.
#[test]
fn unknown_values_and_misplaced_files_are_refused() {
    let refused = |name: &str, text: &str, says: &str| {
        let err = Catalog::from_files(files(&[(name, text)]))
            .unwrap_err()
            .to_string();
        assert!(err.contains(says), "{err}");
    };
    for (good, bad, says) in [
        ("status: candidate", "status: canidate", "status"),
        ("route: none", "route: manual", "unlock route"),
    ] {
        assert!(DEV.contains(good));
        refused("devices/d.yaml", &DEV.replace(good, bad), says);
    }
    for (flash, says) in [
        ("{ method: sdp }", "flash method"),
        ("{ method: spd, wait_seconds: 0 }", "wait_seconds"),
    ] {
        let text = format!("{DEV}flash: {flash}\n");
        refused("devices/d.yaml", &text, says);
    }
    let sha = "0".repeat(64);
    for (kind, contains, format, says) in [
        ("zip", "f.pac", "pac", "source kind"),
        ("file", "f.pac", "img", "container format"),
        ("file", "../f.pac", "pac", "plain names"),
    ] {
        let text = format!(
            "{DEV}source: {{ id: s, name: S, kind: {kind}, parts: [], contains: {contains}, \
             container: {{ format: {format}, size: 1, sha256: \"{sha}\" }} }}\n"
        );
        refused("devices/d.yaml", &text, says);
    }
    // PowerShell's Get-FileHash prints capitals, which no download matches.
    let (low, capitals) = ("ab".repeat(32), "AB".repeat(32));
    for (part, container) in [(&capitals, &low), (&low, &capitals)] {
        let text = format!(
            "{DEV}source: {{ id: s, name: S, kind: file, contains: f.pac, \
             parts: [{{ id: p, file: f.pac, size: 1, sha256: \"{part}\" }}], \
             container: {{ format: pac, size: 1, sha256: \"{container}\" }} }}\n"
        );
        refused("devices/d.yaml", &text, "64 lowercase hex digits");
    }
    let usb = "identify: { usb: [{ vid: 1, pid: 2, mode: downlaod, label: l }] }\n";
    refused("devices/d.yaml", &format!("{DEV}{usb}"), "USB mode");
    refused("profiles/again.yaml", PROFILE, "duplicate profile heavy");
    refused("d.yaml", DEV, "d.yaml is not in a folder");
    let id = "must be a plain name";
    refused("devices/d.yaml", &DEV.replace("id: d", "id: ../d"), id);
    let profile = PROFILE.replace("id: heavy", "id: a/b");
    refused("profiles/b.yaml", &profile, id);
    // Translations are read elsewhere.
    Catalog::from_files(files(&[("i18n/de.yaml", "\"a\": \"b\"\n")])).unwrap();
}

/// The version the app shows and the one packages' `min_installer` is
/// checked against are raised together.
#[test]
fn the_catalog_has_the_installers_version() {
    let c = Catalog::bundled().unwrap();
    assert_eq!(c.root.version, crate::INSTALLER_VERSION);
}

#[test]
fn loads_from_a_directory() {
    let dir = tempfile::tempdir().unwrap();
    for (name, text) in files(&[("devices/d.yaml", DEV)]) {
        let p = dir.path().join(&name);
        std::fs::create_dir_all(p.parent().unwrap()).unwrap();
        std::fs::write(p, text).unwrap();
    }
    let c = Catalog::from_dir(dir.path()).unwrap();
    assert_eq!(
        c.device("d").unwrap().install_on(Host::Linux),
        InstallSupport::None,
        "unlisted host = none"
    );
    assert!(c.device("zz").is_err());
}
