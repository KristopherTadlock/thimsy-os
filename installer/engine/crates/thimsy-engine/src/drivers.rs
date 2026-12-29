//! USB access for the flashing tools. Windows needs a driver for the
//! device's download mode that `spd_dump` can use: Unisoc's own ("SPRD U2S
//! Diag", sprdvcom; unlocking needs it too) or WinUSB. When neither is
//! installed, the bundled Unisoc driver package is, behind one UAC prompt.
//! Another maker's driver for it is replaced only when the user says so.
//! Linux needs a udev rule that lets the user at the computer open the
//! device, written once through `pkexec`; nothing is set up for a remote
//! session. macOS needs nothing.

use crate::catalog::{Device, UsbId};
use crate::error::{Code, EngineError};
use crate::events::Reporter;
use crate::host::Host;
use crate::i18n::tr;
use anyhow::Result;
use serde::Serialize;
use std::path::{Path, PathBuf};

#[derive(Debug, Serialize)]
pub struct DriverStatus {
    pub status: &'static str, // ok | missing | not_required
    pub detail: String,
}

/// Where udev reads rules from (Linux), the first to win first.
pub const UDEV_RULE_DIRS: &[&str] = &[
    "/etc/udev/rules.d",
    "/run/udev/rules.d",
    "/usr/local/lib/udev/rules.d",
    "/usr/lib/udev/rules.d",
    "/lib/udev/rules.d",
];

/// The rule file `drivers --install` writes on Linux.
pub const UDEV_RULE_FILE: &str = "/etc/udev/rules.d/70-thimsy-installer.rules";

/// Whether this computer needs a driver (Windows, for Unisoc's download
/// mode) or a device rule (Linux, for every USB ID the catalog has) before
/// the installer can use the device. Without an ID there is nothing to
/// install or to write a rule for.
fn needs_setup(d: &Device, host: Host) -> bool {
    match host {
        Host::Windows => !usb_ids(d).is_empty(),
        Host::Linux => !d.identify.usb.is_empty(),
        _ => false,
    }
}

pub fn status(d: &Device, host: Host) -> DriverStatus {
    match host {
        Host::Windows if needs_setup(d, host) => windows_status(d),
        Host::Linux if needs_setup(d, host) => linux_status(d),
        Host::Windows | Host::Linux => DriverStatus {
            status: "not_required",
            detail: tr("The installer has nothing to set up on this computer for {name}")
                .replace("{name}", &d.name),
        },
        _ => DriverStatus {
            status: "not_required",
            detail: tr("{host} needs no driver").replace("{host}", host.display()),
        },
    }
}

/// Whether this is a PC with an ARM processor that can't talk to the
/// device: Unisoc's driver has no ARM version, and none the installer can
/// use is there already. One that is there (WinUSB) is as good as on any
/// other PC.
pub fn no_driver_for_arm(d: &Device, host: Host) -> bool {
    host == Host::Windows && needs_setup(d, host) && arm_pc() && !covered_all(&usb_ids(d))
}

/// What the user is told on such a PC.
pub fn arm_text(d: &Device) -> String {
    tr("Unisoc's USB driver has no version for this PC's ARM processor. Run Thimsy Installer on a PC with an Intel or AMD processor to install {device}.")
        .replace("{device}", &d.name)
}

/// The refusal on such a PC. It is a Windows PC already: the usual "Use a
/// Windows PC" would send the user in circles.
pub fn arm_error(d: &Device) -> anyhow::Error {
    EngineError::new(Code::UnsupportedHost, arm_text(d))
        .hint("Use a PC with an Intel or AMD processor")
        .into()
}

/// Whether this PC's own processor is ARM.
fn arm_pc() -> bool {
    test_arm().unwrap_or_else(native_arm)
}

/// Asked of Windows: the engine is an x64 program, which Windows on ARM
/// runs emulated, so neither what it was built for nor
/// `PROCESSOR_ARCHITECTURE` tells. A PC that doesn't answer isn't one.
#[cfg(windows)]
fn native_arm() -> bool {
    use windows_sys::Win32::Foundation::HANDLE;
    use windows_sys::Win32::System::Threading::GetCurrentProcess;
    // Declared here, with the machines as the plain numbers they are.
    const IMAGE_FILE_MACHINE_ARM64: u16 = 0xAA64;
    #[link(name = "kernel32")]
    extern "system" {
        fn IsWow64Process2(process: HANDLE, machine: *mut u16, native: *mut u16) -> i32;
    }
    let (mut machine, mut native) = (0u16, 0u16);
    // SAFETY: the pseudo handle needs no closing; both numbers outlive the
    // call.
    let answered = unsafe { IsWow64Process2(GetCurrentProcess(), &mut machine, &mut native) };
    answered != 0 && native == IMAGE_FILE_MACHINE_ARM64
}

#[cfg(not(windows))]
fn native_arm() -> bool {
    false
}

fn windows_status(d: &Device) -> DriverStatus {
    if covered_all(&usb_ids(d)) {
        return DriverStatus {
            status: "ok",
            detail: tr("A USB driver the installer can use is installed for {ids}")
                .replace("{ids}", &ids(d)),
        };
    }
    if arm_pc() {
        return DriverStatus {
            status: "missing",
            detail: arm_text(d),
        };
    }
    match crate::tools::locate_dir(UNISOC_DRIVER_DIR) {
        Ok(_) => DriverStatus {
            status: "missing",
            detail: tr("Unisoc's USB driver will be installed for {ids} the first time you flash")
                .replace("{ids}", &ids(d)),
        },
        Err(_) => DriverStatus {
            status: "missing",
            detail: tr("Unisoc's USB driver isn't bundled with this build. Install it from the UnisocTools of GammaOS Next's installation guide."),
        },
    }
}

fn linux_status(d: &Device) -> DriverStatus {
    let pretended = test_rule();
    if pretended.is_none() && is_root() {
        return DriverStatus {
            status: "ok",
            detail: tr("The installer runs as root, so it can open the device"),
        };
    }
    let dirs: Vec<PathBuf> = UDEV_RULE_DIRS.iter().map(PathBuf::from).collect();
    let sysfs = Path::new("/sys/bus/usb/devices");
    let nodes = Path::new("/dev/bus/usb");
    let set_up = pretended.unwrap_or_else(|| {
        rules_cover(&dirs, d, &Access::current()) && !connected_but_closed(sysfs, nodes, d)
    });
    if set_up {
        return DriverStatus {
            status: "ok",
            detail: tr("USB access is set up for {ids}").replace("{ids}", &ids(d)),
        };
    }
    DriverStatus {
        status: "missing",
        detail: tr(
            "USB access for {ids} isn't set up yet. Setting it up asks for your password once.",
        )
        .replace("{ids}", &ids(d)),
    }
}

#[cfg(unix)]
fn is_root() -> bool {
    // SAFETY: geteuid can't fail.
    unsafe { libc::geteuid() == 0 }
}

#[cfg(not(unix))]
fn is_root() -> bool {
    false
}

/// What a udev rule can give this user.
pub struct Access {
    /// The groups the engine runs in (a group joined since the login
    /// doesn't count yet).
    pub groups: Vec<String>,
    /// Whether a login manager hands devices to the user at the computer:
    /// `TAG+="uaccess"` does nothing without one.
    pub seats: bool,
}

impl Access {
    fn current() -> Access {
        let text = std::fs::read_to_string("/etc/group").unwrap_or_default();
        Access {
            groups: group_names(&text, &group_ids()),
            seats: Path::new("/run/systemd/seats").is_dir(),
        }
    }
}

#[cfg(unix)]
fn group_ids() -> Vec<u32> {
    // SAFETY: a size of 0 only asks how many there are; the buffer is as
    // long as passed.
    unsafe {
        let n = libc::getgroups(0, std::ptr::null_mut()).max(0);
        let mut gids: Vec<u32> = vec![0; n as usize];
        let n = libc::getgroups(n, gids.as_mut_ptr()).max(0);
        gids.truncate(n as usize);
        gids.push(libc::getegid());
        gids
    }
}

#[cfg(not(unix))]
fn group_ids() -> Vec<u32> {
    Vec::new()
}

/// The names `/etc/group`'s `text` has for `gids`.
fn group_names(text: &str, gids: &[u32]) -> Vec<String> {
    text.lines()
        .filter_map(|l| {
            let mut fields = l.split(':');
            let name = fields.next()?;
            let gid = fields.nth(1)?.parse().ok()?;
            gids.contains(&gid).then(|| name.to_string())
        })
        .collect()
}

/// Whether a device of these IDs is connected and this user may not open
/// it, whatever the rules say (`sysfs` and `nodes`: where Linux lists USB
/// devices, and has their files).
fn connected_but_closed(sysfs: &Path, nodes: &Path, d: &Device) -> bool {
    for dev in std::fs::read_dir(sysfs).into_iter().flatten().flatten() {
        let read = |name: &str| {
            let text = std::fs::read_to_string(dev.path().join(name));
            text.unwrap_or_default().trim().to_string()
        };
        let id = format!("{}:{}", read("idVendor"), read("idProduct"));
        if !ids(d).split(", ").any(|ours| ours == id) {
            continue;
        }
        let node = nodes.join(format!("{:0>3}/{:0>3}", read("busnum"), read("devnum")));
        let opened = std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .open(node);
        if opened.is_err_and(|e| e.kind() == std::io::ErrorKind::PermissionDenied) {
            return true;
        }
    }
    false
}

/// Whether the udev rules in `dirs` let this user open the device: for
/// each of its USB IDs, one rule that matches it and gives access. A file
/// hides those of the same name in later folders, as in udev. A rule this
/// can't tell about doesn't count: asking for the password once more is
/// better than saying "set up" when it isn't.
pub fn rules_cover(dirs: &[PathBuf], d: &Device, access: &Access) -> bool {
    let mut files = std::collections::BTreeMap::new();
    for dir in dirs {
        for e in std::fs::read_dir(dir).into_iter().flatten().flatten() {
            let name = e.file_name().to_string_lossy().into_owned();
            if !name.ends_with(".rules") || files.contains_key(&name) {
                continue;
            }
            // What isn't a file (a link to /dev/null) hides others too.
            let p = e.path();
            let text = if p.is_file() {
                std::fs::read(&p).unwrap_or_default()
            } else {
                Vec::new()
            };
            files.insert(name, String::from_utf8_lossy(&text).into_owned());
        }
    }
    !d.identify.usb.is_empty()
        && d.identify.usb.iter().all(|u| {
            files
                .iter()
                .any(|(name, text)| rules_grant(name, text, (u.vid, u.pid), access))
        })
}

/// Whether a rule in the file `name` gives access to the USB ID. Lines
/// between a GOTO and its LABEL don't count: they may be skipped.
fn rules_grant(name: &str, text: &str, id: (u16, u16), access: &Access) -> bool {
    let mut label: Option<String> = None;
    for line in text.replace("\\\n", "").lines() {
        let Some(rule) = rule_parts(line) else {
            continue;
        };
        if let Some(l) = &label {
            if !rule.iter().any(|(k, _, v)| *k == "LABEL" && v == l) {
                continue;
            }
            label = None;
        }
        if let Some((_, _, to)) = rule.iter().find(|(k, _, _)| *k == "GOTO") {
            label = Some(to.to_string());
        } else if rule_grants(name, &rule, id, access) {
            return true;
        }
    }
    false
}

/// A udev rule's parts (key, operator, value); None for a comment, and for
/// a line udev wouldn't take, such as one with a comment after the rule.
fn rule_parts(line: &str) -> Option<Vec<(&str, &str, &str)>> {
    let between = |c: char| c.is_whitespace() || c == ',';
    let mut parts = Vec::new();
    let mut rest = line.trim_matches(between);
    while !rest.is_empty() {
        let (head, after) = rest.split_once('"')?;
        let (value, after) = after.split_once('"')?;
        let head = head.trim_end();
        let op = ["==", "!=", "+=", "-=", ":=", "="]
            .into_iter()
            .find(|op| head.ends_with(op))?;
        let key = head[..head.len() - op.len()].trim_end();
        if key.is_empty() || key.contains(|c: char| c.is_whitespace() || c == '#') {
            return None;
        }
        parts.push((key, op, value));
        rest = after.trim_start_matches(between);
    }
    (!parts.is_empty()).then_some(parts)
}

