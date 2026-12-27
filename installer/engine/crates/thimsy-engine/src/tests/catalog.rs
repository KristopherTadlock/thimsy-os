use crate::catalog::{Catalog, InstallSupport};
use crate::host::Host;
use std::collections::BTreeMap;
use std::path::Path;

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
    for d in &c.devices {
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
            assert!(d.flash.is_some(), "{} builds but can't flash", d.id);
            assert!(
                !d.guides.download_mode.is_empty(),
                "{} lacks download-mode steps",
                d.id
            );
            assert!(!d.guides.backup.is_empty(), "{} lacks backup steps", d.id);
        }
        // Devices this version can't flash somewhere must explain why on that host.
        if d.install_on(Host::Macos) == InstallSupport::None {
            assert!(
                crate::resolve::host_text(d, Host::Macos).contains("Windows"),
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
    let old_root = "version: t\nrelease: R\nsystems: { heavy: x }\n";
    assert!(Catalog::from_files(vec![("catalog.yaml".into(), old_root.into())]).is_err());
}

#[test]
fn unlock_routes_are_validated() {
    // DEV has route none; swap its guides line for each case.
    let dev = |guides: &str, extra: &str| {
        format!(
            "{}{extra}",
            DEV.replace("id: d", "id: anbernic-rg-cube").replace(
                "guides: { unlock: { route: none } }",
                &format!("guides: {{ unlock: {guides} }}")
            )
        )
    };
    let ok = |guides: &str, extra: &str| {
        Catalog::from_files(files(&[("devices/d.yaml", &dev(guides, extra))]))
            .unwrap_or_else(|e| panic!("{guides} {extra}: {e:#}"))
    };
    let bad = |guides: &str, extra: &str, why: &str| {
        let err = Catalog::from_files(files(&[("devices/d.yaml", &dev(guides, extra))]))
            .unwrap_err()
            .to_string();
        assert!(err.contains(why), "{guides}: {err} (wanted {why:?})");
    };
    ok("{ route: guided, steps: [] }", "");
    ok(
        "{ route: automated, method: fastboot, hosts: [windows, linux] }",
        "",
    );
    let spd = "flash: { method: spd, writes_full: [super] }\n";
    let comp = "component: { file: thimsy-unlock-t820, args: ['--device', '{device}', '--confirm-device', '{device}', '--wait', '{wait_seconds}', 'exec'], requires: [fdl1-boot.bin] }";
    ok(
        &format!(
            "{{ route: automated, method: spd-t820, hosts: [windows], wait_seconds: 300, {comp} }}"
        ),
        spd,
    );
    // Unknown route or method never falls through to something runnable.
    bad("{ route: magic }", "", "unlock route must be");
    bad(
        "{ route: automated, hosts: [windows] }",
        "",
        "needs method fastboot or spd-t820",
    );
    bad(
        "{ route: automated, method: magic, hosts: [windows] }",
        "",
        "needs method fastboot or spd-t820",
    );
    bad("{ route: automated, method: fastboot }", "", "needs hosts");
    // The route hazard: fastboot unlock on an spd device, and the
    // reverse, refuse the catalog.
    bad(
        "{ route: automated, method: fastboot, hosts: [windows] }",
        spd,
        "fastboot unlock can't be used",
    );
    // Candidate T820 siblings: automated unlock without a flash route
    // yet is allowed; a non-spd flash route is not.
    ok(
        &format!("{{ route: automated, method: spd-t820, hosts: [windows], {comp} }}"),
        "",
    );
    bad(
        &format!("{{ route: automated, method: spd-t820, hosts: [windows], {comp} }}"),
        "flash: { method: fastboot, writes_full: [super] }\n",
        "needs flash method spd",
    );
    // Guided/none carry no executable parts.
    bad(
        "{ route: guided, method: spd-t820 }",
        spd,
        "has no method or component",
    );
    // spd-t820 needs its external component, plainly named, hash pinned
    // well-formed when pinned, args with only known placeholders.
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows] }",
        spd,
        "needs a component",
    );
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], component: { file: ../x, args: [exec] } }",
        spd,
        "plain name",
    );
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], component: { file: x, args: [exec], files: [{ name: x.exe, sha256: xyz }] } }",
        spd,
        "64 lowercase hex",
    );
    // A pinned component pins everything it loads: the executable, the
    // companions, each fdl payload and the exec_addr payload. A partial
    // pin list refuses the catalog.
    let h = "a".repeat(64);
    let pinned = |files: &str| {
        format!(
            "{{ route: automated, method: spd-t820, hosts: [windows], component: {{ file: thimsy-unlock-t820, args: ['--device', '{{device}}', '--confirm-device', '{{device}}', 'exec_addr', '0x65012f48', 'fdl', 'fdl1-boot.bin', '0x65000800', 'exec'], requires: [fdl1-boot.bin], files: [{files}] }} }}"
        )
    };
    let pin = |name: &str| format!("{{ name: {name}, sha256: {h} }}");
    ok(
        &pinned(
            &[
                pin("thimsy-unlock-t820.exe"),
                pin("fdl1-boot.bin"),
                pin("custom_exec_no_verify_65012f48.bin"),
            ]
            .join(", "),
        ),
        spd,
    );
    bad(
        &pinned(&[pin("thimsy-unlock-t820.exe")].join(", ")),
        spd,
        "doesn't pin",
    );
    bad(
        &pinned(
            &[
                pin("thimsy-unlock-t820.exe"),
                pin("fdl1-boot.bin"),
                pin("fdl1-boot.bin"),
                pin("custom_exec_no_verify_65012f48.bin"),
            ]
            .join(", "),
        ),
        spd,
        "listed once",
    );
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], component: { file: x, args: ['{payload}'] } }",
        spd,
        "unknown placeholder",
    );
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], wait_seconds: 5, component: { file: x, args: [exec] } }",
        spd,
        "wait_seconds must be between",
    );
    // The component's command line and companion files are catalog data,
    // validated like the rest: args required, requires plain, once each,
    // and not the executable itself (case-insensitively, for Windows).
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], component: { file: thimsy-unlock-t820 } }",
        spd,
        "needs args",
    );
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], component: { file: thimsy-unlock-t820, args: [exec], requires: [../sml_a.bin] } }",
        spd,
        "must be a plain name, listed once",
    );
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], component: { file: thimsy-unlock-t820, args: [exec], requires: [sml_a.bin, SML_A.BIN] } }",
        spd,
        "must be a plain name, listed once",
    );
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], component: { file: thimsy-unlock-t820, args: [exec], requires: [THIMSY-UNLOCK-T820] } }",
        spd,
        "must be a plain name, listed once",
    );
    // Mistaken-selection guards: spd-t820 on a non-T820 device, a
    // different component executable, or args that don't pass the
    // selected+confirmed model all refuse the catalog.
    {
        let guides = format!("{{ route: automated, method: spd-t820, hosts: [windows], {comp} }}");
        let text = DEV.replace(
            "guides: { unlock: { route: none } }",
            &format!("guides: {{ unlock: {guides} }}"),
        );
        let err = Catalog::from_files(files(&[("devices/d.yaml", &text)]))
            .unwrap_err()
            .to_string();
        assert!(err.contains("only for the six T820 devices"), "{err}");
    }
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], component: { file: spd_dump, args: ['--device', '{device}', '--confirm-device', '{device}', 'exec'] } }",
        spd,
        "must be thimsy-unlock-t820",
    );
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], component: { file: thimsy-unlock-t820, args: ['--device', '{device}', 'exec'] } }",
        spd,
        "--confirm-device",
    );
    bad(
        "{ route: automated, method: spd-t820, hosts: [windows], component: { file: thimsy-unlock-t820, args: ['--device', 'anbernic-rg556', '--confirm-device', 'anbernic-rg556', 'exec'] } }",
        spd,
        "--confirm-device",
    );
    // All six T820 devices share the native tool and payload set;
    // none is validated yet.
    let c = Catalog::bundled().unwrap();
    let cube = c.device("anbernic-rg-cube").unwrap();
    assert_eq!(cube.guides.unlock.method.as_deref(), Some("spd-t820"));
    let comp = cube.guides.unlock.component.as_ref().unwrap();
    assert_eq!(comp.file, "thimsy-unlock-t820");
    assert_eq!(
        comp.requires,
        [
            "custom_exec_no_verify_65012f48.bin",
            "fdl1-boot.bin",
            "fdl2-cboot.bin",
            "trustos_a.bin",
            "teecfg_a.bin",
            "sml_a.bin"
        ]
    );
    assert!(comp.args.iter().any(|a| a == "exec_addr"));
    assert_eq!(comp.args.last().map(String::as_str), Some("exec"));
    assert!(cube.guides.unlock.automated_on(Host::Windows));
    assert!(!cube.guides.unlock.automated_on(Host::Linux));
    for dev in [
        "anbernic-rg-cube",
        "anbernic-rg-slide",
        "anbernic-rg406h",
        "anbernic-rg406v",
        "anbernic-rg476h",
        "anbernic-rg556",
    ] {
        let u = &c.device(dev).unwrap().guides.unlock;
        assert_eq!(u.route, "automated", "{dev}");
        assert_eq!(u.method.as_deref(), Some("spd-t820"), "{dev}");
        assert!(!u.validated, "{dev} not validated yet");
        assert_eq!(
            u.component.as_ref().unwrap().file,
            "thimsy-unlock-t820",
            "{dev}"
        );
        let args = &u.component.as_ref().unwrap().args;
        assert!(
            args.windows(2)
                .any(|w| w[0] == "--confirm-device" && w[1] == "{device}"),
            "{dev} args confirm the selected model: {args:?}"
        );
    }
    // And no other catalog device can reach the T820 tool.
    for d in &c.devices {
        if !crate::catalog::T820_UNLOCK_DEVICE_IDS.contains(&d.id.as_str()) {
            assert_ne!(
                d.guides.unlock.method.as_deref(),
                Some("spd-t820"),
                "{} must not use the T820 unlock",
                d.id
            );
            assert!(d.guides.unlock.component.is_none(), "{}", d.id);
        }
    }
}

