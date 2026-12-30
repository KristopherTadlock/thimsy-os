// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Network shares (SHARES, FEATURE-GAPS N-1; linux/docs/session.md "Network shares"; DECISIONS.md CU-SHARES): the pure
//! half of the Shares module. It reads a share slot from Nano's keys, decides the kernel mount calls for it, classifies
//! a failed call into the error names Nano shows, and plans when each slot is mounted, retried and taken down
//! ([`Planner`]). io/share.rs does the system calls.
//!
//! The keys are Nano's (nano/NanoShareConfig.h, Android's share_config.h), the same on both builds:
//!   persist.gammaos.share.<n>.{name,type,host,port,path,user,pass,domain,tls,insecure,ro,enabled}
//!   sys.gammaos.share.<n>.error   "" or unreachable, signin, notfound, denied, certificate, tls, protocol, failed
//! for n in 1..4. This file follows that documented layout and Nano's checks; it shares no code with Nano (I5). The
//! password is stored as its bytes in lowercase hex (Linux's form; Nano's platform/linux/ShareSecrets.cpp writes it).
//!
//! SMB goes to the kernel's cifs client (SMB 3, then 2.1 when the server refuses 3), NFS to its nfs client (version 3,
//! as Android's libnfs, then 4.1). Both mount at /mnt/shares/<name>, SMB files owned by nano and group library (NFS:
//! the server's owners), nosuid and nodev, read-only when the slot says so. WebDAV and FTP go to thimsy-sharefs
//! (WEBDAV, OA-83 OQ-WEBDAV; DECISIONS.md CU-WEBDAV), a FUSE client on libcurl that runs as nano: the session opens
//! /dev/fuse, starts the client with it, and mounts "fuse.thimsy-sharefs" at /mnt/shares/<name> once the client has
//! reached the server ([`FuseClient`]; io/share.rs has the handshake). An image without thimsy-sharefs reports "failed"
//! for such a slot and does not retry it.

use std::ffi::c_ulong;
use std::net::Ipv4Addr;

use thimsy_base::number::leading_long;
use thimsy_base::sys::{EACCES, ECONNREFUSED, EHOSTUNREACH, ENOENT, ENOTDIR, EPERM, ETIMEDOUT};
use thimsy_base::users::{GID_LIBRARY, UID_NANO};

use super::bytes::{contains, whole_number};
use super::usb_gadget::DEBUG_ADDRESS;
use super::volume_policy::parse_mount_info;
use super::{Ms, NEVER};
use crate::io::sys::{
    ECONNABORTED, ECONNRESET, EHOSTDOWN, EINPROGRESS, EKEYEXPIRED, EKEYREJECTED, ENETDOWN,
    ENETUNREACH, ENXIO, EOPNOTSUPP, EPROTO, EPROTONOSUPPORT, MS_NODEV, MS_NOSUID, MS_RDONLY,
};

pub const MAX_SHARES: usize = 4;
/// The directory the shares mount under: a small tmpfs the module mounts over the root's empty /mnt/shares (the root is
/// read-only), so a share's mount point can be made.
pub const SHARES_ROOT: &str = "/mnt/shares";
/// The longest value a key holds (config::MAX_VALUE_LENGTH; Android's PROP_VALUE_MAX - 1).
pub const MAX_VALUE: usize = 91;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Kind {
    #[default]
    Unknown,
    Smb,
    Nfs,
    Webdav,
    Ftp,
}

impl Kind {
    /// Nano's stored type names.
    pub fn from_key(key: &[u8]) -> Self {
        match key {
            b"smb" | b"cifs" => Self::Smb,
            b"nfs" => Self::Nfs,
            b"webdav" | b"http" | b"https" => Self::Webdav,
            b"ftp" | b"ftps" => Self::Ftp,
            _ => Self::Unknown,
        }
    }

    pub fn name(self) -> &'static str {
        match self {
            Self::Smb => "SMB",
            Self::Nfs => "NFS",
            Self::Webdav => "WebDAV",
            Self::Ftp => "FTP",
            Self::Unknown => "unknown",
        }
    }

    /// Whether it is mounted by thimsy-sharefs rather than by a kernel client.
    pub fn uses_fuse_client(self) -> bool {
        matches!(self, Self::Webdav | Self::Ftp)
    }
}

/// Nano's error names (NanoShareConfig.h ShareError), in its order.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ShareError {
    Unreachable = 1,
    SignIn,
    NotFound,
    Denied,
    Certificate,
    Tls,
    Protocol,
    Failed,
}

impl ShareError {
    pub const ALL: [Self; 8] = [
        Self::Unreachable,
        Self::SignIn,
        Self::NotFound,
        Self::Denied,
        Self::Certificate,
        Self::Tls,
        Self::Protocol,
        Self::Failed,
    ];

    /// As stored, which Nano's menus turn into labels and hints (NanoShareConfig.cpp kErrorNames).
    pub fn key(self) -> &'static str {
        match self {
            Self::Unreachable => "unreachable",
            Self::SignIn => "signin",
            Self::NotFound => "notfound",
            Self::Denied => "denied",
            Self::Certificate => "certificate",
            Self::Tls => "tls",
            Self::Protocol => "protocol",
            Self::Failed => "failed",
        }
    }

    /// None for ""; an unknown name is Failed, as Nano reads it.
    pub fn from_key(key: &str) -> Option<Self> {
        let named = Self::ALL.into_iter().find(|e| e.key() == key);
        (!key.is_empty()).then(|| named.unwrap_or(Self::Failed))
    }

    /// The more telling of two errors, the one Nano should show.
    pub fn more_telling(self, other: Self) -> Self {
        let rank = |error| match error {
            Self::SignIn => 0,
            Self::Denied => 1,
            Self::NotFound => 2,
            Self::Certificate => 3,
            Self::Tls => 4,
            Self::Protocol => 5,
            Self::Unreachable => 6,
            Self::Failed => 7,
        };
        if rank(other) < rank(self) {
            other
        } else {
            self
        }
    }
}