/// Whether one rule matches the USB ID being plugged in, as far as its
/// conditions are known here, and gives this user access.
fn rule_grants(
    file: &str,
    rule: &[(&str, &str, &str)],
    (vid, pid): (u16, u16),
    access: &Access,
) -> bool {
    // What a USB device has before any rule says otherwise.
    let (mut mode, mut group, mut uaccess) = (0o664, None, false);
    for &(key, op, value) in rule {
        if op == "==" || op == "!=" {
            let have = match key {
                "SUBSYSTEM" | "SUBSYSTEMS" => "usb".to_string(),
                "ENV{DEVTYPE}" => "usb_device".to_string(),
                "ACTION" => "add".to_string(),
                // The kernel writes them in small letters, and udev tells
                // them apart.
                "ATTR{idVendor}" | "ATTRS{idVendor}" => format!("{vid:04x}"),
                "ATTR{idProduct}" | "ATTRS{idProduct}" => format!("{pid:04x}"),
                _ => return false,
            };
            let same = value
                .split('|')
                .any(|p| glob_matches(p.as_bytes(), have.as_bytes()));
            if same != (op == "==") {
                return false;
            }
            continue;
        }
        match key {
            "MODE" => mode = u32::from_str_radix(value, 8).unwrap_or(0),
            "GROUP" => group = Some(value),
            "TAG" if value == "uaccess" => uaccess = op != "-=",
            _ => {}
        }
    }
    // The tag is acted on in 73-seat-late.rules: later is too late.
    let seat = uaccess && access.seats && file < "73-seat-late.rules";
    let member = group.is_some_and(|g| access.groups.iter().any(|m| m == g));
    seat || (mode & 0o006) == 0o006 || (member && (mode & 0o060) == 0o060)
}

/// Shell-style matching as far as rules for USB IDs use it: `*` and `?`.
fn glob_matches(pattern: &[u8], s: &[u8]) -> bool {
    match pattern.split_first() {
        None => s.is_empty(),
        Some((b'*', rest)) => (0..=s.len()).any(|i| glob_matches(rest, &s[i..])),
        Some((b'?', rest)) => !s.is_empty() && glob_matches(rest, &s[1..]),
        Some((c, rest)) => s.first() == Some(c) && glob_matches(rest, &s[1..]),
    }
}

/// The first line of the rule file.
const UDEV_RULES_HEADER: &str =
    "# Written by Thimsy Installer: lets the logged-in user flash the device.";

/// The rule file's new text: the rules giving the logged-in user access to
/// the device's USB IDs (one line per ID), after what else is in the file
/// now (`before`): another device's rules, or an administrator's.
pub fn udev_rules(d: &Device, before: &str) -> String {
    let ours: Vec<String> = d
        .identify
        .usb
        .iter()
        .map(|u| {
            format!(
                "SUBSYSTEM==\"usb\", ATTR{{idVendor}}==\"{:04x}\", ATTR{{idProduct}}==\"{:04x}\", TAG+=\"uaccess\"",
                u.vid, u.pid
            )
        })
        .collect();
    let mut out = format!("{UDEV_RULES_HEADER}\n");
    for line in before.lines() {
        if line != UDEV_RULES_HEADER && !ours.iter().any(|o| o == line) {
            out.push_str(line);
            out.push('\n');
        }
    }
    for line in ours {
        out.push_str(&line);
        out.push('\n');
    }
    out
}

/// Text of an .inf file: UTF-16 (with a byte-order mark) or 8-bit.
pub fn decode_inf(bytes: &[u8]) -> String {
    if bytes.starts_with(&[0xFF, 0xFE]) {
        let units: Vec<u16> = bytes[2..]
            .as_chunks::<2>()
            .0
            .iter()
            .map(|c| u16::from_le_bytes(*c))
            .collect();
        return String::from_utf16_lossy(&units);
    }
    String::from_utf8_lossy(bytes).into_owned()
}

/// An .inf's lines without comments and whitespace, in capitals.
fn inf_flat(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    for line in text.lines() {
        // A semicolon starts a comment, but not inside quotes.
        let mut quoted = false;
        let code = line.chars().take_while(|&c| {
            quoted ^= c == '"';
            c != ';' || quoted
        });
        out.extend(code.filter(|c| !c.is_whitespace()));
        out.push('\n');
    }
    out.make_ascii_uppercase();
    out
}

/// Whether a flattened .inf names VID:PID itself, not only one of its
/// interfaces (`&MI_00`) or revisions (`&REV_0100`).
fn inf_names(flat: &str, vid: u16, pid: u16) -> bool {
    let id = format!("VID_{vid:04X}&PID_{pid:04X}");
    flat.match_indices(&id)
        .any(|(at, _)| !flat[at + id.len()..].starts_with('&'))
}

/// Whether an .inf installs WinUSB, and only WinUSB, for VID:PID: it names
/// the ID, includes `winusb.inf` and adds no service but WinUSB (libwdi's
/// and Zadig's packages, or any other built the same way). A vendor package
/// that merely mentions WinUSB somewhere doesn't count.
pub fn inf_is_winusb_for(text: &str, vid: u16, pid: u16) -> bool {
    inf_flat_is_winusb_for(&inf_flat(text), vid, pid)
}

fn inf_flat_is_winusb_for(t: &str, vid: u16, pid: u16) -> bool {
    let services = t.matches("ADDSERVICE=").count();
    inf_names(t, vid, pid)
        && t.contains("INCLUDE=WINUSB.INF")
        && services > 0
        && t.matches("ADDSERVICE=WINUSB,").count() == services
}

/// Whether an .inf installs Unisoc's serial driver (sprdvcom, "SPRD U2S
/// Diag") for VID:PID.
pub fn inf_is_unisoc_for(text: &str, vid: u16, pid: u16) -> bool {
    inf_flat_is_unisoc_for(&inf_flat(text), vid, pid)
}

fn inf_flat_is_unisoc_for(flat: &str, vid: u16, pid: u16) -> bool {
    inf_names(flat, vid, pid) && flat.contains("ADDSERVICE=SPRDVCOM,")
}

/// Whether an .inf gives VID:PID a driver `spd_dump` can use.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn inf_flat_covers(flat: &str, vid: u16, pid: u16) -> bool {
    inf_flat_is_unisoc_for(flat, vid, pid) || inf_flat_is_winusb_for(flat, vid, pid)
}

/// Whether an .inf has a driver for ARM PCs: Windows only takes one from a
/// section that names the processor (`[Devices.NTarm64]`). Unisoc's package
/// can be published on an ARM PC too, and does nothing there.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn inf_flat_for_arm(flat: &str) -> bool {
    flat.contains("NTARM64")
}

/// In one pass over the published packages: whether each of `ids` has a
/// driver `spd_dump` can use. Readable without admin rights; a package's
/// original name doesn't matter, so earlier installs (Unisoc's own
/// installer, Zadig) count too. On an ARM PC only packages with an ARM
/// driver do, and WinUSB the device has already.
#[cfg(windows)]
fn store_covers(ids: &[(u16, u16)]) -> Vec<bool> {
    let arm = arm_pc();
    let mut covered = vec![false; ids.len()];
    for_each_published(|_, t| {
        let flat = inf_flat(t);
        for (i, &(v, p)) in ids.iter().enumerate() {
            covered[i] |= inf_flat_covers(&flat, v, p) && (!arm || inf_flat_for_arm(&flat));
        }
    });
    if arm {
        for (i, &(v, p)) in ids.iter().enumerate() {
            covered[i] = covered[i] || has_winusb(v, p);
        }
    }
    covered
}

/// Whether Windows gave a device of VID:PID WinUSB when it was connected
/// (its own WinUSB, picked by hand in Device Manager, publishes no
/// package). Windows keeps that for every USB port the device was on.
#[cfg(windows)]
fn has_winusb(vid: u16, pid: u16) -> bool {
    use std::os::windows::process::CommandExt;
    use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;
    const USB: &str = "HKLM\\SYSTEM\\CurrentControlSet\\Enum\\USB";
    let key = format!("{USB}\\VID_{vid:04X}&PID_{pid:04X}");
    std::process::Command::new(windows_dir().join("System32\\reg.exe"))
        .args(["query", &key, "/s", "/v", "Service"])
        .stdin(std::process::Stdio::null())
        .creation_flags(CREATE_NO_WINDOW)
        .output()
        .is_ok_and(|o| names_winusb(&String::from_utf8_lossy(&o.stdout)))
}

/// Whether `reg query /v Service` lists WinUSB as a device's driver
/// (`    Service    REG_SZ    WinUSB`).
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn names_winusb(listed: &str) -> bool {
    listed.lines().any(|l| {
        let words: Vec<&str> = l.split_whitespace().collect();
        matches!(words[..], ["Service", "REG_SZ", driver] if driver.eq_ignore_ascii_case("WinUSB"))
    })
}

/// Calls `f` with the name and the text of each published third-party
/// package (`<Windows>\INF\oem*.inf`).
#[cfg(windows)]
fn for_each_published(mut f: impl FnMut(&str, &str)) {
    let Ok(files) = std::fs::read_dir(windows_dir().join("INF")) else {
        return;
    };
    for e in files.flatten() {
        let name = e.file_name().to_string_lossy().to_ascii_lowercase();
        if name.starts_with("oem") && name.ends_with(".inf") {
            if let Ok(b) = std::fs::read(e.path()) {
                f(&name, &decode_inf(&b));
            }
        }
    }
}

/// Who a driver package is from (`Provider = %Name%`, with the name under
/// `[Strings]`), as Windows shows it.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn inf_provider(text: &str) -> Option<String> {
    let value = |key: &str| {
        text.lines().find_map(|l| {
            let (k, v) = l.split_once('=')?;
            let v = v.split(';').next()?.trim().trim_matches('"').trim();
            (k.trim().eq_ignore_ascii_case(key) && !v.is_empty()).then(|| v.to_string())
        })
    };
    let name = value("Provider")?;
    match name.strip_prefix('%').and_then(|n| n.strip_suffix('%')) {
        Some(key) => value(key),
        None => Some(name),
    }
}

/// Of the published `packages` (file name, text): another maker's driver
/// for one of `ids` that none of them gives a driver `spd_dump` can use
/// (who it's from, and its file).
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn other_package(packages: &[(String, String)], ids: &[(u16, u16)]) -> Option<String> {
    let flat: Vec<String> = packages.iter().map(|(_, t)| inf_flat(t)).collect();
    ids.iter()
        .filter(|&&(v, p)| !flat.iter().any(|t| inf_flat_covers(t, v, p)))
        .find_map(|&(v, p)| {
            let at = flat
                .iter()
                .position(|t| inf_names(t, v, p) && t.contains("ADDSERVICE="))?;
            let (file, text) = &packages[at];
            Some(match inf_provider(text) {
                Some(by) => format!("{by}, {file}"),
                None => file.clone(),
            })
        })
}

/// [`other_package`] of this computer.
#[cfg(windows)]
fn published_other(ids: &[(u16, u16)]) -> Option<String> {
    let mut ours = Vec::new();
    for_each_published(|name, text| {
        let flat = inf_flat(text);
        if ids.iter().any(|&(v, p)| inf_names(&flat, v, p)) {
            ours.push((name.to_string(), text.to_string()));
        }
    });
    other_package(&ours, ids)
}

#[cfg(not(windows))]
fn published_other(_ids: &[(u16, u16)]) -> Option<String> {
    None
}

/// Another maker's driver (`driver`) has the device: what the user is asked
/// before `drivers --replace` replaces it.
pub(crate) fn other_driver_error(message: String, driver: &str) -> EngineError {
    EngineError::new(Code::OtherDriver, message)
        .hint("Windows uses another driver for the device in download mode: {driver}. If you agree, the installer replaces it with Unisoc's. The other driver stays on this computer. To go back to it later, connect the device in download mode, open it in Device Manager, choose Update driver and pick the other driver from the list.")
        .fill("{driver}", driver)
}

/// The Windows folder, from the system (not the environment).
#[cfg(windows)]
pub(crate) fn windows_dir() -> PathBuf {
    use std::os::windows::ffi::OsStringExt;
    use windows_sys::Win32::System::SystemInformation::GetSystemWindowsDirectoryW;
    let mut buf = [0u16; 512];
    // SAFETY: the buffer is as long as passed.
    let n = unsafe { GetSystemWindowsDirectoryW(buf.as_mut_ptr(), buf.len() as u32) } as usize;
    if n == 0 || n >= buf.len() {
        return PathBuf::from(r"C:\Windows");
    }
    PathBuf::from(std::ffi::OsString::from_wide(&buf[..n]))
}

