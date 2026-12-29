//! A complete synthetic device: official firmware as an encrypted split 7z
//! holding a PAC with a super image, a shared system image (zstd) and deltas.
//! Exercises resolve → fetch → extract → assemble → validate → publish, then
//! flash planning and cleanup.

use crate::catalog::Catalog;
use crate::events::{Event, MemorySink, Reporter};
use crate::host::Host;
use crate::job::{self, BuildOptions, PackageChoice};
use crate::lp::Super;
use crate::pac::{self, Pac};
use crate::testutil::*;
use crate::util::sha256_hex;
use crate::{delta, flash, Code};
use std::path::{Path, PathBuf};
use std::sync::Arc;

const MIB: u64 = 1 << 20;

/// The fixture firmware's partition table (MiB). NV is bigger than its image
/// in the PAC: backups read the whole partition.
pub const TABLE: &[(&str, u64)] = &[
    ("prodnv", 1),
    ("vendor_boot_a", 1),
    ("vendor_boot_b", 1),
    ("boot_a", 1),
    ("super", 12),
    ("persist", 1),
    ("metadata", 1),
    ("userdata", pac::REST_OF_DISK),
];

pub struct Fixture {
    pub dir: tempfile::TempDir,
    pub catalog: Catalog,
    pub system: Vec<u8>,
    pub vendor_new: Vec<u8>,
    /// super's `vendor_a`, which no step touches.
    pub vendor_part: Vec<u8>,
    pub odm_new: Vec<u8>,
    pub src_pac: Vec<u8>,
    pub expected_sha: String,
    /// The package's `pack.json`, as written into `package`.
    pub manifest: serde_json::Value,
    /// The package (a file:// download in the catalog).
    pub package: PathBuf,
}

/// The package file name the fixture's catalog downloads.
pub const PACKAGE: &str = "Thimsy-test-testdev-heavy.tar";

/// Writes a package at `out`: `manifest` as pack.json, then the files it
/// lists, taken from `dir` (`extra` names more files to add).
pub fn write_package(dir: &Path, manifest: &serde_json::Value, out: &Path, extra: &[&str]) {
    let staging = dir.join(format!(
        "staging-{}",
        out.file_name().unwrap().to_string_lossy()
    ));
    let _ = std::fs::remove_dir_all(&staging);
    std::fs::create_dir_all(&staging).unwrap();
    let pj = staging.join("pack.json");
    std::fs::write(&pj, serde_json::to_vec_pretty(manifest).unwrap()).unwrap();
    let mut files = vec![pj];
    let mut names: Vec<String> = Vec::new();
    for m in std::iter::once(&manifest["system"]).chain(manifest["artifacts"].as_array().unwrap()) {
        names.push(m["file"].as_str().unwrap().to_string());
    }
    names.extend(extra.iter().map(|s| s.to_string()));
    for n in names {
        files.push(dir.join(Path::new(&n).file_name().unwrap()));
    }
    let refs: Vec<&Path> = files.iter().map(|p| p.as_path()).collect();
    crate::bundle::write(out, &refs, &mut |_, _| {}).unwrap();
    std::fs::remove_dir_all(&staging).unwrap();
}

/// Builds the fixture. `reference`: the sha256 the package's manifest says
/// the build produces (zeros when None).
pub fn fixture(reference: Option<&str>) -> Fixture {
    let dir = tempfile::tempdir().unwrap();
    let d = dir.path();
    // Source PAC: FDLs, NV (backup), vendor_boot, super, persist, userdata, config.
    let mut sup = build_super(
        12 << 20,
        10 * MIB,
        &[("system_a", 1, 3), ("odm_a", 4, 1), ("vendor_a", 5, 1)],
    );
    let odm_old = pattern(MIB as usize, 20);
    sup[(4 * MIB) as usize..(5 * MIB) as usize].copy_from_slice(&odm_old);
    let vendor_part = vec![0x5A; MIB as usize];
    sup[(5 * MIB) as usize..(6 * MIB) as usize].copy_from_slice(&vendor_part);
    let vendor_old = pattern(64 * 1024, 30);
    let entries = vec![
        E("FDL", "fdl1.bin", pattern(2048, 1)),
        E("FDL2", "fdl2.bin", pattern(4096, 2)),
        E("ProdNV", "prodnv.img", pattern(8192, 3)),
        E("VENDORBOOT", "vendor_boot.img", vendor_old.clone()),
        E("VENDORBOOT_B", "vendor_boot_b.img", vendor_old.clone()),
        E("BOOT", "boot.img", pattern(8192, 6)),
        E("Super", "super.img", sup),
        E("Persist", "persist.img", pattern(4096, 4)),
        E("UserData", "userdata.img", pattern(1024, 5)),
        E("EraseMetadata", "", vec![]),
        E(
            "",
            "cfg.xml",
            config_xml_with_table(
                &[
                    ("FDL", "FDL", None, 0x5500, false),
                    ("FDL2", "NAND_FDL", None, 0x9efffe00, false),
                    ("ProdNV", "CODE2", Some("prodnv"), 0, true),
                    ("VENDORBOOT", "CODE2", Some("vendor_boot_a"), 0, false),
                    ("VENDORBOOT_B", "CODE2", Some("vendor_boot_b"), 0, false),
                    ("BOOT", "CODE2", Some("boot_a"), 0, false),
                    ("Super", "YAFFS_IMG2", Some("super"), 0, false),
                    ("Persist", "YAFFS_IMG2", Some("persist"), 0, false),
                    ("UserData", "YAFFS_IMG2", Some("userdata"), 0, false),
                    ("EraseMetadata", "EraseFlash2", Some("metadata"), 0, false),
                ],
                TABLE,
            ),
        ),
    ];
    let src_pac = build_pac(&entries, "Stock_1.0", "STOCK");
    let src_sha = sha256_hex(&src_pac);
    let parts = build_7z(d, "fw", "firmware.pac", &src_pac, "pw123", 3);

    // Thimsy pieces.
    let system = pattern((3 * MIB + MIB / 2) as usize, 40); // needs the grow
    let sys_path = d.join("thimsy-system.img.zst");
    std::fs::write(&sys_path, zstd::encode_all(&system[..], 3).unwrap()).unwrap();
    let mut vendor_new = vendor_old.clone();
    vendor_new[100..200].fill(0xEE);
    let vb_delta = d.join("vb.bsdiff");
    std::fs::write(&vb_delta, delta::make(&vendor_old, &vendor_new).unwrap()).unwrap();
    let mut odm_new = odm_old.clone();
    odm_new[5000..6000].fill(0x11);
    let odm_delta = d.join("odm.bsdiff");
    std::fs::write(&odm_delta, delta::make(&odm_old, &odm_new).unwrap()).unwrap();

    let member = |id: &str, path: &Path| {
        let data = std::fs::read(path).unwrap();
        serde_json::json!({"id": id, "file": path.file_name().unwrap().to_string_lossy(),
            "size": data.len(), "sha256": sha256_hex(&data)})
    };
    let mut sys = member("sys", &sys_path);
    sys["unpack"] =
        serde_json::json!({"format": "zstd", "size": system.len(), "sha256": sha256_hex(&system)});
    let (vo, vn) = (sha256_hex(&vendor_old), sha256_hex(&vendor_new));
    let (oo, on) = (sha256_hex(&odm_old), sha256_hex(&odm_new));
    let manifest = serde_json::json!({
        "format": 1,
        "device": "testdev",
        "profile": "heavy",
        "release": "Thimsy Test",
        "min_installer": crate::package::MIN_INSTALLER,
        "system": sys,
        "artifacts": [member("vb", &vb_delta), member("odm", &odm_delta)],
        "build": [
            {"op": "pac_delta", "entry": "VENDORBOOT", "artifact": "vb", "in_sha256": vo, "out_sha256": vn},
            {"op": "pac_delta", "entry": "VENDORBOOT_B", "artifact": "vb", "in_sha256": vo, "out_sha256": vn},
            {"op": "lp_grow", "entry": "Super", "partition": "system_a"},
            {"op": "lp_write", "entry": "Super", "partition": "system_a", "artifact": "@system"},
            {"op": "lp_delta", "entry": "Super", "partition": "odm_a", "artifact": "odm", "in_sha256": oo, "out_sha256": on},
            {"op": "pac_set_info", "version": "Thimsy_{profile}", "alias": "TESTDEV"},
            {"op": "pac_fix_crc"},
        ],
        "reference_sha256": reference.map_or_else(|| "0".repeat(64), str::to_string),
        "source_sha256": src_sha,
    });
    let package = d.join(PACKAGE);
    write_package(d, &manifest, &package, &[]);
    let package_size = std::fs::metadata(&package).unwrap().len();

    let parts_yaml: Vec<String> = parts
        .iter()
        .enumerate()
        .map(|(i, p)| format!("    - {}", artifact_yaml(&format!("p{i}"), p)))
        .collect();
    let root = "version: test\nrelease: Thimsy Test\n".to_string();
    let device = format!(
        r#"id: testdev
name: Test Device
maker: Test
soc: Unisoc T820
display: "720×720"
status: testing
hardware: {{ android_api: 34, armv82: true, vulkan: true, ram_gb: 8, gpu: test }}
support: {{ build: verified, boot: qualified, install: {{ windows: automated, linux: automated, macos: none, android: none }} }}
identify: {{ usb: [{{ vid: 0x1782, pid: 0x4d00, mode: download, label: "Unisoc download mode" }}] }}
source:
  id: src
  name: Stock
  kind: archive7z
  password: pw123
  contains: firmware.pac
  container: {{ format: pac, size: {}, sha256: "{}" }}
  parts:
{}
packages:
  heavy: {{ file: {PACKAGE}, approx_size: {package_size}, urls: ["{}"] }}
flash:
  method: spd
  fdl: [FDL, FDL2]
  update: [Super, VENDORBOOT, VENDORBOOT_B]
  update_check: [BOOT]
  read_back: [VENDORBOOT, BOOT]
  writes_full: [vendor_boot_a, vendor_boot_b, boot_a, super]
  writes_update: [vendor_boot_a, vendor_boot_b, super]
  erase_full: [userdata, metadata]
  never_write: [UserData, Persist]
guides:
  download_mode: [{{ title: "Hold Back", body: "Turn the {{device}} off, hold Back and plug in the cable." }}]
  unlock: {{ route: guided, steps: [] }}
"#,
        src_pac.len(),
        src_sha,
        parts_yaml.join("\n"),
        file_url(&package),
    );
    let profiles = ["light", "heavy"]
        .iter()
        .enumerate()
        .map(|(i, p)| (format!("profiles/{p}.yaml"), format!("id: {p}\nname: {p}\nsummary: s\norder: {i}\neditable: [\"nano.theme\"]\nsettings: {{ nano.theme: esde }}\n")));
    let mut files = vec![
        ("catalog.yaml".to_string(), root),
        ("devices/testdev.yaml".to_string(), device),
    ];
    files.extend(profiles);
    let catalog = Catalog::from_files(files).unwrap();
    Fixture {
        dir,
        catalog,
        system,
        vendor_new,
        vendor_part,
        odm_new,
        src_pac,
        expected_sha: reference.map(str::to_string).unwrap_or_default(),
        manifest,
        package,
    }
}

pub(super) fn quiet() -> (Reporter, Arc<MemorySink>) {
    let sink = Arc::new(MemorySink::default());
    (Reporter::new(sink.clone()), sink)
}

pub(super) fn opts(ws: &Path, delete_downloads: bool) -> BuildOptions {
    BuildOptions {
        device: "testdev".into(),
        profile: "heavy".into(),
        workspace: ws.to_path_buf(),
        imports: vec![],
        overrides: vec![],
        host: Host::Linux,
        delete_downloads,
        package: PackageChoice::Ask,
    }
}

/// Builds once with a wrong reference to read the real hash, then returns a
/// fixture whose package names it.
pub fn good_fixture() -> Fixture {
    let probe = fixture(None);
    let ws = probe.dir.path().join("probe-ws");
    let (rep, _) = quiet();
    let err = job::build(&probe.catalog, &opts(&ws, false), &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::HashMismatch, "{err:#}");
    let msg = err.to_string();
    let sha = msg.split("sha256 ").nth(1).unwrap()[..64].to_string();
    fixture(Some(&sha))
}

#[test]
fn builds_the_expected_image_and_records_the_job() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, sink) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    assert_eq!(rec.sha256, fx.expected_sha);
    assert_eq!(rec.matches_reference, Some(true));
    assert!(rec.image.ends_with("testdev-thimsy-heavy.pac"));

    // Contents: deltas applied to both slots, system written into the grown
    // partition, odm patched, strings and CRCs set.
    let p = Pac::open(&rec.image).unwrap();
    assert_eq!(
        p.read_entry(p.find("VENDORBOOT").unwrap()).unwrap(),
        fx.vendor_new
    );
    assert_eq!(
        p.read_entry(p.find("VENDORBOOT_B").unwrap()).unwrap(),
        fx.vendor_new
    );
    assert_eq!(p.version(), "Thimsy_heavy");
    assert_eq!(p.alias(), "TESTDEV");
    // What no step names stays as the official firmware has it.
    let src_path = fx.dir.path().join("src.pac");
    std::fs::write(&src_path, &fx.src_pac).unwrap();
    let src = Pac::open(&src_path).unwrap();
    assert_eq!(p.entries, src.entries, "the table changed");
    for e in &src.entries {
        if e.size > 0 && !["VENDORBOOT", "VENDORBOOT_B", "Super"].contains(&e.id.as_str()) {
            assert!(
                p.read_entry(e).unwrap() == src.read_entry(e).unwrap(),
                "{} ({}) changed",
                e.id,
                e.file
            );
        }
    }
    let e = p.find("Super").unwrap();
    let mut f = std::fs::File::open(&rec.image).unwrap();
    let mut s = Super::new(&mut f, e.offset, e.size);
    let sys = s.read_partition("system_a").unwrap();
    // 3 MiB, and the 5 MiB the group's 10 MiB had left; zeros past the image.
    assert_eq!(sys.len() as u64, 8 * MIB);
    assert_eq!(&sys[..fx.system.len()], &fx.system[..]);
    assert!(sys[fx.system.len()..].iter().all(|&b| b == 0));
    assert_eq!(s.read_partition("odm_a").unwrap(), fx.odm_new);
    assert_eq!(s.read_partition("vendor_a").unwrap(), fx.vendor_part);
    let data = std::fs::read(&rec.image).unwrap();
    let (c1, c2) = pac::stored_crcs(&rec.image).unwrap();
    assert_eq!(c1, pac::crc16_arc(0, &data[..2120]));
    assert_eq!(c2, pac::crc16_arc(0, &data[2124..]));

    // Stages in order, and the scratch folder is gone.
    let stages: Vec<String> = sink
        .0
        .lock()
        .unwrap()
        .iter()
        .filter_map(|e| match e {
            Event::Stage { stage, .. } => Some(stage.clone()),
            _ => None,
        })
        .collect();
    assert_eq!(
        stages,
        ["plan", "fetch", "extract", "assemble", "validate", "publish"]
    );
    let job_dir = job::job_dir(&ws, "testdev", "heavy");
    assert!(!job_dir.join("work").exists());
    assert_eq!(job::load_job(&job_dir).unwrap().sha256, rec.sha256);

    // Rebuilding gives the same bytes (deterministic) and reuses the cache.
    let (rep2, sink2) = quiet();
    let rec2 = job::build(&fx.catalog, &opts(&ws, false), &rep2).unwrap();
    assert_eq!(rec2.sha256, rec.sha256);
    assert!(sink2.0.lock().unwrap().iter().any(
        |e| matches!(e, Event::Log { message, .. } if message.contains("already downloaded"))
    ));
}