/// How an attempt to mount a share ended.
pub type Mounted = Result<(), ShareError>;

// ---- A slot ---------------------------------------------------------------------------------------------------------

/// A slot as the keys hold it.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Config {
    /// From 1
    pub slot: usize,
    pub name: Vec<u8>,
    pub kind: Kind,
    /// Without a port or an IPv6 address's brackets, where [`Config::read`] could tell
    pub host: Vec<u8>,
    /// 0: the protocol's default. NFS uses none: the server's portmapper says.
    pub port: u16,
    /// SMB: the share name (and folders below it); NFS: the export
    pub path: Vec<u8>,
    /// Empty signs in as guest
    pub user: Vec<u8>,
    /// Decoded; None when the stored value was not in the stored form
    pub password: Option<Vec<u8>>,
    /// SMB workgroup
    pub domain: Vec<u8>,
    pub read_only: bool,
    pub enabled: bool,
    pub use_tls: bool,
    pub allow_self_signed: bool,
}

/// persist.gammaos.share.<slot>.<field>
pub fn slot_key(slot: usize, field: &str) -> String {
    format!("persist.gammaos.share.{slot}.{field}")
}

/// sys.gammaos.share.<slot>.error
pub fn error_store_key(slot: usize) -> String {
    format!("sys.gammaos.share.{slot}.error")
}

/// The slot a persist.gammaos.share.<n>.<field> key belongs to; None for any other key.
pub fn slot_of_key(key: &str) -> Option<usize> {
    let (number, field) = key
        .strip_prefix("persist.gammaos.share.")?
        .split_once('.')?;
    let slot = usize::try_from(whole_number(number.as_bytes(), 3)?).ok()?;
    (!field.is_empty() && (1..=MAX_SHARES).contains(&slot)).then_some(slot)
}

/// The stored password's form: two hex digits per byte. None for an odd length or a character that is no hex digit.
pub fn decode_password(stored: &[u8]) -> Option<Vec<u8>> {
    let digit = |c: u8| char::from(c).to_digit(16);
    let byte = |pair: &[u8]| match pair {
        [high, low] => u8::try_from(digit(*high)? << 4 | digit(*low)?).ok(),
        _ => None,
    };
    stored.chunks(2).map(byte).collect()
}

/// A port as typed after an address: its digits and nothing else.
fn typed_port(text: &[u8]) -> Option<u16> {
    let port = u16::try_from(whole_number(text, 5)?).ok()?;
    (port > 0).then_some(port)
}

/// The server's address as people type it can hold its port ("nas:4455", "[fd00::5]:4455"), and an IPv6 address its
/// brackets: the bare address, and the port when there is one. None when it is neither.
fn split_address(typed: &[u8]) -> Option<(&[u8], Option<u16>)> {
    let place = |text: &[u8], wanted: u8| text.iter().position(|c| *c == wanted);
    if let Some(inner) = typed.strip_prefix(b"[") {
        let end = place(inner, b']')?;
        return match &inner[end + 1..] {
            [] => Some((&inner[..end], None)),
            [b':', port @ ..] => Some((&inner[..end], Some(typed_port(port)?))),
            _ => None,
        };
    }
    let colon = place(typed, b':')?;
    // With another colon it is an IPv6 address, which is no port's.
    let port = typed_port(&typed[colon + 1..])?;
    Some((&typed[..colon], Some(port)))
}

impl Config {
    /// Reads a slot through `get` (a key's value, empty when unset).
    pub fn read(get: impl Fn(&str) -> Vec<u8>, slot: usize) -> Self {
        let field = |name: &str| get(&slot_key(slot, name));
        let on = |name: &str| field(name) == b"1";
        let mut c = Self {
            slot,
            name: field("name"),
            kind: Kind::from_key(&field("type")),
            host: field("host"),
            port: u16::try_from(leading_long(&field("port"))).unwrap_or(0),
            path: field("path"),
            user: field("user"),
            password: decode_password(&field("pass")),
            domain: field("domain"),
            read_only: on("ro"),
            enabled: on("enabled"),
            use_tls: on("tls"),
            allow_self_signed: on("insecure"),
        };
        // The name lookup and the kernel take the bare address: the port goes to the slot's own unless Nano's Port row
        // has one. NFS has no port to give (the server's portmapper names it). What stays in the address then is a
        // problem().
        if let Some((host, port)) = split_address(&c.host)
            && (port.is_none() || c.kind != Kind::Nfs)
        {
            if c.port == 0 {
                c.port = port.unwrap_or(0);
            }
            c.host = host.to_vec();
        }
        c
    }

    pub fn present(&self) -> bool {
        !self.name.is_empty()
    }

    /// Switched on, and there.
    pub fn on(&self) -> bool {
        self.enabled && self.present()
    }

    /// /mnt/shares/<name>
    pub fn mount_point(&self) -> Vec<u8> {
        mount_point(&self.name)
    }

    /// Whether a mount depends on the same fields in both: on all but the slot and whether it is switched on.
    pub fn same_share(&self, other: &Self) -> bool {
        let other = Self {
            slot: self.slot,
            enabled: self.enabled,
            ..other.clone()
        };
        *self == other
    }

    /// Why the slot cannot be mounted, for the log: Nano's own checks (its editor refuses to switch such a slot on) and
    /// what the clients cannot take. `fuse_client`: the image has thimsy-sharefs and /dev/fuse; without it a WebDAV or
    /// FTP slot is a problem.
    pub fn problem(&self, fuse_client: bool) -> Option<String> {
        let fuse = self.kind.uses_fuse_client();
        if fuse && !fuse_client && self.present() && valid_name(&self.name) {
            let kind = self.kind.name();
            return Some(format!(
                "{kind} shares need thimsy-sharefs, which this image does not have"
            ));
        }
        self.fault().map(Into::into)
    }

