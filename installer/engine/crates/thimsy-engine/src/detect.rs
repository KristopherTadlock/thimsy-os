//! USB detection: which known devices and flashing modes are connected.

use crate::catalog::Catalog;
use anyhow::Result;
use nusb::MaybeFuture;
use serde::Serialize;

#[derive(Debug, Clone, Serialize, PartialEq, Eq)]
pub struct Seen {
    pub vidpid: String,
    pub mode: String,
    pub device: Option<String>,
    pub label: String,
    /// USB serial number string, when the device reports one without
    /// being opened. Download-mode IDs are shared across a chip family,
    /// so this (when present) is what an irreversible step binds to.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub serial: Option<String>,
}

/// Generic modes we recognise even without a catalog match.
const GENERIC: &[(u16, u16, &str, &str)] = &[
    (0x1782, 0x4d00, "download", "Unisoc download mode"),
    (0x18d1, 0x4ee0, "fastboot", "Android fastboot"),
    (0x18d1, 0xd00d, "fastboot", "Android fastboot"),
    (0x05c6, 0x9008, "edl", "Qualcomm emergency download (EDL)"),
    (0x0e8d, 0x0003, "brom", "MediaTek BootROM"),
    (0x0e8d, 0x2000, "preloader", "MediaTek preloader"),
];

pub fn classify(cat: &Catalog, vid: u16, pid: u16, product: Option<&str>) -> Option<Seen> {
    classify_serial(cat, vid, pid, product, None)
}

pub fn classify_serial(
    cat: &Catalog,
    vid: u16,
    pid: u16,
    product: Option<&str>,
    serial: Option<&str>,
) -> Option<Seen> {
    let vidpid = format!("{vid:04x}:{pid:04x}");
    // Flashing-mode IDs are shared by every device on a chip family, so only
    // name the device when exactly one catalog entry uses the ID.
    let owners: Vec<_> = cat
        .devices
        .iter()
        .filter_map(|d| {
            d.identify
                .usb
                .iter()
                .find(|u| u.vid == vid && u.pid == pid)
                .map(|u| (d, u))
        })
        .collect();
    if let Some((d, u)) = owners.first() {
        let device = (owners.len() == 1).then(|| d.id.clone());
        return Some(Seen {
            vidpid,
            mode: u.mode.clone(),
            device,
            label: u.label.clone(),
            serial: serial.map(str::to_string),
        });
    }
    for d in &cat.devices {
        if let (Some(m), Some(p)) = (&d.identify.adb_model, product) {
            if p == m {
                return Some(Seen {
                    vidpid,
                    mode: "adb".into(),
                    device: Some(d.id.clone()),
                    label: format!("{} (Android)", d.name),
                    serial: serial.map(str::to_string),
                });
            }
        }
    }
    GENERIC
        .iter()
        .find(|g| g.0 == vid && g.1 == pid)
        .map(|g| Seen {
            vidpid,
            mode: g.2.into(),
            device: None,
            label: g.3.into(),
            serial: serial.map(str::to_string),
        })
}

/// (vendor ID, product ID, product string, serial string) of a
/// connected USB device.
pub type UsbDevice = (u16, u16, Option<String>, Option<String>);

/// Every USB device connected.
fn list() -> Result<Vec<UsbDevice>> {
    if let Some(fake) = test_devices() {
        return fake;
    }
    Ok(nusb::list_devices()
        .wait()?
        .map(|i| {
            (
                i.vendor_id(),
                i.product_id(),
                i.product_string().map(str::to_string),
                i.serial_number().map(str::to_string),
            )
        })
        .collect())
}

/// (vendor ID, product ID) of every USB device connected, whether or not
/// this user may open it.
pub fn scan_ids() -> Result<Vec<(u16, u16)>> {
    Ok(list()?.into_iter().map(|(v, p, _, _)| (v, p)).collect())
}

pub fn scan(cat: &Catalog) -> Result<Vec<Seen>> {
    let mut out = Vec::new();
    for (vid, pid, product, serial) in list()? {
        if let Some(s) = classify_serial(cat, vid, pid, product.as_deref(), serial.as_deref()) {
            out.push(s);
        }
    }
    out.sort_by(|a, b| a.vidpid.cmp(&b.vidpid));
    Ok(out)
}

/// Connected devices in `d`'s download mode (by USB ID; the ID is shared
/// across the chip family, so callers that act irreversibly also check
/// how many there are and bind to the serial when one is reported).
pub fn seen_download(cat: &Catalog, d: &crate::catalog::Device) -> Result<Vec<Seen>> {
    let ids: Vec<String> = d
        .identify
        .usb
        .iter()
        .filter(|u| u.mode == "download")
        .map(|u| format!("{:04x}:{:04x}", u.vid, u.pid))
        .collect();
    Ok(scan(cat)?
        .into_iter()
        .filter(|s| s.mode == "download" && ids.contains(&s.vidpid))
        .collect())
}

#[cfg(not(test))]
fn test_devices() -> Option<Result<Vec<UsbDevice>>> {
    None
}

// Kept last: `dev i18n-strings` stops reading a file at its first test-only
// item.

#[cfg(test)]
fn test_devices() -> Option<Result<Vec<UsbDevice>>> {
    if test::FAIL.with(|f| f.get()) {
        return Some(Err(anyhow::anyhow!("USB devices can't be listed (test)")));
    }
    if let Some(next) = test::SCANS.with(|s| s.borrow_mut().pop_front()) {
        return Some(Ok(next));
    }
    test::DEVICES.with(|d| d.borrow().clone()).map(Ok)
}

/// Test hooks, per thread: the USB devices [`scan`] sees, after the
/// queued ones (one per scan), or (FAIL) that they can't be listed.
#[cfg(test)]
pub(crate) mod test {
    use std::cell::{Cell, RefCell};
    use std::collections::VecDeque;
    thread_local! {
        pub static FAIL: Cell<bool> = const { Cell::new(false) };
        pub static DEVICES: RefCell<Option<Vec<super::UsbDevice>>> = const { RefCell::new(None) };
        pub static SCANS: RefCell<VecDeque<Vec<super::UsbDevice>>> = const { RefCell::new(VecDeque::new()) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn classifies_known_ids() {
        let cat = Catalog::bundled().unwrap();
        let s = classify(&cat, 0x1782, 0x4d00, None).unwrap();
        assert_eq!(s.mode, "download");
        // The RG Cube and RG556 share Unisoc's download-mode ID.
        assert_eq!(s.device, None);
        assert_eq!(classify(&cat, 0x05c6, 0x9008, None).unwrap().mode, "edl");
        assert!(classify(&cat, 0x1234, 0x5678, None).is_none());
    }
}