#[test]
fn delete_downloads_frees_the_cache_and_clean_removes_the_rest() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, true), &rep).unwrap();
    let cache: Vec<PathBuf> = std::fs::read_dir(ws.join("cache"))
        .unwrap()
        .flatten()
        .map(|e| e.path())
        .collect();
    assert!(cache.is_empty(), "cache should be empty, has {cache:?}");
    let items = job::cleanable(&fx.catalog, &ws);
    assert!(items.iter().any(|i| i.kind == "image"));
    assert_eq!(job::clean(&fx.catalog, &ws, &["scratch"], &[]).unwrap(), 0);
    assert!(rec.image.exists(), "image survives a scratch-only clean");
    let freed = job::clean(&fx.catalog, &ws, &["image"], &[]).unwrap();
    assert_eq!(freed, rec.bytes);
    assert!(!rec.image.exists());
    assert!(
        job::load_job(&job::job_dir(&ws, "testdev", "heavy")).is_err(),
        "job can't be flashed without its image"
    );
}

#[test]
fn interrupted_assembly_reextracts_instead_of_reapplying_steps() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    // Simulate a crash in the middle of assembling the next build: state says
    // assembling, and the working PAC has already been modified.
    let dir = job::job_dir(&ws, "testdev", "heavy");
    std::fs::create_dir_all(dir.join("work")).unwrap();
    let out = job::load_job(&dir).unwrap().image;
    std::fs::rename(&out, dir.join("work").join("firmware.pac")).unwrap();
    std::fs::write(
        dir.join("state.json"),
        r#"{"extracted":true,"assembling":true}"#,
    )
    .unwrap();
    let (rep, sink) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    assert_eq!(
        rec.sha256, fx.expected_sha,
        "a half-assembled image must not be reused"
    );
    assert!(sink
        .0
        .lock()
        .unwrap()
        .iter()
        .any(|e| matches!(e, Event::Stage { stage, .. } if stage == "extract")));
}

#[test]
fn unpacked_official_firmware_in_an_import_folder_skips_the_download() {
    let fx = good_fixture();
    let imp = fx.dir.path().join("import");
    std::fs::create_dir_all(&imp).unwrap();
    std::fs::write(imp.join("firmware.pac"), &fx.src_pac).unwrap();
    // The archive is gone: only the unpacked firmware can satisfy the build.
    for i in 1..=3 {
        let _ = std::fs::remove_file(fx.dir.path().join(format!("fw.7z.{i:03}")));
    }
    let mut o = opts(&fx.dir.path().join("ws"), false);
    o.imports = vec![imp.clone()];
    let (rep, _) = quiet();
    let rec = job::build(&fx.catalog, &o, &rep).unwrap();
    assert_eq!(rec.sha256, fx.expected_sha);

    // A same-sized but different file is caught by the hash check.
    let mut bad = fx.src_pac.clone();
    bad[3000] ^= 0xFF;
    std::fs::write(imp.join("firmware.pac"), &bad).unwrap();
    let mut o = opts(&fx.dir.path().join("ws2"), false);
    o.imports = vec![imp];
    let (rep, _) = quiet();
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    // The file is named, with what to do about it: every try finds it again.
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::HashMismatch, "{err:#}");
    let bad_file = o.imports[0].join("firmware.pac");
    assert!(
        err.to_string().contains(&bad_file.display().to_string()),
        "{err}"
    );
    assert!(hint.unwrap().contains("Delete it and download again"));
}

#[test]
fn the_package_is_downloaded_picked_or_found_in_a_folder() {
    let fx = good_fixture();
    let d = fx.dir.path().to_path_buf();
    // Downloaded (file:// here), then deleted afterwards with the rest.
    let ws = d.join("ws");
    let (rep, _) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, true), &rep).unwrap();
    assert_eq!(rec.sha256, fx.expected_sha);
    assert_eq!(
        rec.reference_sha256.as_deref(),
        Some(fx.expected_sha.as_str())
    );
    assert_eq!(rec.release.as_deref(), Some("Thimsy Test"));
    assert!(!ws.join("cache").join(PACKAGE).exists());

    // A picked file under any name is used in place and never deleted; the
    // catalog's download is never touched.
    let picked = d.join("my download.tar");
    std::fs::rename(&fx.package, &picked).unwrap();
    let mut o = opts(&d.join("ws2"), true);
    o.imports = vec![picked.clone()];
    let (rep, _) = quiet();
    assert_eq!(
        job::build(&fx.catalog, &o, &rep).unwrap().sha256,
        fx.expected_sha
    );
    assert!(picked.exists());
    assert_eq!(
        std::fs::read_dir(d.join("ws2/cache"))
            .unwrap()
            .flatten()
            .filter(|e| e.file_name().to_string_lossy().contains(".tar"))
            .count(),
        0
    );

    // Split into parts in an import folder, under the name Thimsy gives
    // packages (not the catalog's).
    let bytes = std::fs::read(&picked).unwrap();
    let parts_dir = d.join("parts");
    std::fs::create_dir_all(&parts_dir).unwrap();
    for (i, c) in bytes.chunks(bytes.len() / 3 + 1).enumerate() {
        std::fs::write(
            parts_dir.join(format!("Thimsy-9.9-testdev-heavy.tar.{:03}", i + 1)),
            c,
        )
        .unwrap();
    }
    let mut o = opts(&d.join("ws3"), true);
    o.imports = vec![parts_dir.clone()];
    let (rep, _) = quiet();
    assert_eq!(
        job::build(&fx.catalog, &o, &rep).unwrap().sha256,
        fx.expected_sha
    );
    assert_eq!(
        std::fs::read_dir(&parts_dir).unwrap().count(),
        3,
        "the user's own files stay"
    );
    assert!(
        !d.join("ws3/cache").join(PACKAGE).exists(),
        "not downloaded"
    );

    // A damaged picked file is refused, not silently replaced.
    let mut bad = bytes.clone();
    let mid = bad.len() / 2;
    bad[mid] ^= 0xFF;
    std::fs::write(&picked, &bad).unwrap();
    let mut o = opts(&d.join("ws4"), false);
    o.imports = vec![picked];
    let (rep, _) = quiet();
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::HashMismatch, "{err:#}");
    assert!(hint.unwrap().contains("package file is damaged"));
    assert!(
        !d.join("ws4/cache/fw.7z.001").exists(),
        "nothing downloaded"
    );

    // Published in parts: each is downloaded, and the package only counts
    // as here once all of them are.
    let mut cat = fx.catalog.clone();
    let part = |i: usize| parts_dir.join(format!("Thimsy-9.9-testdev-heavy.tar.{i:03}"));
    let pkg = cat.devices[0].packages.get_mut("heavy").unwrap();
    pkg.urls.clear();
    pkg.parts = (1..=3)
        .map(|i| crate::catalog::PackagePart {
            file: format!("{PACKAGE}.{i:03}"),
            urls: vec![file_url(&part(i))],
        })
        .collect();
    let pkg = pkg.clone();
    let ws = d.join("ws5");
    let cache = crate::fetch::Cache::new(ws.join("cache"), vec![]).unwrap();
    let got = cache.download_package(&pkg, &rep).unwrap();
    assert_eq!(got.len(), 3);
    // What the user picked comes before a folder, that before the cache.
    let mine = d.join("mine.tar");
    std::fs::write(&mine, &bytes).unwrap();
    let folder = [parts_dir.clone()];
    let dev = &cat.devices[0];
    let at = |imports: &[PathBuf], folders: &[PathBuf]| {
        job::locate_package(dev, "heavy", imports, folders, Some(&cache.dir)).unwrap()
    };
    assert_eq!(
        at(&[parts_dir.clone(), mine.clone()], &folder),
        job::PackageAt::Picked(vec![mine.clone()])
    );
    assert_eq!(
        at(&[], &folder),
        job::PackageAt::Folder((1..=3).map(part).collect())
    );
    assert_eq!(at(&[], &[]), job::PackageAt::Cached(got.clone()));
    std::fs::remove_file(cache.dir.join(format!("{PACKAGE}.002.ok"))).unwrap();
    assert_eq!(at(&[], &[]), job::PackageAt::Download);
    // The build fetches the unfinished one only (the others can't be had
    // again), joins them in order and then deletes every one.
    std::fs::remove_file(part(1)).unwrap();
    std::fs::remove_file(part(3)).unwrap();
    let rec = job::build(&cat, &opts(&ws, true), &rep).unwrap();
    assert_eq!(rec.sha256, fx.expected_sha);
    assert!(got.iter().all(|p| !p.exists()), "{got:?}");
}

#[test]
fn tampered_inputs_are_rejected() {
    let fx = good_fixture();
    // Corrupt one archive volume: the download check catches it.
    let part = fx.dir.path().join("fw.7z.002");
    let mut b = std::fs::read(&part).unwrap();
    b[10] ^= 0xFF;
    std::fs::write(&part, &b).unwrap();
    let (rep, _) = quiet();
    let err = job::build(&fx.catalog, &opts(&fx.dir.path().join("ws"), false), &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::HashMismatch, "{err:#}");
}

/// A cached part damaged after its check must not fail every later build:
/// the failed one drops its mark, and the next replaces the file.
#[test]
fn a_download_damaged_after_its_check_is_replaced() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let first = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    // Same size, and still marked as checked. (The archive's signature.)
    let part = ws.join("cache").join("fw.7z.001");
    let mut b = std::fs::read(&part).unwrap();
    b[0] ^= 0xFF;
    std::fs::write(&part, &b).unwrap();
    job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap_err();
    // The build that failed leaves the finished one, ready to install.
    let kept = job::load_job(&job::job_dir(&ws, "testdev", "heavy")).unwrap();
    assert_eq!((&kept.image, &kept.sha256), (&first.image, &first.sha256));
    assert_eq!(
        crate::util::sha256_file(&kept.image, |_, _| {}).unwrap(),
        fx.expected_sha
    );
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    assert_eq!(rec.sha256, fx.expected_sha);
}

/// The drive fills up while the picked firmware is copied into the workspace:
/// told as that. The user's files and what was copied before stay, and with
/// room again the build goes on.
#[cfg(target_os = "linux")]
#[test]
fn a_drive_that_fills_up_during_a_build_is_said_to_be_full() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let imp = fx.dir.path().join("picked");
    std::fs::create_dir_all(&imp).unwrap();
    let parts = ["fw.7z.001", "fw.7z.002", "fw.7z.003"];
    for f in parts {
        std::fs::copy(fx.dir.path().join(f), imp.join(f)).unwrap();
    }
    let cache = ws.join("cache");
    std::fs::create_dir_all(&cache).unwrap();
    let copy = cache.join("fw.7z.002.import");
    std::os::unix::fs::symlink("/dev/full", &copy).unwrap();
    let mut o = opts(&ws, true);
    o.imports = vec![imp.clone()];
    let (rep, _) = quiet();
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(
        crate::error::code_of(&err).0,
        Code::NotEnoughSpace,
        "{err:#}"
    );
    for f in parts {
        let same = std::fs::read(imp.join(f)).unwrap()
            == std::fs::read(fx.dir.path().join(f)).unwrap();
        assert!(same, "{f}");
    }
    assert!(cache.join("fw.7z.001").exists());
    assert!(cache.join("fw.7z.001.ok").exists());
    std::fs::remove_file(&copy).unwrap();
    let rec = job::build(&fx.catalog, &o, &rep).unwrap();
    assert_eq!(rec.sha256, fx.expected_sha);
}

/// The same while a finished build is made ready to install. The unfinished
/// file goes, as the next try needs its room.
#[cfg(target_os = "linux")]
#[test]
fn a_drive_that_fills_up_before_an_install_is_said_to_be_full() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    let dir = job::job_dir(&ws, "testdev", "heavy");
    flash::prepare(&fx.catalog, &dir, flash::Mode::Full, &rep).unwrap();
    std::fs::remove_file(dir.join("flash").join("super.img")).unwrap();
    let part = dir.join("flash").join("super.img.part");
    std::os::unix::fs::symlink("/dev/full", &part).unwrap();
    let err = flash::prepare(&fx.catalog, &dir, flash::Mode::Full, &rep).unwrap_err();
    assert_eq!(
        crate::error::code_of(&err).0,
        Code::NotEnoughSpace,
        "{err:#}"
    );
    assert!(std::fs::symlink_metadata(&part).is_err());
    assert!(rec.image.exists());
    flash::prepare(&fx.catalog, &dir, flash::Mode::Full, &rep).unwrap();
}

