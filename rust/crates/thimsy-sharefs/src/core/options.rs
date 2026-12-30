// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! thimsy-sharefs's command line (linux/src/thimsy-sharefs/README.md, "Command line"). thimsy-session's Shares module
//! writes it from a share slot's keys (core/share_mounts.rs fuse_client); the password never is in it: it comes through
//! --password-fd, read to its end.

use thimsy_base::number;

use crate::bytes;
use crate::core::secret::Secret;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Protocol {
    Webdav,
    Ftp,
}

pub struct Options {
    /// 1 to 4, for the log
    pub slot: i32,
    /// the share's name, for the log
    pub name: Vec<u8>,
    pub protocol: Protocol,
    /// a name, an IPv4 address, or an IPv6 address with or without brackets
    pub host: Vec<u8>,
    /// 0: the protocol's (80, 443, 21; 990 is FTP over implicit TLS)
    pub port: i32,
    /// the folder on the server (empty or "/": its own)
    pub path: Vec<u8>,
    /// empty: anonymous (FTP) or no sign-in (WebDAV)
    pub user: Vec<u8>,
    /// read from `password_fd`
    pub password: Secret,
    /// https; FTP: AUTH TLS (explicit) on any port but 990, implicit on 990
    pub tls: bool,
    /// with `tls`: accept a certificate that is self-signed or for another name
    pub insecure: bool,
    pub read_only: bool,
    /// the opened /dev/fuse that the session mounts with
    pub fuse_fd: Option<i32>,
    pub password_fd: Option<i32>,
    /// "probed\n" once the server answered
    pub status_fd: Option<i32>,
    /// "go\n" once the session mounted
    pub go_fd: Option<i32>,
    /// where a file being written is kept until it is sent
    pub spool_dir: Vec<u8>,
    /// the group the share's files show; None: this process's own
    pub gid: Option<u32>,
    /// reach the server, print "ok" or the error, exit (by hand)
    pub probe_only: bool,
    /// Not on the command line, as the next; the tests make both small. A transfer that moves nothing for this many
    /// seconds is ended.
    pub quiet_s: u32,
    /// Once a WebDAV upload is out, its answer may take a second more for each so many bytes: a proxy hands the file on
    /// only then, or the server moves it to another disk.
    pub quiet_step: u64,
}

impl Default for Options {
    fn default() -> Self {
        Self {
            slot: 0,
            name: vec![],
            protocol: Protocol::Webdav,
            host: vec![],
            port: 0,
            path: vec![],
            user: vec![],
            password: Secret::default(),
            tls: false,
            insecure: false,
            read_only: false,
            fuse_fd: None,
            password_fd: None,
            status_fd: None,
            go_fd: None,
            spool_dir: vec![],
            gid: None,
            probe_only: false,
            quiet_s: 30,
            quiet_step: 16 << 20,
        }
    }
}

fn within(text: &[u8], most: i32) -> Option<i32> {
    let n = i32::try_from(number::exact(text)?).ok()?;
    (0..=most).contains(&n).then_some(n)
}

/// `args`: the arguments without the program's name. An error for an unknown option, a missing value, a bad number, no
/// --type or --host, or (unless --probe-only) a missing descriptor or spool folder.
pub fn parse(args: impl IntoIterator<Item = Vec<u8>>) -> Result<Options, Vec<u8>> {
    let mut o = Options::default();
    let mut have_type = false;
    let mut args = args.into_iter();
    while let Some(a) = args.next() {
        match a.as_slice() {
            b"--tls" => o.tls = true,
            b"--insecure" => o.insecure = true,
            b"--read-only" => o.read_only = true,
            b"--probe-only" => o.probe_only = true,
            _ if a.len() < 3 || !a.starts_with(b"--") => {
                return Err(bytes!("unexpected argument: ", a));
            }
            _ => {
                let Some(v) = args.next() else {
                    return Err(bytes!(a, " needs a value"));
                };
                let int = |most| within(&v, most).ok_or_else(|| bytes!("bad ", a, ": ", v));
                match a.as_slice() {
                    b"--slot" => o.slot = int(99)?,
                    b"--name" => o.name = v,
                    b"--type" => {
                        o.protocol = match v.as_slice() {
                            b"webdav" => Protocol::Webdav,
                            b"ftp" => Protocol::Ftp,
                            _ => return Err(bytes!("bad --type (webdav or ftp): ", v)),
                        };
                        have_type = true;
                    }
                    b"--host" => o.host = v,
                    b"--port" => o.port = int(65535)?,
                    b"--path" => o.path = v,
                    b"--user" => o.user = v,
                    b"--spool-dir" => o.spool_dir = v,
                    b"--gid" => o.gid = Some(int(65535)?.unsigned_abs()),
                    b"--fuse-fd" => o.fuse_fd = Some(int(65535)?),
                    b"--password-fd" => o.password_fd = Some(int(65535)?),
                    b"--status-fd" => o.status_fd = Some(int(65535)?),
                    b"--go-fd" => o.go_fd = Some(int(65535)?),
                    _ => return Err(bytes!("unknown option: ", a)),
                }
            }
        }
    }
    if !have_type {
        return Err(b"--type is needed".to_vec());
    }
    if o.host.is_empty() {
        return Err(b"--host is needed".to_vec());
    }
    if !o.tls {
        o.insecure = false; // nothing to accept without TLS
    }
    if !o.probe_only {
        if o.fuse_fd.is_none() || o.status_fd.is_none() || o.go_fd.is_none() {
            return Err(
                b"--fuse-fd, --status-fd and --go-fd are needed (or --probe-only)".to_vec(),
            );
        }
        if o.spool_dir.is_empty() && !o.read_only {
            return Err(b"--spool-dir is needed unless --read-only".to_vec());
        }
    }
    Ok(o)
}

pub const USAGE: &str = "\
usage: thimsy-sharefs --type webdav|ftp --host HOST [--port N] [--path DIR] [--user NAME]
         [--password-fd FD] [--tls [--insecure]] [--read-only] [--slot N] [--name NAME] [--gid GID]
         (--fuse-fd FD --status-fd FD --go-fd FD --spool-dir DIR | --probe-only)
thimsy-session starts it for a WebDAV or FTP share (linux/src/thimsy-sharefs/README.md).
";
