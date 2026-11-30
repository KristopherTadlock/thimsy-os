//! The info FAT (DEVICE-CATALOG 6.1.1, the fork's docs/linux/info-fat.md):
//! geometry, the bytes `card_image.py` makes for the README-only volume, a
//! whole volume read back by a small FAT reader, and the fork's golden
//! fixture reproduced byte for byte.

use crate::error::{code_of, Code};
use crate::fatpack::{self, Dir, File, Spec, ATTR_DIR, ATTR_HIDDEN, ATTR_SYSTEM};
use crate::linuxcat::{Firmware, FwSource, Pack};
use crate::util::{sha256_hex, u16_at, u32_at};
use std::collections::BTreeMap;

const MIB: u64 = 1 << 20;

fn spec(bytes: u64) -> Spec {
    Spec {
        bytes,
        hidden_sectors: 6 * 2048,
        label: "THIMSY-INFO".into(),
        serial: 0x1234_5678,
        epoch: 1_764_374_400,
    }
}

fn file<'a>(path: &str, data: &'a [u8], attr: u8) -> File<'a> {
    File {
        path: path.into(),
        len: data.len() as u64,
        data,
        attr,
    }
}

/// What a small FAT12/16 reader finds: path to (attributes, contents), and
/// the volume label.
struct Read {
    files: BTreeMap<String, (u8, Vec<u8>)>,
    dirs: BTreeMap<String, u8>,
    label: String,
}

fn read_fat(img: &[u8]) -> Read {
    let bps = u16_at(img, 11) as usize;
    let spc = img[13] as usize;
    let reserved = u16_at(img, 14) as usize;
    let fats = img[16] as usize;
    let root_entries = u16_at(img, 17) as usize;
    let fat_secs = u16_at(img, 22) as usize;
    let fat16 = &img[54..62] == b"FAT16   ";
    let fat_at = reserved * bps;
    let root_at = (reserved + fats * fat_secs) * bps;
    let data_at = root_at + root_entries * 32;
    let cb = spc * bps;
    let next = |c: usize| -> usize {
        if fat16 {
            u16_at(img, fat_at + 2 * c) as usize
        } else {
            let v = u16_at(img, fat_at + c * 3 / 2) as usize;
            if c % 2 == 0 {
                v & 0xFFF
            } else {
                v >> 4
            }
        }
    };
    let eoc = if fat16 { 0xFFF8 } else { 0xFF8 };
    let chain = |first: usize| -> Vec<u8> {
        let mut out = Vec::new();
        let mut c = first;
        while c >= 2 && c < eoc {
            let at = data_at + (c - 2) * cb;
            out.extend_from_slice(&img[at..at + cb]);
            c = next(c);
        }
        out
    };
    let mut r = Read {
        files: BTreeMap::new(),
        dirs: BTreeMap::new(),
        label: String::new(),
    };
    let mut todo: Vec<(String, Vec<u8>)> =
        vec![(String::new(), img[root_at..data_at].to_vec())];
    while let Some((prefix, entries)) = todo.pop() {
        let mut long: Vec<u16> = Vec::new();
        for e in entries.chunks_exact(32) {
            if e[0] == 0 {
                break;
            }
            if e[11] == 0x0F {
                let mut units = Vec::new();
                let at = (1..11)
                    .step_by(2)
                    .chain((14..26).step_by(2))
                    .chain((28..32).step_by(2));
                for k in at {
                    units.push(u16_at(e, k));
                }
                if e[0] & 0x40 != 0 {
                    long.clear();
                }
                let mut piece: Vec<u16> = units
                    .into_iter()
                    .take_while(|&u| u != 0 && u != 0xFFFF)
                    .collect();
                piece.extend_from_slice(&long);
                long = piece;
                continue;
            }
            let short = String::from_utf8_lossy(&e[0..11]).to_string();
            if e[11] & 0x08 != 0 {
                r.label = short.trim_end().to_string();
                continue;
            }
            let name = if long.is_empty() {
                let base = short[..8].trim_end();
                let ext = short[8..].trim_end();
                if ext.is_empty() {
                    base.to_string()
                } else {
                    format!("{base}.{ext}")
                }
            } else {
                String::from_utf16(&long).unwrap()
            };
            long.clear();
            if name == "." || name == ".." {
                continue;
            }
            let path = format!("{prefix}{name}");
            let cluster = u16_at(e, 26) as usize;
            if e[11] & ATTR_DIR != 0 {
                r.dirs.insert(path.clone(), e[11]);
                todo.push((format!("{path}/"), chain(cluster)));
            } else {
                let size = u32_at(e, 28) as usize;
                let mut data = chain(cluster);
                data.truncate(size);
                r.files.insert(path, (e[11], data));
            }
        }
    }
    r
}

