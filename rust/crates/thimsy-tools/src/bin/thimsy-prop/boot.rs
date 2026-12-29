// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-prop boot: writes ro.* from build.props, the running system (the kernel's release, the unit's serial),
//! device.json and install.json, then seals ro.*; then stores each persist.* default of --defaults that persist.props has
//! no value for (S02props), also when ro.* can't be sealed or was already sealed.

use std::fs::File;
use std::os::unix::ffi::OsStringExt;
use std::os::unix::fs::FileExt;

use thimsy_base::config::{ConfigStore, MAX_VALUE_LENGTH, Map, SetError, is_valid_key};
use thimsy_base::json::{self, ParseOptions, Value};
use thimsy_base::{atomic_file, path as as_path, show, sys};

use crate::device::{self, key_part, scalar};

/// What boot says on stderr, and how often: with any, it exits 2.
#[derive(Default)]
pub struct Warnings(u32);

impl Warnings {
    pub fn say(&mut self, what: std::fmt::Arguments) {
        eprintln!("thimsy-prop boot: {what}");
        self.0 += 1;
    }
}

/// The keys one file gives, or the running system.
pub struct Source {
    /// For messages
    name: Vec<u8>,
    props: Vec<(Vec<u8>, Vec<u8>)>,
}

impl Source {
    pub fn new(name: &[u8]) -> Self {
        Self {
            name: name.to_vec(),
            props: Vec::new(),
        }
    }

    /// Within one source, the first (most explicit) wins. An empty value is none.
    pub fn add(&mut self, key: &[u8], value: &[u8]) {
        if !value.is_empty() && !self.props.iter().any(|p| p.0 == key) {
            self.props.push((key.to_vec(), value.to_vec()));
        }
    }
}

/// The most boot reads of install.json; the installer writes three short keys.
const MAX_INSTALL_FILE_BYTES: u64 = 64 << 10;

fn parse_object(path: &[u8], text: &[u8], warnings: &mut Warnings) -> Option<Value> {
    let path = show(path);
    match json::parse(text, ParseOptions::default()) {
        Ok(value @ Value::Object(_)) => Some(value),
        Ok(_) => {
            warnings.say(format_args!("{path}: not a JSON object"));
            None
        }
        Err(why) => {
            warnings.say(format_args!("{path}: {why}"));
            None
        }
    }
}

/// install.json is in nano's folder on the data partition, and Nano starts only after this program ends: a FIFO under
/// its name would hold the boot for good, and a file too big for the memory would end this program before it wrote any
/// ro.* key. Either is left out with a warning; no file is normal: an image written by another tool has none. It is on a
/// user-writable card partition, so it may only add ro.thimsy.install.*.
fn install_source(path: &[u8], warnings: &mut Warnings) -> Option<Source> {
    let text = match atomic_file::read_regular(path, MAX_INSTALL_FILE_BYTES) {
        Ok(text) => text,
        Err(e) => {
            let code = sys::code(&e);
            if code != sys::ENOENT {
                warnings.say(format_args!(
                    "{}: ignored: {}",
                    show(path),
                    sys::strerror(code)
                ));
            }
            return None;
        }
    };
    let document = parse_object(path, &text, warnings)?;
    let mut out = Source::new(path);
    for (key, value) in document.members() {
        if let Some(value) = scalar(value) {
            let key = format!("ro.thimsy.install.{}", key_part(key));
            out.add(key.as_bytes(), &value);
        }
    }
    Some(out)
}

// ---- the running system: ro.thimsy.kernel and ro.thimsy.serial (S-16, S-12; CU-REG-BUILD) --------

/// U-Boot's crc32_no_comp (lib/crc32.c): zlib's CRC-32 without the inversion before and after.
fn crc32_no_comp(crc: u32, bytes: impl Iterator<Item = u8>) -> u32 {
    bytes.fold(crc, |crc, byte| {
        (0..8).fold(crc ^ u32::from(byte), |crc, _| {
            crc >> 1 ^ if crc & 1 != 0 { 0xedb8_8320 } else { 0 }
        })
    })
}