    fn fault(&self) -> Option<&'static str> {
        let has_any = |text: &[u8], chars: &[u8]| text.iter().any(|c| chars.contains(c));
        let fuse = self.kind.uses_fuse_client();
        if !self.present() {
            return Some("the slot has no share");
        }
        if !valid_name(&self.name) {
            return Some("the name cannot be a folder under /mnt/shares");
        }
        if self.kind == Kind::Unknown {
            return Some("the share has no type");
        }
        if self.host.is_empty() {
            return Some("the share has no server address");
        }
        // The address goes into the mount's source (//host/share, host:/export) or the client's URL. A % is an IPv6
        // zone (fe80::1%wlan0), which the name lookup drops: the address then leads nowhere.
        if has_any(&self.host, b"/\\, \t\n\r%") {
            return Some("the server address has a character the mount cannot take");
        }
        // One colon is no IPv6 address: a port that split_address could not take (no number, or an NFS share's).
        let colons = self.host.iter().filter(|c| **c == b':').count();
        if colons == 1 || contains(&self.host, "]:") {
            return Some("the server address has a port this share cannot take");
        }
        if fuse && has_any(&self.host, b"@?#") {
            return Some("the server address has a character a URL cannot take");
        }
        if has_any(&self.path, b"\r\n") {
            return Some("the path has a line break");
        }
        if fuse {
            // WebDAV and FTP take any folder, the server's own included (an empty path). A line break in a name or a
            // password would end an FTP command early, so neither client takes one.
            let Some(password) = &self.password else {
                return Some("the stored password is not in the store's form");
            };
            if has_any(&self.user, b"\r\n") {
                return Some("the user name has a line break");
            }
            return has_any(password, b"\r\n\0").then_some(
                "the password has a line break, which the WebDAV and FTP sign-ins cannot send",
            );
        }
        if self.kind == Kind::Nfs {
            return self
                .path
                .is_empty()
                .then_some("the share has no export path");
        }
        if smb_share_path(&self.path).is_empty() {
            return Some("the share has no share name");
        }
        if self.password.is_none() {
            return Some("the stored password is not in the store's form");
        }
        // cifs takes a comma in a password written twice, but not in a user name or a workgroup.
        if has_any(&self.user, b",\n") {
            return Some("a comma in the user name cannot be passed to the kernel's SMB client");
        }
        has_any(&self.domain, b",\n")
            .then_some("a comma in the workgroup cannot be passed to the kernel's SMB client")
    }

    /// The TCP port an SMB or NFS server answers on: the slot's, else the protocol's own.
    pub fn service_port(&self) -> u16 {
        match (self.kind, self.port) {
            (Kind::Nfs, _) => 2049,
            (_, 0) => 445,
            (_, port) => port,
        }
    }

    fn mount_flags(&self) -> c_ulong {
        let read_only = if self.read_only { MS_RDONLY } else { 0 };
        MS_NOSUID | MS_NODEV | read_only
    }
}

/// A name Nano's editor accepts as a folder: not empty, no '/', not "." or "..", at most [`MAX_VALUE`] bytes, and (for
/// the kernel's mount table) no newline or NUL.
pub fn valid_name(name: &[u8]) -> bool {
    !matches!(name, b"" | b"." | b"..")
        && name.len() <= MAX_VALUE
        && !name.iter().any(|c| matches!(c, b'/' | b'\n' | 0))
}

pub fn mount_point(name: &[u8]) -> Vec<u8> {
    [SHARES_ROOT.as_bytes(), b"/", name].concat()
}

// ---- The kernel's clients -------------------------------------------------------------------------------------------

/// One mount(2) call: mount(source, target, fs_type, flags, data).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct MountCall {
    pub fs_type: &'static str,
    pub source: Vec<u8>,
    pub flags: c_ulong,
    pub data: Vec<u8>,
    /// For the log: "SMB 3", "SMB 2.1", "NFS 3", "NFS 4.1"
    pub what: &'static str,
}

fn is_ipv6(address: &[u8]) -> bool {
    address.contains(&b':')
}

/// The SMB share and the folders below it, as cifs wants them after "//host/": no leading slash, forward slashes.
fn smb_share_path(path: &[u8]) -> Vec<u8> {
    let slash = |c: &u8| matches!(c, b'/' | b'\\');
    let Some(start) = path.iter().position(|c| !slash(c)) else {
        return Vec::new();
    };
    let end = path.iter().rposition(|c| !slash(c)).unwrap_or(start);
    let forward = |c: &u8| if *c == b'\\' { b'/' } else { *c };
    path[start..=end].iter().map(forward).collect()
}

/// The calls to try, in order, for a share at its server's numeric address (IPv4 or IPv6 text, as the name lookup gave
/// it). None at all when it has a problem.
pub fn mount_calls(c: &Config, address: &str) -> Vec<MountCall> {
    if address.is_empty() || c.problem(false).is_some() {
        return Vec::new();
    }
    let call = |what, fs_type, source: &[u8], data| MountCall {
        fs_type,
        source: source.to_vec(),
        flags: c.mount_flags(),
        data,
        what,
    };
    if c.kind == Kind::Smb {
        let source = [b"//", &c.host[..], b"/", &smb_share_path(&c.path)].concat();
        let options = smb_options(c, address);
        let data = |version: &str| [version.as_bytes(), b",", &options].concat();
        return vec![
            call("SMB 3", "cifs", &source, data("vers=3")),
            call("SMB 2.1", "cifs", &source, data("vers=2.1")),
        ];
    }
    let (host, proto) = if is_ipv6(address.as_bytes()) {
        (format!("[{address}]:"), "tcp6")
    } else {
        (format!("{address}:"), "tcp")
    };
    let slash = if c.path.starts_with(b"/") { "" } else { "/" };
    let source = [host.as_bytes(), slash.as_bytes(), &c.path].concat();
    // soft, timeo=10 s, two retransmissions: a server that has gone returns an error to the reader within about half a
    // minute instead of hanging it, as Android's libnfs does. nolock: no rpc.statd on the image; locks stay local to
    // the device.
    let v3 = format!(
        "vers=3,proto={proto},mountproto={proto},nolock,soft,timeo=100,retrans=2,addr={address},mountaddr={address}"
    );
    let v4 = format!("vers=4.1,proto={proto},soft,timeo=100,retrans=2,addr={address}");
    vec![
        call("NFS 3", "nfs", &source, v3.into()),
        call("NFS 4.1", "nfs4", &source, v4.into()),
    ]
}