#[test]
fn geometry_per_size() {
    let g = fatpack::geometry(MIB).unwrap();
    assert!(!g.fat16);
    assert_eq!(g.sectors_per_cluster, 1);
    assert_eq!(g.fat_sectors, 6);
    // The info sizes the 32 MiB steps give (the fork's
    // docs/linux/firmware-sizes.md): 32 MiB is the smallest step.
    // OA-63 uses 64 and 96 MiB (geometry_at_96_mib).
    let g = fatpack::geometry(32 * MIB).unwrap();
    assert!(g.fat16);
    assert_eq!(g.cluster_bytes(), 1024);
    assert_eq!(g.fat_sectors, 128);
    assert_eq!(g.clusters, 32_623);
    // RK3566's info, and nine other families' (OA-63).
    let g = fatpack::geometry(64 * MIB).unwrap();
    assert!(g.fat16);
    assert_eq!(g.cluster_bytes(), 2048);
    assert_eq!(g.fat_sectors, 128);
    assert_eq!(g.clusters, 32_695);
    let g = fatpack::geometry(128 * MIB).unwrap();
    assert!(g.fat16);
    assert_eq!(g.cluster_bytes(), 4096);
    assert!(g.clusters <= 32_768);
    // 192 MiB (OA-61's SM8550 size, no family's now): too many clusters
    // at 4 KiB, so 8 KiB and a smaller FAT.
    let g = fatpack::geometry(192 * MIB).unwrap();
    assert!(g.fat16);
    assert_eq!(g.cluster_bytes(), 8192);
    assert_eq!(g.fat_sectors, 96);
    assert_eq!(g.clusters, 24_561);
    // 256 MiB: the largest info size the catalog allows.
    let g = fatpack::geometry(256 * MIB).unwrap();
    assert!(g.fat16);
    assert_eq!(g.cluster_bytes(), 8192);
    assert_eq!(g.fat_sectors, 128);
    assert_eq!(g.clusters, 32_749);
    let g = fatpack::geometry(16 * MIB).unwrap();
    assert!(g.fat16);
    assert_eq!(g.sectors_per_cluster, 1);
    assert!(fatpack::geometry(MIB + 1).is_err());
}

#[test]
fn geometry_at_96_mib() {
    // SM8250's, SM8550's, SM8650's and SM8750's info (OA-63), worked by
    // hand: 196,608 sectors. 2 KiB clusters would give about 49,000, more
    // than FAT16's 32,768, so 4 KiB (8 sectors). Each FAT is 96 sectors
    // (24,549 entries of 2 bytes, 49,098 bytes; 95 sectors hold 48,640);
    // 1 reserved sector, two FATs and 32 root sectors put the data at
    // sector 225 (byte 115,200), and the 196,383 sectors left make 24,547
    // clusters, 100,544,512 bytes. The fork's catalog.py fat_geometry gives
    // the same (test_fat_geometry_at_96_mib).
    let g = fatpack::geometry(96 * MIB).unwrap();
    assert!(g.fat16);
    assert_eq!(g.total_sectors, 196_608);
    assert_eq!(g.sectors_per_cluster, 8);
    assert_eq!(g.cluster_bytes(), 4096);
    assert_eq!(g.root_sectors, 32);
    assert_eq!(g.fat_sectors, 96);
    assert_eq!(g.clusters, 24_547);
    let data_start = 1 + 2 * g.fat_sectors + g.root_sectors;
    assert_eq!(data_start, 225);
    assert_eq!(
        (g.total_sectors - data_start) / g.sectors_per_cluster,
        g.clusters
    );
    assert_eq!((g.clusters + 2) * 2, 49_098);
    assert!((g.clusters + 2) * 2 > 95 * 512);
    assert_eq!(g.clusters * g.cluster_bytes(), 100_544_512);
    // 2 KiB clusters: even with the largest FAT, about 49,000 clusters.
    let at_2k = (g.total_sectors - 1 - 2 * 192 - g.root_sectors) / 4;
    assert!(at_2k > 32_768);
}