/// A workspace moved to another folder or drive keeps its finished build.
#[test]
fn a_finished_build_moves_with_its_workspace() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    let moved = fx.dir.path().join("moved");
    std::fs::rename(&ws, &moved).unwrap();
    let dir = job::job_dir(&moved, "testdev", "heavy");
    let rec = job::load_job(&dir).unwrap();
    assert_eq!(rec.image, dir.join("out").join("testdev-thimsy-heavy.pac"));
    let r = flash::prepare(&fx.catalog, &dir, flash::Mode::Full, &rep).unwrap();
    assert!(r.files > 0);
}

/// What to do about a finished image that isn't the one that was built.
const BUILD_AGAIN: &str = "Build again; report it if it persists.";

/// A finished image cut short (its workspace copied to a drive that was full)
/// or gone is told as that, not as a fault inside the firmware.
#[test]
fn an_image_cut_short_after_the_build_is_told_as_changed() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    let dir = job::job_dir(&ws, "testdev", "heavy");
    let bytes = std::fs::read(&rec.image).unwrap();
    // Within its last partition, its entry table and its header.
    for left in [bytes.len() - 100, 3000, 100, 0] {
        std::fs::write(&rec.image, &bytes[..left]).unwrap();
        let err = flash::prepare(&fx.catalog, &dir, flash::Mode::Full, &rep).unwrap_err();
        let (code, hint) = crate::error::code_of(&err);
        assert_eq!(code, Code::HashMismatch, "{left}: {err:#}");
        // Nothing to delete first: the jobs folder holds the backups of the
        // device's calibration data.
        assert_eq!(hint.as_deref(), Some(BUILD_AGAIN), "{left}: {err:#}");
        let want = format!("changed since it was built ({left} bytes; expected");
        assert!(err.to_string().contains(&want), "{err:#}");
    }
    std::fs::remove_file(&rec.image).unwrap();
    let err = flash::prepare(&fx.catalog, &dir, flash::Mode::Full, &rep).unwrap_err();
    assert!(err.to_string().contains("is missing"), "{err:#}");
    // The whole file again: ready to install.
    std::fs::write(&rec.image, &bytes).unwrap();
    flash::prepare(&fx.catalog, &dir, flash::Mode::Full, &rep).unwrap();

    // Partition checksums that aren't this image's: the same advice.
    let job_json = dir.join("job.json");
    let mut other: serde_json::Value =
        serde_json::from_slice(&std::fs::read(&job_json).unwrap()).unwrap();
    other["entries"][0]["sha256"] = "00".into();
    std::fs::write(&job_json, serde_json::to_vec(&other).unwrap()).unwrap();
    let err = flash::prepare(&fx.catalog, &dir, flash::Mode::Full, &rep).unwrap_err();
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::HashMismatch, "{err:#}");
    assert_eq!(hint.as_deref(), Some(BUILD_AGAIN), "{err:#}");
}

/// Building again is all a changed image needs, and the backups of the
/// device's calibration data beside it stay.
#[test]
fn building_again_replaces_a_short_image_and_keeps_the_backups() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    let dir = job::job_dir(&ws, "testdev", "heavy");
    let backup = dir.join("backup").join("run-1").join("prodnv.img");
    std::fs::create_dir_all(backup.parent().unwrap()).unwrap();
    std::fs::write(&backup, b"calibration").unwrap();
    std::fs::write(&rec.image, b"short").unwrap();
    flash::prepare(&fx.catalog, &dir, flash::Mode::Full, &rep).unwrap_err();

    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    assert_eq!(
        crate::util::sha256_file(&rec.image, |_, _| {}).unwrap(),
        fx.expected_sha
    );
    flash::prepare(&fx.catalog, &dir, flash::Mode::Full, &rep).unwrap();
    assert_eq!(std::fs::read(&backup).unwrap(), b"calibration");
}

/// `dev source` needs no download when the firmware is there already.
#[test]
fn a_prepared_source_is_used_without_downloading() {
    let fx = fixture(None);
    let ws = fx.dir.path().join("ws");
    let out = ws.join("source").join("firmware.pac");
    std::fs::create_dir_all(out.parent().unwrap()).unwrap();
    std::fs::write(&out, &fx.src_pac).unwrap();
    for i in 1..=3 {
        std::fs::remove_file(fx.dir.path().join(format!("fw.7z.{i:03}"))).unwrap();
    }
    let (rep, _) = quiet();
    let got = job::prepare_source(&fx.catalog, "testdev", &ws, &[], &rep).unwrap();
    assert_eq!(got, out);
}

/// What can still fail once the new image is whole (here its record can't
/// be written) leaves the last build as it was, ready to install.
#[test]
fn a_build_that_fails_while_finishing_leaves_the_last_one() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let dir = job::job_dir(&ws, "testdev", "heavy");
    let (rep, _) = quiet();
    let last = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    // Told apart from the image the next build makes.
    std::fs::write(&last.image, b"the last build").unwrap();
    let record = std::fs::read(dir.join("job.json")).unwrap();
    let in_the_way = dir.join("job.json.new");
    std::fs::create_dir_all(in_the_way.join("x")).unwrap();
    job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap_err();
    assert_eq!(std::fs::read(&last.image).unwrap(), b"the last build");
    assert_eq!(std::fs::read(dir.join("job.json")).unwrap(), record);
    // With that out of the way, the next build finishes and replaces it.
    std::fs::remove_dir_all(&in_the_way).unwrap();
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    assert_eq!(
        crate::util::sha256_file(&rec.image, |_, _| {}).unwrap(),
        fx.expected_sha
    );
    assert!(!in_the_way.exists());
}

/// "Delete the downloads" means after a finished build: one that fails keeps
/// them, so the next try needs no network.
#[test]
fn a_failed_build_keeps_the_downloads_it_was_told_to_delete() {
    // Its package names a result the steps don't give: it fails at the end.
    let fx = fixture(None);
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let err = job::build(&fx.catalog, &opts(&ws, true), &rep).unwrap_err();
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::HashMismatch, "{err:#}");
    assert_eq!(hint.as_deref(), Some(BUILD_AGAIN), "{err:#}");
    for f in ["fw.7z.001", "fw.7z.002", "fw.7z.003", PACKAGE] {
        for f in [f.to_string(), format!("{f}.ok")] {
            assert!(ws.join("cache").join(&f).exists(), "{f} was deleted");
        }
    }
}

#[test]
fn not_enough_space_is_reported_before_anything_is_written() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let d = fx.catalog.device("testdev").unwrap();
    let sp = crate::resolve::space(d, "heavy");
    let sc = job::check_space(&fx.catalog, "testdev", "heavy", &ws, &[], false).unwrap();
    assert!(sc.ok);
    assert!(sc.need >= sc.downloads);
    assert_eq!(sc.cached, 0);
    // The plan's figure is the same as `space`'s for an empty workspace.
    let plan = crate::resolve::resolve(&fx.catalog, "testdev", "heavy", &[], Host::Linux).unwrap();
    assert_eq!(plan.disk_bytes, sc.need);
    assert_eq!(plan.download_bytes, sc.downloads);
    let with_delete = job::check_space(&fx.catalog, "testdev", "heavy", &ws, &[], true).unwrap();
    assert!(with_delete.flash_need <= sc.flash_need);
    // Flashing needs the image (not built yet), the unpacked partitions and,
    // when downloads are kept, the downloads still missing; the build needs
    // its peak minus what's cached. Nothing is subtracted twice.
    std::fs::create_dir_all(ws.join("cache")).unwrap();
    std::fs::copy(fx.dir.path().join("fw.7z.001"), ws.join("cache/fw.7z.001")).unwrap();
    for delete in [false, true] {
        let sc = job::check_space(&fx.catalog, "testdev", "heavy", &ws, &[], delete).unwrap();
        assert_eq!(
            sc.cached,
            std::fs::metadata(ws.join("cache/fw.7z.001")).unwrap().len()
        );
        let kept = if delete { 0 } else { sc.downloads - sc.cached };
        assert_eq!(
            sc.flash_need,
            sp.image + sp.flash_extra + kept,
            "delete={delete}"
        );
        assert!(
            sc.need >= sp.image + sp.flash_extra + kept,
            "delete={delete}"
        );
        let fresh = sc.downloads - sc.cached;
        assert_eq!(sc.build_need, fresh + sp.image + (fresh + sp.image) / 20);
        assert!(sc.need >= sc.build_need, "delete={delete}");
        if !delete {
            assert!(sc.need >= sp.image + sp.flash_extra + (sc.downloads - sc.cached));
        }
    }
    // The message for the app.
    let e = job::not_enough_space(&ws, 10_000_000_000, 1_000);
    assert_eq!(crate::error::code_of(&e).0, Code::NotEnoughSpace);
    assert!(e.to_string().contains("10.00 GB"));
}

#[test]
fn picked_files_that_the_build_cant_use_are_refused() {
    let fx = good_fixture();
    let other = fx.dir.path().join("holiday.mp4");
    std::fs::write(&other, b"not firmware").unwrap();
    let mut o = opts(&fx.dir.path().join("ws"), false);
    o.imports = vec![other];
    let (rep, _) = quiet();
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::BadPackage, "{err:#}");
    let msg = err.to_string();
    assert!(
        msg.contains("holiday.mp4 (the file you chose) isn't a Thimsy package"),
        "{msg}"
    );
    assert!(
        !fx.dir.path().join("ws/cache").join(PACKAGE).exists(),
        "the package isn't downloaded instead"
    );
    assert!(
        !fx.dir.path().join("ws/cache/fw.7z.001").exists(),
        "nothing downloaded"
    );
    // Settings overrides can't be applied yet: refused, not ignored.
    let mut o = opts(&fx.dir.path().join("ws"), false);
    o.overrides = vec![("nano.theme".into(), "minima".into())];
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::BadInput, "{err:#}");
}

#[test]
fn flash_plan_backs_up_nv_and_never_writes_protected_partitions() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    let d = fx.catalog.device("testdev").unwrap();
    let p = Pac::open(&rec.image).unwrap();
    let full = flash::spd_plan(d, &p, flash::Mode::Full).unwrap();
    let written: Vec<&str> = full.writes.iter().map(|w| w.partition.as_str()).collect();
    assert_eq!(
        written,
        ["vendor_boot_a", "vendor_boot_b", "boot_a", "super"]
    );
    assert!(full.base.is_empty(), "a full install checks no base");
    assert_eq!(
        full.backups
            .iter()
            .map(|b| b.partition.as_str())
            .collect::<Vec<_>>(),
        ["prodnv"]
    );
    assert_eq!(full.erases, ["userdata", "metadata"]);
    let fdl: Vec<(&str, usize, u64)> = full
        .fdl
        .iter()
        .map(|f| (f.id.as_str(), f.index, f.address))
        .collect();
    assert_eq!(fdl, [("FDL", 0, 0x5500), ("FDL2", 1, 0x9efffe00)]);
    let upd = flash::spd_plan(d, &p, flash::Mode::Update).unwrap();
    assert!(upd.erases.is_empty());
    assert_eq!(upd.writes.len(), 3);
    // An update reads back what it relies on: boot, at its image's size,
    // and checks the device's table has it.
    assert_eq!(upd.base.len(), 1);
    assert_eq!(upd.base[0].partition, "boot_a");
    assert_eq!(upd.base[0].bytes, 8192);
    assert!(upd.checks.contains(&("boot_a".to_string(), 1)));
    // What the plan shows is what's written: a recipe whose list differs
    // from the firmware is refused.
    let mut bad = d.clone();
    bad.flash.as_mut().unwrap().writes_full.pop();
    let err = flash::spd_plan(&bad, &p, flash::Mode::Full).unwrap_err();
    assert!(err.to_string().contains("writes_full"), "{err}");
    let mut bad = d.clone();
    bad.flash.as_mut().unwrap().update_check = vec!["VENDORBOOT".into()];
    let err = flash::spd_plan(&bad, &p, flash::Mode::Update).unwrap_err();
    assert!(err.to_string().contains("which the update writes"), "{err}");
    // The plan lists the same partitions before anything is built.
    let plan = crate::resolve::resolve(&fx.catalog, "testdev", "heavy", &[], Host::Linux).unwrap();
    let names = |w: &[flash::Write]| w.iter().map(|w| w.partition.clone()).collect::<Vec<_>>();
    assert_eq!(plan.partitions_full, names(&full.writes));
    assert_eq!(plan.partitions_update, names(&upd.writes));
    assert_eq!(plan.erases_full, full.erases);

    // Backups read the whole partition (1 MiB), not the PAC image (8 KiB).
    assert_eq!(full.backups[0].bytes, MIB);
    // Everything touched is checked against the device's table.
    assert_eq!(
        full.checks,
        [
            ("prodnv".to_string(), 1),
            ("vendor_boot_a".to_string(), 1),
            ("vendor_boot_b".to_string(), 1),
            ("boot_a".to_string(), 1),
            ("super".to_string(), 12),
            ("userdata".to_string(), pac::REST_OF_DISK),
            ("metadata".to_string(), 1),
        ]
    );
    // Erasing NV is refused too, whatever the case.
    let mut bad = d.clone();
    bad.flash.as_mut().unwrap().erase_full = vec!["userdata".into(), "ProdNV".into()];
    let err = flash::spd_plan(&bad, &p, flash::Mode::Full).unwrap_err();
    assert!(
        err.to_string().contains("erase protected partition ProdNV"),
        "{err}"
    );
    // Listing persist for update doesn't make it writable.
    let mut bad = d.clone();
    bad.flash.as_mut().unwrap().update.push("Persist".into());
    bad.flash.as_mut().unwrap().never_write = vec!["UserData".into()];
    let err = flash::spd_plan(&bad, &p, flash::Mode::Update).unwrap_err();
    assert!(
        err.to_string()
            .contains("write protected partition persist"),
        "{err}"
    );
    // A misspelt never_write name is refused.
    let mut bad = d.clone();
    bad.flash
        .as_mut()
        .unwrap()
        .never_write
        .push("Persits".into());
    let err = flash::spd_plan(&bad, &p, flash::Mode::Full).unwrap_err();
    assert!(err.to_string().contains("Persits"), "{err}");
    // A recipe that forgets to exclude persist is refused.
    let mut bad = d.clone();
    bad.flash.as_mut().unwrap().never_write = vec!["UserData".into()];
    let err = flash::spd_plan(&bad, &p, flash::Mode::Full).unwrap_err();
    assert!(
        err.to_string().contains("protected partition persist"),
        "{err}"
    );
    // An update list naming an unknown entry is refused.
    let mut bad = d.clone();
    bad.flash.as_mut().unwrap().update = vec!["Nope".into()];
    assert!(flash::spd_plan(&bad, &p, flash::Mode::Update).is_err());

    // Hosts: macOS is "none" for this device → unsupported_host, except dry runs.
    let o = flash::FlashOptions {
        job: job::job_dir(&ws, "testdev", "heavy"),
        mode: flash::Mode::Full,
        dry_run: false,
        host: Host::Macos,
    };
    let err = flash::flash(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::UnsupportedHost);
    let o = flash::FlashOptions { dry_run: true, ..o };
    let r = flash::flash(&fx.catalog, &o, &rep).unwrap();
    assert!(r.commands[0].contains("write_part super super.img"));

    // A build made with another catalog version is flagged.
    let mut rec2 = job::load_job(&o.job).unwrap();
    rec2.catalog = "older".into();
    std::fs::write(o.job.join("job.json"), serde_json::to_vec(&rec2).unwrap()).unwrap();
    let (rep, sink) = quiet();
    flash::flash(&fx.catalog, &o, &rep).unwrap();
    assert!(sink.0.lock().unwrap().iter().any(|e| matches!(e,
        Event::Log { level, message } if level == "warn" && message.contains("catalog older"))));
}

