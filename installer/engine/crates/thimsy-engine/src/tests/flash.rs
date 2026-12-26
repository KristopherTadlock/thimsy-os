//! The real RG Cube recipe against the bundled catalog (no firmware needed).
use crate::catalog::{Catalog, Device, Flash};
use crate::detect;
use crate::flash::{self, Mode};
use crate::pac::{Entry, Pac, REST_OF_DISK};
use crate::testutil::config_xml_with_table;
use std::path::Path;

#[test]
fn rg_cube_recipe_never_writes_device_unique_partitions() {
    let c = Catalog::bundled().unwrap();
    let d = c.device("anbernic-rg-cube").unwrap();
    let f = d.flash.as_ref().unwrap();
    for p in ["Persist", "calinv", "isedata", "UserData"] {
        assert!(
            f.never_write.iter().any(|x| x == p),
            "{p} must be in never_write"
        );
    }
    assert_eq!(
        f.update,
        [
            "Super",
            "VENDORBOOT",
            "VENDORBOOT_B",
            "DTBO",
            "DTBO_B",
            "BootLogo",
            "Fastboot_Logo"
        ]
    );
    assert_eq!(
        f.writes_update,
        [
            "logo",
            "fbootlogo",
            "vendor_boot_a",
            "vendor_boot_b",
            "dtbo_a",
            "dtbo_b",
            "super"
        ]
    );
    // An update writes the dtbo (the USB-C dock fix) instead of requiring
    // the stock one; the rest of the boot chain is still checked.
    assert!(!f.update_check.iter().any(|e| e.starts_with("DTBO")));
    for e in ["BOOT", "INITBOOT", "DTB", "DTB_B", "VBMETA"] {
        assert!(f.update_check.iter().any(|x| x == e), "{e} is checked");
    }
    assert_eq!(f.erase_full, ["userdata", "metadata"]);
    // The boot-area loaders aren't in the PAC's partition table.
    assert_eq!(f.unchecked_partitions, ["splloader", "splloader_bak"]);
    // Its sizes come in 8 KiB units (prodnv: 8192 for 64 MiB).
    assert!(f.partition_list_4k);
    assert!(
        Mode::parse("full").is_ok() && Mode::parse("update").is_ok() && Mode::parse("x").is_err()
    );
}