#[test]
fn a_96_mib_volume_reads_back() {
    let fw = super::linux::pattern(10_000, 3);
    let readme = b"README\r\n".to_vec();
    let files = [
        file("README.TXT", &readme, 0),
        file("firmware/qcom/sm8550/adsp.mbn", &fw, 0),
    ];
    let img = fatpack::make(&spec(96 * MIB), &files, &[]).unwrap();
    assert_eq!(img.len(), (96 * MIB) as usize);
    // The boot sector: 8 sectors a cluster, 96-sector FATs, and the
    // sector count in the 32-bit field (more than 65,535).
    assert_eq!(img[13], 8);
    assert_eq!(u16_at(&img, 19), 0);
    assert_eq!(u16_at(&img, 22), 96);
    assert_eq!(u32_at(&img, 32), 196_608);
    assert_eq!(&img[54..62], b"FAT16   ");
    let r = read_fat(&img);
    assert_eq!(r.label, "THIMSY-INFO");
    assert_eq!(r.files["README.TXT"].1, readme);
    assert_eq!(r.files["firmware/qcom/sm8550/adsp.mbn"].1, fw);
    assert_eq!(r.files.len(), 2);
}

#[test]
fn readme_only_volume_matches_card_image() {
    let readme = b"Thimsy Linux\r\n".to_vec();
    let dirs: [Dir; 0] = [];
    let img = fatpack::make(&spec(MIB), &[file("README.TXT", &readme, 0)], &dirs).unwrap();
    assert_eq!(img.len(), MIB as usize);
    // card_image.py's boot sector.
    assert_eq!(&img[0..3], &[0xEB, 0x3C, 0x90]);
    assert_eq!(&img[3..11], b"MSWIN4.1");
    assert_eq!(u16_at(&img, 19), 2048);
    assert_eq!(img[21], 0xF8);
    assert_eq!(u32_at(&img, 28), 6 * 2048);
    assert_eq!(u32_at(&img, 39), 0x1234_5678);
    assert_eq!(&img[43..54], b"THIMSY-INFO");
    assert_eq!(&img[54..62], b"FAT12   ");
    assert_eq!(&img[510..512], &[0x55, 0xAA]);
    // The FATs: media mark, end mark, README.TXT's one cluster.
    assert_eq!(&img[512..517], &[0xF8, 0xFF, 0xFF, 0xFF, 0x0F]);
    // The root: the label, then README.TXT at cluster 2.
    let root = (1 + 2 * 6) * 512;
    assert_eq!(&img[root..root + 11], b"THIMSY-INFO");
    assert_eq!(img[root + 11], 0x08);
    assert_eq!(&img[root + 32..root + 43], b"README  TXT");
    assert_eq!(img[root + 43], 0x20);
    assert_eq!(u16_at(&img, root + 32 + 26), 2);
    assert_eq!(u32_at(&img, root + 32 + 28), readme.len() as u32);
    let data = root + 32 * 512;
    assert_eq!(&img[data..data + readme.len()], &readme[..]);
    // FAT dates: 2025-11-29 (the epoch), 00:00.
    let date = u16_at(&img, root + 32 + 24);
    assert_eq!((date >> 9) + 1980, 2025);
    assert_eq!((date >> 5) & 0xF, 11);
    assert_eq!(date & 0x1F, 29);
}