#[test]
fn every_partition_touched_must_be_checkable_on_the_device() {
    let dir = tempfile::tempdir().unwrap();
    let mk = |name: &str, table: &[(&str, u64)]| -> Pac {
        let entries = vec![
            E("FDL", "fdl1.bin", pattern(2048, 1)),
            E("FDL2", "fdl2.bin", pattern(4096, 2)),
            E("SPLLoader", "spl.img", pattern(4096, 3)),
            E("Boot", "boot.img", pattern(4096, 4)),
            E(
                "",
                "cfg.xml",
                config_xml_with_table(
                    &[
                        ("FDL", "FDL", None, 0x5500, false),
                        ("FDL2", "NAND_FDL", None, 0x9efffe00, false),
                        ("SPLLoader", "UBOOT_LOADER2", Some("splloader"), 0, false),
                        ("Boot", "CODE2", Some("BOOT_A"), 0, false),
                    ],
                    table,
                ),
            ),
        ];
        let path = dir.path().join(format!("{name}.pac"));
        std::fs::write(&path, build_pac(&entries, "v", "a")).unwrap();
        Pac::open(&path).unwrap()
    };
    let cat = Catalog::bundled().unwrap();
    let mut d = cat.device("anbernic-rg-cube").unwrap().clone();
    let set = |d: &mut crate::catalog::Device, unchecked: &[&str]| {
        let f = d.flash.as_mut().unwrap();
        f.fdl = vec!["FDL".into(), "FDL2".into()];
        f.update.clear();
        f.update_check.clear();
        f.writes_full = vec!["splloader".into(), "boot_a".into()];
        f.erase_full.clear();
        f.never_write.clear();
        f.read_back.clear();
        f.unchecked_partitions = unchecked.iter().map(|s| s.to_string()).collect();
    };
    let p = mk("normal", &[("boot_a", 1), ("userdata", pac::REST_OF_DISK)]);
    // The table names partitions in another case: still checked.
    set(&mut d, &["SPLLOADER"]);
    let plan = flash::spd_plan(&d, &p, flash::Mode::Full).unwrap();
    assert_eq!(plan.checks, [("BOOT_A".to_string(), 1)]);
    assert_eq!(plan.writes.len(), 2);
    // A partition missing from the table is refused unless the recipe
    // names it as unchecked.
    set(&mut d, &[]);
    let err = flash::spd_plan(&d, &p, flash::Mode::Full).unwrap_err();
    assert!(
        err.to_string()
            .contains("splloader isn't in the PAC's partition table"),
        "{err}"
    );
    // The list only names partitions outside the table, written by the PAC.
    set(&mut d, &["splloader", "boot_a"]);
    let err = flash::spd_plan(&d, &p, flash::Mode::Full).unwrap_err();
    assert!(
        err.to_string()
            .contains("boot_a, which is in the PAC's partition table"),
        "{err}"
    );
    set(&mut d, &["splloader", "splloader_bak"]);
    let err = flash::spd_plan(&d, &p, flash::Mode::Full).unwrap_err();
    assert!(
        err.to_string()
            .contains("splloader_bak, which isn't a partition"),
        "{err}"
    );
    // Nothing left to check: refused, never an empty check that "matches".
    let p = mk("other", &[("other", 1), ("userdata", pac::REST_OF_DISK)]);
    set(&mut d, &["splloader", "boot_a"]);
    let err = flash::spd_plan(&d, &p, flash::Mode::Full).unwrap_err();
    assert!(
        err.to_string().contains("nothing this flash touches"),
        "{err}"
    );
}

#[test]
fn an_unpacked_firmware_isnt_downloaded_again() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    // An earlier run unpacked the official firmware, then stopped.
    let dir = job::job_dir(&ws, "testdev", "heavy");
    std::fs::create_dir_all(dir.join("work")).unwrap();
    std::fs::write(dir.join("work").join("firmware.pac"), &fx.src_pac).unwrap();
    std::fs::write(
        dir.join("state.json"),
        r#"{"extracted":true,"assembling":false}"#,
    )
    .unwrap();
    // Its download is gone (deleted to save space): fetching it would fail.
    for i in 1..=3 {
        std::fs::remove_file(fx.dir.path().join(format!("fw.7z.{i:03}"))).unwrap();
    }
    let (rep, sink) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    assert_eq!(rec.sha256, fx.expected_sha);
    assert!(sink.0.lock().unwrap().iter().any(
        |e| matches!(e, Event::Log { message, .. } if message == "Firmware already unpacked")
    ));
}

/// The app crashes, and the player starts it again and builds: the first
/// run has let go of the workspace, and what it finished is used.
#[test]
fn a_build_whose_app_is_gone_stops_and_the_next_one_goes_on() {
    use crate::tools::test::PARENT_GONE;

    /// The app is gone at the first event that says this.
    struct AppGoneAt(&'static str);
    impl crate::events::Sink for AppGoneAt {
        fn emit(&self, event: &Event) {
            let said = match event {
                Event::Stage { stage, .. } => stage,
                Event::Progress { label, .. } => label,
                Event::Log { message, .. } => message,
                _ => return,
            };
            if said.starts_with(self.0) {
                PARENT_GONE.with(|g| g.set(true));
            }
        }
    }

    let fx = good_fixture();
    let downloaded = "fw.7z.003 already downloaded";
    let unpacked = "Firmware already unpacked";
    // Where the app goes, and what the next run then finds of the firmware.
    for (at, found) in [
        ("Importing Thimsy-test", None),
        ("extract", Some(downloaded)),
        // Unpacking is not cut short.
        ("Unpacking firmware.pac", Some(unpacked)),
        ("assemble", Some(unpacked)),
        // Half built: unpacked again.
        ("Step 3/", Some(downloaded)),
    ] {
        let ws = fx.dir.path().join(format!("ws {}", at.replace('/', "")));
        let gone = Reporter::new(Arc::new(AppGoneAt(at)));
        let r = job::build(&fx.catalog, &opts(&ws, false), &gone);
        PARENT_GONE.with(|g| g.set(false));
        let code = crate::error::code_of(&r.unwrap_err()).0;
        assert_eq!(code, Code::Cancelled, "{at}");
        drop(job::lock_workspace(&ws).unwrap());
        let (rep, sink) = quiet();
        let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
        assert_eq!(rec.sha256, fx.expected_sha, "{at}");
        let mut said = Vec::new();
        for event in sink.0.lock().unwrap().iter() {
            match event {
                Event::Progress { label, .. } => said.push(label.clone()),
                Event::Log { message, .. } => said.push(message.clone()),
                _ => {}
            }
        }
        for text in [downloaded, unpacked] {
            let is_said = said.iter().any(|s| s == text);
            assert_eq!(is_said, found == Some(text), "{at}: {text}");
        }
        // The package is there every time.
        let again = format!("Importing {PACKAGE}");
        assert!(!said.contains(&again), "{at}");
    }

    // Getting a finished build ready is the same.
    let job_dir = job::job_dir(&fx.dir.path().join("ws extract"), "testdev", "heavy");
    let gone = Reporter::new(Arc::new(AppGoneAt("prepare")));
    let r = flash::prepare(&fx.catalog, &job_dir, flash::Mode::Full, &gone);
    PARENT_GONE.with(|g| g.set(false));
    let code = crate::error::code_of(&r.unwrap_err()).0;
    assert_eq!(code, Code::Cancelled);
    let (rep, _) = quiet();
    flash::prepare(&fx.catalog, &job_dir, flash::Mode::Full, &rep).unwrap();
}

/// What an earlier run left unpacked is another firmware (a newer catalog
/// names a new one) or damaged: unpacked again, not built from.
#[test]
fn an_unpacked_firmware_that_isnt_the_catalogs_is_unpacked_again() {
    let fx = good_fixture();
    let mut damaged = fx.src_pac.clone();
    let mid = damaged.len() / 2;
    damaged[mid] ^= 0xFF;
    let cut_short = fx.src_pac[..mid].to_vec();
    for (i, left) in [damaged, cut_short].into_iter().enumerate() {
        let ws = fx.dir.path().join(format!("ws{i}"));
        let dir = job::job_dir(&ws, "testdev", "heavy");
        std::fs::create_dir_all(dir.join("work")).unwrap();
        std::fs::write(dir.join("work").join("firmware.pac"), &left).unwrap();
        std::fs::write(
            dir.join("state.json"),
            r#"{"extracted":true,"assembling":false}"#,
        )
        .unwrap();
        let (rep, _) = quiet();
        let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
        assert_eq!(rec.sha256, fx.expected_sha);
    }
}

#[test]
fn unavailable_profile_is_refused() {
    let fx = good_fixture();
    let (rep, _) = quiet();
    let mut o = opts(&fx.dir.path().join("ws"), false);
    o.profile = "light".into();
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::ProfileUnavailable);
}

