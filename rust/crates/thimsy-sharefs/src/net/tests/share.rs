// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A server of one kind and the folder it serves.

use std::fs::{self, File, OpenOptions};
use std::io;
use std::net::{TcpListener, TcpStream};
use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::{Child, Command};
use std::sync::atomic::{AtomicU32, Ordering};
use std::time::Duration;
use std::{env, ffi, thread};

use thimsy_base::process::{SIGKILL, SIGTERM, send_signal};
use thimsy_base::sys;

use super::{PASSWORD, USER};
use crate::core::options::{Options, Protocol};
use crate::core::secret::Secret;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Kind {
    Dav,
    /// over https, with a self-signed certificate; /to/<port>/ leads to http on that port
    DavTls,
    /// MLSD listings
    Ftp,
    /// refuses MLSD: LIST listings
    OldFtp,
}

const APACHE: &str = "/usr/sbin/apache2";
const APACHE_MODULES: &str = "/usr/lib/apache2/modules";
const PROFTPD: &str = "/usr/sbin/proftpd";

/// Of `PASSWORD`: SHA-1 for Apache, crypt's SHA-512 for ProFTPD.
const APACHE_HASH: &str = "{SHA}BGdJwqVpZJNYOoEQOqxmNkPINx4=";
const CRYPT_HASH: &str = "$6$thimsytest$04PJBcpc5nClcUGOMjLcPDK6ngeksblQrOjjbrQ/IXphO0eAnfIabzTA10r7hEdXxsfWoqDLYUeT63pJvA0711";

pub struct Share {
    pub kind: Kind,
    dir: PathBuf,
    port: u16,
    server: Option<Child>,
}

unsafe extern "C" {
    fn prctl(option: ffi::c_int, ...) -> ffi::c_int;
}

fn free_port() -> u16 {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    listener.local_addr().unwrap().port()
}

/// This user's or its group's name (`id -un`, `id -gn`).
fn own_name(which: &str) -> Option<String> {
    let id = Command::new("id").arg(which).output().ok()?;
    let name = String::from_utf8(id.stdout).ok()?;
    id.status.success().then(|| name.trim().to_owned())
}

fn what_is_missing(kind: Kind) -> Option<&'static str> {
    let there = |path: &str| Path::new(path).exists();
    let module = |name: &str| there(&format!("{APACHE_MODULES}/mod_{name}.so"));
    let openssl = || {
        let version = Command::new("openssl").arg("version").output();
        version.is_ok_and(|v| v.status.success())
    };
    let missing = match kind {
        _ if sys::effective_ids().0 == 0 => {
            "the servers run as the test's own user, which must not be root"
        }
        Kind::Dav | Kind::DavTls if !there(APACHE) => "no Apache (Ubuntu: apache2-bin)",
        Kind::Dav | Kind::DavTls if !module("dav_fs") => "Apache has no mod_dav_fs",
        Kind::DavTls if !module("ssl") => "Apache has no mod_ssl",
        Kind::DavTls if !openssl() => "no openssl program",
        Kind::Ftp | Kind::OldFtp if !there(PROFTPD) => "no ProFTPD (Ubuntu: proftpd-core)",
        Kind::Ftp | Kind::OldFtp if own_name("-un").is_none() || own_name("-gn").is_none() => {
            "this user or its group has no name"
        }
        _ => return None,
    };
    Some(missing)
}

/// Apache: the user may do anything but this.
fn all_but(method: &str) -> String {
    format!("<RequireAll>\nRequire valid-user\nRequire not method {method}\n</RequireAll>\n")
}

impl Share {
    /// None when what it needs is not here.
    pub fn start(kind: Kind) -> Option<Self> {
        if let Some(missing) = what_is_missing(kind) {
            let need = env::var_os("THIMSY_NEED_SHARE_SERVERS").is_some_and(|need| need == "1");
            assert!(!need, "THIMSY_NEED_SHARE_SERVERS=1, but {missing}");
            eprintln!("skipped: {missing}");
            return None;
        }
        static COUNT: AtomicU32 = AtomicU32::new(0);
        let count = COUNT.fetch_add(1, Ordering::Relaxed);
        let name = format!("thimsy-share-servers-{}-{count}", std::process::id());
        let dir = env::temp_dir().canonicalize().unwrap().join(name);
        fs::create_dir(&dir).unwrap();
        let mut s = Self {
            kind,
            dir,
            port: 0,
            server: None,
        };
        fs::create_dir_all(s.root()).unwrap();
        fs::create_dir(s.spool()).unwrap();
        if kind == Kind::DavTls {
            s.make_certificate();
        }
        for _ in 0..3 {
            // Another program may take the port first.
            s.port = free_port();
            s.configure();
            s.launch();
            if s.up() {
                return Some(s);
            }
            s.stop();
        }
        panic!("the server did not start");
    }