/// Owned by nano and group library, files 0664 and folders 0775, as Nano writes the drives; names in UTF-8.
fn smb_options(c: &Config, address: &str) -> Vec<u8> {
    let port = c.service_port();
    let mut options = format!(
        "ip={address},port={port},uid={UID_NANO},forceuid,gid={GID_LIBRARY},forcegid,file_mode=0664,dir_mode=0775,\
         iocharset=utf8"
    )
    .into_bytes();
    if !c.domain.is_empty() {
        options.extend([b",domain=", &c.domain[..]].concat());
    }
    // A blank user name is a guest: Samba's "map to guest" and Windows' guest account take the name "guest" with no
    // password (Android's libsmb2 connects the same way).
    if c.user.is_empty() {
        options.extend(b",username=guest,password=");
        return options;
    }
    options.extend([b",username=", &c.user[..], b",password="].concat());
    // cifs's option parser takes a comma in a password written twice. The password is the last option, so a doubled
    // comma at its end cannot swallow another option.
    for byte in c.password.iter().flatten() {
        options.push(*byte);
        if *byte == b',' {
            options.push(b',');
        }
    }
    options
}

/// The data with the password's value replaced by "<redacted>", for logs and fake hardware.
pub fn redact_data(data: &[u8]) -> Vec<u8> {
    const KEY: &[u8] = b"password=";
    let starts = |at: &usize| data[*at..].starts_with(KEY) && (*at == 0 || data[*at - 1] == b',');
    // The password is the last option (smb_options), so everything after it is the password.
    match (0..data.len()).find(starts) {
        Some(at) => [&data[..at + KEY.len()], b"<redacted>"].concat(),
        None => data.to_vec(),
    }
}

// ---- thimsy-sharefs (WebDAV, FTP) -----------------------------------------------------------------------------------

pub const FUSE_CLIENT_PATH: &str = "/usr/libexec/thimsy/thimsy-sharefs";
pub const FUSE_FS_TYPE: &str = "fuse.thimsy-sharefs";
/// Where the client may keep the files being written
pub const SPOOL_ROOT: &str = "/storage/.cache/thimsy-sharefs";
// The client's descriptors (its documented interface, linux/src/thimsy-sharefs/README.md).
/// The opened /dev/fuse
pub const FUSE_FD: i32 = 3;
/// The password, read to its end
pub const PASSWORD_FD: i32 = 4;
/// The status line it writes once the server answered ("probed")
pub const STATUS_FD: i32 = 5;
/// The line the session writes once the mount is made ("go")
pub const GO_FD: i32 = 6;

/// How the session starts and mounts the client for a slot.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FuseClient {
    /// After the program, up to the spool folder, which follows "--spool-dir": no password (it goes through
    /// [`PASSWORD_FD`])
    pub args: Vec<Vec<u8>>,
    /// [`SPOOL_ROOT`]/<slot>, made by the session, owned by nano
    pub spool_dir: String,
    /// The mount's source: the server's URL, without credentials
    pub source: Vec<u8>,
    pub flags: c_ulong,
    /// For the log: "WebDAV", "WebDAV over TLS", "FTP", "FTP over TLS"
    pub what: String,
}

/// None for a share that has a problem, or is a kernel client's.
pub fn fuse_client(c: &Config) -> Option<FuseClient> {
    if !c.kind.uses_fuse_client() || c.problem(true).is_some() {
        return None;
    }
    let ftp = c.kind == Kind::Ftp;
    let spool_dir = format!("{SPOOL_ROOT}/{}", c.slot);
    let mut args: Vec<Vec<u8>> = Vec::new();
    let mut option = |name: &str, value: &[u8]| args.extend([name.into(), value.to_vec()]);
    option("--slot", c.slot.to_string().as_bytes());
    option("--name", &c.name);
    option("--type", if ftp { b"ftp" } else { b"webdav" });
    option("--host", &c.host);
    option("--port", c.port.to_string().as_bytes());
    option("--path", &c.path);
    option("--user", &c.user);
    option("--fuse-fd", FUSE_FD.to_string().as_bytes());
    option("--password-fd", PASSWORD_FD.to_string().as_bytes());
    option("--status-fd", STATUS_FD.to_string().as_bytes());
    option("--go-fd", GO_FD.to_string().as_bytes());
    option("--spool-dir", spool_dir.as_bytes());
    option("--gid", GID_LIBRARY.to_string().as_bytes());
    for (on, name) in [
        (c.use_tls, "--tls"),
        (c.use_tls && c.allow_self_signed, "--insecure"),
        (c.read_only, "--read-only"),
    ] {
        if on {
            args.push(name.into());
        }
    }
    // The source names the server as the client reaches it, never with the sign-in.
    let scheme = match (ftp, c.use_tls) {
        (true, true) => "ftps://",
        (true, false) => "ftp://",
        (false, true) => "https://",
        (false, false) => "http://",
    };
    // An IPv6 address goes into a URL in brackets (the user may have typed them).
    let (open, close) = if is_ipv6(&c.host) && !c.host.starts_with(b"[") {
        ("[", "]")
    } else {
        ("", "")
    };
    let port = match c.port {
        0 => String::new(),
        port => format!(":{port}"),
    };
    let lead = c.path.iter().take_while(|c| **c == b'/').count();
    let source = [
        scheme.as_bytes(),
        open.as_bytes(),
        &c.host,
        close.as_bytes(),
        port.as_bytes(),
        b"/",
        &c.path[lead..],
    ];
    Some(FuseClient {
        args,
        spool_dir,
        source: source.concat(),
        flags: c.mount_flags(),
        what: format!(
            "{}{}",
            c.kind.name(),
            if c.use_tls { " over TLS" } else { "" }
        ),
    })
}