/// The serial U-Boot makes from a Rockchip CPU id (arch/arm/mach-rockchip/misc.c, rockchip_cpuid_set(), the same mix as
/// the vendor kernel's rockchip-cpuinfo.c): the odd bytes and the even bytes of the 16, a CRC of each, 16 lower-case hex
/// digits. So a unit whose U-Boot did not put serial-number in the device tree gets the serial a U-Boot that did would
/// have given (guess: read from memory of U-Boot's source; Phase 0 check in TODO.md, CU-REG-BUILD).
fn serial_from_cpuid(cpuid: &[u8; 16]) -> String {
    let every_second = |from: usize| cpuid.iter().skip(from).step_by(2).copied();
    let low = crc32_no_comp(0, every_second(1));
    let high = crc32_no_comp(low, every_second(0));
    format!("{high:08x}{low:08x}")
}

/// Where a Rockchip OTP or eFuse keeps the CPU id's 16 bytes, by the nvmem device's compatible (guesses from mainline's
/// device trees: rk356x-base.dtsi's cpu-id cell at 0x0a, rk3399's and rk3588's at 0x07; Phase 0 check in TODO.md,
/// CU-REG-BUILD).
const CPUID_CELLS: [(&[u8], u64); 4] = [
    (b"rockchip,rk3568-otp", 0x0a),
    (b"rockchip,rk3588-otp", 0x07),
    (b"rockchip,rk3399-efuse", 0x07),
    (b"rockchip,rk3328-efuse", 0x07),
];

/// A serial read from the device tree, kept to [A-Za-z0-9._-] (the property is NUL-terminated and may carry padding);
/// empty when nothing printable is left.
fn clean_serial(raw: &[u8]) -> Vec<u8> {
    let legal = |c: &u8| c.is_ascii_alphanumeric() || b"._-".contains(c);
    let text = raw.iter().copied().take_while(|c| *c != 0);
    text.filter(legal).take(MAX_VALUE_LENGTH).collect()
}

/// The unit's serial: the device tree's serial-number (U-Boot writes it on Rockchip), else the CPU id in a Rockchip OTP
/// or eFuse through nvmem, mixed as U-Boot mixes it; empty when neither is there (the QEMU disk). The one serial every
/// reader uses (DEVINFO's System Information, PCFG-A's device identity).
fn unit_serial(device_tree: &[u8], nvmem: &[u8]) -> Vec<u8> {
    if let Ok(raw) = atomic_file::read(device_tree) {
        let serial = clean_serial(&raw);
        if !serial.is_empty() {
            return serial;
        }
    }
    let Ok(entries) = std::fs::read_dir(as_path(nvmem)) else {
        return Vec::new();
    };
    let mut names: Vec<Vec<u8>> = entries
        .flatten()
        .map(|entry| entry.file_name().into_vec())
        .filter(|name| !name.starts_with(b"."))
        .collect();
    names.sort();
    for name in names {
        let device = [nvmem, b"/", &name].concat();
        let Ok(compatible) = atomic_file::read(&[&device, &b"/of_node/compatible"[..]].concat())
        else {
            continue;
        };
        for (cell, offset) in CPUID_CELLS {
            // compatible is a list of NUL-terminated strings.
            if !compatible.split(|c| *c == 0).any(|one| one == cell) {
                continue;
            }
            let mut id = [0; 16];
            let read = File::open(as_path(&[&device, &b"/nvmem"[..]].concat()))
                .and_then(|f| f.read_at(&mut id, offset));
            let blank = id.iter().all(|b| matches!(b, 0 | 0xff)); // an unprogrammed fuse block
            if read.is_ok_and(|n| n == id.len()) && !blank {
                return serial_from_cpuid(&id).into_bytes();
            }
        }
    }
    Vec::new()
}