#[test]
fn whole_volume_reads_back() {
    let fw1 = super::linux::pattern(10_000, 1);
    let fw2 = super::linux::pattern(5000, 2);
    let lic = b"licence text".to_vec();
    let json = b"{\"format\":1}".to_vec();
    let readme = b"README\r\n".to_vec();
    let files = [
        file("README.TXT", &readme, 0),
        file("firmware/rtw88/rtw8821c_fw.bin", &fw1, 0),
        file("firmware/rtl_bt/rtl8821cs_fw.bin", &fw2, 0),
        file("firmware/rtl_bt/rtl8821cs_config.bin", &fw2, 0),
        file("firmware/LICENCES/LICENCE.rtlwifi_firmware.txt", &lic, 0),
        file("firmware/brcm/brcmfmac43455-sdio.AW-CM256SM, rev 2.txt", &lic, 0),
        file("firmware.json", &json, ATTR_HIDDEN | ATTR_SYSTEM),
    ];
    let dirs = [Dir {
        path: "firmware".into(),
        attr: ATTR_HIDDEN | ATTR_SYSTEM,
    }];
    for size in [MIB, 32 * MIB] {
        let img = fatpack::make(&spec(size), &files, &dirs).unwrap();
        let r = read_fat(&img);
        assert_eq!(r.label, "THIMSY-INFO");
        for f in &files {
            let (attr, data) = &r.files[&f.path];
            assert_eq!(data, f.data, "{} at {size}", f.path);
            assert_eq!(*attr & ATTR_HIDDEN, f.attr & ATTR_HIDDEN, "{}", f.path);
        }
        assert_eq!(r.files.len(), files.len());
        let hidden = ATTR_HIDDEN | ATTR_SYSTEM;
        assert_eq!(r.dirs["firmware"] & hidden, hidden);
        assert!(r.dirs.contains_key("firmware/rtl_bt"));
        // The same files give the same bytes.
        assert_eq!(fatpack::make(&spec(size), &files, &dirs).unwrap(), img);
    }
}

#[test]
fn short_names_follow_the_rule() {
    let a = b"a".to_vec();
    let files = [
        file("firmware/rtl8821cs_fw.bin", &a, 0),
        file("firmware/rtl8821cs_config.bin", &a, 0),
        file("firmware/RTL882~1.BIN", &a, 0),
    ];
    let img = fatpack::make(&spec(MIB), &files, &[]).unwrap();
    let r = read_fat(&img);
    assert_eq!(r.files.len(), 3);
    // The folder's short names: the exact one is taken, so the long names
    // get ~2 and ~3, in sorted order.
    let raw = String::from_utf8_lossy(&img).to_string();
    assert!(raw.contains("RTL882~1BIN"));
    assert!(raw.contains("RTL882~2BIN"));
    assert!(raw.contains("RTL882~3BIN"));
}

#[test]
fn an_empty_folder_and_an_empty_file() {
    let none: [u8; 0] = [];
    let dirs = [Dir {
        path: "firmware".into(),
        attr: ATTR_HIDDEN,
    }];
    let img = fatpack::make(&spec(MIB), &[file("EMPTY.TXT", &none, 0)], &dirs).unwrap();
    let r = read_fat(&img);
    assert!(r.files["EMPTY.TXT"].1.is_empty());
    assert!(r.dirs.contains_key("firmware"));
}

#[test]
fn full_volume_and_clashes_refused() {
    let big = vec![1u8; (MIB + 1) as usize];
    let err = fatpack::make(&spec(MIB), &[file("BIG.BIN", &big, 0)], &[]).unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadPackage);
    assert!(err.to_string().contains("full"), "{err}");
    // plan says the same without the contents.
    let sized = File {
        path: "BIG.BIN".into(),
        len: MIB + 1,
        data: &[],
        attr: 0,
    };
    assert!(fatpack::plan(&spec(MIB), &[sized], &[]).is_err());
    let a = b"a".to_vec();
    let err =
        fatpack::make(&spec(MIB), &[file("a/x.bin", &a, 0), file("A/X.BIN", &a, 0)], &[])
            .unwrap_err();
    assert!(err.to_string().contains("clashes"), "{err}");
    let err =
        fatpack::make(&spec(MIB), &[file("a", &a, 0), file("a/x", &a, 0)], &[]).unwrap_err();
    assert!(err.to_string().contains("clashes"), "{err}");
    for bad in ["../x", "a//b", "a/b:c", "x."] {
        assert!(fatpack::make(&spec(MIB), &[file(bad, &a, 0)], &[]).is_err(), "{bad}");
    }
}