    pub fn stop(&mut self) {
        let Some(mut server) = self.server.take() else {
            return;
        };
        let pid = server.id() as i32;
        let _ = send_signal(pid, SIGTERM);
        for _ in 0..100 {
            if !Path::new(&format!("/proc/{pid}/exe")).exists() {
                break; // ended, and not waited for yet: its number is not another's
            }
            thread::sleep(Duration::from_millis(30));
        }
        let _ = send_signal(-pid, SIGKILL); // whatever is left of it: ProFTPD has a process for each connection
        let _ = server.wait();
    }

    pub fn dav(&self) -> bool {
        matches!(self.kind, Kind::Dav | Kind::DavTls)
    }

    /// The folder the share shows, which is one folder below the server's own.
    pub fn root(&self) -> PathBuf {
        self.dir.join("served/My share")
    }

    /// A folder of the same user that the share does not hold.
    pub fn outside(&self) -> PathBuf {
        self.dir.join("other disk")
    }

    pub fn spool(&self) -> PathBuf {
        self.dir.join("spool")
    }

    pub fn options(&self) -> Options {
        Options {
            protocol: if self.dav() {
                Protocol::Webdav
            } else {
                Protocol::Ftp
            },
            host: b"127.0.0.1".to_vec(),
            port: self.port.into(),
            path: b"My share".to_vec(),
            user: USER.into(),
            password: Secret::from_bytes(PASSWORD.as_bytes()),
            tls: self.kind == Kind::DavTls,
            ..Options::default()
        }
    }

    pub fn make(&self, dir: &str) {
        fs::create_dir_all(self.root().join(dir)).unwrap();
    }

    pub fn put(&self, path: &str, data: impl AsRef<[u8]>) {
        fs::write(self.root().join(path), data).unwrap();
    }

    pub fn get(&self, path: &str) -> Vec<u8> {
        fs::read(self.root().join(path)).unwrap()
    }

    /// What a link itself is counts too: a link to nothing is there.
    pub fn there(&self, path: &str) -> bool {
        self.root().join(path).symlink_metadata().is_ok()
    }

    pub fn is_link(&self, path: &str) -> bool {
        self.root().join(path).is_symlink()
    }

    /// The commands an FTP server was sent, a line each.
    pub fn commands(&self) -> String {
        self.logged("commands.log")
    }

    fn logged(&self, file: &str) -> String {
        let log = fs::read(self.dir.join(file)).unwrap_or_default();
        String::from_utf8_lossy(&log).into_owned()
    }

    fn make_certificate(&self) {
        let made = Command::new("openssl")
            .args("req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=127.0.0.1".split(' '))
            .args(["-keyout", "key.pem", "-out", "cert.pem"])
            .current_dir(&self.dir)
            .output()
            .unwrap();
        assert!(made.status.success(), "no certificate: {made:?}");
    }

    fn configure(&self) {
        let config = if self.dav() {
            self.apache()
        } else {
            self.proftpd()
        };
        fs::write(self.dir.join("config"), config).unwrap();
    }

    fn apache(&self) -> String {
        let users = format!("{USER}:{APACHE_HASH}\n");
        fs::write(self.dir.join("users"), users).unwrap();
        let (dir, port) = (self.dir.display(), self.port);
        let root = self.root();
        let root = root.display();
        let mut c =
            format!("ServerRoot \"{dir}\"\nServerName 127.0.0.1:{port}\nListen 127.0.0.1:{port}\n");
        let load = |m: &str| format!("LoadModule {m}_module {APACHE_MODULES}/mod_{m}.so\n");
        c.extend(
            "mpm_event authn_core authn_file authz_core authz_user auth_basic dav dav_fs rewrite"
                .split(' ')
                .map(load),
        );
        c += &format!(
            r#"DefaultRuntimeDir "{dir}"
PidFile "{dir}/pid"
ErrorLog "{dir}/server.log"
DocumentRoot "{dir}/served"
DavLockDB "{dir}/locks"
<Directory "{dir}/served">
  Dav On
  AuthType Basic
  AuthName test
  AuthUserFile "{dir}/users"
  Require valid-user
</Directory>
"#
        );
        // Servers that rename nothing, that take no name of the client's own, and that let no file be written over
        // (there only a store beside can work). One behind a proxy that gives up waiting for a MOVE.
        let part = r"<FilesMatch \.thimsy-part$>";
        for (name, start, method, end) in [
            ("no moves", "", "MOVE", ""),
            ("no parts", part, "PUT", "</FilesMatch>"),
            ("stuck", part, "PUT DELETE", "</FilesMatch>"),
            ("no puts", "<Files x.sav>", "PUT", "</Files>"),
        ] {
            let rule = all_but(method);
            c += &format!("<Directory \"{root}/{name}\">\n{start}\n{rule}{end}\n</Directory>\n");
        }
        c += &format!(
            r#"<Directory "{root}/slow moves">
Options FollowSymLinks
RewriteEngine On
RewriteCond %{{REQUEST_METHOD}} =MOVE
RewriteRule ^ - [R=504]
</Directory>
"#
        );
        if self.kind == Kind::DavTls {
            c += &load("ssl");
            c += &format!(
                r#"SSLEngine on
SSLCertificateFile "{dir}/cert.pem"
SSLCertificateKeyFile "{dir}/key.pem"
RewriteEngine On
RewriteRule ^/to/([0-9]+)/ http://127.0.0.1:$1/dav/ [R=307,L]
"#
            );
        }
        c
    }