/// Flashes the fixture through the fake spd_dump (installer/tests/fake-tools).
#[cfg(unix)]
#[test]
fn flash_checks_the_image_the_device_and_the_backups() {
    use crate::tools;
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    let job_dir = job::job_dir(&ws, "testdev", "heavy");
    let flash_dir = job_dir.join("flash");
    let backup_dir = job_dir.join("backup");
    let fake = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tests/fake-tools");
    tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = Some(fake));
    let log = fx.dir.path().join("spd.log");
    let fake_env = |extra: Option<(&str, String)>| {
        let _ = std::fs::remove_file(&log);
        let mut env = vec![
            ("FAKE_SPD_LOG".to_string(), log.display().to_string()),
            ("FAKE_SPD_HASH".to_string(), "1".to_string()),
        ];
        env.extend(extra.map(|(k, v)| (k.to_string(), v)));
        tools::test::ENV.with(|e| *e.borrow_mut() = env);
    };
    let o = flash::FlashOptions {
        job: job_dir.clone(),
        mode: flash::Mode::Full,
        dry_run: false,
        host: Host::Linux,
    };
    let p = Pac::open(&rec.image).unwrap();
    let super_sha = sha256_hex(&p.read_entry(p.find("Super").unwrap()).unwrap());

    // Files left by a flash of an older image, the same size as this one's:
    // thrown away, not flashed.
    std::fs::create_dir_all(&flash_dir).unwrap();
    std::fs::write(flash_dir.join(".image-sha256"), "0".repeat(64)).unwrap();
    std::fs::write(flash_dir.join("super.img"), vec![0xAA; 12 << 20]).unwrap();
    fake_env(None);
    let (rep, sink) = quiet();
    let r = flash::flash(&fx.catalog, &o, &rep).unwrap();
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(
        text.contains(&format!("sha256 super {super_sha}")),
        "super must come from this image:\n{text}"
    );
    // The device's table is read into this run's backup folder.
    assert!(text.contains("partition_list ../backup/run-"), "{text}");
    assert!(text.contains("erase_part metadata"));
    assert!(!flash_dir.exists(), "scratch removed after a good flash");
    // Read straight into a folder of its own in the job's backup folder.
    let first_run = r.backup.clone().unwrap();
    assert_eq!(first_run.parent(), Some(backup_dir.as_path()));
    assert!(first_run
        .file_name()
        .unwrap()
        .to_string_lossy()
        .starts_with("run-"));
    // The backup is the whole partition: what the fixture's ProdNV holds,
    // zeros past it.
    let mut prodnv = pattern(8192, 3);
    prodnv.resize(MIB as usize, 0);
    assert!(std::fs::read(first_run.join("prodnv.img")).unwrap() == prodnv);
    // Its checksum is kept with it.
    assert_eq!(
        std::fs::read_to_string(first_run.join("SHA256SUMS")).unwrap(),
        format!(
            "{}  prodnv.img\n",
            sha256_hex(&std::fs::read(first_run.join("prodnv.img")).unwrap())
        )
    );
    let runs = |dir: &Path| -> Vec<PathBuf> {
        let mut v: Vec<PathBuf> = std::fs::read_dir(dir)
            .unwrap()
            .flatten()
            .map(|e| e.path())
            .collect();
        v.sort();
        v
    };
    assert!(sink.0.lock().unwrap().iter().any(|e| matches!(e,
        Event::Log { message, .. } if message.contains("partition table matches"))));
    // The backup's progress has its own label, on the same bar as the writes.
    let progress = |sink: &crate::events::MemorySink, label: &str| -> Vec<(u64, u64)> {
        sink.0
            .lock()
            .unwrap()
            .iter()
            .filter_map(|e| match e {
                Event::Progress {
                    label: l,
                    done,
                    total,
                    ..
                } if l == label => Some((*done, *total)),
                _ => None,
            })
            .collect()
    };
    let backing_up = progress(&sink, "Backing up prodnv");
    let wrote = progress(&sink, "Wrote super");
    assert!(
        !backing_up.is_empty() && !wrote.is_empty(),
        "{backing_up:?} {wrote:?}"
    );
    assert!(backing_up
        .iter()
        .all(|(d, t)| d < t && Some(t) == wrote.last().map(|w| &w.1)));
    assert!(!text.contains("blk_size"), "full speed reads: {text}");

    // Another device (or stock layout): super is a different size. Nothing
    // is confirmed, so nothing is written or erased.
    let parts = fx.dir.path().join("other-device.xml");
    let mut table = String::from("<Partitions>\n");
    for (i, (name, mib)) in TABLE.iter().enumerate() {
        let mib = if *name == "super" { 10 } else { *mib };
        let size = if i + 1 == TABLE.len() {
            "0xffffffff".to_string()
        } else {
            mib.to_string()
        };
        table.push_str(&format!("    <Partition id=\"{name}\" size=\"{size}\"/>\n"));
    }
    table.push_str("</Partitions>\n");
    std::fs::write(&parts, table).unwrap();
    fake_env(Some(("FAKE_SPD_PARTS", parts.display().to_string())));
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::WrongDevice, "{err:#}");
    assert!(
        err.to_string().contains("super is 10 MiB on the device"),
        "{err}"
    );
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(
        !text.contains("write_part") && !text.contains("erase_part"),
        "{text}"
    );
    // Its backup is kept, next to (not over) the first one.
    let kept = runs(&backup_dir);
    assert_eq!(kept.len(), 2, "both backups kept: {kept:?}");
    for run in &kept {
        assert_eq!(
            std::fs::metadata(run.join("prodnv.img")).unwrap().len(),
            MIB
        );
    }

    // spd_dump says the device's table is unusable (sizes in the wrong
    // unit): refused like a different device.
    let bad_table = fx.dir.path().join("error-table.xml");
    std::fs::write(&bad_table, "<Partitions>\n    <Partition id=\"prodnv\" size=\"1\"/>\n<error>Wrong unit size, do not use this table!</error>\n</Partitions>\n").unwrap();
    fake_env(Some(("FAKE_SPD_PARTS", bad_table.display().to_string())));
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::WrongDevice, "{err:#}");
    assert!(err.to_string().contains("Wrong unit size"), "{err}");
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(
        !text.contains("write_part") && !text.contains("erase_part"),
        "{text}"
    );

    // A backup read short: nothing is confirmed, and it's tried once more
    // reading 4 KB at a time (the device restarted in download mode). It
    // stays short: each run's file is kept, marked incomplete.
    // The device is still in download mode's loader after the first run:
    // the second waits until it's gone and back. (The first two looks at
    // USB, before the run and before its first answer, count the devices.)
    let cube = (0x1782u16, 0x4d00u16, None::<String>);
    let restarts = || {
        crate::detect::test::SCANS.with(|s| {
            *s.borrow_mut() = [vec![cube.clone()], vec![cube.clone()], vec![]].into();
        });
        crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = Some(vec![cube.clone()]));
    };
    let restarted = || {
        assert!(crate::detect::test::SCANS.with(|s| s.borrow().is_empty()));
        crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = None);
    };
    restarts();
    fake_env(Some(("FAKE_SPD_SHORT_READ", "prodnv".to_string())));
    let before = runs(&backup_dir);
    let (rep, sink) = quiet();
    let err = flash::flash(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::ToolFailed, "{err:#}");
    assert!(
        format!("{err:#}").contains("backup of prodnv is incomplete"),
        "{err:#}"
    );
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(
        !text.contains("write_part") && !text.contains("erase_part"),
        "{text}"
    );
    assert_eq!(text.matches("blk_size 0x1000").count(), 1, "{text}");
    let prompts = sink
        .0
        .lock()
        .unwrap()
        .iter()
        .filter(|e| matches!(e, Event::Prompt { id, .. } if id == "enter_download_mode"))
        .count();
    assert_eq!(prompts, 2);
    restarted();
    let new: Vec<PathBuf> = runs(&backup_dir)
        .into_iter()
        .filter(|r| !before.contains(r))
        .collect();
    assert_eq!(new.len(), 2, "{new:?}");
    for run in &new {
        assert_eq!(
            std::fs::metadata(run.join("prodnv.img.incomplete"))
                .unwrap()
                .len(),
            MIB / 2
        );
        assert!(!run.join("prodnv.img").exists());
    }
    for run in &before {
        assert_eq!(
            std::fs::metadata(run.join("prodnv.img")).unwrap().len(),
            MIB
        );
    }

    // FDL2 refuses the larger reads it offered: the run stops at the first
    // backup (nothing written), and the second run, 4 KB at a time, installs.
    restarts();
    fake_env(Some(("FAKE_SPD_BIG_READ_FAIL", "prodnv".to_string())));
    let before = runs(&backup_dir);
    let (rep, sink) = quiet();
    let r = flash::flash(&fx.catalog, &o, &rep).unwrap();
    restarted();
    let text = std::fs::read_to_string(&log).unwrap();
    let (first, second) = text.split_once("blk_size 0x1000").expect(&text);
    assert!(first.contains("read_part prodnv") && first.contains("refused"));
    assert!(
        !first.contains("write_part") && !first.contains("erase_part"),
        "{first}"
    );
    assert!(
        second.contains(&format!("sha256 super {super_sha}")),
        "{second}"
    );
    let ev = sink.0.lock().unwrap();
    assert!(ev.iter().any(|e| matches!(e,
        Event::Stage { stage, title } if stage == "wait_device" && title.ends_with("again"))));
    assert!(ev.iter().any(|e| matches!(e,
        Event::Log { level, message } if level == "warn" && message.contains("4 KB at a time"))));
    drop(ev);
    let new: Vec<PathBuf> = runs(&backup_dir)
        .into_iter()
        .filter(|r| !before.contains(r))
        .collect();
    assert_eq!(new.len(), 2, "{new:?}");
    // The installed run's backup is complete; the stopped one's is kept,
    // marked incomplete.
    let done = r.backup.unwrap();
    assert_eq!(
        std::fs::metadata(done.join("prodnv.img")).unwrap().len(),
        MIB
    );
    let stopped = new.iter().find(|r| **r != done).unwrap();
    assert!(stopped.join("prodnv.img.incomplete").exists());

    // The device stops answering halfway through a write: spd_dump says so
    // and carries on (exit 0), but the flash stops there and fails.
    fake_env(Some(("FAKE_SPD_SHORT_WRITE", "vendor_boot_b".to_string())));
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::ToolFailed, "{err:#}");
    assert!(
        format!("{err:#}").contains("unexpected response"),
        "{err:#}"
    );
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(
        text.contains("write_part vendor_boot_b vendor_boot_b.img short"),
        "{text}"
    );
    assert!(
        !text.contains("write_part super") && !text.contains("erase_part"),
        "nothing after the broken write:\n{text}"
    );

    // An spd_dump that writes without asking (old or forked): stopped at
    // its first write, and an error even though it would exit 0.
    fake_env(Some(("FAKE_SPD_NO_PROMPT", "1".to_string())));
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::ToolFailed, "{err:#}");
    assert!(
        format!("{err:#}").contains("without asking first"),
        "{err:#}"
    );
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(text.matches("write_part").count() <= 1, "{text}");
    assert!(!text.contains("erase_part"), "{text}");

    // A job that wasn't checked against its package's reference (made by
    // an earlier engine, or edited): refused before the device is touched.
    let job_json = job_dir.join("job.json");
    let good = std::fs::read(&job_json).unwrap();
    let mut old: serde_json::Value = serde_json::from_slice(&good).unwrap();
    old.as_object_mut().unwrap().remove("reference_sha256");
    std::fs::write(&job_json, serde_json::to_vec(&old).unwrap()).unwrap();
    fake_env(None);
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::HashMismatch, "{err:#}");
    assert!(
        err.to_string()
            .contains("isn't the heavy image its package names"),
        "{err}"
    );
    assert!(!log.exists(), "spd_dump never ran");
    std::fs::write(&job_json, &good).unwrap();

    // Backups an earlier engine left unmoved in the scratch folder survive
    // a scratch clean (moved to the backup folder), and a backup clean is
    // the only thing that removes backups.
    let legacy = flash_dir.join("backup");
    std::fs::create_dir_all(&legacy).unwrap();
    std::fs::write(legacy.join("prodnv.img"), vec![7u8; 4096]).unwrap();
    let items = job::cleanable(&fx.catalog, &ws);
    assert!(items
        .iter()
        .any(|i| i.kind == "backup" && i.path == legacy && i.bytes == 4096));
    assert!(items
        .iter()
        .any(|i| i.kind == "scratch" && i.path == flash_dir));
    let backups_before = runs(&backup_dir).len();
    job::clean(&fx.catalog, &ws, &["scratch"], &[]).unwrap();
    assert!(!flash_dir.exists());
    let after = runs(&backup_dir);
    assert_eq!(after.len(), backups_before + 1);
    let recovered = after
        .iter()
        .find(|r| r.to_string_lossy().ends_with("-recovered"))
        .unwrap();
    assert_eq!(
        std::fs::read(recovered.join("prodnv.img")).unwrap(),
        vec![7u8; 4096]
    );
    // Each run is its own item, with what its device.json says.
    let items = job::cleanable(&fx.catalog, &ws);
    assert!(items
        .iter()
        .any(|i| i.kind == "backup" && i.path == *recovered));
    assert!(items.iter().any(|i| i.kind == "backup"
        && i.path == first_run
        && i.info.as_ref().is_some_and(|v| v["device"] == "testdev")));

    // Publishing a new image clears the old unpacked partitions, but not
    // a backup left among them.
    std::fs::create_dir_all(&legacy).unwrap();
    std::fs::write(flash_dir.join("super.img"), b"old").unwrap();
    std::fs::write(legacy.join("miscdata.img"), b"nv").unwrap();
    let (rep, _) = quiet();
    job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    assert!(!flash_dir.exists(), "build must remove <job>/flash");
    assert!(runs(&backup_dir)
        .iter()
        .any(|r| std::fs::read(r.join("miscdata.img")).is_ok_and(|b| b == b"nv")));

    // The image changed after the build (same size): refused before the
    // device is touched.
    let mut bytes = std::fs::read(&rec.image).unwrap();
    let mid = bytes.len() / 2;
    bytes[mid] ^= 0xFF;
    std::fs::write(&rec.image, &bytes).unwrap();
    fake_env(None);
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::HashMismatch, "{err:#}");
    assert!(!log.exists(), "spd_dump never ran");
    tools::test::ENV.with(|e| e.borrow_mut().clear());
    tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = None);
}