/// What boot reads from the running system, after build.props and before device.json (so a device.json "props" entry
/// cannot stand in for them): ro.thimsy.kernel, uname's release (S-16's About line), and ro.thimsy.serial. A missing
/// serial is no warning: the QEMU disk has none.
fn runtime_source(device_tree: &[u8], nvmem: &[u8]) -> Source {
    let mut out = Source::new(b"the running system");
    out.add(
        b"ro.thimsy.kernel",
        &sys::kernel_release().unwrap_or_default(),
    );
    out.add(b"ro.thimsy.serial", &unit_serial(device_tree, nvmem));
    out
}

// ---- files of key=value lines ------------------------------------------------------------------

fn trim(text: &[u8]) -> &[u8] {
    let space = |c: &u8| matches!(c, b' ' | b'\t');
    let start = text.iter().position(|c| !space(c)).unwrap_or(text.len());
    let end = text
        .iter()
        .rposition(|c| !space(c))
        .map_or(start, |e| e + 1);
    &text[start..end]
}

/// A key=value file: build.props (prefix "ro.") or the image's defaults for settings (prefix "persist."). '#' comments
/// and blank lines are ignored; any other line that is not a key=value line with a key under prefix is a warning (`what`
/// names the expected line in it, "an ro.*").
fn props_source(
    text: &[u8],
    path: &[u8],
    prefix: &str,
    what: &str,
    warnings: &mut Warnings,
) -> Source {
    let mut out = Source::new(path);
    for (index, line) in text.split(|c| *c == b'\n').enumerate() {
        let line = line.strip_suffix(b"\r").unwrap_or(line);
        let content = trim(line);
        if content.is_empty() || content.starts_with(b"#") {
            continue;
        }
        let eq = line.iter().position(|c| *c == b'=').unwrap_or(line.len());
        let key = trim(&line[..eq]);
        if eq == line.len() || !key.starts_with(prefix.as_bytes()) || !is_valid_key(key) {
            warnings.say(format_args!(
                "{}:{}: \"{}\" ignored (not {what} key=value line)",
                show(path),
                index + 1,
                show(line)
            ));
            continue;
        }
        // As Android's build.prop loader: whitespace around the value is not part of it.
        out.add(key, trim(&line[eq + 1..]));
    }
    out
}

/// The image's defaults for settings (OA-35; S02props passes thimsy-data's copy of mods/nano-theme.props, the theme
/// settings Android's build.prop gets): every persist.* key that persist.props has no value for is stored there, as a
/// choice made in Settings is; a stored value is never changed, so a later choice sticks and a default changed by a later
/// release reaches new installs only. A line that is not a persist.* key=value line, or a value the store refuses, is a
/// warning. False when the store could not be written.
fn seed_defaults(store: &ConfigStore, path: &[u8], warnings: &mut Warnings) -> bool {
    let file = show(path);
    let Ok(text) = atomic_file::read(path) else {
        warnings.say(format_args!("{file}: missing"));
        return true;
    };
    let source = props_source(&text, path, "persist.", "a persist.*", warnings);
    // set_defaults refuses the whole map for one bad value, so a bad value is dropped here, alone.
    let mut defaults = Map::new();
    for (key, value) in source.props {
        let bad = if value.contains(&0) {
            SetError::InvalidValue
        } else if value.len() > MAX_VALUE_LENGTH {
            SetError::ValueTooLong
        } else {
            defaults.insert(key, value);
            continue;
        };
        warnings.say(format_args!("{file}: {} ignored: {bad}", show(&key)));
    }
    match store.set_defaults(&defaults) {
        Ok(_) => true,
        Err(why) => {
            warnings.say(format_args!("{file}: the defaults were not stored: {why}"));
            why != SetError::IoError
        }
    }
}

fn env_or(name: &str, default: &str) -> Vec<u8> {
    match std::env::var_os(name) {
        Some(value) if !value.is_empty() => value.into_vec(),
        _ => default.into(),
    }
}