/// An update plan for the real RG Cube recipe, on a synthetic PAC with the
/// RG Cube's entries for it: the spd_dump command writes both dtbo slots and
/// never reads a dtbo back, but still reads back the rest of the boot chain
/// (e2e.sh checks the same on the real firmware, when it is given it).
#[test]
fn rg_cube_update_writes_dtbo_and_reads_back_the_rest() {
    use crate::pac;
    use crate::testutil::*;
    let c = Catalog::bundled().unwrap();
    let d = c.device("anbernic-rg-cube").unwrap();
    let f = d.flash.as_ref().unwrap();
    let written: &[(&str, &str)] = &[
        ("VENDORBOOT", "vendor_boot_a"),
        ("VENDORBOOT_B", "vendor_boot_b"),
        ("DTBO", "dtbo_a"),
        ("DTBO_B", "dtbo_b"),
        ("BootLogo", "logo"),
        ("Fastboot_Logo", "fbootlogo"),
        ("Super", "super"),
    ];
    // update_check's entries and their partitions (BOOT_B: boot_b, INITBOOT: init_boot_a).
    let checked: Vec<(String, String)> = f
        .update_check
        .iter()
        .map(|id| {
            let (stem, slot) = match id.strip_suffix("_B") {
                Some(s) => (s, "b"),
                None => (id.as_str(), "a"),
            };
            let block = match stem {
                "INITBOOT" => "init_boot".to_string(),
                s => s.to_ascii_lowercase(),
            };
            (id.clone(), format!("{block}_{slot}"))
        })
        .collect();
    let never: Vec<(String, String)> = f
        .never_write
        .iter()
        .map(|n| (n.clone(), n.to_ascii_lowercase()))
        .collect();
    let mut files: Vec<(&str, &str, Option<&str>, u64, bool)> = vec![
        ("FDL", "FDL", None, 0x65000800, false),
        ("FDL2", "NAND_FDL", None, 0xb4fffe00, false),
        ("SPLLoader", "UBOOT_LOADER2", Some("splloader"), 0, false),
        (
            "SPLLoader_bak",
            "UBOOT_LOADER2",
            Some("splloader_bak"),
            0,
            false,
        ),
        ("ProdNV", "CODE2", Some("prodnv"), 0, true),
    ];
    let mut table: Vec<(&str, u64)> = vec![("prodnv", 64)];
    for &(id, block) in written {
        files.push((id, "CODE2", Some(block), 0, false));
        table.push((block, if id == "Super" { 12 } else { 1 }));
    }
    for (id, block) in &checked {
        files.push((id.as_str(), "CODE2", Some(block.as_str()), 0, false));
        table.push((block.as_str(), 1));
    }
    for (id, block) in &never {
        files.push((id.as_str(), "CODE2", Some(block.as_str()), 0, false));
    }
    table.push(("userdata", pac::REST_OF_DISK));
    // never_write entries need no data here.
    let mut entries: Vec<E> = files
        .iter()
        .enumerate()
        .map(|(i, file)| {
            let empty = never.iter().any(|(n, _)| n == file.0);
            let data = if empty {
                Vec::new()
            } else {
                pattern(4096, i as u32 + 1)
            };
            E(file.0, "img", data)
        })
        .collect();
    entries.push(E("", "cfg.xml", config_xml_with_table(&files, &table)));
    let dir = tempfile::tempdir().unwrap();
    let path = dir.path().join("cube.pac");
    std::fs::write(&path, build_pac(&entries, "v", "a")).unwrap();
    let p = Pac::open(&path).unwrap();

    let plan = flash::spd_plan(d, &p, Mode::Update).unwrap();
    let mut got: Vec<&str> = plan.writes.iter().map(|w| w.partition.as_str()).collect();
    got.sort();
    let mut want: Vec<&str> = f.writes_update.iter().map(String::as_str).collect();
    want.sort();
    assert_eq!(got, want);
    assert!(got.contains(&"dtbo_a") && got.contains(&"dtbo_b"));
    assert!(plan.erases.is_empty());
    let base: Vec<&str> = plan.base.iter().map(|b| b.partition.as_str()).collect();
    assert_eq!(base.len(), f.update_check.len());
    assert!(!base.iter().any(|b| b.starts_with("dtbo")), "{base:?}");
    for b in [
        "boot_a",
        "boot_b",
        "init_boot_a",
        "dtb_a",
        "dtb_b",
        "vbmeta_a",
        "vbmeta_system_b",
    ] {
        assert!(base.contains(&b), "{b} is read back");
    }
    let s = flash::spd_invocation(d, &plan, "backup", false).display();
    assert!(s.contains("write_part dtbo_a dtbo_a.img"), "{s}");
    assert!(s.contains("write_part dtbo_b dtbo_b.img"), "{s}");
    assert!(
        s.contains("read_part dtb_b 0 0x1000 backup/check-dtb_b.img"),
        "{s}"
    );
    assert!(!s.contains("read_part dtbo"), "{s}");
    assert!(!s.contains("erase_part"), "{s}");
}