#[test]
fn fat_dates_are_clamped() {
    assert_eq!(fatpack::fat_datetime(0), ((1 << 5) | 1, 0));
    let (d, t) = fatpack::fat_datetime(1_764_374_400 + 3 * 3600 + 25 * 60 + 7);
    assert_eq!(d, ((2025 - 1980) << 9) | (11 << 5) | 29);
    assert_eq!(t, (3 << 11) | (25 << 5) | 3);
}

/// The fork's golden fixture (docs/linux/info-fat.md section 10), copied
/// unchanged into `data/fwpack`.
fn fwpack(rel: &str) -> Vec<u8> {
    let path = format!("{}/src/tests/data/fwpack/{rel}", env!("CARGO_MANIFEST_DIR"));
    std::fs::read(path).unwrap_or_else(|e| panic!("fwpack/{rel}: {e}"))
}

/// `expected/<case>.sectors`: each sector's number and its 512 bytes.
fn sector_dump(text: &str) -> Vec<(u64, Vec<u8>)> {
    let mut out: Vec<(u64, Vec<u8>)> = Vec::new();
    for line in text.lines().filter(|l| !l.trim().is_empty()) {
        if let Some(n) = line.strip_prefix("sector ") {
            out.push((n.trim().parse().unwrap(), Vec::new()));
        } else {
            let bytes = hex::decode(line.trim()).unwrap();
            assert_eq!(bytes.len(), 16, "{line}");
            out.last_mut().expect("a sector line first").1.extend(bytes);
        }
    }
    for (n, bytes) in &out {
        assert_eq!(bytes.len(), 512, "sector {n}");
    }
    out
}

/// A firmware entry of the fixture's list as the cards file has it: the
/// source from the text `firmware.json` shows ("linux-firmware 20261124",
/// "ROCKNIX 20261101", "Thimsy").
fn fixture_firmware(f: &serde_json::Value, template: &Firmware) -> Firmware {
    let source = f["source"].as_str().unwrap();
    let (name, tag) = match source.split_once(' ') {
        Some((n, t)) => (n, Some(t)),
        None => (source, None),
    };
    let kind = match name {
        "ROCKNIX" => "rocknix",
        "Thimsy" => "thimsy-release",
        n => n,
    };
    let source: FwSource =
        serde_json::from_value(serde_json::json!({"kind": kind, "tag": tag})).unwrap();
    Firmware {
        path: f["path"].as_str().unwrap().into(),
        source,
        link_to: f["link_to"].as_str().map(String::from),
        bytes: f["bytes"].as_u64().unwrap(),
        sha256: f["sha256"].as_str().unwrap().into(),
        ..template.clone()
    }
}