/// Whether every one of `ids` has a driver `spd_dump` can use.
#[cfg(windows)]
fn covered_all(ids: &[(u16, u16)]) -> bool {
    store_covers(ids).iter().all(|&c| c)
}

#[cfg(not(windows))]
fn covered_all(_ids: &[(u16, u16)]) -> bool {
    test_driver()
}

/// The device's IDs Unisoc's driver is for: those of its download mode.
fn download_ids(d: &Device) -> impl Iterator<Item = &UsbId> {
    d.identify.usb.iter().filter(|u| u.mode == "download")
}

fn usb_ids(d: &Device) -> Vec<(u16, u16)> {
    download_ids(d).map(|u| (u.vid, u.pid)).collect()
}

fn ids(d: &Device) -> String {
    d.identify
        .usb
        .iter()
        .map(|u| format!("{:04x}:{:04x}", u.vid, u.pid))
        .collect::<Vec<_>>()
        .join(", ")
}

/// `drivers --install`: Windows installs Unisoc's driver (one UAC prompt),
/// Linux writes the udev rule (one password prompt), both also when one
/// seems to be there already; other hosts need nothing.
pub fn install_for(d: &Device, host: Host, rep: &Reporter) -> Result<()> {
    match host {
        Host::Windows if needs_setup(d, host) => install(d, true, rep),
        Host::Linux if needs_setup(d, host) => linux_install(d, rep),
        _ => {
            rep.info("No driver needed on this computer");
            Ok(())
        }
    }
}

/// `drivers --replace`, the user's yes to replacing another maker's driver
/// ([`Code::OtherDriver`]): Windows gives the device Unisoc's driver when
/// it next connects in download mode. Other hosts have nothing to replace.
pub fn replace_for(d: &Device, host: Host, rep: &Reporter) -> Result<()> {
    if host != Host::Windows || !needs_setup(d, host) {
        rep.info("No driver needed on this computer");
        return Ok(());
    }
    if arm_pc() {
        return Err(arm_error(d));
    }
    test_replace(d, rep).unwrap_or_else(|| platform_replace(d, rep))
}

/// The flash's driver step: Windows installs Unisoc's driver when no
/// driver `spd_dump` can use is there; Linux only warns when no udev rule
/// covers the device (the app offers `drivers --install`; asking for a
/// password in the middle of a flash would be a surprise); other hosts need
/// nothing. Returns whether that rule is missing, for what the flash says
/// if the device never answers.
pub fn ensure_for_flash(d: &Device, host: Host, rep: &Reporter) -> Result<bool> {
    match host {
        Host::Windows if needs_setup(d, host) => install(d, false, rep).map(|()| false),
        Host::Linux if needs_setup(d, host) => {
            let missing = linux_status(d).status != "ok";
            if missing {
                rep.warn(format!(
                    "No udev rule gives this user access to {}; if the device isn't found, set up USB access and try again",
                    ids(d)
                ));
            }
            Ok(missing)
        }
        _ => {
            rep.info("No driver needed on this computer");
            Ok(false)
        }
    }
}

/// A PowerShell single-quoted string literal. Every character PowerShell
/// treats as a single quote (`'` and U+2018 to U+201B) is doubled, so
/// nothing in `s` can end the literal.
pub fn ps_literal(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 2);
    out.push('\'');
    for c in s.chars() {
        if matches!(c, '\'' | '\u{2018}' | '\u{2019}' | '\u{201A}' | '\u{201B}') {
            out.push(c);
        }
        out.push(c);
    }
    out.push('\'');
    out
}

/// The start of every elevated script: stop on any error, `$code` 20001, the
/// administrators and SYSTEM SIDs, `New-AdminSecurity` (a protected ACL that
/// only they can change; with `$true`, signed-in users may read too) and
/// `Assert-AdminRoot`, which makes `$root` (`<ProgramData>\Thimsy
/// Installer`) a plain folder owned by Administrators or SYSTEM that nobody
/// else may change, or stops with code 20006, and `New-AdminFolder`, which
/// makes a new folder in it and checks it's what was made. Standard users
/// can create folders under ProgramData, so an existing one is never taken
/// over or re-permissioned (a junction or a user's folder there would make
/// that change something else).
pub const ADMIN_PRELUDE: &str = r#"$ErrorActionPreference = 'Stop'
$code = 20001
$admins = New-Object System.Security.Principal.SecurityIdentifier('S-1-5-32-544')
$system = New-Object System.Security.Principal.SecurityIdentifier('S-1-5-18')
function New-AdminSecurity([bool]$readable) {
  $sec = New-Object System.Security.AccessControl.DirectorySecurity
  $sec.SetAccessRuleProtection($true, $false)
  foreach ($sid in @($admins, $system)) {
    $sec.AddAccessRule((New-Object System.Security.AccessControl.FileSystemAccessRule($sid, 'FullControl', 'ContainerInherit,ObjectInherit', 'None', 'Allow')))
  }
  if ($readable) {
    $users = New-Object System.Security.Principal.SecurityIdentifier('S-1-5-11')
    $sec.AddAccessRule((New-Object System.Security.AccessControl.FileSystemAccessRule($users, 'ReadAndExecute', 'ContainerInherit,ObjectInherit', 'None', 'Allow')))
  }
  $sec.SetOwner($admins)
  return $sec
}
$root = Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'Thimsy Installer'
# A plain folder (not a junction or link) owned by Administrators or
# SYSTEM, or stop (code 20006).
function Assert-AdminOwned([string]$path) {
  $item = Get-Item -LiteralPath $path -Force
  if (-not $item.PSIsContainer -or ($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint)) {
    $script:code = 20006; throw "$path isn't a plain folder"
  }
  $owner = (Get-Acl -LiteralPath $path).GetOwner([System.Security.Principal.SecurityIdentifier])
  if ($owner -ne $admins -and $owner -ne $system) {
    $script:code = 20006; throw "$path isn't owned by administrators"
  }
}
function Assert-AdminRoot {
  if (-not (Test-Path -LiteralPath $root)) {
    # Fails when a link that leads nowhere has the name.
    try { [void][System.IO.Directory]::CreateDirectory($root, (New-AdminSecurity $false)) }
    catch { $script:code = 20006; throw }
  }
  # Checked after creating it too: someone may have made it first.
  Assert-AdminOwned $root
  # Nobody else may make or change anything in it (a folder another
  # installer made with ProgramData's inherited rights may let users).
  $trusted = @($admins, $system,
    (New-Object System.Security.Principal.SecurityIdentifier('S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')),
    (New-Object System.Security.Principal.SecurityIdentifier('S-1-3-0')))
  $writes = [int][System.Security.AccessControl.FileSystemRights]'CreateFiles, CreateDirectories, WriteAttributes, WriteExtendedAttributes, DeleteSubdirectoriesAndFiles, Delete, ChangePermissions, TakeOwnership'
  # GENERIC_ALL and GENERIC_WRITE, which rules may carry unmapped.
  $writes = $writes -bor 0x10000000 -bor 0x40000000
  foreach ($rule in (Get-Acl -LiteralPath $root).GetAccessRules($true, $true, [System.Security.Principal.SecurityIdentifier])) {
    if ($rule.AccessControlType -eq 'Allow' -and
        -not ($rule.PropagationFlags -band [System.Security.AccessControl.PropagationFlags]::InheritOnly) -and
        ([int]$rule.FileSystemRights -band $writes) -and
        -not ($trusted -contains $rule.IdentityReference)) {
      $script:code = 20006; throw "others can change $root"
    }
  }
}
# A new folder only administrators and SYSTEM can change (signed-in users
# may read it with $readable), or stop: code 20005 if it exists, 20006 if what was
# made isn't one (someone made it first).
function New-AdminFolder([string]$path, [bool]$readable) {
  if (Test-Path -LiteralPath $path) { $script:code = 20005; throw "$path already exists" }
  [void][System.IO.Directory]::CreateDirectory($path, (New-AdminSecurity $readable))
  Assert-AdminOwned $path
}
"#;

/// Why an elevated script stopped with code 20006.
pub const UNSAFE_ROOT: &str = "the Thimsy Installer folder in ProgramData isn't one only administrators control; delete it and try again";

/// A driver package: its folder, and each file's path in it and SHA-256.
pub type Package = (PathBuf, Vec<(String, String)>);

/// The bundled Unisoc driver package: a folder next to the tools.
pub const UNISOC_DRIVER_DIR: &str = "unisoc-driver";

/// Its files (as GammaOS's UnisocTools has them; signed by Microsoft).
pub const UNISOC_DRIVER_FILES: &[&str] = &[
    "sprdvcom.inf",
    "sprdvcom.cat",
    "amd64/sprdvcom.sys",
    "amd64/WdfCoInstaller01009.dll",
    "i386/sprdvcom.sys",
    "i386/WdfCoInstaller01009.dll",
];

/// The script the elevated PowerShell runs to install the driver package
/// ([`package_script`]) with Windows' own `pnputil`: exits with pnputil's
/// exit code (0 also when Windows had no device to give it to yet), or with
/// one of its own when it didn't get that far ([`install_problem`]).
pub fn driver_script(src: &Path, files: &[(String, String)]) -> String {
    package_script(
        src,
        files,
        r#"  $pnputil = Join-Path ([Environment]::SystemDirectory) 'pnputil.exe'
  $code = 20004
  & $pnputil '/add-driver' (Join-Path $pkg 'sprdvcom.inf') '/install'
  $code = $LASTEXITCODE
  # 259: installed, no device to give it to right now.
  if ($code -eq 259) { $code = 0 }
"#,
    )
}

/// The C# [`replace_script`] compiles: `[ThimsyNewDev]::Switch` gives the
/// connected devices of a hardware ID the driver of an .inf, whatever
/// Windows would choose.
const NEWDEV_CS: &str = r#"using System;
using System.Runtime.InteropServices;
public static class ThimsyNewDev {
    [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr parent, string hardwareId, string infPath, uint flags, out bool reboot);
    // FORCE | NONINTERACTIVE: replace the device's driver, and fail rather
    // than wait on a dialog nobody sees. 0, or the Windows error read right
    // after the call; -1 for a failure Windows gave no error for.
    public static int Switch(string hardwareId, string infPath, out bool reboot) {
        if (UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, hardwareId, infPath, 5, out reboot)) return 0;
        int e = Marshal.GetLastWin32Error();
        return e != 0 ? e : -1;
    }
}"#;

/// The script the elevated PowerShell runs to replace another maker's
/// driver. Windows only does that while the device is connected, and
/// download mode lasts seconds, so it waits for the device: up to 5
/// minutes, or until the engine (process `engine`) ends. Then it gives
/// whichever of the USB IDs `ids` is there the driver of the package
/// ([`package_script`]). Exits with 0 or [`RESTART`] once that's done, or
/// with one of its own codes. The other driver's package isn't touched.
pub fn replace_script(
    src: &Path,
    files: &[(String, String)],
    ids: &[(u16, u16)],
    engine: u32,
) -> String {
    let ids: Vec<String> = ids
        .iter()
        .map(|(v, p)| ps_literal(&format!("USB\\VID_{v:04X}&PID_{p:04X}")))
        .collect();
    let mut install = format!("  $code = 20001\n  $ids = @({})\n", ids.join(", "));
    install.push_str(&format!(
        "  # Held from here on, so it's the engine that ends, not a later process\n  # with its ID.\n  $engine = [System.Diagnostics.Process]::GetProcessById({engine})\n"
    ));
    install.push_str(
        r#"  # What Add-Type compiles goes where nobody else can change it.
  $env:TEMP = $dir
  $env:TMP = $dir
  Add-Type -TypeDefinition @'
"#,
    );
    install.push_str(NEWDEV_CS);
    install.push_str(
        r#"
'@
  $inf = Join-Path $pkg 'sprdvcom.inf'
  # ERROR_NO_SUCH_DEVINST (0xE000020B): that ID isn't connected.
  $noDevice = -536870389
  $code = 20007
  $failures = 0
  $until = [DateTime]::UtcNow.AddMinutes(5)
  while ($code -eq 20007 -and [DateTime]::UtcNow -lt $until -and -not $engine.HasExited) {
    foreach ($id in $ids) {
      $restart = $false
      $e = [ThimsyNewDev]::Switch($id, $inf, [ref]$restart)
      if ($e -eq 0) {
        if ($restart) { $code = 3010 } else { $code = 0 }
        break
      }
      # The device may have gone meanwhile: a few tries before giving up.
      if ($e -ne $noDevice) {
        $failures++
        if ($failures -ge 3) { $code = 20008; break }
      }
    }
    if ($code -eq 20007) { Start-Sleep -Milliseconds 200 }
  }
"#,
    );
    package_script(src, files, &install)
}