/// One entry of the RG Cube's firmware: its ID, type, partition ("" for a
/// loader), image size, partition size in MiB (0: not in the partition
/// table), and whether the vendor's tool backs it up.
type Row = (&'static str, &'static str, &'static str, u64, u64, bool);

const MIB: u64 = 1 << 20;

/// The RG Cube's official firmware as its PAC lists it (GammaOS Next 1.2,
/// the one the catalog names). The device's own table has the same sizes.
#[rustfmt::skip]
const CUBE: &[Row] = &[
    ("FDL", "FDL", "", 54168, 0, false),
    ("FDL2", "NAND_FDL", "", 1_091_576, 0, false),
    ("ProdNV", "CODE2", "prodnv", 64 * MIB, 64, true),
    ("PhaseCheck", "CODE2", "miscdata", MIB, 1, true),
    ("misc", "CODE2", "misc", MIB, 1, false),
    ("EraseUBOOTLOG", "EraseFlash2", "uboot_log", 0, 16, false),
    ("Trustos", "CODE2", "trustos_a", 6 * MIB, 6, false),
    ("Trustos_b", "CODE2", "trustos_b", 6 * MIB, 6, false),
    ("SML", "CODE2", "sml_a", MIB, 1, false),
    ("SML_B", "CODE2", "sml_b", MIB, 1, false),
    ("UBOOTLoader", "UBOOT_LOADER2", "uboot_a", 3 * MIB, 3, false),
    ("UBOOTLoader", "UBOOT_LOADER2", "uboot_b", 3 * MIB, 3, false),
    ("BootLogo", "CODE2", "logo", 8 * MIB, 8, false),
    ("Fastboot_Logo", "CODE2", "fbootlogo", 8 * MIB, 8, false),
    ("nr_fixnv1_a", "EraseFlash2", "nr_fixnv1_a", 50 * MIB, 50, false),
    ("nr_fixnv1_b", "EraseFlash2", "nr_fixnv1_b", 50 * MIB, 50, false),
    ("nr_fixnv2_a", "EraseFlash2", "nr_fixnv2_a", 50 * MIB, 50, false),
    ("nr_fixnv2_b", "EraseFlash2", "nr_fixnv2_b", 50 * MIB, 50, false),
    ("nr_runtimenv1", "EraseFlash2", "nr_runtimenv1", 55 * MIB, 55, false),
    ("nr_runtimenv2", "EraseFlash2", "nr_runtimenv2", 55 * MIB, 55, false),
    ("Persist", "YAFFS_IMG2", "persist", 2 * MIB, 2, false),
    ("Modem_GNSS", "CODE2", "nr_modem_a", 50 * MIB, 50, false),
    ("Modem_GNSS_B", "CODE2", "nr_modem_b", 50 * MIB, 50, false),
    ("Modem_LTE_DELTANV", "CODE2", "nr_deltanv_a", MIB, 1, false),
    ("Modem_LTE_DELTANV_B", "CODE2", "nr_deltanv_b", MIB, 1, false),
    ("Modem_LTE", "CODE2", "nr_phy_a", 50 * MIB, 50, false),
    ("Modem_LTE_B", "CODE2", "nr_phy_b", 50 * MIB, 50, false),
    ("DSP_LTE_AG", "CODE2", "l_agdsp_a", 6 * MIB, 6, false),
    ("DSP_LTE_AG_B", "CODE2", "l_agdsp_b", 6 * MIB, 6, false),
    ("DFS", "CODE2", "pm_sys_a", MIB, 1, false),
    ("DFS_B", "CODE2", "pm_sys_b", MIB, 1, false),
    ("ch_sys_a", "CODE2", "ch_sys_a", 16 * MIB, 16, false),
    ("ch_sys_b", "CODE2", "ch_sys_b", 16 * MIB, 16, false),
    ("Teecfg", "CODE2", "teecfg_a", MIB, 1, false),
    ("Teecfg_b", "CODE2", "teecfg_b", MIB, 1, false),
    ("HYPERVSIOR", "CODE2", "hypervsior_a", 10 * MIB, 10, false),
    ("HYPERVSIOR_B", "CODE2", "hypervsior_b", 10 * MIB, 10, false),
    ("BOOT", "CODE2", "boot_a", 64 * MIB, 64, false),
    ("BOOT_B", "CODE2", "boot_b", 64 * MIB, 64, false),
    ("VENDORBOOT", "CODE2", "vendor_boot_a", 100 * MIB, 100, false),
    ("VENDORBOOT_B", "CODE2", "vendor_boot_b", 100 * MIB, 100, false),
    ("INITBOOT", "CODE2", "init_boot_a", 8 * MIB, 8, false),
    ("INITBOOT_B", "CODE2", "init_boot_b", 8 * MIB, 8, false),
    ("DTB", "CODE2", "dtb_a", 8 * MIB, 8, false),
    ("DTB_B", "CODE2", "dtb_b", 8 * MIB, 8, false),
    ("DTBO", "CODE2", "dtbo_a", 8 * MIB, 8, false),
    ("DTBO_B", "CODE2", "dtbo_b", 8 * MIB, 8, false),
    ("Super", "YAFFS_IMG2", "super", 5600 * MIB, 5600, false),
    ("Cache", "YAFFS_IMG2", "cache", 64 * MIB, 64, false),
    ("BLACKBOX", "CODE2", "blackbox", 500 * MIB, 500, false),
    ("VBMETA", "CODE2", "vbmeta_a", MIB, 1, false),
    ("VBMETA_B", "CODE2", "vbmeta_b", MIB, 1, false),
    ("EraseMetadata", "EraseFlash2", "metadata", 0, 64, false),
    ("sysdumpdb", "CODE2", "sysdumpdb", 10 * MIB, 10, false),
    ("VBMETA_SYSTEM", "CODE2", "vbmeta_system_a", MIB, 1, false),
    ("VBMETA_SYSTEM_B", "CODE2", "vbmeta_system_b", MIB, 1, false),
    ("VBMETA_VENDOR", "CODE2", "vbmeta_vendor_a", MIB, 1, false),
    ("VBMETA_VENDOR_B", "CODE2", "vbmeta_vendor_b", MIB, 1, false),
    ("VBMETA_SYSTEM_EXT", "CODE2", "vbmeta_system_ext_a", MIB, 1, false),
    ("VBMETA_SYSTEM_EXT_B", "CODE2", "vbmeta_system_ext_b", MIB, 1, false),
    ("VBMETA_PRODUCT", "CODE2", "vbmeta_product_a", MIB, 1, false),
    ("VBMETA_PRODUCT_B", "CODE2", "vbmeta_product_b", MIB, 1, false),
    ("VBMETA_ODM", "CODE2", "vbmeta_odm_a", MIB, 1, false),
    ("VBMETA_ODM_B", "CODE2", "vbmeta_odm_b", MIB, 1, false),
    ("AVBMETA_RS", "CODE2", "avbmeta_rs_a", MIB, 1, false),
    ("AVBMETA_RS_B", "CODE2", "avbmeta_rs_b", MIB, 1, false),
    ("COMMON_RS1", "CODE2", "common_rs1_a", 8 * MIB, 8, false),
    ("COMMON_RS1_B", "CODE2", "common_rs1_b", 8 * MIB, 8, false),
    ("COMMON_RS2", "CODE2", "common_rs2_a", 16 * MIB, 16, false),
    ("COMMON_RS2_B", "CODE2", "common_rs2_b", 16 * MIB, 16, false),
    ("ise_a", "CODE2", "ise_a", 4 * MIB, 4, false),
    ("ise_b", "CODE2", "ise_b", 4 * MIB, 4, false),
    ("isedata", "CODE2", "isedata", 34 * MIB, 34, false),
    ("calinv", "CODE2", "calinv", 15 * MIB, 15, false),
    ("UserData", "YAFFS_IMG2", "userdata", 2_261_268, REST_OF_DISK, false),
    ("SPLLoader", "UBOOT_LOADER2", "splloader", 4 * MIB, 0, false),
    ("SPLLoader_bak", "UBOOT_LOADER2", "splloader_bak", 4 * MIB, 0, false),
];

/// What a full install ran on the RG Cube before the plan's checks of sizes
/// and names were added (from a run's log), and the question about reading
/// back what was written.
const CUBE_FULL: &str = "\
    spd_dump --wait 300 keep_charge 1 fdl fdl.img 0x65000800 fdl fdl2.img 0xb4fffe00 \
    partition_list_4k backup/device-partitions.xml read_part prodnv 0 0x4000000 \
    backup/prodnv.img read_part miscdata 0 0x100000 backup/miscdata.img write_part misc \
    misc.img write_part trustos_a trustos_a.img write_part trustos_b trustos_b.img \
    write_part sml_a sml_a.img write_part sml_b sml_b.img write_part uboot_a \
    uboot_a.img write_part uboot_b uboot_b.img write_part logo logo.img write_part \
    fbootlogo fbootlogo.img write_part nr_modem_a nr_modem_a.img write_part nr_modem_b \
    nr_modem_b.img write_part nr_deltanv_a nr_deltanv_a.img write_part nr_deltanv_b \
    nr_deltanv_b.img write_part nr_phy_a nr_phy_a.img write_part nr_phy_b nr_phy_b.img \
    write_part l_agdsp_a l_agdsp_a.img write_part l_agdsp_b l_agdsp_b.img write_part \
    pm_sys_a pm_sys_a.img write_part pm_sys_b pm_sys_b.img write_part ch_sys_a \
    ch_sys_a.img write_part ch_sys_b ch_sys_b.img write_part teecfg_a teecfg_a.img \
    write_part teecfg_b teecfg_b.img write_part hypervsior_a hypervsior_a.img \
    write_part hypervsior_b hypervsior_b.img write_part boot_a boot_a.img write_part \
    boot_b boot_b.img write_part vendor_boot_a vendor_boot_a.img write_part \
    vendor_boot_b vendor_boot_b.img write_part init_boot_a init_boot_a.img write_part \
    init_boot_b init_boot_b.img write_part dtb_a dtb_a.img write_part dtb_b dtb_b.img \
    write_part dtbo_a dtbo_a.img write_part dtbo_b dtbo_b.img write_part super \
    super.img write_part cache cache.img write_part vbmeta_a vbmeta_a.img write_part \
    vbmeta_b vbmeta_b.img write_part vbmeta_system_a vbmeta_system_a.img write_part \
    vbmeta_system_b vbmeta_system_b.img write_part vbmeta_vendor_a vbmeta_vendor_a.img \
    write_part vbmeta_vendor_b vbmeta_vendor_b.img write_part vbmeta_system_ext_a \
    vbmeta_system_ext_a.img write_part vbmeta_system_ext_b vbmeta_system_ext_b.img \
    write_part vbmeta_product_a vbmeta_product_a.img write_part vbmeta_product_b \
    vbmeta_product_b.img write_part vbmeta_odm_a vbmeta_odm_a.img write_part \
    vbmeta_odm_b vbmeta_odm_b.img write_part avbmeta_rs_a avbmeta_rs_a.img write_part \
    avbmeta_rs_b avbmeta_rs_b.img write_part common_rs1_a common_rs1_a.img write_part \
    common_rs1_b common_rs1_b.img write_part common_rs2_a common_rs2_a.img write_part \
    common_rs2_b common_rs2_b.img write_part ise_a ise_a.img write_part ise_b ise_b.img \
    write_part splloader splloader.img write_part splloader_bak splloader_bak.img \
    erase_part userdata erase_part metadata ask reset";

const CUBE_UPDATE: &str = "\
    spd_dump --wait 300 keep_charge 1 fdl fdl.img 0x65000800 fdl fdl2.img 0xb4fffe00 \
    partition_list_4k backup/device-partitions.xml read_part prodnv 0 0x4000000 \
    backup/prodnv.img read_part miscdata 0 0x100000 backup/miscdata.img read_part \
    boot_a 0 0x4000000 backup/check-boot_a.img read_part boot_b 0 0x4000000 \
    backup/check-boot_b.img read_part init_boot_a 0 0x800000 \
    backup/check-init_boot_a.img read_part init_boot_b 0 0x800000 \
    backup/check-init_boot_b.img read_part dtb_a 0 0x800000 backup/check-dtb_a.img \
    read_part dtb_b 0 0x800000 backup/check-dtb_b.img read_part vbmeta_a 0 0x100000 \
    backup/check-vbmeta_a.img read_part vbmeta_b 0 0x100000 backup/check-vbmeta_b.img \
    read_part vbmeta_system_a 0 0x100000 backup/check-vbmeta_system_a.img read_part \
    vbmeta_system_b 0 0x100000 backup/check-vbmeta_system_b.img read_part \
    vbmeta_vendor_a 0 0x100000 backup/check-vbmeta_vendor_a.img read_part \
    vbmeta_vendor_b 0 0x100000 backup/check-vbmeta_vendor_b.img read_part \
    vbmeta_system_ext_a 0 0x100000 backup/check-vbmeta_system_ext_a.img read_part \
    vbmeta_system_ext_b 0 0x100000 backup/check-vbmeta_system_ext_b.img read_part \
    vbmeta_product_a 0 0x100000 backup/check-vbmeta_product_a.img read_part \
    vbmeta_product_b 0 0x100000 backup/check-vbmeta_product_b.img read_part \
    vbmeta_odm_a 0 0x100000 backup/check-vbmeta_odm_a.img read_part vbmeta_odm_b 0 \
    0x100000 backup/check-vbmeta_odm_b.img write_part logo logo.img write_part \
    fbootlogo fbootlogo.img write_part vendor_boot_a vendor_boot_a.img write_part \
    vendor_boot_b vendor_boot_b.img write_part dtbo_a dtbo_a.img write_part dtbo_b \
    dtbo_b.img write_part super super.img ask reset";

/// A PAC with these entries. Only its config can be read: the images are
/// just their sizes.
fn pac_of(dir: &Path, rows: &[Row]) -> Pac {
    let mut files: Vec<(&str, &str, Option<&str>, u64, bool)> = Vec::new();
    let mut table: Vec<(&str, u64)> = Vec::new();
    let mut entries: Vec<Entry> = Vec::new();
    for &(id, kind, partition, size, mib, backup) in rows {
        let address = match id {
            "FDL" => 0x65000800,
            "FDL2" => 0xb4fffe00,
            _ => 0,
        };
        let block = Some(partition).filter(|p| !p.is_empty());
        files.push((id, kind, block, address, backup));
        if mib > 0 {
            table.push((partition, mib));
        }
        entries.push(Entry {
            index: entries.len(),
            id: id.to_string(),
            file: format!("{id}.img"),
            size,
            offset: 0,
        });
    }
    let xml = config_xml_with_table(&files, &table);
    let path = dir.join("cube.xml");
    std::fs::write(&path, &xml).unwrap();
    entries.push(Entry {
        index: entries.len(),
        id: String::new(),
        file: "cfg.xml".to_string(),
        size: xml.len() as u64,
        offset: 0,
    });
    Pac {
        path,
        header: Vec::new(),
        entries,
        len: xml.len() as u64,
    }
}

/// The RG Cube's firmware with one entry changed.
fn cube_with(id: &str, change: impl Fn(&mut Row)) -> Vec<Row> {
    let mut rows = CUBE.to_vec();
    change(rows.iter_mut().find(|r| r.0 == id).unwrap());
    rows
}

/// Why the plan for this firmware and recipe is refused.
fn refused(d: &Device, rows: &[Row], mode: Mode) -> String {
    let dir = tempfile::tempdir().unwrap();
    let p = pac_of(dir.path(), rows);
    let err = flash::spd_plan(d, &p, mode).unwrap_err();
    format!("{err:#}")
}

/// The bundled RG Cube recipe with one change.
fn recipe_with(change: impl Fn(&mut Flash)) -> Device {
    let c = Catalog::bundled().unwrap();
    let mut d = c.device("anbernic-rg-cube").unwrap().clone();
    change(d.flash.as_mut().unwrap());
    d
}

fn rename(names: &mut [String], from: &str, to: &str) {
    for n in names.iter_mut().filter(|n| n.as_str() == from) {
        *n = to.to_string();
    }
}

/// Every check of the plan lets the real firmware through, and what
/// spd_dump is told to do stays exactly what it was.
#[test]
fn the_real_rg_cube_firmware_installs_as_before() {
    let d = recipe_with(|_| {});
    let dir = tempfile::tempdir().unwrap();
    let p = pac_of(dir.path(), CUBE);
    let full = flash::spd_plan(&d, &p, Mode::Full).unwrap();
    let inv = flash::spd_invocation(&d, &full, "backup", false);
    assert_eq!(inv.display(), CUBE_FULL);
    assert_eq!(inv.stdin.len(), 62, "59 writes, 2 erases and the ask");
    let mib = |p: &flash::SpdPlan| p.read_back.iter().map(|w| w.bytes).sum::<u64>() / MIB;
    assert_eq!((full.read_back.len(), mib(&full)), (22, 388));
    let update = flash::spd_plan(&d, &p, Mode::Update).unwrap();
    let inv = flash::spd_invocation(&d, &update, "backup", false);
    assert_eq!(inv.display(), CUBE_UPDATE);
    let read_back: Vec<&str> = update.read_back.iter().map(|w| &w.partition[..]).collect();
    assert_eq!(
        read_back,
        ["vendor_boot_a", "vendor_boot_b", "dtbo_a", "dtbo_b"]
    );
    assert_eq!(mib(&update), 216);
    let device = p.config().unwrap().partitions;
    flash::check_device(&full.checks, &device).unwrap();
    flash::check_device(&update.checks, &device).unwrap();
}

#[test]
fn a_misspelt_read_back_entry_is_refused() {
    let d = recipe_with(|f| f.read_back.push("B00T".to_string()));
    let why = refused(&d, CUBE, Mode::Update);
    assert!(why.contains("read_back names B00T"), "{why}");
}

#[test]
fn an_image_bigger_than_its_partition_is_refused() {
    let d = recipe_with(|_| {});
    let rows = cube_with("BOOT", |r| r.3 += 1);
    let want = "boot_a is 67108865 bytes, more than its 64 MiB partition holds";
    // Written by a full install, read back by an update.
    for mode in [Mode::Full, Mode::Update] {
        let err = refused(&d, &rows, mode);
        assert!(err.contains(want), "{err}");
    }
    // A backup of a size no disk has.
    let rows = cube_with("ProdNV", |r| r.4 = 1 << 44);
    let err = refused(&d, &rows, Mode::Full);
    assert!(err.contains("prodnv has no fixed size"), "{err}");
}

#[test]
fn two_images_never_share_a_partition_or_a_file() {
    // The recipe lists the partition twice too, or it wouldn't match.
    let d = recipe_with(|f| rename(&mut f.writes_full, "boot_b", "boot_a"));
    let rows = cube_with("BOOT_B", |r| r.2 = "BOOT_A");
    let err = refused(&d, &rows, Mode::Full);
    assert!(
        err.contains("boot_a.img would be written more than once"),
        "{err}"
    );
    // A partition named like a loader.
    let d = recipe_with(|f| rename(&mut f.writes_full, "misc", "fdl2"));
    let rows = cube_with("misc", |r| r.2 = "fdl2");
    let err = refused(&d, &rows, Mode::Full);
    assert!(
        err.contains("fdl2.img would be written more than once"),
        "{err}"
    );
    // Two backups whose names differ only by case.
    let d = recipe_with(|_| {});
    let rows = cube_with("PhaseCheck", |r| r.2 = "PRODNV");
    let err = refused(&d, &rows, Mode::Full);
    assert!(
        err.contains("prodnv.img would be read more than once"),
        "{err}"
    );
}

#[test]
fn an_erase_never_hits_what_is_written_or_never_written() {
    for (name, want) in [
        ("isedata", "refusing to erase isedata"),
        ("SYSDUMPDB", "refusing to erase SYSDUMPDB"),
        ("Super", "super would be written or erased more than once"),
        ("userdata", "userdata would be written or erased more"),
    ] {
        let d = recipe_with(|f| f.erase_full.push(name.to_string()));
        let err = refused(&d, CUBE, Mode::Full);
        assert!(err.contains(want), "{name}: {err}");
    }
}

#[test]
fn never_write_protects_the_partition_from_every_entry() {
    let d = recipe_with(|f| rename(&mut f.writes_full, "ise_b", "isedata"));
    let rows = cube_with("ise_b", |r| r.2 = "isedata");
    let err = refused(&d, &rows, Mode::Full);
    assert!(err.contains("refusing to write isedata"), "{err}");
}

/// Backups and an update's base are read into files named after partitions
/// the firmware's own config lists.
#[test]
fn a_partition_name_is_never_a_path() {
    let d = recipe_with(|_| {});
    for name in [
        "x/../../../../victim",
        "..\\victim",
        "..",
        "C:victim",
        "-boot",
        "nul",
        "boot a",
        "bööt",
    ] {
        let want = format!("names a partition {name:?}");
        let rows = cube_with("PhaseCheck", |r| r.2 = name);
        let err = refused(&d, &rows, Mode::Full);
        assert!(err.contains(&want), "{err}");
        let rows = cube_with("VBMETA_ODM", |r| r.2 = name);
        let err = refused(&d, &rows, Mode::Update);
        assert!(err.contains(&want), "{err}");
    }
}

/// A file that happens to be called like a loader isn't sent in its place.
#[test]
fn a_loader_is_found_by_its_id_only() {
    let d = recipe_with(|_| {});
    let dir = tempfile::tempdir().unwrap();
    let mut rows = CUBE.to_vec();
    let misc = rows.iter().position(|r| r.0 == "misc").unwrap();
    rows.swap(0, misc);
    let mut p = pac_of(dir.path(), &rows);
    p.entries[0].file = "FDL".to_string();
    assert_eq!(p.find("FDL").unwrap().id, "misc", "a lookup by name or ID");
    let plan = flash::spd_plan(&d, &p, Mode::Full).unwrap();
    let fdl = &plan.fdl[0];
    assert_eq!((fdl.index, fdl.address), (misc, 0x65000800));
    assert_eq!(p.entries[fdl.index].id, "FDL");
}

#[test]
fn unlock_routes() {
    let asked = crate::awake::test::asked;
    let before = asked();
    let c = Catalog::bundled().unwrap();
    let rep =
        crate::events::Reporter::new(std::sync::Arc::new(crate::events::MemorySink::default()));
    let err = flash::unlock(&c, "anbernic-rg-cube", &rep).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, crate::Code::UnlockGuided);
    // Route none.
    flash::unlock(&c, "anbernic-rg557", &rep).unwrap();
    // Neither writes anything: the computer may sleep.
    assert_eq!(asked(), before);
}