/// Update mode's base check, a device that never shows up, a damaged
/// unpacked partition, and the workspace lock, through the fake spd_dump.
#[cfg(unix)]
#[test]
fn flash_checks_the_base_the_connection_and_each_partition() {
    use crate::tools;
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    let job_dir = job::job_dir(&ws, "testdev", "heavy");
    let fake = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tests/fake-tools");
    tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = Some(fake));
    crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = Some(vec![]));
    let log = fx.dir.path().join("spd.log");
    let fake_env = |extra: &[(&str, &str)]| {
        let _ = std::fs::remove_file(&log);
        let mut env = vec![
            ("FAKE_SPD_LOG".to_string(), log.display().to_string()),
            ("FAKE_SPD_HASH".to_string(), "1".to_string()),
        ];
        env.extend(extra.iter().map(|(k, v)| (k.to_string(), v.to_string())));
        tools::test::ENV.with(|e| *e.borrow_mut() = env);
    };
    let o = |mode| flash::FlashOptions {
        job: job_dir.clone(),
        mode,
        dry_run: false,
        host: Host::Linux,
    };
    let p = Pac::open(&rec.image).unwrap();
    let entry_sha = |id: &str| sha256_hex(&p.read_entry(p.find(id).unwrap()).unwrap());
    let written = |text: &str| text.contains("write_part") || text.contains("erase_part");

    // An update on a device running the matching base: boot_a is read back
    // at its image's size and compared, then the update is written.
    fake_env(&[]);
    let (rep, sink) = quiet();
    let r = flash::flash(&fx.catalog, &o(flash::Mode::Update), &rep).unwrap();
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(
        text.contains("read_part boot_a 0x2000 ../backup/run-"),
        "{text}"
    );
    assert!(text.contains("write_part super") && !text.contains("write_part boot_a"));
    assert!(sink.0.lock().unwrap().iter().any(|e| matches!(e,
        Event::Log { message, .. } if message.contains("runs the base this update needs"))));
    // The backup and the base check each show under their own label.
    for label in ["Backing up prodnv", "Reading boot_a"] {
        assert!(
            sink.0.lock().unwrap().iter().any(|e| matches!(e,
                Event::Progress { label: l, stage, .. } if l == label && stage == "flash")),
            "{label}"
        );
    }
    // What was read for the check isn't kept with the backups; the run says
    // which device and table it came from.
    let run = r.backup.unwrap();
    assert!(!run.join("check-boot_a.img").exists());
    let info: serde_json::Value =
        serde_json::from_slice(&std::fs::read(run.join("device.json")).unwrap()).unwrap();
    assert_eq!(info["device"], "testdev");
    assert_eq!(info["mode"], "update");
    let table = std::fs::read(run.join("device-partitions.xml")).unwrap();
    assert_eq!(info["partition_table_sha256"], sha256_hex(&table));

    // Another base: refused before the first write, nothing written.
    fake_env(&[("FAKE_SPD_UPDATE_MISMATCH", "boot_a")]);
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o(flash::Mode::Update), &rep).unwrap_err();
    assert_eq!(
        crate::error::code_of(&err).0,
        Code::FullInstallNeeded,
        "{err:#}"
    );
    assert!(err.to_string().contains("boot_a"), "{err}");
    assert!(!format!("{err:#}").contains("stopped partway"), "{err:#}");
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(!written(&text), "{text}");

    // The device never answers in download mode: device_not_found, and no
    // "flashing stopped" wording (nothing was written).
    let usb_rule = |there| crate::drivers::test::RULE.with(|r| r.set(there));
    usb_rule(Some(true));
    fake_env(&[("FAKE_SPD_NO_DEVICE", "1")]);
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o(flash::Mode::Full), &rep).unwrap_err();
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::DeviceNotFound, "{err:#}");
    assert!(hint.unwrap().contains("Repeat the download-mode steps"));
    assert!(!format!("{err:#}").contains("stopped partway"), "{err:#}");
    // The same on Linux without a USB rule: what the driver step found
    // reaches the hint, beside the steps.
    usb_rule(Some(false));
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o(flash::Mode::Full), &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::DeviceNotFound);
    let shown = crate::error::shown_hint(&err).unwrap();
    assert!(shown.contains("Set up USB access"), "{shown}");
    assert!(shown.contains("Repeat the download-mode steps"), "{shown}");
    usb_rule(None);
    // On Linux, with the device connected but not openable: USB access.
    crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = Some(vec![(0x1782, 0x4d00, None)]));
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o(flash::Mode::Full), &rep).unwrap_err();
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::DeviceNotFound, "{err:#}");
    assert!(hint.unwrap().contains("USB connection"), "{err:#}");
    crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = Some(vec![]));
    // Two devices in download mode: refused before spd_dump even starts.
    let cube = (0x1782u16, 0x4d00u16, None::<String>);
    let two = vec![cube.clone(), cube.clone()];
    crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = Some(two));
    fake_env(&[]);
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o(flash::Mode::Full), &rep).unwrap_err();
    let more_than_one = Code::MoreThanOneDevice;
    assert_eq!(crate::error::code_of(&err).0, more_than_one, "{err:#}");
    assert!(!log.exists(), "spd_dump never ran");
    // The second one joins while the first is waited for: refused before
    // the first write.
    crate::detect::test::SCANS.with(|s| s.borrow_mut().push_back(vec![cube]));
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o(flash::Mode::Full), &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, more_than_one, "{err:#}");
    assert!(!format!("{err:#}").contains("stopped partway"), "{err:#}");
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(text.contains("read_part prodnv"), "{text}");
    assert!(!written(&text), "{text}");
    crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = Some(vec![]));
    // A write that breaks off after the first confirmed one: says so.
    fake_env(&[("FAKE_SPD_SHORT_WRITE", "vendor_boot_b")]);
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o(flash::Mode::Full), &rep).unwrap_err();
    assert!(
        format!("{err:#}").contains("stopped partway: the device may not start"),
        "{err:#}"
    );

    // An unpacked partition changed after unpacking (same size, the stamp
    // still says this image): unpacked again before it's written.
    let flash_dir = job_dir.join("flash");
    let sup = flash_dir.join("super.img");
    let mut bytes = std::fs::read(&sup).unwrap();
    bytes[1000] ^= 0xFF;
    std::fs::write(&sup, &bytes).unwrap();
    fake_env(&[]);
    let (rep, sink) = quiet();
    flash::flash(&fx.catalog, &o(flash::Mode::Full), &rep).unwrap();
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(
        text.contains(&format!("sha256 super {}", entry_sha("Super"))),
        "{text}"
    );
    // Each partition gets its own entry's image.
    for (partition, id) in [
        ("vendor_boot_a", "VENDORBOOT"),
        ("vendor_boot_b", "VENDORBOOT_B"),
        ("boot_a", "BOOT"),
    ] {
        let want = format!("sha256 {partition} {}", entry_sha(id));
        assert!(text.contains(&want), "{want}:\n{text}");
    }
    assert!(sink.0.lock().unwrap().iter().any(|e| matches!(e,
        Event::Log { level, message } if level == "warn" && message.contains("super.img doesn't match"))));
    // job.json records every data entry's checksum.
    let rec = job::load_job(&job_dir).unwrap();
    let sup_entry = rec.entries.iter().find(|e| e.id == "Super").unwrap();
    assert_eq!(sup_entry.sha256, entry_sha("Super"));

    // An unpacked partition changed after its check, while the device was
    // awaited: refused before the first write.
    fake_env(&[("FAKE_SPD_SWAP", "super.img")]);
    let (rep, _) = quiet();
    let err = flash::flash(&fx.catalog, &o(flash::Mode::Full), &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::HashMismatch, "{err:#}");
    assert!(err.to_string().contains("super.img changed"), "{err:#}");
    let text = std::fs::read_to_string(&log).unwrap();
    assert!(text.contains("read_part prodnv"), "{text}");
    assert!(!written(&text), "{text}");

    // Another run holds the workspace: flash, build and clean are refused.
    let lock = job::lock_workspace(&ws).unwrap();
    fake_env(&[]);
    let (rep, _) = quiet();
    let busy = |e: anyhow::Error| crate::error::code_of(&e).0 == Code::Busy;
    assert!(busy(
        flash::flash(&fx.catalog, &o(flash::Mode::Full), &rep).unwrap_err()
    ));
    assert!(!log.exists(), "spd_dump never ran");
    assert!(busy(
        job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap_err()
    ));
    assert!(busy(
        job::clean(&fx.catalog, &ws, &["scratch"], &[]).unwrap_err()
    ));
    // A dry run changes nothing and doesn't need the lock.
    let dry = flash::FlashOptions {
        dry_run: true,
        ..o(flash::Mode::Full)
    };
    flash::flash(&fx.catalog, &dry, &rep).unwrap();
    drop(lock);
    job::clean(&fx.catalog, &ws, &["scratch"], &[]).unwrap();
    tools::test::ENV.with(|e| e.borrow_mut().clear());
    tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = None);
    crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = None);
}

/// The computer is held awake while spd_dump runs and at no other time,
/// however the run ends.
#[cfg(unix)]
#[test]
fn the_computer_stays_awake_only_while_spd_dump_runs() {
    use crate::awake::test::{asked, held, Span, REFUSES};
    use crate::events::Sink;
    use crate::tools;

    /// Passes events on; the app is gone once the device has answered.
    struct AppGoes(Arc<dyn Sink>);
    impl Sink for AppGoes {
        fn emit(&self, event: &Event) {
            self.0.emit(event);
            if matches!(event, Event::Stage { stage, .. } if stage == "flash") {
                tools::test::PARENT_GONE.with(|g| g.set(true));
            }
        }
    }

    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let before = asked();
    job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    assert_eq!(asked(), before, "a build may be interrupted");
    let job_dir = job::job_dir(&ws, "testdev", "heavy");
    let fake = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tests/fake-tools");
    tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = Some(fake));
    crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = Some(vec![]));
    let log = fx.dir.path().join("spd.log");
    // One install: how it ended, and how often the computer was asked.
    let install = |rep: &Reporter, fault: &[(&str, &str)], dry_run: bool| {
        let mut env = vec![("FAKE_SPD_LOG".to_string(), log.display().to_string())];
        env.extend(fault.iter().map(|(k, v)| (k.to_string(), v.to_string())));
        tools::test::ENV.with(|e| *e.borrow_mut() = env);
        let o = flash::FlashOptions {
            job: job_dir.clone(),
            mode: flash::Mode::Full,
            dry_run,
            host: Host::Linux,
        };
        let before = asked();
        let r = flash::flash(&fx.catalog, &o, rep);
        assert!(!held(), "still held: {fault:?}");
        (r, asked() - before)
    };

    // Done: while spd_dump installs and reads back, not while the image is
    // checked or the player reads how to connect the device, nor once
    // spd_dump has ended and the app says that the device restarts.
    let (rep, span) = Span::reporter();
    let (r, times) = install(&rep, &[], false);
    r.unwrap();
    assert_eq!(times, 1);
    for name in ["Checking the image", "enter_download_mode", "reboot"] {
        assert_eq!(span.at(name), Some(false), "{name}");
    }
    for name in ["flash", "Wrote super", "verify"] {
        assert_eq!(span.at(name), Some(true), "{name}");
    }

    // The device never shows up.
    let (rep, _) = Span::reporter();
    let (r, times) = install(&rep, &[("FAKE_SPD_NO_DEVICE", "1")], false);
    let code = crate::error::code_of(&r.unwrap_err()).0;
    assert_eq!((code, times), (Code::DeviceNotFound, 1));

    // It breaks off in the middle of a write.
    let (rep, span) = Span::reporter();
    let (r, times) = install(&rep, &[("FAKE_SPD_SHORT_WRITE", "vendor_boot_b")], false);
    let err = format!("{:#}", r.unwrap_err());
    assert!(err.contains("stopped partway"), "{err}");
    assert_eq!((span.at("flash"), times), (Some(true), 1));

    // Stopped: the app went away before the first write.
    let (rep, span) = Span::reporter();
    let rep = rep.wrapped(|sink| Arc::new(AppGoes(sink)));
    let (r, times) = install(&rep, &[], false);
    tools::test::PARENT_GONE.with(|g| g.set(false));
    let code = crate::error::code_of(&r.unwrap_err()).0;
    assert_eq!((code, times), (Code::Cancelled, 1));
    assert_eq!(span.at("flash"), Some(true));

    // A dry run writes nothing.
    let (rep, _) = Span::reporter();
    let (r, times) = install(&rep, &[], true);
    r.unwrap();
    assert_eq!(times, 0);

    // A computer that can't be asked is no reason not to install.
    REFUSES.with(|r| r.set(true));
    let (rep, span) = Span::reporter();
    let (r, times) = install(&rep, &[], false);
    assert_eq!(r.unwrap().restarted, Some(true));
    assert_eq!((span.at("flash"), times), (Some(false), 1));
    REFUSES.with(|r| r.set(false));

    tools::test::ENV.with(|e| e.borrow_mut().clear());
    tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = None);
    crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = None);
}

/// What was written is read back before the device restarts: right, wrong
/// once, wrong twice, and when it can't be read or the restart fails.
#[cfg(unix)]
#[test]
fn boot_partitions_are_read_back_before_the_restart() {
    use crate::tools;
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    let job_dir = job::job_dir(&ws, "testdev", "heavy");
    let fake = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tests/fake-tools");
    tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = Some(fake));
    crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = Some(vec![]));
    let log = fx.dir.path().join("spd.log");
    // One install: how it ended, spd_dump's log and the engine's events.
    let install = |mode, fault: &[(&str, &str)]| {
        let _ = std::fs::remove_file(&log);
        let mut env = vec![("FAKE_SPD_LOG".to_string(), log.display().to_string())];
        env.extend(fault.iter().map(|(k, v)| (k.to_string(), v.to_string())));
        tools::test::ENV.with(|e| *e.borrow_mut() = env);
        let o = flash::FlashOptions {
            job: job_dir.clone(),
            mode,
            dry_run: false,
            host: Host::Linux,
        };
        let (rep, sink) = quiet();
        let r = flash::flash(&fx.catalog, &o, &rep);
        // Nothing read to be compared stays with the backups.
        for run in std::fs::read_dir(job_dir.join("backup")).unwrap() {
            for f in std::fs::read_dir(run.unwrap().path()).unwrap() {
                let name = f.unwrap().file_name().into_string().unwrap();
                assert!(!name.starts_with("check-"), "{name} was kept");
            }
        }
        let events = std::mem::take(&mut *sink.0.lock().unwrap());
        (r, std::fs::read_to_string(&log).unwrap(), events)
    };
    let count = |text: &str, line: &str| text.lines().filter(|l| l.starts_with(line)).count();
    let stages = |events: &[Event]| -> Vec<String> {
        let mut names = Vec::new();
        for e in events {
            if let Event::Stage { stage, .. } = e {
                names.push(stage.clone());
            }
        }
        names
    };

    // Right: read once each, after every write and erase, then restarted.
    let (r, text, events) = install(flash::Mode::Full, &[]);
    let r = r.unwrap();
    assert_eq!((r.restarted, r.verified), (Some(true), Some(true)));
    assert!(r.blank_backups.is_empty());
    let after = text.split_once("erase_part metadata\n").expect(&text).1;
    let mut lines = after.lines().map(|l| l.split(" ../").next().unwrap());
    // The sizes are those of the images, in the order they're written.
    for want in ["ask", "read_part vendor_boot_a", "read_part boot_a 0x2000"] {
        let line = lines.next().unwrap();
        assert!(line.starts_with(want), "{want}: {text}");
    }
    assert_eq!(lines.collect::<Vec<_>>(), ["ask", "reset"], "{text}");
    let last = stages(&events).split_off(4);
    assert_eq!(last, ["flash", "verify", "reboot"]);
    assert!(events.iter().any(|e| matches!(e,
        Event::Progress { stage, label, done, total }
            if stage == "verify" && label == "Checking boot_a" && done == total)));
    // An update reads back only what it wrote.
    let (r, text, _) = install(flash::Mode::Update, &[]);
    assert_eq!(r.unwrap().verified, Some(true));
    let after = text.split_once("ask\n").expect(&text).1;
    assert_eq!(count(after, "read_part vendor_boot_a"), 1, "{text}");
    assert_eq!(count(after, "read_part"), 1, "{text}");

    // Written wrong once: only that partition is written again, read back,
    // and then the device restarts.
    let (r, text, _) = install(flash::Mode::Full, &[("FAKE_SPD_BAD_WRITE", "boot_a")]);
    let r = r.unwrap();
    assert_eq!((r.restarted, r.verified), (Some(true), Some(true)));
    assert_eq!(count(&text, "write_part boot_a"), 2, "{text}");
    assert_eq!(count(&text, "read_part boot_a"), 2, "{text}");
    assert_eq!(count(&text, "write_part vendor_boot_a"), 1, "{text}");
    assert_eq!(count(&text, "read_part vendor_boot_a"), 1, "{text}");
    assert_eq!(count(&text, "erase_part"), 2, "{text}");
    assert_eq!(count(&text, "ask"), 4, "{text}");
    assert!(text.ends_with("ask\nreset\n"), "{text}");

    // Wrong again: said by name, and the device isn't restarted.
    let (r, text, events) = install(flash::Mode::Full, &[("FAKE_SPD_BAD_WRITE", "boot_a:9")]);
    let err = r.unwrap_err();
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::InstallNotVerified, "{err:#}");
    assert!(err.to_string().contains("boot_a doesn't read back"));
    assert!(!format!("{err:#}").contains("partway"), "{err:#}");
    assert!(hint.unwrap().contains("don't unplug or restart it yet"));
    let shown = crate::error::shown_hint(&err).unwrap();
    assert!(shown.starts_with("boot_a didn't read back"), "{shown}");
    assert_eq!(count(&text, "write_part boot_a"), 2, "{text}");
    assert!(!text.contains("reset"), "{text}");
    assert!(!stages(&events).contains(&"reboot".to_string()));

    // The second write breaks off: that is an install stopped partway.
    let broken = [
        ("FAKE_SPD_BAD_WRITE", "boot_a:9"),
        ("FAKE_SPD_SHORT_WRITE_AGAIN", "boot_a"),
    ];
    let (r, text, _) = install(flash::Mode::Full, &broken);
    let err = format!("{:#}", r.unwrap_err());
    assert!(err.contains("stopped partway"), "{err}");
    assert!(!text.contains("reset"), "{text}");

    // One that can't be read isn't called wrong: the install goes on.
    let (r, text, events) = install(
        flash::Mode::Full,
        &[("FAKE_SPD_READ_BACK_SHORT", "vendor_boot_a")],
    );
    let r = r.unwrap();
    assert_eq!((r.restarted, r.verified), (Some(true), Some(false)));
    assert_eq!(count(&text, "read_part boot_a"), 1, "{text}");
    assert_eq!(count(&text, "write_part vendor_boot_a"), 1, "{text}");
    assert!(text.ends_with("ask\nreset\n"), "{text}");
    assert!(events.iter().any(|e| matches!(e,
        Event::Log { level, message } if level == "warn" && message.contains("couldn't read vendor_boot_a back"))));

    // The connection breaks while it's read back, or the device doesn't
    // take the restart: installed all the same, and restarted by hand.
    for (fault, value, verified) in [
        ("FAKE_SPD_READ_BACK_DIES", "vendor_boot_a", false),
        ("FAKE_SPD_NO_RESET", "1", true),
    ] {
        let (r, text, events) = install(flash::Mode::Full, &[(fault, value)]);
        let r = r.unwrap();
        assert_eq!(r.restarted, Some(false), "{fault}");
        assert_eq!(r.verified, Some(verified), "{fault}");
        assert_eq!(count(&text, "erase_part"), 2, "{text}");
        assert!(!stages(&events).contains(&"reboot".to_string()));
        assert!(r.backup.unwrap().join("prodnv.img").exists());
    }

    // Calibration data that is blank on the device: installed, and its
    // backup is named as one that holds nothing.
    let (r, _, _) = install(flash::Mode::Full, &[("FAKE_SPD_BLANK", "prodnv")]);
    assert_eq!(r.unwrap().blank_backups, ["prodnv"]);

    // A dry run says nothing about either.
    let dry = flash::FlashOptions {
        job: job_dir.clone(),
        mode: flash::Mode::Full,
        dry_run: true,
        host: Host::Linux,
    };
    let r = flash::flash(&fx.catalog, &dry, &rep).unwrap();
    assert_eq!((r.restarted, r.verified), (None, None));
    assert!(r.commands[0].ends_with("erase_part metadata ask reset"));
    tools::test::ENV.with(|e| e.borrow_mut().clear());
    tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = None);
    crate::detect::test::DEVICES.with(|d| *d.borrow_mut() = None);
}