#[test]
fn bundled_unlock_component_pins_match_sha256sums() {
    // The bundled T820 unlock component is pinned in three places that
    // must agree: the catalog (what the engine verifies at runtime),
    // installer/tools/unlock-t820/SHA256SUMS (what CI verifies before
    // shipping the folder), and the committed files themselves. The
    // workflow comment promises a test keeps them in step; this is it.
    let c = Catalog::bundled().unwrap();
    let cube = c.device("anbernic-rg-cube").unwrap();
    let comp = cube.guides.unlock.component.as_ref().unwrap();
    assert!(comp.pinned(), "the bundled Cube component is pinned");
    let pins: BTreeMap<&str, &str> = comp
        .files
        .iter()
        .map(|f| (f.name.as_str(), f.sha256.as_str()))
        .collect();
    assert_eq!(pins.len(), comp.files.len(), "each file pinned once");

    let dir = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tools/unlock-t820");
    let sums = std::fs::read_to_string(dir.join("SHA256SUMS"))
        .unwrap_or_else(|e| panic!("{}: {e}", dir.join("SHA256SUMS").display()));
    let listed: BTreeMap<&str, &str> = sums
        .lines()
        .filter(|l| !l.trim().is_empty())
        .map(|l| {
            let (hash, name) = l
                .split_once("  ")
                .unwrap_or_else(|| panic!("SHA256SUMS line isn't '<sha256>  <name>': {l:?}"));
            (name, hash)
        })
        .collect();
    // Catalog pins are the payloads the native tool loads; SHA256SUMS
    // also covers the committed Gamma executable/Channel9.dll, which
    // the native packaging does not ship. Every catalog pin must
    // agree with SHA256SUMS.
    for (name, pin) in &pins {
        assert_eq!(
            listed.get(name),
            Some(pin),
            "catalog pin for {name} disagrees with SHA256SUMS"
        );
    }
    // All six T820 devices pin the same payload set.
    for id in crate::catalog::T820_UNLOCK_DEVICE_IDS {
        let comp = c
            .device(id)
            .unwrap()
            .guides
            .unlock
            .component
            .as_ref()
            .unwrap();
        let theirs: BTreeMap<&str, &str> = comp
            .files
            .iter()
            .map(|f| (f.name.as_str(), f.sha256.as_str()))
            .collect();
        assert_eq!(theirs, pins, "{id} payload pins differ from the Cube's");
    }

    // The committed files hash to their pins, and the folder holds
    // nothing else besides the pins and the provenance README.
    for (name, pin) in &pins {
        let path = dir.join(name);
        let hash = crate::util::sha256_file(&path, |_, _| {})
            .unwrap_or_else(|e| panic!("{}: {e:#}", path.display()));
        assert_eq!(&hash, pin, "{name} doesn't hash to its catalog pin");
    }
    let mut present: Vec<String> = std::fs::read_dir(&dir)
        .unwrap()
        .map(|e| e.unwrap().file_name().to_string_lossy().into_owned())
        .collect();
    present.sort();
    let mut expected: Vec<String> = listed.keys().map(|n| n.to_string()).collect();
    expected.extend(["README.md".into(), "SHA256SUMS".into()]);
    expected.sort();
    assert_eq!(
        present, expected,
        "unlock-t820/ holds exactly the SHA256SUMS files"
    );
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