/// Held while fastboot runs, not while the player is only told what to do.
#[cfg(unix)]
#[test]
fn the_computer_stays_awake_during_an_unlock() {
    use crate::awake::test::{held, Span};
    use std::os::unix::fs::PermissionsExt;
    let c = Catalog::bundled().unwrap();
    let dir = tempfile::tempdir().unwrap();
    crate::tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = Some(dir.path().to_path_buf()));
    let unlock = |script: &str| {
        let exe = dir.path().join("fastboot");
        std::fs::write(&exe, script).unwrap();
        std::fs::set_permissions(&exe, std::fs::Permissions::from_mode(0o755)).unwrap();
        let (rep, span) = Span::reporter();
        let r = flash::unlock(&c, "retroid-pocket-4-pro", &rep);
        assert_eq!(span.at("confirm_unlock"), Some(false));
        assert_eq!(span.at("unlocking"), Some(true));
        assert!(!held());
        r
    };
    unlock("#!/bin/sh\necho unlocking\n").unwrap();
    // The device said no: let go all the same.
    let err = unlock("#!/bin/sh\necho unlocking\nexit 1\n").unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, crate::Code::ToolFailed);
    crate::tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = None);
}

#[test]
fn detect_names_generic_modes() {
    let c = Catalog::bundled().unwrap();
    assert_eq!(
        detect::classify(&c, 0x18d1, 0x4ee0, None).unwrap().mode,
        "fastboot"
    );
    assert_eq!(
        detect::classify(&c, 0x0e8d, 0x2000, None).unwrap().mode,
        "preloader"
    );
    let adb = detect::classify(&c, 0x1234, 0x0001, Some("RG Cube")).unwrap();
    assert_eq!(
        (adb.mode.as_str(), adb.device.as_deref()),
        ("adb", Some("anbernic-rg-cube"))
    );
}

/// What is backed up is the device's own data: never written or erased,
/// whatever its partition is called.
#[test]
fn a_backed_up_partition_is_never_written_or_erased() {
    let rows = cube_with("PhaseCheck", |r| r.2 = "devinfo");
    let d = recipe_with(|f| f.erase_full.push("DevInfo".to_string()));
    let err = refused(&d, &rows, Mode::Full);
    assert!(
        err.contains("refusing to erase protected partition DevInfo"),
        "{err}"
    );
    let d = recipe_with(|f| rename(&mut f.writes_full, "misc", "devinfo"));
    let mut rows = rows;
    rows.iter_mut().find(|r| r.0 == "misc").unwrap().2 = "devinfo";
    let err = refused(&d, &rows, Mode::Full);
    assert!(
        err.contains("refusing to write protected partition devinfo"),
        "{err}"
    );
}