/// mount(2)'s data for the opened /dev/fuse at `fd`, the kernel's FUSE options. rootmode: the root is a folder
/// (S_IFDIR, octal). user_id and group_id: the mount's owner, the client's user. allow_other: not only that user, as
/// the session and the games' processes reach it as Nano does. default_permissions: the kernel checks the modes that
/// the client reports (0664 files, 0775 folders), so the client need not.
pub fn fuse_mount_data(fd: i32) -> String {
    format!(
        "fd={fd},rootmode=40000,user_id={UID_NANO},group_id={GID_LIBRARY},allow_other,default_permissions"
    )
}

/// Whether the client's status text so far holds its "probed" line. Whole lines only: a line without its newline yet
/// may still grow.
pub fn client_probed(status: &[u8]) -> bool {
    let mut lines = status.split_inclusive(|c| *c == b'\n');
    lines.any(|line| line == b"probed\n")
}

// ---- What an attempt came to ----------------------------------------------------------------------------------------

/// What a failed call's errno means for this kind of share (a guess per errno, checked on a unit: TODO.md "Phase 0,
/// network shares").
pub fn classify_mount_errno(kind: Kind, errno: i32) -> ShareError {
    match errno {
        // EINPROGRESS: cifs, and nothing answered its connect in 5 s (a firewall that drops it).
        EHOSTUNREACH | ENETUNREACH | ENETDOWN | EHOSTDOWN | ECONNREFUSED | ETIMEDOUT
        | EINPROGRESS => ShareError::Unreachable,
        ENOENT | ENOTDIR | ENXIO => ShareError::NotFound,
        // cifs turns both a refused sign-in (STATUS_LOGON_FAILURE) and a refused share (STATUS_ACCESS_DENIED) into
        // EACCES; a refused sign-in is the common one. NFS: the export does not allow this address.
        EACCES if kind == Kind::Smb => ShareError::SignIn,
        EKEYEXPIRED | EKEYREJECTED => ShareError::SignIn,
        EACCES | EPERM => ShareError::Denied,
        EOPNOTSUPP | EPROTO | EPROTONOSUPPORT | ECONNRESET | ECONNABORTED => ShareError::Protocol,
        _ => ShareError::Failed,
    }
}

/// Whether a failed call is worth the next call of the list: SMB only on a protocol answer (the server does not speak
/// SMB 3); NFS on anything but a refusal of this device (version 3 needs rpcbind and mountd, which a version-4-only
/// server lacks).
pub fn try_next_call(kind: Kind, error: ShareError) -> bool {
    match kind {
        Kind::Smb => error == ShareError::Protocol,
        Kind::Nfs => !matches!(error, ShareError::Denied | ShareError::SignIn),
        _ => false,
    }
}

/// How long to wait after the n-th failure in a row before trying again.
pub fn retry_delay(failures: u32) -> Ms {
    match failures {
        0 | 1 => 5000,
        2 => 10000,
        3 => 30000,
        4 => 60000,
        _ => 120000,
    }
}

/// How long a slot's keys must rest before a mount is tried: Nano's editor writes a slot as up to eleven keys, one
/// after another.
pub const SETTLE_MS: Ms = 500;

/// A mount attempt's child reports its result in its exit status: 0 mounted, 20 + the error's number for a failure
/// (these are thimsy-sharefs's numbers too).
pub fn exit_code(result: Mounted) -> i32 {
    result.map_or_else(|error| 20 + error as i32, |()| 0)
}

/// Any other status (an exec failure, a signal) is a failure too.
pub fn result_of_exit(code: i32) -> Mounted {
    if code == 0 {
        return Ok(());
    }
    let mut errors = ShareError::ALL.into_iter();
    Err(errors
        .find(|error| exit_code(Err(*error)) == code)
        .unwrap_or(ShareError::Failed))
}

// ---- What the system says -------------------------------------------------------------------------------------------

/// proc(5): mountinfo writes a space, tab, newline or backslash in a path as a backslash and three octal digits (\040,
/// \011, \012, \134). Each such escape becomes its byte again; a backslash that does not start one stays as it is.
fn decode_mount_point(field: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(field.len());
    let mut rest = field;
    loop {
        let (byte, used) = match rest {
            [] => return out,
            [b'\\', a @ b'0'..=b'3', b @ b'0'..=b'7', c @ b'0'..=b'7', ..] => {
                ((a - b'0') << 6 | (b - b'0') << 3 | (c - b'0'), 4)
            }
            [byte, ..] => (*byte, 1),
        };
        out.push(byte);
        rest = &rest[used..];
    }
}

fn mount_points(mount_info: &[u8]) -> impl Iterator<Item = Vec<u8>> {
    let mounts = parse_mount_info(mount_info).into_iter();
    mounts.map(|m| decode_mount_point(m.mount_point))
}

/// How many mounts mountinfo text (/proc/self/mountinfo) has at a path, one over the other.
pub fn mount_count(mount_info: &[u8], path: &[u8]) -> usize {
    mount_points(mount_info).filter(|p| p == path).count()
}