#[test]
fn clean_removes_only_what_the_engine_made() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    let cache = ws.join("cache");
    let pkg = cache.join(PACKAGE);
    assert!(pkg.exists(), "the downloaded package stays in the cache");
    // Ours: known downloads, their markers, scratch of known names.
    for (name, data) in [
        (format!("{PACKAGE}.partial"), &b"part"[..]),
        (format!("{PACKAGE}.partial.json"), b"{}"),
        ("fw.7z.002.import".to_string(), b"x"),
        ("fw.7z.002.ok.tmp".to_string(), b"x"),
        // write_atomic's temporary, as an interrupted write leaves it.
        ("fw.7z.002.ok.tmp.1234".to_string(), b"x"),
        ("fw.7z.002.ok.tmp.1234-2".to_string(), b"x"),
        (format!("{PACKAGE}.partial.json.tmp.999"), b"x"),
    ] {
        std::fs::write(cache.join(name), data).unwrap();
    }
    // Not ours: the user's files in the cache and the workspace, a job
    // folder for no catalog device.
    std::fs::write(cache.join("my-notes.txt"), b"keep").unwrap();
    std::fs::write(cache.join("holiday.partial"), b"keep").unwrap();
    std::fs::write(cache.join("holiday.tmp.1234"), b"keep").unwrap();
    std::fs::write(cache.join("fw.7z.002.ok.tmp.abc"), b"keep").unwrap();
    std::fs::write(ws.join("readme.txt"), b"keep").unwrap();
    let other_job = ws.join("jobs/someone-else");
    std::fs::create_dir_all(other_job.join("out")).unwrap();
    std::fs::write(other_job.join("out/x.pac"), b"keep").unwrap();
    let items = job::cleanable(&fx.catalog, &ws);
    let listed = |p: &Path| items.iter().any(|i| i.path == p);
    assert!(listed(&cache.join("fw.7z.001")));
    assert!(listed(&pkg));
    assert!(listed(&cache.join("fw.7z.002.import")));
    assert!(listed(&cache.join(format!("{PACKAGE}.partial.json"))));
    assert!(listed(&cache.join("fw.7z.002.ok.tmp.1234")));
    assert!(listed(&cache.join("fw.7z.002.ok.tmp.1234-2")));
    assert!(listed(
        &cache.join(format!("{PACKAGE}.partial.json.tmp.999"))
    ));
    assert!(
        !listed(&cache.join("fw.7z.001.ok")),
        "markers go with their download"
    );
    for p in [
        cache.join("my-notes.txt"),
        cache.join("holiday.partial"),
        cache.join("holiday.tmp.1234"),
        cache.join("fw.7z.002.ok.tmp.abc"),
        other_job.join("out"),
    ] {
        assert!(!listed(&p), "{} listed", p.display());
    }
    // Clean by path: only listed items, and only ones clean knows. One it
    // doesn't know: none is removed.
    let paths = [pkg.clone(), cache.join("my-notes.txt")];
    let err = job::clean(&fx.catalog, &ws, &[], &paths).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::BadInput);
    assert!(pkg.exists());
    let freed = job::clean(&fx.catalog, &ws, &[], std::slice::from_ref(&pkg)).unwrap();
    assert!(freed > 0);
    assert!(!pkg.exists() && !cache.join(format!("{PACKAGE}.ok")).exists());
    assert!(cache.join("fw.7z.001").exists(), "only the listed path");
    // Everything clean may remove, at once; a backup only when it's asked for.
    let backup = job::job_dir(&ws, "testdev", "heavy").join("backup/run-1/prodnv.img");
    std::fs::create_dir_all(backup.parent().unwrap()).unwrap();
    std::fs::write(&backup, b"nv").unwrap();
    job::clean(&fx.catalog, &ws, &["downloads", "scratch", "image"], &[]).unwrap();
    assert!(backup.exists());
    assert_eq!(job::clean(&fx.catalog, &ws, &["backup"], &[]).unwrap(), 2);
    assert!(!backup.exists());
    for keep in [
        cache.join("my-notes.txt"),
        cache.join("holiday.partial"),
        ws.join("readme.txt"),
        other_job.join("out/x.pac"),
    ] {
        assert!(keep.exists(), "{} was removed", keep.display());
    }
    assert!(!cache.join(format!("{PACKAGE}.partial")).exists());
    assert!(!cache.join("fw.7z.002.import").exists());
    assert!(!cache.join("fw.7z.001").exists());
}

/// A backup an early engine left in the scratch folder, chosen together with
/// that folder: deleted, not moved out of the way and reported as deleted.
#[test]
fn clean_deletes_a_chosen_backup_with_the_scratch_folder_around_it() {
    let fx = fixture(None);
    let ws = fx.dir.path().join("ws");
    let dir = job::job_dir(&ws, "testdev", "heavy");
    let legacy = dir.join("flash/backup");
    let fill = || {
        std::fs::create_dir_all(&legacy).unwrap();
        std::fs::write(legacy.join("prodnv.img"), [7u8; 100]).unwrap();
        std::fs::write(dir.join("flash/super.img"), [7u8; 1000]).unwrap();
    };
    fill();
    let clean = |kinds: &[&str], paths: &[PathBuf]| {
        let freed = job::clean(&fx.catalog, &ws, kinds, paths).unwrap();
        let there = |sub: &str| dir.join(sub).exists();
        (freed, there("flash"), there("backup"))
    };
    assert_eq!(clean(&["scratch", "backup"], &[]), (1100, false, false));
    fill();
    let both = [dir.join("flash"), legacy.clone()];
    assert_eq!(clean(&[], &both), (1100, false, false));
    // The scratch folder alone: the backup is kept.
    fill();
    assert_eq!(clean(&[], &both[..1]), (1000, false, true));
}

/// Only what the engine names there is a backup.
#[test]
fn clean_leaves_the_users_own_files_in_the_backup_folder() {
    let fx = fixture(None);
    let ws = fx.dir.path().join("ws");
    let backup = job::job_dir(&ws, "testdev", "heavy").join("backup");
    for dir in ["run-20261112-171443", "my old console"] {
        std::fs::create_dir_all(backup.join(dir)).unwrap();
        std::fs::write(backup.join(dir).join("prodnv.img"), b"nv").unwrap();
    }
    // As the first engines kept them.
    std::fs::write(backup.join("prodnv.img"), b"nv").unwrap();
    std::fs::write(backup.join("notes.txt"), b"mine").unwrap();
    assert_eq!(job::clean(&fx.catalog, &ws, &["backup"], &[]).unwrap(), 4);
    let mut left: Vec<_> = std::fs::read_dir(&backup)
        .unwrap()
        .map(|e| e.unwrap().file_name())
        .collect();
    left.sort();
    assert_eq!(left, ["my old console", "notes.txt"]);
}

/// An item that can't be removed is named, and the others still go.
#[cfg(unix)]
#[test]
fn clean_names_what_it_couldnt_remove() {
    use std::os::unix::fs::PermissionsExt;
    let fx = fixture(None);
    let ws = fx.dir.path().join("ws");
    let dir = job::job_dir(&ws, "testdev", "heavy");
    let (work, out) = (dir.join("work"), dir.join("out"));
    for d in [&work, &out] {
        std::fs::create_dir_all(d).unwrap();
        std::fs::write(d.join("x.pac"), [0u8; 100]).unwrap();
    }
    let mode = |m| std::fs::set_permissions(&work, std::fs::Permissions::from_mode(m)).unwrap();
    mode(0o555);
    // Root may write there all the same: nothing to see then.
    if std::fs::write(work.join("probe"), b"").is_ok() {
        return;
    }
    let err = job::clean(&fx.catalog, &ws, &["scratch", "image"], &[]).unwrap_err();
    mode(0o755);
    let msg = err.to_string();
    assert!(msg.contains(&work.display().to_string()), "{msg}");
    assert!(msg.contains("100 B of the rest was removed"), "{msg}");
    assert!(work.join("x.pac").exists() && !out.exists());
}

#[test]
fn space_counts_picked_files_and_refuses_fat32_and_unknown_drives() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let d = fx.catalog.device("testdev").unwrap();
    let sp = crate::resolve::space(d, "heavy");
    let empty = job::check_space(&fx.catalog, "testdev", "heavy", &ws, &[], false).unwrap();
    // The unpacked official firmware picked: its download parts aren't
    // needed at all.
    let pac = fx.dir.path().join("my firmware.pac");
    std::fs::write(&pac, &fx.src_pac).unwrap();
    let sc = job::check_space(
        &fx.catalog,
        "testdev",
        "heavy",
        &ws,
        std::slice::from_ref(&pac),
        false,
    )
    .unwrap();
    let parts: u64 = d
        .source
        .as_ref()
        .unwrap()
        .parts
        .iter()
        .map(|p| p.size)
        .sum();
    assert_eq!(sc.imported, parts);
    assert_eq!(sc.build_need, sp.need(0, parts, false).0);
    assert!(sc.need < empty.need);
    // A folder holding the downloads: copied into the cache, so they still
    // take room but aren't downloaded.
    let sc = job::check_space(
        &fx.catalog,
        "testdev",
        "heavy",
        &ws,
        &[fx.dir.path().to_path_buf()],
        false,
    )
    .unwrap();
    assert_eq!(sc.imported, sc.downloads);
    assert!(
        sc.need < empty.need,
        "the package in the folder is used in place"
    );

    // FAT32 can't hold the image; a drive that can't be checked is never
    // assumed to have room.
    let probe = |r: Result<crate::disk::Probe, String>| {
        crate::disk::test::PROBE.with(|p| *p.borrow_mut() = Some(r))
    };
    let mut cat = fx.catalog.clone();
    cat.devices[0].source.as_mut().unwrap().container.size = 5 << 30;
    probe(Ok(crate::disk::Probe {
        free: u64::MAX / 2,
        fat32: true,
    }));
    let sc = job::check_space(&cat, "testdev", "heavy", &ws, &[], false).unwrap();
    assert!(!sc.ok);
    assert_eq!(sc.reason, Some("fat32"));
    assert!(sc.hint.as_deref().unwrap().contains("FAT32"));
    // Small enough for FAT32: fine there.
    let sc = job::check_space(&fx.catalog, "testdev", "heavy", &ws, &[], false).unwrap();
    assert!(sc.ok, "{sc:?}");
    probe(Err("permission denied".into()));
    let sc = job::check_space(&fx.catalog, "testdev", "heavy", &ws, &[], false).unwrap();
    assert!(!sc.ok);
    assert_eq!((sc.free, sc.reason), (0, Some("probe_failed")));
    let (rep, _) = quiet();
    let err = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::BadInput, "{err:#}");
    probe(Ok(crate::disk::Probe {
        free: 1000,
        fat32: false,
    }));
    let sc = job::check_space(&fx.catalog, "testdev", "heavy", &ws, &[], false).unwrap();
    assert_eq!(sc.reason, Some("not_enough_space"));
    let err = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap_err();
    assert_eq!(
        crate::error::code_of(&err).0,
        Code::NotEnoughSpace,
        "{err:#}"
    );
    assert_eq!(
        std::fs::read_dir(ws.join("cache")).unwrap().count(),
        0,
        "nothing downloaded"
    );
    crate::disk::test::PROBE.with(|p| *p.borrow_mut() = None);
}