#[test]
fn the_forks_golden_fixture_comes_out_byte_for_byte() {
    let spec_json: serde_json::Value = serde_json::from_slice(&fwpack("spec.json")).unwrap();
    let s = &spec_json;
    let text = |k: &str| s[k].as_str().unwrap().to_string();
    // The inputs are the fork's, unchanged.
    let firmware_json = fwpack("expected/firmware.json");
    assert_eq!(sha256_hex(&firmware_json), text("firmware_json_sha256"));
    let list = s["firmware"].as_array().unwrap();
    let mut contents: BTreeMap<String, Vec<u8>> = BTreeMap::new();
    for f in list {
        if let Some(file) = f["file"].as_str() {
            let data = fwpack(file);
            assert_eq!(sha256_hex(&data), f["sha256"].as_str().unwrap(), "{file}");
            assert_eq!(data.len() as u64, f["bytes"].as_u64().unwrap(), "{file}");
            contents.insert(f["path"].as_str().unwrap().into(), data);
        }
    }
    // A link is a copy of its target's bytes.
    for f in list {
        if let Some(target) = f["link_to"].as_str() {
            let data = contents[target].clone();
            assert_eq!(sha256_hex(&data), f["sha256"].as_str().unwrap());
            contents.insert(f["path"].as_str().unwrap().into(), data);
        }
    }

    // The README and firmware.json through the cards file's own code: the
    // fixture's release, device, model and README template.
    let mut cards = super::linux::fixture();
    cards.release = text("release");
    cards.manifest_version = s["manifest_version"].as_u64().unwrap();
    let template = String::from_utf8(fwpack(s["readme_template"].as_str().unwrap())).unwrap();
    let d = cards
        .devices
        .iter_mut()
        .find(|d| d.id == super::linux::DEVICE)
        .unwrap();
    d.id = text("device");
    d.model = Some(text("model"));
    let layout_name = d.card.as_ref().unwrap().layout.clone();
    let fw_template = d.firmware[0].clone();
    cards.layouts.get_mut(&layout_name).unwrap().info.readme = template;
    let d = cards.devices.iter().find(|d| d.id == text("device")).unwrap();
    let layout = cards.layout_of(d).unwrap();
    let readme = cards.readme(d, layout).unwrap();

    let firmware: Vec<Firmware> = list
        .iter()
        .map(|f| fixture_firmware(f, &fw_template))
        .collect();
    let refs: Vec<&Firmware> = firmware.iter().collect();
    let packs: Vec<Pack> = s["packs"]
        .as_array()
        .unwrap()
        .iter()
        .map(|p| Pack {
            id: p.as_str().unwrap().into(),
            name: "pack".into(),
            default: false,
            firmware: Vec::new(),
        })
        .collect();
    let pack_refs: Vec<&Pack> = packs.iter().collect();
    // Only `written_by` names this installer's version, not the fixture's.
    let ours = format!("\"written_by\":\"thimsy-installer {}\"", crate::INSTALLER_VERSION);
    let theirs = format!("\"written_by\":\"{}\"", text("written_by"));
    let made = String::from_utf8(cards.firmware_json(d, &pack_refs, &refs)).unwrap();
    assert_eq!(made.matches(&ours).count(), 1);
    assert_eq!(made.replace(&ours, &theirs).into_bytes(), firmware_json);

    let dirs = [Dir {
        path: "firmware".into(),
        attr: ATTR_HIDDEN | ATTR_SYSTEM,
    }];
    for case in s["cases"].as_array().unwrap() {
        let name = case["name"].as_str().unwrap();
        let spec = Spec {
            bytes: case["bytes"].as_u64().unwrap(),
            hidden_sectors: case["hidden_sectors"].as_u64().unwrap() as u32,
            label: text("label"),
            serial: s["serial"].as_u64().unwrap() as u32,
            epoch: s["epoch"].as_u64().unwrap(),
        };
        let mut files = vec![file("README.TXT", &readme, 0)];
        if case["firmware"].as_bool().unwrap() {
            for f in list {
                let path = f["path"].as_str().unwrap();
                files.push(File {
                    path: format!("firmware/{path}"),
                    len: contents[path].len() as u64,
                    data: &contents[path],
                    attr: 0,
                });
            }
            files.push(file("firmware.json", &firmware_json, ATTR_HIDDEN | ATTR_SYSTEM));
        }
        let img = fatpack::make(&spec, &files, &dirs).unwrap();
        assert_eq!(img.len() as u64, spec.bytes, "{name}");
        assert_eq!(sha256_hex(&img), case["sha256"].as_str().unwrap(), "{name}");
        let dump = String::from_utf8(fwpack(&format!("expected/{name}.sectors"))).unwrap();
        let sectors = sector_dump(&dump);
        let listed: Vec<u64> = case["sectors"]
            .as_object()
            .unwrap()
            .values()
            .map(|v| v.as_u64().unwrap())
            .collect();
        for lba in &listed {
            assert!(sectors.iter().any(|(n, _)| n == lba), "{name}: sector {lba}");
        }
        for (lba, bytes) in sectors {
            let at = lba as usize * 512;
            assert_eq!(&img[at..at + 512], &bytes[..], "{name}: sector {lba}");
        }
    }
}