/// What every elevated driver script does: copies the driver package's
/// `files` (path in the package, SHA-256) from `src` into a new folder only
/// administrators and SYSTEM can change (`<ProgramData>\Thimsy
/// Installer\driver-<random GUID>`), checks each copy is the file the
/// engine hashed, runs `install` (which sets `$code`, with the package in
/// `$pkg`), removes the folder and exits with `$code`.
fn package_script(src: &Path, files: &[(String, String)], install: &str) -> String {
    let mut s = String::from(ADMIN_PRELUDE);
    s.push_str(
        r#"$dir = Join-Path $root ('driver-' + [guid]::NewGuid().ToString())
$made = $false
try {
  Assert-AdminRoot
  New-AdminFolder $dir $false
  $made = $true
  $pkg = Join-Path $dir 'pkg'
  New-Item -ItemType Directory -Path (Join-Path $pkg 'amd64'), (Join-Path $pkg 'i386') | Out-Null
"#,
    );
    s.push_str(&format!(
        "  $src = {}
  $code = 20002
",
        ps_literal(&src.display().to_string())
    ));
    for (file, sha) in files {
        let win = file.replace('/', "\\");
        s.push_str(&format!(
            "  Copy-Item -LiteralPath (Join-Path $src {f}) -Destination (Join-Path $pkg {f})
  if ((Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $pkg {f})).Hash -ne {h}) {{ $code = 20003; throw 'the driver package changed before it could be installed' }}
",
            f = ps_literal(&win),
            h = ps_literal(&sha.to_ascii_uppercase())
        ));
    }
    s.push_str(install);
    s.push_str(
        r#"} catch {
  if ($code -eq 0) { $code = 20001 }
} finally {
  if ($made) { Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue }
}
exit $code
"#,
    );
    s
}

/// PowerShell's `-EncodedCommand` form of a script: base64 of UTF-16LE.
pub fn encode_command(script: &str) -> String {
    let bytes: Vec<u8> = script
        .encode_utf16()
        .flat_map(|u| u.to_le_bytes())
        .collect();
    crate::util::base64(&bytes)
}

/// `ERROR_CANCELLED`: the user declined the UAC prompt.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
const DECLINED: i32 = 1223;

/// `ERROR_SUCCESS_REBOOT_REQUIRED`: pnputil installed the driver, and
/// Windows wants a restart.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
const RESTART: i32 = 3010;

/// [`replace_script`]: the device never came in download mode.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
const NO_DEVICE_CAME: i32 = 20007;

/// Why an elevated install that ended with `code` failed: the script's own
/// codes (from 20001, apart from any of pnputil's), or pnputil's.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn install_problem(code: Option<i32>) -> String {
    match code {
        Some(DECLINED) => "the Windows permission prompt was declined".into(),
        Some(20001 | 20005) => "Windows PowerShell couldn't prepare the install".into(),
        Some(20002) => {
            "its files couldn't be copied; put the installer on this computer's own drive".into()
        }
        Some(20003) => "the driver package changed before it could be installed".into(),
        Some(20004) => "Windows' pnputil couldn't be started".into(),
        Some(20006) => UNSAFE_ROOT.into(),
        Some(NO_DEVICE_CAME) => "the device didn't connect in download mode".into(),
        Some(20008) => "Windows refused; it notes why in INF\\setupapi.dev.log".into(),
        Some(c) => format!("exit code {c}; Windows notes why in INF\\setupapi.dev.log"),
        None => "it was still running after 10 minutes".into(),
    }
}

/// Installs the Unisoc driver package (in `src`, with `files`) behind one
/// elevated run, when an ID has no driver `spd_dump` can use or, with
/// `again`, in any case: `run(script)` runs the script elevated and returns
/// its exit code ([`DECLINED`] when the UAC prompt was declined; None when
/// it didn't end); `covered(vid, pid)` looks in the driver store. Every ID
/// must be covered afterwards.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn install_ids(
    d: &Device,
    again: bool,
    package: &dyn Fn() -> Result<Package>,
    rep: &Reporter,
    covered: &dyn Fn(u16, u16) -> bool,
    run: &mut dyn FnMut(&str) -> Result<Option<i32>>,
) -> Result<()> {
    let todo: Vec<_> = download_ids(d)
        .filter(|u| {
            let have = covered(u.vid, u.pid);
            if have {
                rep.info(format!(
                    "A USB driver the installer can use is installed for {}",
                    u.label
                ));
            }
            again || !have
        })
        .collect();
    if todo.is_empty() {
        return Ok(());
    }
    let names: Vec<String> = todo
        .iter()
        .map(|u| format!("{} ({:04x}:{:04x})", u.label, u.vid, u.pid))
        .collect();
    let (src, files) = package()?;
    rep.info(format!(
        "Installing Unisoc's USB driver for {}; Windows asks for permission",
        names.join(", ")
    ));
    let code = run(&driver_script(&src, &files))?;
    if code == Some(RESTART) {
        rep.warn("Windows wants a restart to finish installing the driver; if the device isn't found, restart the computer and try again");
    } else if code != Some(0) {
        let why = install_problem(code);
        let e = EngineError::new(
            Code::ToolFailed,
            format!("driver install for {} failed ({why})", names.join(", ")),
        );
        if code == Some(DECLINED) {
            return Err(e.hint("Accept the Windows permission prompt, or install Unisoc's USB driver from the UnisocTools of GammaOS Next's installation guide.").into());
        }
        return Err(e.hint("Install Unisoc's USB driver from the UnisocTools of GammaOS Next's installation guide, then try again.").into());
    }
    for u in todo {
        if !covered(u.vid, u.pid) {
            return Err(EngineError::new(
                Code::ToolFailed,
                format!(
                    "the driver install finished, but Windows still has no driver the installer can use for {} ({:04x}:{:04x})",
                    u.label, u.vid, u.pid
                ),
            )
            .hint("Install Unisoc's USB driver from the UnisocTools of GammaOS Next's installation guide, then try again.")
            .into());
        }
    }
    Ok(())
}

/// Replaces another maker's driver for the device's download mode with the
/// Unisoc driver package behind one elevated run: `run(script, allowed)`
/// calls `allowed` once the user accepted the UAC prompt, and returns the
/// script's exit code as in [`install_ids`]. Only then is the device asked
/// for: download mode doesn't last long enough for a UAC prompt.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
#[allow(clippy::type_complexity)]
fn replace_ids(
    d: &Device,
    package: &dyn Fn() -> Result<Package>,
    rep: &Reporter,
    run: &mut dyn FnMut(&str, &dyn Fn()) -> Result<Option<i32>>,
) -> Result<()> {
    let (src, files) = package()?;
    rep.stage("driver", "Replacing the USB driver");
    rep.info("Windows asks for permission to replace the driver");
    let script = replace_script(&src, &files, &usb_ids(d), std::process::id());
    let step = crate::resolve::trs(&d.guides.download_mode, &d.name)
        .into_iter()
        .next();
    let allowed = || {
        rep.prompt(
            "enter_download_mode",
            step.as_ref()
                .map_or("Connect the device in download mode", |s| s.title.as_str()),
            step.as_ref().map_or("", |s| s.body.as_str()),
            None,
        );
    };
    let code = run(&script, &allowed)?;
    match code {
        Some(0) => {
            rep.info("Windows gives the device Unisoc's driver now");
            return Ok(());
        }
        Some(RESTART) => {
            rep.warn("Windows wants a restart to finish replacing the driver; if the device isn't found, restart the computer and try again");
            return Ok(());
        }
        _ => {}
    }
    let why = install_problem(code);
    if code == Some(NO_DEVICE_CAME) {
        return Err(EngineError::new(
            Code::DeviceNotFound,
            format!("the driver wasn't replaced: {why}"),
        )
        .hint("Repeat the download-mode steps, then try again.")
        .into());
    }
    let e = EngineError::new(
        Code::ToolFailed,
        format!("the driver wasn't replaced ({why})"),
    );
    Err(if code == Some(DECLINED) {
        e.hint("Accept the Windows permission prompt, or install Unisoc's USB driver from the UnisocTools of GammaOS Next's installation guide.")
    } else {
        e.hint("Install Unisoc's USB driver from the UnisocTools of GammaOS Next's installation guide, then try again.")
    }
    .into())
}

/// The bundled driver package: its folder and each file's SHA-256.
#[cfg_attr(not(any(windows, test)), allow(dead_code))]
fn bundled_package() -> Result<Package> {
    let dir = crate::tools::locate_dir(UNISOC_DRIVER_DIR)?;
    let mut files = Vec::new();
    for f in UNISOC_DRIVER_FILES {
        let sha = crate::util::sha256_file(&dir.join(f), |_, _| {})?;
        files.push((f.to_string(), sha));
    }
    Ok((dir, files))
}

/// Installs Unisoc's driver when an ID of the device has no driver
/// `spd_dump` can use, or in any case with `again` (Windows only). Another
/// maker's driver is asked about first: this may be what replaces it. On an
/// ARM PC there is nothing to install: it has a driver already, or can't.
fn install(d: &Device, again: bool, rep: &Reporter) -> Result<()> {
    if arm_pc() {
        crate::resolve::require_host(d, Host::Windows)?;
        rep.info(format!(
            "A USB driver the installer can use is installed for {}",
            ids(d)
        ));
        return Ok(());
    }
    let ids = usb_ids(d);
    if let Some(found) = test_other().or_else(|| published_other(&ids)) {
        return Err(other_driver_error(
            format!("Windows has another driver for the device in download mode ({found}); it wasn't replaced, and nothing was written"),
            &found,
        )
        .into());
    }
    if let Some(r) = test_install(d, again, rep) {
        return r;
    }
    platform_install(d, again, rep)
}

#[cfg(windows)]
fn platform_install(d: &Device, again: bool, rep: &Reporter) -> Result<()> {
    let ids = usb_ids(d);
    let before = store_covers(&ids);
    // From the one pass until the install ran; looked up again after it.
    let ran = std::cell::Cell::new(false);
    let rescan = std::cell::OnceCell::new();
    install_ids(
        d,
        again,
        &bundled_package,
        rep,
        &|v, p| {
            let at = ids.iter().position(|&id| id == (v, p));
            let now = if ran.get() {
                rescan.get_or_init(|| store_covers(&ids))
            } else {
                &before
            };
            at.is_some_and(|i| now[i])
        },
        &mut |script| {
            ran.set(true);
            run_elevated(script, &|| {})
        },
    )
}

#[cfg(windows)]
fn platform_replace(d: &Device, rep: &Reporter) -> Result<()> {
    replace_ids(d, &bundled_package, rep, &mut run_elevated)
}

#[cfg(not(windows))]
fn platform_replace(_d: &Device, _rep: &Reporter) -> Result<()> {
    Err(EngineError::new(
        Code::UnsupportedHost,
        "a Windows driver can only be replaced on Windows",
    )
    .into())
}

#[cfg(not(windows))]
fn platform_install(_d: &Device, _again: bool, _rep: &Reporter) -> Result<()> {
    Err(EngineError::new(
        Code::UnsupportedHost,
        "Unisoc's USB driver can only be installed on Windows",
    )
    .into())
}

/// Windows PowerShell, by absolute path in the system folder.
#[cfg(windows)]
pub(crate) fn powershell_path() -> Result<PathBuf> {
    use std::os::windows::ffi::OsStringExt;
    use windows_sys::Win32::System::SystemInformation::GetSystemDirectoryW;
    let mut buf = [0u16; 512];
    // SAFETY: the buffer is as long as passed.
    let n = unsafe { GetSystemDirectoryW(buf.as_mut_ptr(), buf.len() as u32) } as usize;
    if n == 0 || n >= buf.len() {
        return Err(std::io::Error::last_os_error().into());
    }
    let sys = PathBuf::from(std::ffi::OsString::from_wide(&buf[..n]));
    Ok(sys.join("WindowsPowerShell\\v1.0\\powershell.exe"))
}