/// What a job's folder already holds isn't asked for again: the image a new
/// build replaces, and what a stopped run left.
#[test]
fn space_counts_what_the_job_already_has() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let dir = job::job_dir(&ws, "testdev", "heavy");
    let sp = crate::resolve::space(fx.catalog.device("testdev").unwrap(), "heavy");
    let check = || job::check_space(&fx.catalog, "testdev", "heavy", &ws, &[], false).unwrap();
    let (rep, _) = quiet();
    job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    // Everything is downloaded. The new image is made beside the last one,
    // then takes its place.
    let sc = check();
    assert_eq!(sc.build_need, sp.image + sp.image / 20);
    assert_eq!(sc.flash_need, sp.flash_extra);
    // So do the partitions unpacked from the last image, but not a backup
    // an earlier engine left among them.
    let backup = dir.join("flash/backup");
    std::fs::create_dir_all(&backup).unwrap();
    std::fs::write(dir.join("flash/super.img"), vec![0u8; 5000]).unwrap();
    std::fs::write(backup.join("prodnv.img"), vec![0u8; 700]).unwrap();
    assert_eq!(check().flash_need, sp.flash_extra - 5000);
    std::fs::remove_dir_all(dir.join("flash")).unwrap();
    // A run stopped while building, and one while unpacking.
    let work = dir.join("work");
    std::fs::create_dir_all(&work).unwrap();
    std::fs::write(work.join("firmware.pac"), vec![0u8; 3000]).unwrap();
    std::fs::write(work.join("firmware.partial"), vec![0u8; 1000]).unwrap();
    let sc = check();
    assert_eq!(sc.build_need, sp.image + sp.image / 20 - 4200);
    assert_eq!(sc.flash_need, sp.flash_extra - 4000);
    // The build does remove them.
    let rec = job::build(&fx.catalog, &opts(&ws, false), &rep).unwrap();
    assert_eq!(rec.sha256, fx.expected_sha);
    assert!(!work.exists());
}

#[test]
fn space_counts_unfinished_downloads_and_no_file_twice() {
    let fx = fixture(None);
    let ws = fx.dir.path().join("ws");
    let cache = ws.join("cache");
    std::fs::create_dir_all(&cache).unwrap();
    let d = fx.catalog.device("testdev").unwrap();
    let sp = crate::resolve::space(d, "heavy");
    let check = |imports: &[PathBuf]| {
        job::check_space(&fx.catalog, "testdev", "heavy", &ws, imports, false).unwrap()
    };
    std::fs::write(cache.join(format!("{PACKAGE}.partial")), [0u8; 1000]).unwrap();
    std::fs::write(cache.join("fw.7z.002.partial"), [0u8; 500]).unwrap();
    let sc = check(&[]);
    assert_eq!(sc.cached, 1500);
    assert_eq!(sc.build_need, sp.need(1500, 0, false).0);
    // The firmware both downloaded and, unpacked, among the picked files:
    // the package that's still missing must fit all the same.
    std::fs::remove_file(cache.join(format!("{PACKAGE}.partial"))).unwrap();
    for i in 1..=3 {
        let part = format!("fw.7z.{i:03}");
        std::fs::copy(fx.dir.path().join(&part), cache.join(&part)).unwrap();
    }
    let pac = fx.dir.path().join("my firmware.pac");
    std::fs::write(&pac, &fx.src_pac).unwrap();
    let sc = check(&[pac]);
    let package = std::fs::metadata(&fx.package).unwrap().len();
    assert_eq!(sc.downloads - sc.cached - sc.imported, package);
    assert_eq!(sc.build_need, sp.need(sp.downloads - package, 0, false).0);
}

#[test]
fn picked_package_parts_are_used_in_order_found_next_to_each_other_and_missing_ones_named() {
    let fx = good_fixture();
    let d = fx.dir.path().to_path_buf();
    let bytes = std::fs::read(&fx.package).unwrap();
    let chunk = bytes.len() / 3 + 1;
    // The user's copies, renamed (the browser added " (1)"), chosen in order.
    let mine: Vec<PathBuf> = bytes
        .chunks(chunk)
        .enumerate()
        .map(|(i, c)| {
            let p = d.join(format!("download ({}).bin", i + 1));
            std::fs::write(&p, c).unwrap();
            p
        })
        .collect();
    let mut o = opts(&d.join("ws"), false);
    o.imports = mine.clone();
    let (rep, _) = quiet();
    assert_eq!(
        job::build(&fx.catalog, &o, &rep).unwrap().sha256,
        fx.expected_sha
    );
    // Numbered parts chosen in any order: put in order.
    let numbered: Vec<PathBuf> = (1..=3)
        .map(|i| {
            let p = d.join(format!("pack.tar.{i:03}"));
            std::fs::copy(&mine[i - 1], &p).unwrap();
            p
        })
        .collect();
    let mut o = opts(&d.join("ws2"), false);
    o.imports = vec![
        numbered[2].clone(),
        numbered[0].clone(),
        numbered[1].clone(),
    ];
    assert_eq!(
        job::build(&fx.catalog, &o, &rep).unwrap().sha256,
        fx.expected_sha
    );
    // Only the first part chosen (as for a split 7-Zip archive): the rest
    // are found next to it, counted by the space check and used.
    let sc = job::check_space(
        &fx.catalog,
        "testdev",
        "heavy",
        &d.join("ws2"),
        &numbered[..1],
        false,
    )
    .unwrap();
    assert_eq!(sc.imported, bytes.len() as u64);
    for pick in [
        vec![numbered[0].clone()],
        vec![numbered[0].clone(), numbered[2].clone()],
    ] {
        let mut o = opts(&d.join("ws2"), false);
        o.imports = pick;
        assert_eq!(
            job::build(&fx.catalog, &o, &rep).unwrap().sha256,
            fx.expected_sha
        );
    }
    // A part missing below the highest one chosen: bad_input naming it, and
    // nothing downloaded.
    let aside = d.join("aside");
    std::fs::create_dir(&aside).unwrap();
    std::fs::rename(&numbered[1], aside.join("pack.tar.002")).unwrap();
    let mut o = opts(&d.join("ws3"), false);
    o.imports = vec![numbered[0].clone(), numbered[2].clone()];
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::BadInput, "{err:#}");
    assert!(err.to_string().contains("pack.tar.002"), "{err}");
    // Missing after the parts chosen: the package is cut short, and the
    // missing part is named.
    let mut o = opts(&d.join("ws3"), false);
    o.imports = vec![numbered[0].clone()];
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::BadPackage, "{err:#}");
    let msg = err.to_string();
    assert!(
        msg.contains("pack.tar.001 (the file you chose) isn't")
            && msg.contains("cut short")
            && msg.contains("; pack.tar.002 may be missing or still downloading"),
        "{msg}"
    );
    // The last part still downloading: named too, and the parts used that
    // weren't chosen are said to be next to the chosen one.
    std::fs::rename(aside.join("pack.tar.002"), &numbered[1]).unwrap();
    std::fs::rename(&numbered[2], d.join("pack.tar.003.crdownload")).unwrap();
    let mut o = opts(&d.join("ws3"), false);
    o.imports = vec![numbered[0].clone()];
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::BadPackage, "{err:#}");
    let msg = err.to_string();
    assert!(
        msg.contains(&format!(
            "pack.tar.001 and 1 more part (the file you chose and 1 part next to it in {})",
            d.display()
        )) && msg.contains("; pack.tar.003 may be missing or still downloading"),
        "{msg}"
    );
    // The same in a folder of downloads.
    let folder = d.join("downloads");
    std::fs::create_dir(&folder).unwrap();
    for (i, p) in numbered[..2].iter().enumerate() {
        std::fs::copy(p, folder.join(format!("{PACKAGE}.{:03}", i + 1))).unwrap();
    }
    let mut o = opts(&d.join("ws3"), false);
    o.imports = vec![folder];
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::BadPackage, "{err:#}");
    let msg = err.to_string();
    assert!(
        msg.contains(&format!("; {PACKAGE}.003 may be missing or still")),
        "{msg}"
    );
    // Both chosen: cut short, as they say.
    let mut o = opts(&d.join("ws3"), false);
    o.imports = vec![numbered[0].clone(), numbered[1].clone()];
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::BadPackage, "{err:#}");
    let msg = err.to_string();
    assert!(
        msg.contains("(the file you chose)") && msg.contains("pack.tar.003 may be missing"),
        "{msg}"
    );
    assert!(!d.join("ws3/cache/fw.7z.001").exists());
    assert!(!d.join("ws3/cache").join(PACKAGE).exists());
    assert!(!d
        .join("ws3/cache")
        .join(format!("{PACKAGE}.partial"))
        .exists());
}

/// Another package under the same name on the server: `min_installer` and a
/// release of its own, and another size.
fn publish_newer(fx: &Fixture, min_installer: &str) -> String {
    let release = format!("Thimsy Newer {}", "x".repeat(2000));
    let mut m = fx.manifest.clone();
    m["release"] = release.clone().into();
    m["min_installer"] = min_installer.into();
    write_package(fx.dir.path(), &m, &fx.package, &[]);
    release
}

/// The server has a newer package than the one an earlier build downloaded:
/// the build stops for the answer, and does what it says.
#[test]
fn a_newer_package_is_used_only_after_a_yes() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let build = |package| {
        let o = BuildOptions {
            package,
            ..opts(&ws, false)
        };
        job::build(&fx.catalog, &o, &rep)
    };
    let release = |r: anyhow::Result<job::JobRecord>| r.unwrap().release.unwrap();
    build(PackageChoice::Ask).unwrap();
    let cached = ws.join("cache").join(PACKAGE);
    let old = std::fs::read(&cached).unwrap();
    // The server still has the same one: nothing to ask.
    assert_eq!(release(build(PackageChoice::Ask)), "Thimsy Test");

    let newer = publish_newer(&fx, crate::package::MIN_INSTALLER);
    let size = std::fs::metadata(&fx.package).unwrap().len();
    let err = build(PackageChoice::Ask).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::NewerPackage, "{err:#}");
    // The question says how much there is to download.
    let hint = crate::error::shown_hint(&err).unwrap();
    assert!(hint.contains(&crate::util::human_bytes(size)), "{hint}");
    // Nothing was touched: the last build can still be installed.
    assert_eq!(std::fs::read(&cached).unwrap(), old);
    let last = job::load_job(&job::job_dir(&ws, "testdev", "heavy")).unwrap();
    assert_eq!(last.release.as_deref(), Some("Thimsy Test"));

    assert_eq!(release(build(PackageChoice::Cached)), "Thimsy Test");
    // The server can't be reached: the one that is here, without a word.
    let away = fx.dir.path().join("away.tar");
    std::fs::rename(&fx.package, &away).unwrap();
    assert_eq!(release(build(PackageChoice::Ask)), "Thimsy Test");
    // The newer one was asked for, and the connection is gone since: said,
    // and the older one isn't used in its place, nor lost.
    let err = build(PackageChoice::Newest).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::DownloadFailed);
    assert_eq!(std::fs::read(&cached).unwrap(), old);
    std::fs::rename(&away, &fx.package).unwrap();

    assert_eq!(release(build(PackageChoice::Newest)), newer);
    assert_ne!(std::fs::read(&cached).unwrap(), old);
    assert_eq!(release(build(PackageChoice::Ask)), newer);
}

/// The newer package can't be used by this installer: the one that is here
/// stays, and can still be chosen.
#[test]
fn a_newer_package_for_a_newer_installer_does_not_replace_the_cached_one() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let mut o = opts(&ws, false);
    job::build(&fx.catalog, &o, &rep).unwrap();
    publish_newer(&fx, "99.0.0");
    o.package = PackageChoice::Newest;
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::BadPackage, "{err:#}");
    assert!(hint.unwrap().contains("newer Thimsy Installer"));
    // Kept for that installer, not downloaded for nothing.
    let kept = ws.join("cache").join(format!("{PACKAGE}.partial"));
    let newer = std::fs::read(&fx.package).unwrap();
    assert!(std::fs::read(kept).unwrap() == newer);
    o.package = PackageChoice::Cached;
    let rec = job::build(&fx.catalog, &o, &rep).unwrap();
    assert_eq!(rec.release.as_deref(), Some("Thimsy Test"));
}

/// The older package stays until the newer one is here, so both must fit;
/// what is there already of the newer one isn't asked for again.
#[test]
fn a_newer_package_needs_room_beside_the_cached_one() {
    let fx = good_fixture();
    let ws = fx.dir.path().join("ws");
    let (rep, _) = quiet();
    let mut o = opts(&ws, false);
    job::build(&fx.catalog, &o, &rep).unwrap();
    publish_newer(&fx, crate::package::MIN_INSTALLER);
    let size = std::fs::metadata(&fx.package).unwrap().len();
    let sc = job::check_space(&fx.catalog, "testdev", "heavy", &ws, &[], false).unwrap();
    // Room for the build, but not for that package.
    let room = crate::disk::Probe {
        free: sc.need + 10_000,
        fat32: false,
    };
    crate::disk::test::PROBE.with(|p| *p.borrow_mut() = Some(Ok(room)));
    o.package = PackageChoice::Newest;
    let err = job::build(&fx.catalog, &o, &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::NotEnoughSpace);
    assert!(ws.join("cache").join(PACKAGE).exists());
    // All but the end of it was downloaded before.
    let begun = vec![0u8; size as usize - 1000];
    std::fs::write(ws.join("cache").join(format!("{PACKAGE}.partial")), begun).unwrap();
    job::build(&fx.catalog, &o, &rep).unwrap();
    crate::disk::test::PROBE.with(|p| *p.borrow_mut() = None);
}