/// The mount points one level under /mnt/shares in mountinfo text, decoded, in its order.
pub fn shares_in_mount_info(mount_info: &[u8]) -> Vec<Vec<u8>> {
    let folder = mount_point(b"");
    let mut out: Vec<Vec<u8>> = Vec::new();
    for path in mount_points(mount_info) {
        let share = path
            .strip_prefix(&folder[..])
            .is_some_and(|name| !name.is_empty() && !name.contains(&b'/'));
        if share && !out.contains(&path) {
            out.push(path);
        }
    }
    out
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum NetState {
    Down,
    Up,
    #[default]
    Unknown,
}

/// The number a field starts with in base 16, as strtoul reads it from the kernel's own text.
fn hex(field: &[u8]) -> u64 {
    let digits = field
        .iter()
        .map_while(|c| char::from(*c).to_digit(16))
        .map(u64::from);
    digits.fold(0, |n, digit| n.saturating_mul(16).saturating_add(digit))
}

fn fields(line: &[u8]) -> Vec<&[u8]> {
    let words = line.split(|c| matches!(c, b' ' | b'\t'));
    words.filter(|word| !word.is_empty()).collect()
}

/// Whether a /proc/net/route line is the subnet of USB Debugging's own link: the destination and the mask of
/// [`DEBUG_ADDRESS`]. The kernel prints both as numbers in network byte order. Not told by the interface's name: a
/// tethering phone is a usbN too.
fn debug_link_route(destination: &[u8], mask: &[u8]) -> bool {
    let link = DEBUG_ADDRESS.split_once('/').and_then(|(ip, prefix)| {
        let ip: Ipv4Addr = ip.parse().ok()?;
        let bits: u32 = prefix.parse().ok()?;
        let mask = u32::MAX.checked_shl(32 - bits)?.to_be();
        Some((u32::from(ip).to_be() & mask, mask))
    });
    link.is_some_and(|(net, link_mask)| {
        hex(destination) == u64::from(net) && hex(mask) == u64::from(link_mask)
    })
}

/// Whether the device has a network, from /proc/net/route (IPv4: a route that is up, through an interface other than
/// lo) and /proc/net/if_inet6 (IPv6: an address of global scope on such an interface). `operstate` gives an interface's
/// /sys/class/net/<if>/operstate (empty when unknown); an interface that is "down" or "lowerlayerdown" does not count.
/// Nor does the route of USB Debugging's own link: it is there while a computer is on the cable, and leads to that
/// computer only. A phone or an adapter on USB counts. Unknown when neither file was read.
pub fn network_from(
    route: Option<&[u8]>,
    inet6: Option<&[u8]>,
    operstate: impl Fn(&[u8]) -> Vec<u8>,
) -> NetState {
    if route.is_none() && inet6.is_none() {
        return NetState::Unknown;
    }
    let up = |interface: &[u8]| {
        interface != b"lo"
            && !matches!(
                &operstate(interface)[..],
                b"down" | b"lowerlayerdown" | b"notpresent"
            )
    };
    let lines = |text: Option<_>| <[u8]>::split(text.unwrap_or(b""), |c| *c == b'\n').map(fields);
    // Iface Destination Gateway Flags RefCnt Use Metric Mask MTU Window IRTT; a header first.
    let v4 = lines(route).skip(1).any(|f| match f[..] {
        [_, destination, _, _, _, _, _, mask, ..] if debug_link_route(destination, mask) => false,
        // RTF_UP
        [interface, _, _, flags, ..] => hex(flags) & 1 != 0 && up(interface),
        _ => false,
    });
    // address ifindex prefixlen scope flags ifname; scope 00 is global.
    let has_network = v4
        || lines(inet6).any(|f| match f[..] {
            [_, _, _, scope, _, interface, ..] => scope == b"00" && up(interface),
            _ => false,
        });
    if has_network {
        NetState::Up
    } else {
        NetState::Down
    }
}

// ---- The planner ----------------------------------------------------------------------------------------------------

/// What the module must do now.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ShareStep {
    /// The slot as it is now
    Mount(Config),
    Unmount {
        /// The slot whose folder it is now
        slot: Option<usize>,
        mount_point: Vec<u8>,
    },
}

#[derive(Debug)]
struct Attempt {
    /// What it started with
    config: Config,
    /// The caller was told to end it: it is no config's, also when the keys change back.
    outdated: bool,
}

#[derive(Debug)]
struct Slot {
    config: Config,
    /// What it was mounted with, while it is
    mounted: Option<Config>,
    attempt: Option<Attempt>,
    /// Config::problem had something to say.
    problem: bool,
    failures: u32,
    /// Clients that ended under a mount since the config last changed
    losses: u32,
    next_try: Ms,
    error: Option<ShareError>,
}

impl Slot {
    fn new(slot: usize) -> Self {
        Self {
            config: Config {
                slot,
                ..Config::default()
            },
            mounted: None,
            attempt: None,
            problem: false,
            failures: 0,
            losses: 0,
            next_try: NEVER,
            error: None,
        }
    }

    fn mountable(&self) -> bool {
        self.config.on() && !self.problem
    }

    fn idle(&self) -> bool {
        self.mounted.is_none() && self.attempt.is_none()
    }

    /// Whether it is mounted, or being mounted, on the folder of this name.
    fn has_folder(&self, name: &[u8]) -> bool {
        let attempted = self.attempt.as_ref().map(|a| &a.config);
        let configs = self.mounted.iter().chain(attempted);
        configs.into_iter().any(|config| config.name == name)
    }

    /// A first try, or one that starts the count again.
    fn start_over(&mut self, at: Ms) {
        self.failures = 0;
        self.next_try = at;
    }

    fn failed(&mut self, error: ShareError, now: Ms) {
        self.error = Some(error);
        self.next_try = now + retry_delay(self.failures);
    }
}

/// Whether a share mounted with `mounted` must be mounted again for `now`: any field a mount of its kind depends on
/// differs.
fn remount_needed(mounted: &Config, now: &Config) -> bool {
    if now.kind.uses_fuse_client() {
        return !mounted.same_share(now);
    }
    // The kernel's clients take neither.
    let mounted = Config {
        use_tls: now.use_tls,
        allow_self_signed: now.allow_self_signed,
        ..mounted.clone()
    };
    !mounted.same_share(now)
}