/// Runs `script` in a hidden, elevated Windows PowerShell (one UAC prompt)
/// and waits for it, for 10 minutes at most (an install takes seconds): its
/// exit code, [`DECLINED`] when the prompt was declined, or None when it
/// hasn't ended. `allowed` is called once the prompt was accepted. The
/// elevated process inherits none of the engine's handles.
#[cfg(windows)]
fn run_elevated(script: &str, allowed: &dyn Fn()) -> Result<Option<i32>> {
    Ok(match Process::launch(script)? {
        None => Some(DECLINED),
        Some(p) => {
            allowed();
            p.wait(10 * 60 * 1000);
            p.exit_code()
        }
    })
}

/// An elevated Windows PowerShell (the driver install).
#[cfg(windows)]
struct Process(windows_sys::Win32::Foundation::HANDLE);

#[cfg(windows)]
impl Process {
    /// Runs `script` in a hidden, elevated Windows PowerShell (one UAC
    /// prompt) without waiting for it; `None` when the prompt was
    /// declined. It inherits none of the engine's handles.
    fn launch(script: &str) -> Result<Option<Process>> {
        use std::os::windows::ffi::OsStrExt;
        use windows_sys::Win32::Foundation::ERROR_CANCELLED;
        use windows_sys::Win32::UI::Shell::{
            ShellExecuteExW, SEE_MASK_NOASYNC, SEE_MASK_NOCLOSEPROCESS, SHELLEXECUTEINFOW,
        };
        let wide = |s: &std::ffi::OsStr| -> Vec<u16> { s.encode_wide().chain([0]).collect() };
        let exe = wide(powershell_path()?.as_os_str());
        let verb = wide(std::ffi::OsStr::new("runas"));
        let params = wide(std::ffi::OsStr::new(&format!(
            "-NoProfile -NonInteractive -WindowStyle Hidden -EncodedCommand {}",
            encode_command(script)
        )));
        // SAFETY: the strings outlive the call; the process handle is kept
        // and closed when the Process is dropped.
        unsafe {
            let mut info: SHELLEXECUTEINFOW = std::mem::zeroed();
            info.cbSize = std::mem::size_of::<SHELLEXECUTEINFOW>() as u32;
            info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
            info.lpVerb = verb.as_ptr();
            info.lpFile = exe.as_ptr();
            info.lpParameters = params.as_ptr();
            info.nShow = 0; // SW_HIDE
            if ShellExecuteExW(&mut info) == 0 {
                let why = std::io::Error::last_os_error();
                if why.raw_os_error() == Some(ERROR_CANCELLED as i32) {
                    return Ok(None);
                }
                return Err(EngineError::new(
                    Code::ToolFailed,
                    format!("Windows couldn't start the driver install ({why})"),
                )
                .hint("Install Unisoc's USB driver from the UnisocTools of GammaOS Next's installation guide, then try again.")
                .into());
            }
            if info.hProcess.is_null() {
                return Err(EngineError::new(
                    Code::ToolFailed,
                    "the elevated PowerShell couldn't start (Windows didn't start it); nothing was written",
                )
                .into());
            }
            Ok(Some(Process(info.hProcess)))
        }
    }

    /// Its exit code, once it has ended.
    fn exit_code(&self) -> Option<i32> {
        use windows_sys::Win32::Foundation::WAIT_OBJECT_0;
        use windows_sys::Win32::System::Threading::{GetExitCodeProcess, WaitForSingleObject};
        // SAFETY: the handle stays open until drop.
        unsafe {
            if WaitForSingleObject(self.0, 0) != WAIT_OBJECT_0 {
                return None;
            }
            let mut code = 0u32;
            (GetExitCodeProcess(self.0, &mut code) != 0).then_some(code as i32)
        }
    }

    /// Waits up to `ms` for it to end; whether it has.
    fn wait(&self, ms: u32) -> bool {
        use windows_sys::Win32::Foundation::WAIT_OBJECT_0;
        use windows_sys::Win32::System::Threading::WaitForSingleObject;
        // SAFETY: the handle stays open until drop.
        unsafe { WaitForSingleObject(self.0, ms) == WAIT_OBJECT_0 }
    }
}

#[cfg(windows)]
impl Drop for Process {
    fn drop(&mut self) {
        // SAFETY: the handle is open and closed once, here.
        unsafe {
            windows_sys::Win32::Foundation::CloseHandle(self.0);
        }
    }
}

/// First of `candidates` that exists.
fn first_existing(candidates: &[&str]) -> Option<PathBuf> {
    candidates.iter().map(PathBuf::from).find(|p| p.is_file())
}

/// The fixed shell script that runs as root: writes the rules (`$1`) to
/// [`UDEV_RULE_FILE`], has udev read them with `$2` (udevadm's absolute
/// path) and apply them to the USB devices already connected. The rules and
/// path are arguments, never part of the script. It exits with
/// [`NOT_WRITTEN`] or [`NOT_RELOADED`] when one of the first two failed.
pub const UDEV_INSTALL_SCRIPT: &str = r#"f=/etc/udev/rules.d/70-thimsy-installer.rules
t="$f.$$"
umask 022
if ! { mkdir -p "${f%/*}" && printf '%s' "$1" > "$t" && mv -f "$t" "$f"; }; then
  rm -f "$t"
  exit 10
fi
"$2" control --reload-rules || exit 11
"$2" trigger --subsystem-match=usb
"$2" settle --timeout=5
exit 0
"#;

const NOT_WRITTEN: i32 = 10;
const NOT_RELOADED: i32 = 11;

/// What the run of [`UDEV_INSTALL_SCRIPT`] came to: its exit code (or
/// pkexec's own) and what was said on stderr.
fn udev_outcome(code: Option<i32>, stderr: &str) -> Result<(), EngineError> {
    let lines: Vec<&str> = stderr
        .lines()
        .map(str::trim)
        .filter(|l| !l.is_empty())
        .collect();
    let said: String = lines.join("; ").chars().take(300).collect();
    let message = match code {
        Some(0) => return Ok(()),
        // pkexec: the dialog was closed.
        Some(126) => {
            "setting up USB access was cancelled (the password prompt was declined)".to_string()
        }
        // pkexec: a wrong password, a user who may not, or nothing running
        // that could ask.
        Some(127) => format!("Linux didn't allow setting up USB access ({said})"),
        Some(NOT_WRITTEN) => format!("{UDEV_RULE_FILE} couldn't be written ({said})"),
        Some(NOT_RELOADED) => {
            format!("{UDEV_RULE_FILE} was written, but udev didn't read it ({said})")
        }
        c => format!("setting up USB access failed (exit code {c:?}; {said})"),
    };
    let e = EngineError::new(Code::ToolFailed, message);
    if code == Some(127) && said.contains("authentication agent") {
        return Err(e.hint("Install polkit (pkexec), or add a udev rule for the device's download mode yourself, then try again."));
    }
    Err(match code {
        Some(126) | Some(127) => e.hint("Enter your password when asked, then try again."),
        Some(NOT_RELOADED) => e.hint("Restart the computer, then try again."),
        _ => e.hint("Add a udev rule for the device's download mode yourself, then try again."),
    })
}

/// A shell that runs as root: through `pkexec` (one password prompt)
/// unless the engine is root itself.
fn root_shell() -> Result<std::process::Command> {
    if is_root() {
        return Ok(std::process::Command::new("/bin/sh"));
    }
    let pkexec = first_existing(&["/usr/bin/pkexec", "/bin/pkexec", "/usr/local/bin/pkexec"])
        .ok_or_else(|| {
            EngineError::new(Code::ToolMissing, "pkexec isn't installed, so USB access can't be set up from the installer")
                .hint("Install polkit (pkexec), or add a udev rule for the device's download mode yourself, then try again.")
        })?;
    let mut run = std::process::Command::new(pkexec);
    run.arg("/bin/sh");
    Ok(run)
}

/// Linux: writes the udev rule through `pkexec` (one password prompt; as
/// root, without it), then checks it took effect. Runs even when a rule
/// seems to be there: it was asked for, and is the way to repair one that
/// doesn't work.
fn linux_install(d: &Device, rep: &Reporter) -> Result<()> {
    let udevadm = first_existing(&[
        "/usr/bin/udevadm",
        "/bin/udevadm",
        "/usr/sbin/udevadm",
        "/sbin/udevadm",
    ])
    .ok_or_else(|| {
        EngineError::new(Code::ToolMissing, "udevadm isn't installed")
            .hint("Add a udev rule for the device's download mode yourself, then try again.")
    })?;
    let mut shell = root_shell()?;
    let asks = if is_root() {
        ""
    } else {
        "; Linux asks for your password"
    };
    rep.info(format!("Writing {UDEV_RULE_FILE} for {}{asks}", ids(d)));
    let before = std::fs::read_to_string(UDEV_RULE_FILE).unwrap_or_default();
    let ran = shell
        .arg("-c")
        .arg(UDEV_INSTALL_SCRIPT)
        .arg("sh")
        .arg(udev_rules(d, &before))
        .arg(&udevadm)
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::null())
        .output()?;
    udev_outcome(ran.status.code(), &String::from_utf8_lossy(&ran.stderr))?;
    if linux_status(d).status != "ok" {
        return Err(EngineError::new(
            Code::ToolFailed,
            format!(
                "{UDEV_RULE_FILE} was written, but this user still can't open {}",
                ids(d)
            ),
        )
        .hint("Add a udev rule for the device's download mode yourself, then try again.")
        .into());
    }
    Ok(())
}

#[cfg(not(test))]
fn test_install(_d: &Device, _again: bool, _rep: &Reporter) -> Option<Result<()>> {
    None
}

#[cfg(not(test))]
fn test_replace(_d: &Device, _rep: &Reporter) -> Option<Result<()>> {
    None
}

#[cfg(not(test))]
fn test_other() -> Option<String> {
    None
}

#[cfg(not(test))]
fn test_arm() -> Option<bool> {
    None
}

#[cfg(not(test))]
fn test_rule() -> Option<bool> {
    None
}

#[cfg(all(not(test), not(windows)))]
fn test_driver() -> bool {
    false
}

// Kept last: `dev i18n-strings` stops reading a file at its first test-only
// item.

/// Test hook: pretend to be Windows with this elevated-run exit code.
#[cfg(test)]
fn test_install(d: &Device, again: bool, rep: &Reporter) -> Option<Result<()>> {
    let code = test::ELEVATED_EXIT.with(|c| c.get())?;
    Some(install_ids(
        d,
        again,
        &test_package,
        rep,
        &|v, p| covered_all(&[(v, p)]),
        &mut |_| {
            if code == 0 {
                test::DRIVER.with(|w| w.set(true));
            }
            Ok(Some(code))
        },
    ))
}

/// Test hook: the same for `drivers --replace`.
#[cfg(test)]
fn test_replace(d: &Device, rep: &Reporter) -> Option<Result<()>> {
    let code = test::ELEVATED_EXIT.with(|c| c.get())?;
    Some(replace_ids(d, &test_package, rep, &mut |_, allowed| {
        if code != DECLINED {
            allowed();
        }
        if code == 0 {
            test::DRIVER.with(|w| w.set(true));
            test::OTHER.with(|o| *o.borrow_mut() = None);
        }
        Ok(Some(code))
    }))
}

#[cfg(test)]
fn test_package() -> Result<Package> {
    Ok((
        PathBuf::from(r"C:\Program Files\Thimsy Installer\engine\tools\unisoc-driver"),
        UNISOC_DRIVER_FILES
            .iter()
            .map(|f| (f.to_string(), "0".repeat(64)))
            .collect(),
    ))
}

#[cfg(test)]
fn test_other() -> Option<String> {
    test::OTHER.with(|o| o.borrow().clone())
}

#[cfg(test)]
fn test_arm() -> Option<bool> {
    test::ARM.with(|a| a.get())
}

#[cfg(test)]
fn test_rule() -> Option<bool> {
    test::RULE.with(|r| r.get())
}

#[cfg(all(test, not(windows)))]
fn test_driver() -> bool {
    test::DRIVER.with(|w| w.get())
}