/// The sources in one, an earlier one's key winning: each with its value and the source it came from.
fn merge(sources: &[Source], warnings: &mut Warnings) -> Vec<(Vec<u8>, Vec<u8>)> {
    let mut merged: Vec<(Vec<u8>, Vec<u8>, &Source)> = Vec::new();
    for source in sources {
        for (key, value) in &source.props {
            match merged.iter().find(|m| m.0 == *key) {
                Some((_, had, from)) if had != value => warnings.say(format_args!(
                    "{} from {} ignored: already set by {}",
                    show(key),
                    show(&source.name),
                    show(&from.name)
                )),
                Some(_) => {}
                None => merged.push((key.clone(), value.clone(), source)),
            }
        }
    }
    merged.into_iter().map(|m| (m.0, m.1)).collect()
}

pub fn run(args: &[Vec<u8>]) -> u8 {
    let mut device_path = env_or("THIMSY_DEVICE_JSON", "/usr/share/thimsy/device.json");
    let mut build_path = env_or("THIMSY_BUILD_PROPS", "/usr/share/thimsy/build.props");
    // The card's thimsy/ folder on the data partition, which S00base has mounted at /storage before S02props runs
    // (G2e-14, linux/docs/init.md); S02props passes all three paths itself, and --defaults (OA-35).
    let mut install_path = env_or("THIMSY_INSTALL_JSON", "/storage/thimsy/install.json");
    let mut defaults_path = Vec::new(); // no defaults unless given
    let device_tree = env_or("THIMSY_SERIAL_DT", "/proc/device-tree/serial-number");
    let nvmem = env_or("THIMSY_NVMEM_DIR", "/sys/bus/nvmem/devices");
    for pair in args.chunks(2) {
        let [option, value] = pair else {
            return crate::usage();
        };
        *match &option[..] {
            b"--device" => &mut device_path,
            b"--install" => &mut install_path,
            b"--build" => &mut build_path,
            b"--defaults" => &mut defaults_path,
            _ => return crate::usage(),
        } = value.clone();
    }
    let Some(store) = crate::open_store() else {
        return 1;
    };
    let mut warnings = Warnings::default();
    let seed = |warnings: &mut Warnings| {
        defaults_path.is_empty() || seed_defaults(&store, &defaults_path, warnings)
    };
    // The defaults are seeded whenever the store opens, as S02props' old loop did after a failed boot: also when ro.* was
    // already sealed this boot or can't be sealed (W8-DEFAULTS-10).
    if store.read_only_sealed() {
        eprintln!("thimsy-prop boot: ro.* is already sealed for this boot");
        seed(&mut warnings);
        return 1;
    }
    let mut sources = Vec::new(); // in precedence order: an earlier source's key wins
    let missing = |path: &[u8], warnings: &mut Warnings| {
        warnings.say(format_args!("{}: missing", show(path)));
    };
    match atomic_file::read(&build_path) {
        Ok(text) => sources.push(props_source(
            &text,
            &build_path,
            "ro.",
            "an ro.*",
            &mut warnings,
        )),
        Err(_) => missing(&build_path, &mut warnings),
    }
    sources.push(runtime_source(&device_tree, &nvmem));
    match atomic_file::read(&device_path) {
        Ok(text) => {
            if let Some(d) = parse_object(&device_path, &text, &mut warnings) {
                sources.push(device::source(&d, &device_path, &mut warnings));
            }
        }
        Err(_) => missing(&device_path, &mut warnings),
    }
    sources.extend(install_source(&install_path, &mut warnings));

    let mut failed = false;
    for (key, value) in merge(&sources, &mut warnings) {
        if let Err(why) = store.set(&key, &value) {
            warnings.say(format_args!("{}: {why}", show(&key)));
            failed |= why == SetError::IoError;
        }
    }
    let sealed = store.seal_read_only();
    if !sealed {
        eprintln!("thimsy-prop boot: can't seal ro.*");
    }
    failed |= !seed(&mut warnings);
    match warnings.0 {
        _ if failed || !sealed => 1,
        0 => 0,
        _ => 2,
    }
}