/// One plan for the four slots. The module feeds it what happens (a slot's keys changed, a mount attempt ended, the
/// network came or went, the device sleeps or wakes) and does the steps [`Self::due`] hands back; a mount attempt then
/// runs in a child until [`Self::mount_done`]. Unmounts are lazy (MNT_DETACH), so the session never waits on a server
/// that has gone (io/share.rs unmount).
///
/// Rules:
///   - a slot is mounted while it is enabled, present, without a config problem, the network is up and the device
///     awake; else it is unmounted;
///   - an attempt that fails sets the slot's error and is tried again after [`retry_delay`]; a config change, the
///     network coming back or a wake tries again at once (the count starts again);
///   - an attempt that succeeds after its slot's keys changed mounted the share as it was before (another server,
///     another folder): down, and tried again with the new keys after [`SETTLE_MS`];
///   - a config problem is reported as Failed and not retried until the config changes (a mounted share edited into one
///     is taken down);
///   - two switched-on slots with one name would be one folder: the slot that is mounted there (or whose attempt runs)
///     keeps it, else the lower one. The other is Failed until the folder is free;
///   - the network going away unmounts every share and reports Unreachable for each enabled slot;
///   - a sleep unmounts every share (the error stays as it was); the wake tries them again;
///   - a mount whose config changed while it was up is another share: down at once, and up again with the new keys once
///     they have rested [`SETTLE_MS`], so never with half of an edit. TLS and Allow Self-Signed count for WebDAV and
///     FTP only (the kernel's clients take neither). Nano writes an edit between enabled 0 and 1, but the session can
///     read the off and on as one unchanged "enabled"; what the mount was made with is compared instead;
///   - an attempt whose slot's keys changed is ended ([`Self::take_outdated_attempt`]), and the next one starts only
///     when it is gone, so an old server's mount never lands on the new one's folder;
///   - a slot switched off, removed or renamed has its error cleared;
///   - a WebDAV or FTP mount whose client ended ([`Self::lost`]) is taken down and tried again after [`retry_delay`],
///     with the client's reason as the error.
#[derive(Debug)]
pub struct Planner {
    slots: [Slot; MAX_SHARES],
    /// Mount points to take down at the next due()
    unmounts: Vec<Vec<u8>>,
    network: bool,
    asleep: bool,
    fuse_client: bool,
}

impl Planner {
    /// `fuse_client`: whether the image has thimsy-sharefs ([`Config::problem`]).
    pub fn new(fuse_client: bool) -> Self {
        Self {
            slots: std::array::from_fn(|i| Slot::new(i + 1)),
            unmounts: Vec::new(),
            network: true,
            asleep: false,
            fuse_client,
        }
    }

    pub fn has_fuse_client(&self) -> bool {
        self.fuse_client
    }

    fn slot(&self, slot: usize) -> Option<&Slot> {
        self.slots.get(slot.checked_sub(1)?)
    }

    /// Whether shares may be up at all.
    fn awake(&self) -> bool {
        self.network && !self.asleep
    }

    /// The slot's keys as they are now (also the first reading at start).
    pub fn update(&mut self, c: Config, now: Ms) {
        let Some(s) = c.slot.checked_sub(1).and_then(|i| self.slots.get_mut(i)) else {
            return;
        };
        let was_on = s.config.on();
        let changed = !was_on || !c.same_share(&s.config);
        s.config = c;
        let mut unmount = |s: &mut Slot| {
            self.unmounts
                .extend(s.mounted.take().map(|c| c.mount_point()))
        };
        if !s.config.on() {
            // Switched off or removed: down, and nothing to report (init clears it on Android).
            unmount(s);
            s.problem = false;
            s.error = None;
            s.losses = 0;
            s.start_over(NEVER);
            return;
        }
        if changed {
            s.losses = 0;
        }
        s.problem = s.config.problem(self.fuse_client).is_some();
        if let Some(mounted) = &s.mounted {
            // An edit of a share that is up is used at once: down, and up again after the keys settle. Nano writes the
            // new keys between enabled 0 and 1, which the session can read as one unchanged value, so what the mount
            // was made with decides (CU-SHARES-7).
            if !remount_needed(mounted, &s.config) {
                return;
            }
            unmount(s);
        }
        if s.problem {
            s.error = Some(ShareError::Failed);
            s.start_over(NEVER);
            return;
        }
        // While an attempt runs, mount_done sees whether its config is still this one.
        if s.attempt.is_none() && (changed || s.next_try == NEVER) {
            if changed {
                s.error = None;
            }
            s.start_over(now + SETTLE_MS);
        }
    }

    /// A mount found under /mnt/shares at start (a session before made it): unmounted by [`Self::due`], before any slot
    /// is mounted.
    pub fn stray(&mut self, mount_point: Vec<u8>) {
        if !self.unmounts.contains(&mount_point) {
            self.unmounts.push(mount_point);
        }
    }

    fn unmount_all(&mut self) {
        let mounted = self.slots.iter_mut().filter_map(|s| s.mounted.take());
        self.unmounts.extend(mounted.map(|c| c.mount_point()));
    }

    /// Whether the device has a network (a route other than the loopback's).
    pub fn set_network(&mut self, up: bool, now: Ms) {
        if up == self.network {
            return;
        }
        self.network = up;
        if !up {
            self.unmount_all();
        }
        for s in self.slots.iter_mut().filter(|s| s.mountable()) {
            if !up {
                s.error = Some(ShareError::Unreachable);
            } else if s.idle() {
                s.error = None; // "Connecting..." while the attempt runs
                s.start_over(now);
            }
        }
    }

    pub fn network_up(&self) -> bool {
        self.network
    }

    pub fn sleep(&mut self) {
        self.asleep = true;
        self.unmount_all();
    }

    pub fn wake(&mut self, now: Ms) {
        self.asleep = false;
        if self.network {
            let idle = self.slots.iter_mut().filter(|s| s.mountable() && s.idle());
            idle.for_each(|s| s.start_over(now));
        }
    }