#[cfg(test)]
pub(crate) mod test {
    use std::cell::{Cell, RefCell};
    thread_local! {
        /// Some(code): `install` runs the Windows path with this exit code.
        pub static ELEVATED_EXIT: Cell<Option<i32>> = const { Cell::new(None) };
        /// What the driver store says (non-Windows test builds).
        pub static DRIVER: Cell<bool> = const { Cell::new(false) };
        /// Whether this is a PC with an ARM processor (None: as it is).
        pub static ARM: Cell<Option<bool>> = const { Cell::new(None) };
        /// Whether Linux has a USB rule for the device (None: as it is).
        pub static RULE: Cell<Option<bool>> = const { Cell::new(None) };
        /// Another maker's driver the store has for download mode.
        pub static OTHER: RefCell<Option<String>> = const { RefCell::new(None) };
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// Sample .inf texts and whether each is a WinUSB package, and
    /// Unisoc's driver, for 1782:4d00.
    const INF_SAMPLES: &[(&str, bool, bool)] = &[
        // libwdi's (and Zadig's) package.
        (
            "[Devices.NTamd64]\r\n\"Unisoc download mode\" = USB_Install, USB\\VID_1782&PID_4D00\r\n[USB_Install]\r\nInclude = winusb.inf\r\nNeeds = WINUSB.NT\r\n[USB_Install.Services]\r\nInclude    = winusb.inf\r\nAddService = WinUSB,0x00000002,WinUSB_ServiceInstall\r\n[WinUSB_ServiceInstall]\r\nServiceBinary = %12%\\WinUSB.sys\r\n",
            true,
            false,
        ),
        // Unisoc's own driver (as in sprdvcom.inf).
        (
            "[SPRD.NTamd64]\r\n%USBCOMM_DL%  = Serial_Inst, USB\\VID_1782&PID_4D00\r\n[Serial_Inst.Services]\r\nAddService=sprdvcom,0x00000002,Serial_Service \r\n[Serial_Service]\r\nServiceBinary  = %12%\\sprdvcom.sys\r\n",
            false,
            true,
        ),
        // Unisoc's driver for other IDs only.
        (
            "%USBCOMM_DIAG% = Serial_Inst, USB\\VID_1782&PID_4D01\r\nAddService=sprdvcom,0x00000002,Serial_Service\r\n",
            false,
            false,
        ),
        // A vendor package that also uses WinUSB, for another interface.
        (
            "USB\\VID_1782&PID_4D00\r\nAddService = rdavcom,2,S\r\n[Adb]\r\nInclude = winusb.inf\r\nAddService = WinUSB,0x00000002,W\r\n",
            false,
            false,
        ),
        // Mentions both only in a comment.
        (
            "; works like WinUSB or sprdvcom\r\nUSB\\VID_1782&PID_4D00\r\nAddService = usbser,2,S\r\n",
            false,
            false,
        ),
        // Unisoc's driver, but this ID only in a comment.
        (
            "; %DL% = I, USB\\VID_1782&PID_4D00\r\n%DIAG% = I, USB\\VID_1782&PID_4D01\r\nAddService=sprdvcom,2,S\r\n",
            false,
            false,
        ),
        // For one interface of the device only.
        (
            "%DL% = I, USB\\VID_1782&PID_4D00&MI_00\r\nAddService=sprdvcom,2,S\r\n",
            false,
            false,
        ),
        // A semicolon in a name starts no comment.
        (
            "\"Unisoc; download\" = I, USB\\VID_1782&PID_4D00 ; ours\r\nAddService=sprdvcom,2,S\r\n",
            false,
            true,
        ),
        // WinUSB, with another service only in a comment.
        (
            "USB\\VID_1782&PID_4D00\r\nInclude = winusb.inf\r\n; AddService = usbser,2,S\r\nAddService = WinUSB,2,W\r\n",
            true,
            false,
        ),
        // A WinUSB package for another device.
        (
            "USB\\VID_18D1&PID_4EE0\r\nInclude = winusb.inf\r\nAddService = WinUSB,0x00000002,W\r\n",
            false,
            false,
        ),
    ];

    #[test]
    fn recognises_the_drivers_spd_dump_can_use() {
        for (text, winusb, unisoc) in INF_SAMPLES {
            assert_eq!(inf_is_winusb_for(text, 0x1782, 0x4d00), *winusb, "{text}");
            assert_eq!(inf_is_unisoc_for(text, 0x1782, 0x4d00), *unisoc, "{text}");
            assert_eq!(
                inf_flat_covers(&inf_flat(text), 0x1782, 0x4d00),
                *winusb || *unisoc,
                "{text}"
            );
        }
        let (libwdi, _, _) = INF_SAMPLES[0];
        assert!(!inf_is_winusb_for(libwdi, 0x1782, 0x4d01));
        // Windows keeps some packages as UTF-16.
        let mut utf16 = vec![0xFF, 0xFE];
        for u in INF_SAMPLES[1].0.encode_utf16() {
            utf16.extend_from_slice(&u.to_le_bytes());
        }
        assert!(inf_is_unisoc_for(&decode_inf(&utf16), 0x1782, 0x4d00));
    }

    #[test]
    fn powershell_literals_double_every_kind_of_single_quote() {
        assert_eq!(ps_literal("plain"), "'plain'");
        assert_eq!(ps_literal("Ann O'Neil"), "'Ann O''Neil'");
        // PowerShell ends a single-quoted string at any of these.
        for q in ['\'', '\u{2018}', '\u{2019}', '\u{201A}', '\u{201B}'] {
            let s = format!("a{q}b; Remove-Item C:\\ -Recurse #");
            let lit = ps_literal(&s);
            assert_eq!(lit, format!("'a{q}{q}b; Remove-Item C:\\ -Recurse #'"));
            // Inside the quotes, every quote character comes in pairs.
            let inner: Vec<char> = lit[1..lit.len() - 1].chars().collect();
            let mut i = 0;
            while i < inner.len() {
                if matches!(
                    inner[i],
                    '\'' | '\u{2018}' | '\u{2019}' | '\u{201A}' | '\u{201B}'
                ) {
                    assert!(i + 1 < inner.len() && inner[i + 1] == inner[i], "{lit}");
                    i += 2;
                } else {
                    i += 1;
                }
            }
        }
        // Not quote characters: left alone.
        assert_eq!(ps_literal("\u{201C}x\u{201D}"), "'\u{201C}x\u{201D}'");
    }

    fn package() -> Result<Package> {
        Ok((
            PathBuf::from("C:\\Users\\Ann O\u{2019}Neil\\Thimsy Installer\\tools\\unisoc-driver"),
            UNISOC_DRIVER_FILES
                .iter()
                .map(|f| (f.to_string(), "abc123".to_string()))
                .collect(),
        ))
    }

    #[test]
    fn driver_script_copies_checks_installs_and_cleans_up() {
        let (src, files) = package().unwrap();
        let s = driver_script(&src, &files);
        assert!(s.contains("$src = 'C:\\Users\\Ann O\u{2019}\u{2019}Neil\\Thimsy Installer\\tools\\unisoc-driver'"), "{s}");
        assert!(s.contains("[guid]::NewGuid()"));
        assert!(s.contains("GetFolderPath('CommonApplicationData')) 'Thimsy Installer'"));
        assert!(s.contains("SetAccessRuleProtection($true, $false)"));
        // The shared start: the ProgramData folder is checked, never taken
        // over (it may be a user's junction), before anything goes in it.
        assert!(s.starts_with(ADMIN_PRELUDE));
        assert!(!s.contains("takeown") && !s.contains("Set-Acl"));
        let checked = s.find("\n  Assert-AdminRoot\n").expect("checks the root");
        assert!(checked < s.find("New-AdminFolder $dir $false").unwrap());
        assert!(ADMIN_PRELUDE.contains("throw \"others can change $root\""));
        assert!(ADMIN_PRELUDE.contains("PropagationFlags]::InheritOnly"));
        assert!(ADMIN_PRELUDE.contains("ReparsePoint"));
        assert!(ADMIN_PRELUDE.contains("GetOwner([System.Security.Principal.SecurityIdentifier])"));
        assert!(ADMIN_PRELUDE.contains("$owner -ne $admins -and $owner -ne $system"));
        assert!(s.contains("'S-1-5-32-544'") && s.contains("'S-1-5-18'"));
        // Every file is copied and checked, in Windows' path form.
        for f in UNISOC_DRIVER_FILES {
            let win = ps_literal(&f.replace('/', "\\"));
            let copy = format!(
                "Copy-Item -LiteralPath (Join-Path $src {win}) -Destination (Join-Path $pkg {win})"
            );
            let at = s.find(&copy).unwrap_or_else(|| panic!("{f}: {s}"));
            let check = format!("(Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $pkg {win})).Hash -ne 'ABC123'");
            assert!(at < s.find(&check).unwrap(), "{f}");
        }
        // Then installed with Windows' own pnputil, by absolute path.
        assert!(s.contains("$pnputil = Join-Path ([Environment]::SystemDirectory) 'pnputil.exe'"));
        assert!(s.contains("$code = 20004\n  & $pnputil '/add-driver' (Join-Path $pkg 'sprdvcom.inf') '/install'\n  $code = $LASTEXITCODE"));
        assert!(s.rfind("Get-FileHash").unwrap() < s.find("& $pnputil").unwrap());
        assert!(s.contains("if ($code -eq 259) { $code = 0 }"));
        // The folder is made admin-only (and checked) before anything is
        // copied into it, and removed whatever happens, if it was made.
        let made = s
            .find("New-AdminFolder $dir $false\n  $made = $true")
            .unwrap();
        assert!(made < s.find("Copy-Item").unwrap());
        assert!(
            s.contains("finally {\n  if ($made) { Remove-Item -LiteralPath $dir -Recurse -Force")
        );
        assert!(s.trim_end().ends_with("exit $code"));
        explains_its_codes(&s);
        // The encoded form PowerShell decodes back to the script.
        let enc = encode_command("exit 0");
        assert_eq!(enc, "ZQB4AGkAdAAgADAA");
    }

    /// A script's own codes are all explained, and none is a small one, as
    /// pnputil's are.
    fn explains_its_codes(script: &str) {
        for part in script.split("code = ").skip(1) {
            let digits: String = part.chars().take_while(char::is_ascii_digit).collect();
            let Ok(code) = digits.parse::<i32>() else {
                continue; // $LASTEXITCODE
            };
            let why = install_problem(Some(code));
            assert!(
                code == 0 || code == RESTART || !why.contains("exit code"),
                "{code}: {why}"
            );
        }
    }

    #[test]
    fn replace_script_waits_for_the_device_and_leaves_the_other_package() {
        let (src, files) = package().unwrap();
        let s = replace_script(&src, &files, &[(0x1782, 0x4d00), (0x1782, 0x4d0a)], 4321);
        // The same checked copy of the package as an install.
        let install = driver_script(&src, &files);
        let copied = install.split("  $pnputil").next().unwrap();
        assert!(s.starts_with(copied));
        assert!(s.contains("  $ids = @('USB\\VID_1782&PID_4D00', 'USB\\VID_1782&PID_4D0A')\n"));
        assert!(s.contains("GetProcessById(4321)"));
        // Compiled in the folder only administrators can change.
        let temp = s.find("$env:TMP = $dir").unwrap();
        assert!(s.find("New-AdminFolder $dir $false").unwrap() < temp);
        assert!(temp < s.find("Add-Type -TypeDefinition").unwrap());
        // A here-string ends at the start of a line.
        assert!(s.contains("@'\nusing System;") && s.contains("}\n'@\n"));
        assert!(s.contains("-not $engine.HasExited"));
        assert!(s.contains("AddMinutes(5)"));
        // 0xE000020B as PowerShell's Int32.
        assert!(s.contains(&format!("$noDevice = {}\n", 0xE000_020B_u32 as i32)));
        // No package is removed: the way back stays.
        assert!(!s.contains("delete-driver") && !s.contains("remove-device"));
        explains_its_codes(&s);
        assert!(s.trim_end().ends_with("exit $code"));
        // Windows takes a command line of 32,767 characters at most.
        let long = PathBuf::from(format!("C:\\{}", "x".repeat(250)));
        let hashed: Vec<_> = files
            .iter()
            .map(|(f, _)| (f.clone(), "0".repeat(64)))
            .collect();
        let s = replace_script(&long, &hashed, &[(0x1782, 0x4d00)], u32::MAX);
        let len = encode_command(&s).len();
        assert!(len < 31_000, "{len}");
    }

    #[test]
    fn another_makers_driver_is_only_replaced_when_asked() {
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let sink = std::sync::Arc::new(crate::events::MemorySink::default());
        let rep = Reporter::new(sink.clone());
        let set = |code: Option<i32>, other: Option<&str>| {
            test::ELEVATED_EXIT.with(|c| c.set(code));
            test::OTHER.with(|o| *o.borrow_mut() = other.map(str::to_string));
        };
        // The flash's driver step and `drivers --install` ask first: the
        // elevated script isn't run.
        set(Some(0), Some("Acme, oem7.inf"));
        for r in [
            ensure_for_flash(d, Host::Windows, &rep).map(|_| ()),
            install_for(d, Host::Windows, &rep),
        ] {
            let err = r.unwrap_err();
            assert_eq!(crate::error::code_of(&err).0, Code::OtherDriver);
            let shown = crate::error::shown_hint(&err).unwrap();
            assert!(shown.contains("download mode: Acme, oem7.inf."), "{shown}");
            assert!(shown.contains("Device Manager"), "{shown}");
        }
        // Declined, no device, refused by Windows: said, and the device is
        // only asked for once Windows allowed it.
        let prompts = || {
            let events = std::mem::take(&mut *sink.0.lock().unwrap());
            let asks = |e: &&crate::events::Event| matches!(e, crate::events::Event::Prompt { .. });
            events.iter().filter(asks).count()
        };
        prompts();
        for (code, says, want, asked) in [
            (DECLINED, "declined", Code::ToolFailed, 0),
            (NO_DEVICE_CAME, "didn't connect", Code::DeviceNotFound, 1),
            (20008, "setupapi.dev.log", Code::ToolFailed, 1),
        ] {
            set(Some(code), Some("Acme, oem7.inf"));
            let err = replace_for(d, Host::Windows, &rep).unwrap_err();
            assert_eq!(crate::error::code_of(&err).0, want);
            assert!(err.to_string().contains(says), "{err}");
            assert_eq!(prompts(), asked, "{code}");
        }
        // Replaced: the flash goes on from there (Windows' own test run
        // looks in the real driver store for that).
        set(Some(0), Some("Acme, oem7.inf"));
        replace_for(d, Host::Windows, &rep).unwrap();
        assert_eq!(prompts(), 1);
        #[cfg(not(windows))]
        ensure_for_flash(d, Host::Windows, &rep).unwrap();
        set(Some(RESTART), None);
        replace_for(d, Host::Windows, &rep).unwrap();
        // Nothing to replace elsewhere.
        set(None, None);
        replace_for(d, Host::Linux, &rep).unwrap();
        test::DRIVER.with(|w| w.set(false));
    }

    #[test]
    fn an_arm_driver_is_told_from_one_that_does_nothing_there() {
        // As libwdi writes it, for each processor.
        let (libwdi, _, _) = INF_SAMPLES[0];
        assert!(!inf_flat_for_arm(&inf_flat(libwdi)));
        let arm = libwdi.replace("NTamd64", "NTarm64");
        assert!(inf_flat_for_arm(&inf_flat(&arm)));
        assert!(inf_flat_covers(&inf_flat(&arm), 0x1782, 0x4d00));
        // Unisoc's, and one that only speaks of ARM.
        let (unisoc, _, _) = INF_SAMPLES[1];
        assert!(!inf_flat_for_arm(&inf_flat(unisoc)));
        assert!(!inf_flat_for_arm(&inf_flat("; no NTarm64 yet\r\n")));
        // What Windows gave the device: reg.exe's own lines.
        let port = "HKEY_LOCAL_MACHINE\\SYSTEM\\...\\USB\\VID_1782&PID_4D00\\5&1a2b&0&3";
        let listed = |driver: &str| format!("{port}\r\n    Service    REG_SZ    {driver}\r\n");
        assert!(names_winusb(&listed("WinUSB")));
        assert!(names_winusb(&(listed("sprdvcom") + &listed("WINUSB"))));
        assert!(!names_winusb(&listed("sprdvcom")));
        assert!(!names_winusb(""));
    }

    /// Windows' own test run looks in the real driver store.
    #[cfg(not(windows))]
    #[test]
    fn a_pc_with_an_arm_processor_needs_a_driver_that_is_there_already() {
        use crate::catalog::InstallSupport;
        use crate::resolve::{install_here, require_host, resolve};
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let rep = Reporter::new(std::sync::Arc::new(crate::events::MemorySink::default()));
        let set = |arm: Option<bool>, driver: bool| {
            test::ARM.with(|a| a.set(arm));
            test::DRIVER.with(|w| w.set(driver));
        };
        // Any elevated run would be a mistake here: it ends "declined".
        test::ELEVATED_EXIT.with(|c| c.set(Some(DECLINED)));
        set(Some(true), false);
        // Said before the build, which can still be made here.
        assert_eq!(install_here(d, Host::Windows), InstallSupport::None);
        let plan = resolve(&cat, &d.id, "heavy", &[], Host::Windows).unwrap();
        assert!(plan.available);
        assert!(plan.host_message.unwrap().contains("ARM processor"));
        let st = status(d, Host::Windows);
        assert_eq!(st.status, "missing");
        assert!(st.detail.contains("ARM processor"), "{}", st.detail);
        for r in [
            require_host(d, Host::Windows),
            ensure_for_flash(d, Host::Windows, &rep).map(|_| ()),
            install_for(d, Host::Windows, &rep),
            replace_for(d, Host::Windows, &rep),
        ] {
            let err = r.unwrap_err();
            let (code, hint) = crate::error::code_of(&err);
            assert_eq!(code, Code::UnsupportedHost);
            assert!(err.to_string().contains(&d.name), "{err}");
            // Not "Use a Windows PC": this is one.
            assert!(hint.unwrap().contains("Intel or AMD"));
        }
        // WinUSB is there: it installs like any other PC, with nothing to
        // add.
        set(Some(true), true);
        assert_eq!(install_here(d, Host::Windows), d.install_on(Host::Windows));
        assert_eq!(status(d, Host::Windows).status, "ok");
        require_host(d, Host::Windows).unwrap();
        ensure_for_flash(d, Host::Windows, &rep).unwrap();
        install_for(d, Host::Windows, &rep).unwrap();
        // Another processor without a driver: the bundled one is installed.
        set(Some(false), false);
        require_host(d, Host::Windows).unwrap();
        let err = ensure_for_flash(d, Host::Windows, &rep).unwrap_err();
        assert!(err.to_string().contains("declined"), "{err}");
        // Only Windows asks for that driver.
        set(Some(true), false);
        assert_eq!(install_here(d, Host::Linux), d.install_on(Host::Linux));
        test::ELEVATED_EXIT.with(|c| c.set(None));
        set(None, false);
    }

    #[test]
    fn finds_another_makers_driver_for_download_mode() {
        let ids = [(0x1782, 0x4d00)];
        let of = |texts: &[&str]| {
            let packages: Vec<(String, String)> = texts
                .iter()
                .enumerate()
                .map(|(i, t)| (format!("oem{i}.inf"), t.to_string()))
                .collect();
            other_package(&packages, &ids)
        };
        let acme = "[Version]\r\nProvider = %Maker% ; who\r\n[M]\r\n%D% = I, USB\\VID_1782&PID_4D00\r\n[I.Services]\r\nAddService = acmeser,2,S\r\n[Strings]\r\nMaker = \"Acme Inc.\"\r\n";
        let unisoc = "%D% = I, USB\\VID_1782&PID_4D00\r\nAddService=sprdvcom,2,S\r\n";
        let unnamed = "%D% = I, USB\\VID_1782&PID_4D00\r\nAddService=other,2,S\r\n";
        let elsewhere = "%D% = I, USB\\VID_18D1&PID_4EE0\r\nAddService=other,2,S\r\n";
        assert_eq!(of(&[]), None);
        assert_eq!(of(&[elsewhere]), None);
        assert_eq!(
            of(&[elsewhere, acme]).as_deref(),
            Some("Acme Inc., oem1.inf")
        );
        assert_eq!(of(&[unnamed]).as_deref(), Some("oem0.inf"));
        // With one the installer can use there too, Windows' choice shows
        // once the device is connected.
        assert_eq!(of(&[acme, unisoc]), None);
        assert_eq!(
            inf_provider("Provider=\"Direct\"\n").as_deref(),
            Some("Direct")
        );
        assert_eq!(inf_provider("Provider=%Gone%\n"), None);
    }

    /// A script run by Windows PowerShell, as the installer runs them.
    #[cfg(windows)]
    fn powershell(script: &str) -> String {
        let out = std::process::Command::new(powershell_path().unwrap())
            .args(["-NoProfile", "-NonInteractive", "-EncodedCommand"])
            .arg(encode_command(script))
            .output()
            .unwrap();
        assert!(
            out.status.success(),
            "{}",
            String::from_utf8_lossy(&out.stderr)
        );
        String::from_utf8_lossy(&out.stdout).trim().to_string()
    }

    #[cfg(windows)]
    #[test]
    fn windows_powershell_parses_the_driver_script() {
        // Without what both have and the C#, the second time: a command line
        // only holds so much.
        let (src, files) = package().unwrap();
        let replace = replace_script(&src, &files, &[(0x1782, 0x4d00)], 1);
        let replace = replace.replace(ADMIN_PRELUDE, "").replace(NEWDEV_CS, "x");
        for s in [driver_script(&src, &files), replace] {
            let check = format!(
                "$e = $null; [void][System.Management.Automation.Language.Parser]::ParseInput({}, [ref]$null, [ref]$e); $e.Count",
                ps_literal(&s)
            );
            assert_eq!(powershell(&check), "0", "{s}");
        }
    }

    #[test]
    fn declined_or_ineffective_driver_installs_fail_clearly() {
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let sink = std::sync::Arc::new(crate::events::MemorySink::default());
        let rep = Reporter::new(sink.clone());
        let tool_failed = |e: &anyhow::Error| crate::error::code_of(e).0 == Code::ToolFailed;
        // UAC declined.
        let mut ran = Vec::new();
        let err = install_ids(d, false, &package, &rep, &|_, _| false, &mut |ps| {
            ran.push(ps.to_string());
            Ok(Some(DECLINED))
        })
        .unwrap_err();
        assert!(
            tool_failed(&err) && err.to_string().contains("declined"),
            "{err}"
        );
        assert!(ran[0].starts_with("$ErrorActionPreference = 'Stop'"));
        // Stopped by pnputil, or a changed file.
        let failed = |code: i32| {
            install_ids(d, false, &package, &rep, &|_, _| false, &mut |_| {
                rep.info("elevated");
                Ok(Some(code))
            })
            .unwrap_err()
        };
        let err = failed(1);
        assert!(err.to_string().contains("exit code 1"), "{err}");
        let hint = crate::error::code_of(&err).1.unwrap();
        assert!(hint.starts_with("Install Unisoc's"), "{hint}");
        let err = failed(20003);
        assert!(err.to_string().contains("changed before"), "{err}");
        // pnputil's own 3 and 6 aren't taken for the script's codes.
        for code in [3, 6] {
            let err = failed(code).to_string();
            assert!(err.contains(&format!("exit code {code};")), "{err}");
        }
        assert!(failed(20006).to_string().contains(UNSAFE_ROOT));
        // Reported success, but Windows still has no driver for the ID.
        let err = failed(0);
        assert!(
            tool_failed(&err)
                && err
                    .to_string()
                    .contains("still has no driver the installer can use"),
            "{err}"
        );
        // No bundled package (as next to the test binary): says so,
        // without asking for permission.
        assert!(bundled_package()
            .unwrap_err()
            .to_string()
            .contains("unisoc-driver isn't bundled"));
        let err = install_ids(
            d,
            false,
            &|| {
                Err(anyhow::anyhow!(
                    "unisoc-driver isn't bundled with this installer"
                ))
            },
            &rep,
            &|_, _| false,
            &mut |_| panic!("nothing to run"),
        )
        .unwrap_err();
        assert!(err.to_string().contains("isn't bundled"), "{err}");
        // Installed for real.
        let done = std::cell::Cell::new(false);
        install_ids(d, false, &package, &rep, &|_, _| done.get(), &mut |_| {
            done.set(true);
            Ok(Some(0))
        })
        .unwrap();
        // Already there (Unisoc's own installer, or WinUSB): nothing runs,
        // and the package isn't even looked for.
        let no_package = || -> Result<Package> { panic!("not needed") };
        install_ids(d, false, &no_package, &rep, &|_, _| true, &mut |_| {
            panic!("nothing to install")
        })
        .unwrap();
        // Asked for in so many words: installed again, the way to repair
        // one that is there and doesn't work. A restart Windows wants is
        // said, and is no failure.
        let runs = std::cell::Cell::new(0);
        install_ids(d, true, &package, &rep, &|_, _| true, &mut |_| {
            runs.set(runs.get() + 1);
            Ok(Some(RESTART))
        })
        .unwrap();
        assert_eq!(runs.get(), 1);
        let said = format!("{:?}", sink.0.lock().unwrap().last().unwrap());
        assert!(said.contains("restart the computer"), "{said}");
    }

    #[test]
    fn nothing_is_set_up_for_a_device_without_usb_ids() {
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let rep = Reporter::new(std::sync::Arc::new(crate::events::MemorySink::default()));
        let none = cat.device("retroid-pocket-4-pro").unwrap();
        assert!(none.identify.usb.is_empty());
        for host in [Host::Windows, Host::Linux] {
            assert_eq!(status(none, host).status, "not_required");
            assert!(status(none, host).detail.contains(&none.name));
            // No prompt, no rule file without a rule, no error.
            install_for(none, host, &rep).unwrap();
            assert!(!ensure_for_flash(none, host, &rep).unwrap());
        }
        // Unisoc's driver is for download mode only; Linux needs a rule for
        // any ID.
        let mut d = cat.device("anbernic-rg-cube").unwrap().clone();
        assert!(needs_setup(&d, Host::Windows) && needs_setup(&d, Host::Linux));
        assert!(!needs_setup(&d, Host::Macos));
        d.identify.usb[0].mode = "fastboot".into();
        assert!(!needs_setup(&d, Host::Windows) && needs_setup(&d, Host::Linux));
    }

    #[test]
    fn linux_udev_rules_are_fixed_text_and_cover_the_device() {
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let rules = udev_rules(d, "");
        assert!(rules.contains(
            "SUBSYSTEM==\"usb\", ATTR{idVendor}==\"1782\", ATTR{idProduct}==\"4d00\", TAG+=\"uaccess\"\n"
        ));
        assert_eq!(
            rules.lines().filter(|l| !l.starts_with('#')).count(),
            d.identify.usb.len()
        );
        // Set up again: the same file. Another device's rule, and what an
        // administrator added, stay.
        assert_eq!(udev_rules(d, &rules), rules);
        let mut other = d.clone();
        other.identify.usb[0].pid = 0x4d01;
        let both = udev_rules(&other, &format!("{rules}# mine\n"));
        assert_eq!(both.lines().count(), 4, "{both}");
        for line in rules.lines().chain(["# mine"]) {
            assert!(both.lines().any(|l| l == line), "{line}: {both}");
        }
        assert!(both.contains("\"4d01\""));
        // The script pkexec runs takes the rules and udevadm as arguments.
        assert!(!UDEV_INSTALL_SCRIPT.contains("1782"));
        assert!(UDEV_INSTALL_SCRIPT.starts_with(&format!("f={UDEV_RULE_FILE}\n")));
        let dir = tempfile::tempdir().unwrap();
        let dirs = vec![dir.path().to_path_buf(), dir.path().join("missing")];
        let cover = |dirs: &[PathBuf]| rules_cover(dirs, d, &access(&[]));
        assert!(!cover(&dirs));
        std::fs::write(dir.path().join(RULE_NAME), &rules).unwrap();
        assert!(cover(&dirs));
        // Only .rules files count.
        let other = tempfile::tempdir().unwrap();
        std::fs::write(other.path().join("notes.txt"), rules).unwrap();
        assert!(!cover(&[other.path().to_path_buf()]));
    }

    const RULE_NAME: &str = "70-thimsy-installer.rules";

    /// At the computer, in `groups`.
    fn access(groups: &[&str]) -> Access {
        Access {
            groups: groups.iter().map(|g| g.to_string()).collect(),
            seats: true,
        }
    }

    #[test]
    fn only_udev_rules_that_give_this_user_access_count() {
        const USB: &str = r#"SUBSYSTEM=="usb", ATTR{idVendor}=="1782", ATTR{idProduct}=="4d00""#;
        let grants =
            |file: &str, text: &str, a: &Access| rules_grant(file, text, (0x1782, 0x4d00), a);
        let user = access(&["users"]);
        for (grant, given) in [
            (r#"TAG+="uaccess""#, true),
            (r#"MODE="0666""#, true),
            (r#"MODE="0660", GROUP="users""#, true),
            (r#"GROUP:="users""#, true),
            // For a group this user isn't in, or for root only.
            (r#"MODE="0660", GROUP="plugdev""#, false),
            (r#"MODE="0600", OWNER="root""#, false),
            (r#"MODE="0640", GROUP="users""#, false),
            (r#"TAG-="uaccess""#, false),
            (r#"TAG+="systemd""#, false),
            // udev doesn't take a line with a comment after the rule.
            (r#"MODE="0666" # for "all""#, false),
        ] {
            let rule = format!("{USB}, {grant}");
            assert_eq!(grants("51-android.rules", &rule, &user), given, "{rule}");
        }
        let plugdev = r#"MODE="0660", GROUP="plugdev""#;
        let rule = format!("{USB}, {plugdev}");
        assert!(grants("51-android.rules", &rule, &access(&["plugdev"])));
        // The tag comes too late after 73-seat-late.rules, and does nothing
        // without a login manager.
        let rule = format!("{USB}, TAG+=\"uaccess\"");
        assert!(!grants("99-usb.rules", &rule, &user));
        let no_seats = Access {
            seats: false,
            ..access(&[])
        };
        assert!(!grants(RULE_NAME, &rule, &no_seats));
        let matches = |when: &str| {
            let rule = format!("{when} MODE=\"0666\"\n");
            grants("51-android.rules", &rule, &user)
        };
        for when in [
            // The whole vendor, a pattern, one of several, and one rule
            // over two lines.
            r#"ATTR{idVendor}=="1782","#,
            r#"ATTRS{idVendor}=="1782", ATTRS{idProduct}=="4d*","#,
            r#"ATTR{idVendor}=="18d1|1782", ACTION!="remove","#,
            "ATTR{idVendor}==\"1782\", \\\n  ATTR{idProduct}==\"4d00\",",
            // After the label an earlier line may jump to.
            "ACTION==\"x\", GOTO=\"end\"\nLABEL=\"end\"\nATTR{idVendor}==\"1782\",",
        ] {
            assert!(matches(when), "{when}");
        }
        for when in [
            // Every device but this one, another one, or swapped.
            r#"ATTR{idVendor}!="1782","#,
            r#"ATTR{idVendor}=="1782", ATTR{idProduct}=="4d01","#,
            r#"ATTR{idVendor}=="4d00", ATTR{idProduct}=="1782","#,
            // The kernel's IDs are in small letters.
            r#"ATTR{idVendor}=="1782", ATTR{idProduct}=="4D00","#,
            // The numbers in something else, or another subsystem.
            r#"ATTR{serial}=="17824d00","#,
            r#"SUBSYSTEM=="tty", ATTRS{idVendor}=="1782","#,
            r#"# ATTR{idVendor}=="1782","#,
            // May be skipped.
            "SUBSYSTEM!=\"usb\", GOTO=\"end\"\nATTR{idVendor}==\"1782\",",
        ] {
            assert!(!matches(when), "{when}");
        }
    }

    #[test]
    fn an_earlier_folder_hides_udev_rules_of_the_same_name() {
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let (etc, lib) = (tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap());
        let dirs = [etc.path().to_path_buf(), lib.path().to_path_buf()];
        // A byte that isn't UTF-8 (in a comment) doesn't lose the file.
        let mut rules = b"# caf\xe9\n".to_vec();
        rules.extend_from_slice(udev_rules(d, "").as_bytes());
        std::fs::write(lib.path().join("51-android.rules"), rules).unwrap();
        assert!(rules_cover(&dirs, d, &access(&[])));
        std::fs::write(etc.path().join("51-android.rules"), "").unwrap();
        assert!(!rules_cover(&dirs, d, &access(&[])));
    }

    /// The script itself, on a folder of the test's, with `echo` (or
    /// `false`) as udevadm.
    #[cfg(unix)]
    #[test]
    fn the_udev_script_writes_the_rules_and_says_what_failed() {
        let tmp = tempfile::tempdir().unwrap();
        let folder = tmp.path().join("udev/rules.d");
        let file = folder.join(RULE_NAME);
        let run = |file: &Path, rules: &str, udevadm: &str| {
            let script = UDEV_INSTALL_SCRIPT.replace(UDEV_RULE_FILE, file.to_str().unwrap());
            let out = std::process::Command::new("/bin/sh")
                .args(["-c", &script, "sh", rules, udevadm])
                .output()
                .unwrap();
            let said = String::from_utf8(out.stdout).unwrap();
            (out.status.code(), said)
        };
        let rules = "# 100% \"$HOME\" `id`\nx\n";
        let (code, asked) = run(&file, rules, "echo");
        assert_eq!(code, Some(0));
        assert_eq!(std::fs::read_to_string(&file).unwrap(), rules);
        let asked: Vec<&str> = asked.lines().collect();
        assert_eq!(asked[0], "control --reload-rules");
        assert_eq!(asked[1], "trigger --subsystem-match=usb");
        // The old file is replaced whole, and nothing is left beside it.
        assert_eq!(run(&file, "y\n", "false").0, Some(NOT_RELOADED));
        assert_eq!(std::fs::read_to_string(&file).unwrap(), "y\n");
        assert_eq!(std::fs::read_dir(&folder).unwrap().count(), 1);
        // A folder that can't be made: udev isn't asked.
        let blocked = file.join("rules.d").join(RULE_NAME);
        let (code, asked) = run(&blocked, rules, "echo");
        assert_eq!((code, asked.as_str()), (Some(NOT_WRITTEN), ""));
    }

    #[test]
    fn a_failed_udev_setup_says_what_to_do() {
        let of = |code: i32, said: &str| {
            let e = udev_outcome(Some(code), said).unwrap_err();
            (e.message, e.hint.unwrap())
        };
        udev_outcome(Some(0), "a warning").unwrap();
        assert!(of(126, "").0.contains("cancelled"));
        // As pkexec says it.
        let said = "Error executing command as another user: Not authorized\n\nReported.\n";
        let (message, hint) = of(127, said);
        assert!(message.contains("Not authorized; Reported."), "{message}");
        assert!(hint.starts_with("Enter your password"), "{hint}");
        let said = "Error executing command as another user: No authentication agent found.";
        assert!(of(127, said).1.starts_with("Install polkit"));
        let (message, hint) = of(NOT_WRITTEN, "sh: cannot create: Read-only file system");
        assert!(message.contains("Read-only file system"), "{message}");
        assert!(hint.starts_with("Add a udev rule"), "{hint}");
        assert!(of(NOT_RELOADED, "").1.starts_with("Restart the computer"));
    }

    #[test]
    fn group_names_are_those_the_engine_runs_in() {
        let text = "root:x:0:\nplugdev:x:46:ann\nbad line\nusers:x:100:\n";
        assert_eq!(group_names(text, &[100, 0]), ["root", "users"]);
    }

    #[cfg(unix)]
    #[test]
    fn a_connected_device_this_user_cant_open_isnt_set_up() {
        use std::os::unix::fs::PermissionsExt;
        if is_root() {
            eprintln!("skipped: root may open every file");
            return;
        }
        let cat = crate::catalog::Catalog::bundled().unwrap();
        let d = cat.device("anbernic-rg-cube").unwrap();
        let (sysfs, nodes) = (tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap());
        let closed = || connected_but_closed(sysfs.path(), nodes.path(), d);
        assert!(!closed());
        let dev = sysfs.path().join("1-2");
        std::fs::create_dir(&dev).unwrap();
        for (name, text) in [
            ("idVendor", "1782\n"),
            ("idProduct", "4d00\n"),
            ("busnum", "1\n"),
            ("devnum", "17\n"),
        ] {
            std::fs::write(dev.join(name), text).unwrap();
        }
        // Unplugged in between: not a question of access.
        assert!(!closed());
        std::fs::create_dir(nodes.path().join("001")).unwrap();
        let node = nodes.path().join("001/017");
        std::fs::write(&node, "").unwrap();
        assert!(!closed());
        std::fs::set_permissions(&node, std::fs::Permissions::from_mode(0o444)).unwrap();
        assert!(closed());
        // Another device's file doesn't matter.
        std::fs::write(dev.join("idProduct"), "4d01\n").unwrap();
        assert!(!closed());
    }
}