    fn proftpd(&self) -> String {
        let (dir, port) = (self.dir.display(), self.port);
        let root = self.root();
        let root = root.display();
        let (uid, gid) = sys::effective_ids();
        let users = self.dir.join("users");
        let line = format!("{USER}:{CRYPT_HASH}:{uid}:{gid}::{dir}/served:/bin/sh\n");
        fs::write(&users, line).unwrap();
        // ProFTPD refuses one that others can read.
        fs::set_permissions(&users, fs::Permissions::from_mode(0o600)).unwrap();
        let user = own_name("-un").unwrap();
        let group = own_name("-gn").unwrap();
        let mut c = format!(
            r#"ServerName test
ServerType standalone
DefaultServer on
DefaultAddress 127.0.0.1
SocketBindTight on
UseIPv6 off
UseReverseDNS off
Port {port}
User {user}
Group {group}
PidFile "{dir}/pid"
ScoreboardFile "{dir}/scoreboard"
SystemLog "{dir}/server.log"
TransferLog none
ExtendedLog "{dir}/commands.log" ALL
AuthOrder mod_auth_file.c
AuthUserFile "{dir}/users"
RequireValidShell off
UseFtpUsers off
Umask 022
AllowOverwrite on
ShowSymlinks on
<IfModule mod_auth_pam.c>
  AuthPAM off
</IfModule>
<IfModule mod_delay.c>
  DelayEngine off
</IfModule>
<IfModule mod_ctrls.c>
  ControlsEngine off
</IfModule>
<IfModule mod_lang.c>
  UseEncoding off
</IfModule>
# A server that does not rename onto a file that is there.
<Directory "{root}/strict">
  AllowOverwrite off
</Directory>
# One that lets files be written, but neither renamed nor deleted.
<Directory "{root}/keep">
  <Limit DELE RNFR RNTO>
    DenyAll
  </Limit>
</Directory>
"#
        );
        if self.kind == Kind::OldFtp {
            c += "<Limit MLSD>\n  DenyAll\n</Limit>\n";
        }
        c
    }

    fn launch(&mut self) {
        let config = self.dir.join("config");
        // Apache: -X, one process in the foreground. ProFTPD: -n, in the foreground.
        let mut server = if self.dav() {
            let mut c = Command::new(APACHE);
            c.args(["-X", "-d"]).arg(&self.dir).arg("-f");
            c
        } else {
            let mut c = Command::new(PROFTPD);
            c.args(["-n", "-c"]);
            c
        };
        let log = OpenOptions::new()
            .append(true)
            .create(true)
            .mode(0o600)
            .open(self.dir.join("output.log"))
            .unwrap();
        server
            .arg(config)
            .env("LC_ALL", "C.UTF-8")
            .stdin(File::open("/dev/null").unwrap())
            .stdout(log.try_clone().unwrap())
            .stderr(log)
            .process_group(0);
        let ends_with_the_test = || {
            const PR_SET_PDEATHSIG: ffi::c_int = 1;
            // SAFETY: numbers only.
            sys::check(unsafe { prctl(PR_SET_PDEATHSIG, SIGKILL as ffi::c_ulong) }).map(drop)
        };
        // SAFETY: between the fork and the exec it makes one system call and touches no memory of the parent's.
        unsafe { server.pre_exec(ends_with_the_test) };
        self.server = Some(server.spawn().unwrap());
    }

    fn up(&mut self) -> bool {
        for _ in 0..200 {
            let server = self.server.as_mut().unwrap();
            let ended: io::Result<_> = server.try_wait();
            if !matches!(ended, Ok(None)) {
                self.server = None;
                return false;
            }
            if TcpStream::connect(("127.0.0.1", self.port)).is_ok() {
                return true;
            }
            thread::sleep(Duration::from_millis(50));
        }
        false
    }
}

impl Drop for Share {
    fn drop(&mut self) {
        if thread::panicking() {
            let log = ["server.log", "output.log", "commands.log"].map(|l| self.logged(l));
            eprintln!("---- the server's logs\n{}----", log.concat());
        }
        self.stop();
        let _ = fs::remove_dir_all(&self.dir); // removes links, never what they point to
    }
}