    /// The end of the attempt a Mount step started: mounted at the step's mount point, or why not (an attempt ended by
    /// a sleep or the network's loss is not counted).
    pub fn mount_done(&mut self, slot: usize, result: Mounted, now: Ms) {
        let awake = self.awake();
        let Some(s) = slot.checked_sub(1).and_then(|i| self.slots.get_mut(i)) else {
            return;
        };
        let Some(attempt) = s.attempt.take() else {
            return;
        };
        let current = !attempt.outdated && attempt.config.same_share(&s.config);
        let wanted = s.mountable() && awake;
        if result.is_ok() {
            if wanted && current {
                s.mounted = Some(attempt.config);
                s.error = None;
                s.start_over(NEVER);
                return;
            }
            // Switched off, asleep or offline while it connected; or its keys changed, and what came up is the share as
            // it was before (another server, another folder).
            self.unmounts.push(attempt.config.mount_point());
        }
        if !wanted {
            // update() said what to show, and wake() tries again.
            if result.is_err() && s.mountable() && !self.asleep {
                s.error = Some(ShareError::Unreachable);
            }
        } else if let (Err(error), true) = (result, current) {
            s.failures += 1;
            s.failed(error, now);
        } else {
            // The keys changed while it connected: try what they say now.
            s.error = None;
            s.start_over(now + SETTLE_MS);
        }
    }

    /// True once when the slot is switched on and its running attempt started with other keys than it has now: the
    /// caller ends that attempt (io/share.rs cancel) and still reports its end to [`Self::mount_done`], which starts
    /// over with the new keys, whatever the attempt came to.
    pub fn take_outdated_attempt(&mut self, slot: usize) -> bool {
        let Some(s) = slot.checked_sub(1).and_then(|i| self.slots.get_mut(i)) else {
            return false;
        };
        match &mut s.attempt {
            Some(a) if s.config.on() && !a.outdated && !a.config.same_share(&s.config) => {
                a.outdated = true;
                true
            }
            _ => false,
        }
    }

    /// The client serving the slot's mount at `mount_point` ended on its own (thimsy-sharefs crashed or was killed):
    /// its dead mount is taken down, the error is shown and the slot is tried again after [`retry_delay`], as a failed
    /// attempt; a client that keeps ending backs off further each time, even though each mount between succeeded.
    /// Nothing when the slot is not mounted there (a mount the planner took down already, whose client ended after it).
    pub fn lost(&mut self, slot: usize, mount_point: &[u8], error: Option<ShareError>, now: Ms) {
        let awake = self.awake();
        let Some(s) = slot.checked_sub(1).and_then(|i| self.slots.get_mut(i)) else {
            return;
        };
        if s.mounted.as_ref().map(Config::mount_point).as_deref() != Some(mount_point) {
            return;
        }
        // The dead mount (its reads now fail at once) comes down lazily.
        s.mounted = None;
        self.unmounts.push(mount_point.to_vec());
        if s.mountable() && awake {
            s.losses += 1;
            s.failures = s.losses.max(s.failures + 1);
            s.failed(error.unwrap_or(ShareError::Failed), now);
        }
    }

    /// The steps due now. A Mount step marks its slot busy until [`Self::mount_done`].
    pub fn due(&mut self, now: Ms) -> Vec<ShareStep> {
        let unmounts = std::mem::take(&mut self.unmounts);
        let step = |mount_point: Vec<u8>| {
            let at = |s: &Slot| s.config.mount_point() == mount_point;
            ShareStep::Unmount {
                slot: self.slots.iter().rposition(at).map(|i| i + 1),
                mount_point,
            }
        };
        let mut steps: Vec<_> = unmounts.into_iter().map(step).collect();
        for slot in 1..=MAX_SHARES {
            if !self.waits(slot) || self.slots[slot - 1].next_try > now {
                continue;
            }
            let s = &mut self.slots[slot - 1];
            s.attempt = Some(Attempt {
                config: s.config.clone(),
                outdated: false,
            });
            s.next_try = NEVER;
            steps.push(ShareStep::Mount(s.config.clone()));
        }
        steps
    }

    /// Whether the slot is to be mounted at its next try.
    fn waits(&self, slot: usize) -> bool {
        let waits = |s: &Slot| self.awake() && s.mountable() && s.idle();
        self.slot(slot).is_some_and(waits) && !self.name_taken(slot)
    }

    /// When [`Self::due`] next has something ([`NEVER`]: nothing until an input changes).
    pub fn next_deadline(&self) -> Ms {
        if !self.unmounts.is_empty() {
            return 0;
        }
        let waiting = (1..=MAX_SHARES).filter(|slot| self.waits(*slot));
        let tries = waiting.map(|slot| self.slots[slot - 1].next_try);
        tries.min().unwrap_or(NEVER)
    }

    /// The slot's error, as Nano reads it.
    pub fn error(&self, slot: usize) -> Option<ShareError> {
        let s = self.slot(slot)?;
        // Down, and it stays down: edited into a config problem while it was mounted, or another share has its folder.
        let stuck = || {
            let down = s.mounted.is_none() && s.config.on();
            (down && (s.problem || self.name_taken(slot))).then_some(ShareError::Failed)
        };
        s.error.or_else(stuck)
    }

    pub fn mounted(&self, slot: usize) -> bool {
        self.slot(slot).is_some_and(|s| s.mounted.is_some())
    }

    pub fn busy(&self, slot: usize) -> bool {
        self.slot(slot).is_some_and(|s| s.attempt.is_some())
    }

    /// Whether another slot has this slot's folder: a mount, an attempt, or a lower switched-on slot with the same name
    /// (the rules above).
    pub fn name_taken(&self, slot: usize) -> bool {
        let Some(s) = self.slot(slot) else {
            return false;
        };
        let name = &s.config.name;
        if s.has_folder(name) {
            return false;
        }
        let mut others = self.slots.iter().filter(|o| o.config.slot != slot);
        others.any(|o| {
            let lower = o.config.slot < slot && o.mountable() && o.config.name == *name;
            lower || o.has_folder(name)
        })
    }

    /// Whether any slot is switched on (the module watches the network only then).
    pub fn any_enabled(&self) -> bool {
        self.slots.iter().any(|s| s.config.on())
    }
}
