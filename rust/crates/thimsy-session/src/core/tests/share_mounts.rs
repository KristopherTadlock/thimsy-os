// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Network shares (SHARES): the slot keys, the kernel mount calls for SMB and NFS, thimsy-sharefs's command line and
//! FUSE mount for WebDAV and FTP (WEBDAV, CU-WEBDAV), the errno classes Nano's error names come from, the mount table
//! and network reads, the child's exit codes, and the planner with a fake clock (settle, retry and back-off, the
//! network's loss and return, sleep and wake, a config changed during an attempt, mounts left by a session before, a
//! WebDAV client that ended).

use thimsy_base::sys::{EACCES, ECONNREFUSED, EHOSTUNREACH, EIO, ENOENT, EPERM, ETIMEDOUT};

use crate::core::share_mounts::*;
use crate::core::{Ms, NEVER};
use crate::io::sys::{
    ECONNRESET, EINPROGRESS, EKEYEXPIRED, ENODEV, EOPNOTSUPP, MS_NODEV, MS_NOSUID, MS_RDONLY,
};
use crate::testing::{hex, text};

fn read(slot: usize, fields: &[(&str, &str)]) -> Config {
    let get = |key: &str| {
        let of = |(name, _): &&(&str, &str)| slot_key(slot, name) == key;
        fields.iter().find(of).map_or("", |f| f.1).into()
    };
    Config::read(get, slot)
}

fn smb(slot: usize) -> Config {
    Config {
        slot,
        name: b"NAS".into(),
        kind: Kind::Smb,
        host: b"192.168.1.10".into(),
        path: b"media".into(),
        user: b"kris".into(),
        password: Some(b"pw".into()),
        enabled: true,
        ..Config::default()
    }
}

fn webdav(slot: usize) -> Config {
    Config {
        slot,
        name: b"Dav".into(),
        kind: Kind::Webdav,
        host: b"nas".into(),
        port: 5006,
        path: b"/dav/Games".into(),
        user: b"kris".into(),
        password: Some(b"p w".into()),
        use_tls: true,
        allow_self_signed: true,
        enabled: true,
        ..Config::default()
    }
}

fn nfs(slot: usize) -> Config {
    Config {
        slot,
        name: b"Exports".into(),
        kind: Kind::Nfs,
        host: b"nas.local".into(),
        path: b"/volume1/media".into(),
        password: Some(Vec::new()),
        enabled: true,
        ..Config::default()
    }
}

/// A share with something changed.
fn with(mut c: Config, edit: impl FnOnce(&mut Config)) -> Config {
    edit(&mut c);
    c
}

fn off(c: &Config) -> Config {
    with(c.clone(), |c| c.enabled = false)
}

fn contains(text: &[u8], part: &str) -> bool {
    text.windows(part.len()).any(|w| w == part.as_bytes())
}

// ---- Names and keys -------------------------------------------------------------------------------------------------

#[test]
fn kinds_and_errors_as_nano_stores_them() {
    for (key, kind) in [
        ("smb", Kind::Smb),
        ("cifs", Kind::Smb),
        ("nfs", Kind::Nfs),
        ("webdav", Kind::Webdav),
        ("http", Kind::Webdav),
        ("https", Kind::Webdav),
        ("ftp", Kind::Ftp),
        ("ftps", Kind::Ftp),
        ("", Kind::Unknown),
        ("SMB", Kind::Unknown), // Nano stores lowercase
    ] {
        assert_eq!(Kind::from_key(key.as_bytes()), kind, "{key}");
    }
    // Nano's own names (NanoShareConfig.cpp kErrorNames): each picks the label the user reads.
    for (error, key) in [
        (ShareError::Unreachable, "unreachable"),
        (ShareError::SignIn, "signin"),
        (ShareError::NotFound, "notfound"),
        (ShareError::Denied, "denied"),
        (ShareError::Certificate, "certificate"),
        (ShareError::Tls, "tls"),
        (ShareError::Protocol, "protocol"),
        (ShareError::Failed, "failed"),
    ] {
        assert_eq!(error.key(), key);
        assert_eq!(ShareError::from_key(key), Some(error));
    }
    assert_eq!(ShareError::from_key(""), None);
    let newer = ShareError::from_key("from-a-newer-mounter");
    assert_eq!(newer, Some(ShareError::Failed));
}

#[test]
fn slot_keys() {
    assert_eq!(slot_key(3, "enabled"), "persist.gammaos.share.3.enabled");
    assert_eq!(error_store_key(2), "sys.gammaos.share.2.error");
    for (key, slot) in [
        ("persist.gammaos.share.1.name", Some(1)),
        ("persist.gammaos.share.4.pass", Some(4)),
        ("persist.gammaos.share.5.name", None),
        ("persist.gammaos.share.0.name", None),
        ("persist.gammaos.share.1", None),
        ("persist.gammaos.share.1.", None),
        ("persist.gammaos.share.x.name", None),
        ("persist.gammaos.shares.1.name", None),
        ("sys.gammaos.share.1.error", None),
    ] {
        assert_eq!(slot_of_key(key), slot, "{key}");
    }
}

#[test]
fn passwords_are_hex() {
    let decoded = |stored: &str| decode_password(stored.as_bytes()).map(text);
    let some = |plain: &str| Some(plain.to_owned());
    assert_eq!(decoded(""), some(""));
    let comma = "hunter2, with a comma";
    assert_eq!(decoded(&hex(comma)), some(comma));
    assert_eq!(decoded("4A4b"), some("JK"));
    assert_eq!(decoded("abc"), None); // odd length
    assert_eq!(decoded("zz"), None);
}

#[test]
fn reads_a_slot() {
    let password = hex("pw");
    let fields = [
        ("name", "My Music"),
        ("type", "smb"),
        ("host", "nas"),
        ("port", "4455"),
        ("path", "music"),
        ("user", "kris"),
        ("pass", &password),
        ("domain", "HOME"),
        ("ro", "1"),
        ("enabled", "1"),
    ];
    let want = Config {
        slot: 2,
        name: b"My Music".into(),
        kind: Kind::Smb,
        host: b"nas".into(),
        port: 4455,
        path: b"music".into(),
        user: b"kris".into(),
        password: Some(b"pw".into()),
        domain: b"HOME".into(),
        read_only: true,
        enabled: true,
        use_tls: false,
        allow_self_signed: false,
    };
    assert_eq!(read(2, &fields), want);
    // Another slot's keys are not this one's.
    let get = |key: &str| match key {
        "persist.gammaos.share.1.name" => b"Other".to_vec(),
        _ => Vec::new(),
    };
    let empty = Config::read(get, 3);
    assert!(!empty.present());
    assert!(!empty.enabled);
    let mut bad = fields;
    bad[3].1 = "70000";
    bad[6].1 = "not hex";
    let b = read(2, &bad);
    assert_eq!(b.port, 0);
    assert_eq!(b.password, None);
    assert_ne!(b.problem(false), None);
}

/// The address row takes what people type; the lookup and the kernel take only the bare address, and answered anything
/// else with "not reachable" for ever.
#[test]
fn an_address_with_its_port_or_brackets() {
    for (kind, host, port, want_host, want_port, ok) in [
        ("smb", "nas:4455", "0", "nas", 4455, true),
        ("smb", "nas:4455", "1445", "nas", 1445, true), // the Port row was filled in: it counts
        ("webdav", "nas.local:5006", "", "nas.local", 5006, true),
        ("ftp", "[fd00::5]:2121", "0", "fd00::5", 2121, true),
        ("smb", "[fd00::5]", "0", "fd00::5", 0, true),
        ("nfs", "[fd00::5]", "0", "fd00::5", 0, true),
        ("nfs", "fd00::5", "0", "fd00::5", 0, true),
        ("nfs", "nas:2049", "0", "nas:2049", 0, false), // NFS has no port to give
        ("nfs", "[fd00::5]:2049", "0", "[fd00::5]:2049", 0, false),
        ("smb", "nas:music", "0", "nas:music", 0, false),
        ("smb", "nas:70000", "0", "nas:70000", 0, false),
        ("smb", "nas:0", "0", "nas:0", 0, false),
        ("smb", "nas:", "0", "nas:", 0, false),
        ("smb", ":445", "0", "", 445, false),
        ("nfs", "fe80::1%wlan0", "0", "fe80::1%wlan0", 0, false), // the zone would be lost
    ] {
        let fields = [
            ("name", "NAS"),
            ("type", kind),
            ("host", host),
            ("port", port),
            ("path", "media"),
        ];
        let c = read(1, &fields);
        assert_eq!(text(&c.host), want_host, "{kind} {host}");
        assert_eq!(c.port, want_port, "{kind} {host}");
        assert_eq!(c.problem(true).is_none(), ok, "{kind} {host}");
    }
}

#[test]
fn names_and_problems() {
    assert!(valid_name(b"NAS"));
    assert!(valid_name(b"My Music"));
    assert!(!valid_name(b""));
    assert!(!valid_name(b"."));
    assert!(!valid_name(b".."));
    assert!(!valid_name(b"a/b"));
    assert!(!valid_name(&[b'n'; MAX_VALUE + 1]));
    assert_eq!(text(mount_point(b"My Music")), "/mnt/shares/My Music");

    assert_eq!(smb(1).problem(false), None);
    assert_eq!(nfs(2).problem(false), None);
    let problem = |edit: fn(&mut Config)| with(smb(1), edit).problem(false);
    let no_client = problem(|c| c.kind = Kind::Webdav).expect("a problem");
    assert!(no_client.contains("thimsy-sharefs"));
    assert_ne!(problem(|c| c.host.clear()), None);
    assert_ne!(problem(|c| c.host = b"nas/share".into()), None);
    assert_ne!(problem(|c| c.path = b"/".into()), None);
    assert_ne!(problem(|c| c.user = b"a,b".into()), None);
    assert_ne!(problem(|c| c.domain = b"W,G".into()), None);
    // A password may have commas: written twice.
    assert_eq!(problem(|c| c.password = Some(b"a,b".into())), None);
    assert_ne!(with(nfs(2), |c| c.path.clear()).problem(false), None);
}

#[test]
fn webdav_and_ftp_need_the_client_and_clean_sign_ins() {
    assert!(Kind::Webdav.uses_fuse_client());
    assert!(Kind::Ftp.uses_fuse_client());
    assert!(!Kind::Smb.uses_fuse_client());
    assert!(!Kind::Nfs.uses_fuse_client());
    let no_client = webdav(3).problem(false).expect("a problem");
    assert!(no_client.contains("thimsy-sharefs"));
    assert_eq!(webdav(3).problem(true), None);
    let problem = |edit: fn(&mut Config)| with(webdav(3), edit).problem(true);
    assert_eq!(problem(|c| c.path.clear()), None); // the server's own folder
    let anonymous = |c: &mut Config| {
        c.kind = Kind::Ftp;
        c.user.clear();
        c.password = Some(Vec::new());
    };
    assert_eq!(problem(anonymous), None);
    assert_eq!(problem(|c| c.host = b"[fd00::5]".into()), None);
    for host in ["nas@evil", "nas?x", "nas#x", "nas%20", "nas/x", "nas x", ""] {
        let c = with(webdav(3), |c| c.host = host.into());
        assert_ne!(c.problem(true), None, "{host}");
    }
    assert_ne!(problem(|c| c.user = b"a\r\nDELE x".into()), None);
    assert_ne!(problem(|c| c.password = Some(b"a\nb".into())), None);
    assert_ne!(problem(|c| c.password = Some(b"a\0b".into())), None);
    assert_ne!(problem(|c| c.password = None), None);
    assert_ne!(problem(|c| c.path = b"dav\r\n".into()), None);
    // A comma is the kernel SMB client's limit, not the URL's.
    assert_eq!(problem(|c| c.user = b"a,b".into()), None);
    // SMB and NFS do not depend on the client.
    assert_eq!(smb(1).problem(true), None);
    assert_eq!(nfs(2).problem(true), None);
}

// ---- The kernel's calls ---------------------------------------------------------------------------------------------

#[test]
fn smb_three_then_two_point_one() {
    let c = with(smb(1), |c| {
        c.password = Some(b"p,w".into());
        c.domain = b"HOME".into();
    });
    let calls = mount_calls(&c, "192.168.1.10");
    assert_eq!(calls.len(), 2);
    assert_eq!(calls[0].fs_type, "cifs");
    assert_eq!(text(&calls[0].source), "//192.168.1.10/media");
    assert_eq!(calls[0].what, "SMB 3");
    assert_eq!(calls[1].what, "SMB 2.1");
    assert_eq!(calls[0].flags, MS_NOSUID | MS_NODEV);
    let data = "vers=3,ip=192.168.1.10,port=445,uid=1000,forceuid,gid=1003,forcegid,file_mode=0664,\
                dir_mode=0775,iocharset=utf8,domain=HOME,username=kris,password=";
    assert_eq!(text(&calls[0].data), format!("{data}p,,w"));
    assert!(calls[1].data.starts_with(b"vers=2.1,"));
    let redacted = format!("{data}<redacted>");
    assert_eq!(text(redact_data(&calls[0].data)), redacted);
    let redacted = redact_data(b"password=x,y");
    assert_eq!(text(redacted), "password=<redacted>");
    assert_eq!(redact_data(b"vers=3"), b"vers=3");
}

#[test]
fn smb_guest_port_path_and_read_only() {
    let c = with(smb(1), |c| {
        c.user.clear();
        c.password = Some(b"ignored".into());
        c.port = 1445;
        c.read_only = true;
        c.host = b"nas".into();
        c.path = br"\media\games\".into();
    });
    let calls = mount_calls(&c, "10.0.0.2");
    assert_eq!(calls.len(), 2);
    assert_eq!(text(&calls[0].source), "//nas/media/games");
    let data = &calls[0].data;
    assert!(contains(data, "ip=10.0.0.2,port=1445,"));
    assert!(contains(data, ",username=guest,password="));
    assert!(!contains(data, "ignored"));
    assert!(!contains(data, "domain="));
    assert_ne!(calls[0].flags & MS_RDONLY, 0);
}

/// The second call is tried when the first is refused, so nothing else in the suite would notice it mounting another
/// share, or without the read-only or nosuid flags.
#[test]
fn the_second_call_differs_only_in_its_version() {
    for base in [smb(1), nfs(2)] {
        let c = with(base, |c| c.read_only = true);
        let calls = mount_calls(&c, "192.168.1.10");
        assert_eq!(calls.len(), 2);
        assert_eq!(calls[1].source, calls[0].source);
        for call in &calls {
            assert_eq!(call.flags, MS_NOSUID | MS_NODEV | MS_RDONLY);
        }
        if c.kind == Kind::Smb {
            assert_eq!(calls[1].fs_type, "cifs");
            let rest = calls[0].data.strip_prefix(b"vers=3,").expect("vers=3");
            assert_eq!(calls[1].data, [b"vers=2.1,", rest].concat());
        }
    }
}

#[test]
fn nfs_three_then_four_point_one() {
    let calls = mount_calls(&nfs(2), "192.168.1.20");
    assert_eq!(calls.len(), 2);
    assert_eq!(calls[0].fs_type, "nfs");
    assert_eq!(text(&calls[0].source), "192.168.1.20:/volume1/media");
    assert_eq!(
        text(&calls[0].data),
        "vers=3,proto=tcp,mountproto=tcp,nolock,soft,timeo=100,retrans=2,addr=192.168.1.20,mountaddr=192.168.1.20"
    );
    assert_eq!(calls[1].fs_type, "nfs4");
    assert_eq!(
        text(&calls[1].data),
        "vers=4.1,proto=tcp,soft,timeo=100,retrans=2,addr=192.168.1.20"
    );
    let c = with(nfs(2), |c| c.path = b"export".into());
    let calls = mount_calls(&c, "fd00::5");
    assert_eq!(calls.len(), 2);
    assert_eq!(text(&calls[0].source), "[fd00::5]:/export");
    assert!(contains(&calls[0].data, "proto=tcp6,mountproto=tcp6"));
    assert!(contains(&calls[1].data, "addr=fd00::5"));
    let c = with(c, |c| c.kind = Kind::Ftp);
    assert!(mount_calls(&c, "fd00::5").is_empty());
    assert!(mount_calls(&nfs(2), "").is_empty());
}

#[test]
fn the_clients_command_line_and_mount() {
    let c = with(webdav(3), |c| c.read_only = true);
    let f = fuse_client(&c).expect("a client");
    let args: Vec<_> = f.args.iter().map(text).collect();
    let want = "--slot 3 --name Dav --type webdav --host nas --port 5006 --path /dav/Games --user kris --fuse-fd 3 \
                --password-fd 4 --status-fd 5 --go-fd 6 --spool-dir /storage/.cache/thimsy-sharefs/3 --gid 1003 --tls \
                --insecure --read-only";
    assert_eq!(args, want.split(' ').collect::<Vec<_>>());
    assert!(!args.iter().any(|a| a.contains("p w"))); // never the password
    assert_eq!(f.spool_dir, "/storage/.cache/thimsy-sharefs/3");
    assert_eq!(text(&f.source), "https://nas:5006/dav/Games");
    assert_eq!(f.flags, MS_NOSUID | MS_NODEV | MS_RDONLY);
    assert_eq!(f.what, "WebDAV over TLS");

    let c = with(webdav(2), |c| {
        c.kind = Kind::Ftp;
        c.use_tls = false; // Allow Self-Signed means nothing without TLS
        c.port = 0;
        c.host = b"fd00::5".into();
        c.path.clear();
        c.user.clear();
    });
    let f = fuse_client(&c).expect("a client");
    let args: Vec<_> = f.args.iter().map(text).collect();
    assert!(!args.iter().any(|a| a.contains("p w")));
    assert_eq!(args[5], "ftp");
    assert_eq!(args[9], "0");
    assert_eq!(args[13], "");
    assert!(!args.contains(&"--insecure".to_owned()));
    assert!(!args.contains(&"--tls".to_owned()));
    assert_eq!(text(&f.source), "ftp://[fd00::5]/");
    assert_eq!(f.flags, MS_NOSUID | MS_NODEV);
    assert_eq!(f.what, "FTP");
    let c = with(c, |c| c.host = b"[fd00::5]".into());
    let source = fuse_client(&c).expect("a client").source;
    assert_eq!(text(source), "ftp://[fd00::5]/");

    // Not for a slot with a problem, nor for SMB and NFS.
    let c = with(webdav(3), |c| c.user = b"a\nb".into());
    assert_eq!(fuse_client(&c), None);
    assert_eq!(fuse_client(&smb(1)), None);
    // ... and SMB's and NFS's kernel calls are not for WebDAV.
    assert!(mount_calls(&webdav(3), "10.0.0.2").is_empty());

    assert_eq!(
        fuse_mount_data(7),
        "fd=7,rootmode=40000,user_id=1000,group_id=1003,allow_other,default_permissions"
    );
    assert_eq!(FUSE_FS_TYPE, "fuse.thimsy-sharefs");
}

#[test]
fn the_probed_line() {
    assert!(client_probed(b"probed\n"));
    assert!(client_probed(b"thimsy-sharefs 1.0\nprobed\n"));
    assert!(!client_probed(b"probed")); // not a whole line yet
    assert!(!client_probed(b"probedx\n"));
    assert!(!client_probed(b"not probed\n"));
    assert!(!client_probed(b""));
}

#[test]
fn errno_classes_and_the_next_call() {
    use Kind::{Nfs, Smb};
    use ShareError::{Denied, Failed, NotFound, Protocol, SignIn, Unreachable};
    for (kind, errno, error) in [
        (Smb, EACCES, SignIn),
        (Nfs, EACCES, Denied),
        (Smb, EKEYEXPIRED, SignIn),
        // A Windows PC whose firewall drops the connection: cifs gives up its connect with this one.
        (Smb, EINPROGRESS, Unreachable),
        (Smb, ENOENT, NotFound),
        (Nfs, EPERM, Denied),
        (Smb, EHOSTUNREACH, Unreachable),
        (Nfs, ECONNREFUSED, Unreachable),
        (Smb, ETIMEDOUT, Unreachable),
        (Smb, EOPNOTSUPP, Protocol),
        (Smb, ECONNRESET, Protocol),
        (Smb, ENODEV, Failed), // no cifs in the kernel
        (Smb, EIO, Failed),
    ] {
        assert_eq!(classify_mount_errno(kind, errno), error, "{kind:?} {errno}");
    }

    assert!(try_next_call(Smb, Protocol));
    assert!(!try_next_call(Smb, SignIn));
    assert!(!try_next_call(Smb, Unreachable));
    assert!(try_next_call(Nfs, Unreachable)); // no rpcbind on a v4-only server
    assert!(try_next_call(Nfs, NotFound));
    assert!(!try_next_call(Nfs, Denied));

    assert_eq!(Unreachable.more_telling(NotFound), NotFound);
    assert_eq!(Denied.more_telling(Unreachable), Denied);
    assert_eq!(Failed.more_telling(Protocol), Protocol);
}

#[test]
fn retry_delays() {
    assert_eq!(retry_delay(1), 5000);
    assert_eq!(retry_delay(2), 10000);
    assert_eq!(retry_delay(3), 30000);
    assert_eq!(retry_delay(4), 60000);
    assert_eq!(retry_delay(5), 120000);
    assert_eq!(retry_delay(50), 120000);
}

#[test]
fn exit_codes() {
    assert_eq!(result_of_exit(exit_code(Ok(()))), Ok(()));
    // The numbers are thimsy-sharefs's too (its tests/session.rs has the same ones).
    for (code, error) in [
        (21, ShareError::Unreachable),
        (22, ShareError::SignIn),
        (23, ShareError::NotFound),
        (24, ShareError::Denied),
        (25, ShareError::Certificate),
        (26, ShareError::Tls),
        (27, ShareError::Protocol),
        (28, ShareError::Failed),
    ] {
        assert_eq!(exit_code(Err(error)), code);
        assert_eq!(result_of_exit(code), Err(error));
    }
    for code in [-1, 1, 126, 127, 19, 20, 29] {
        assert_eq!(result_of_exit(code), Err(ShareError::Failed), "{code}");
    }
}

// ---- What the system says -------------------------------------------------------------------------------------------

#[test]
fn mount_table() {
    // No newline at the end.
    let mounts = r"22 1 179:3 / / ro,relatime shared:1 - erofs /dev/mmcblk1p3 ro
60 22 0:50 / /mnt/shares rw,nosuid,nodev,noexec shared:30 - tmpfs thimsy-shares rw,mode=755
61 60 0:51 / /mnt/shares/My\040Music rw,nosuid,nodev shared:31 - cifs //nas/music rw
62 61 0:52 / /mnt/shares/My\040Music/inner rw - cifs //nas/x rw
63 60 0:53 / /mnt/shares/NAS rw - nfs 1.2.3.4:/e rw";
    let count = |mounts: &str, path: &str| mount_count(mounts.as_bytes(), path.as_bytes());
    assert_eq!(count(mounts, "/mnt/shares"), 1);
    assert_eq!(count(mounts, "/mnt/shares/My Music"), 1);
    assert_eq!(count(mounts, r"/mnt/shares/My\040Music"), 0);
    assert_eq!(count(mounts, "/mnt/shares/NAS"), 1);
    assert_eq!(count(mounts, "/mnt/shares/Other"), 0);
    assert_eq!(count("", "/"), 0);
    let twice = format!("{mounts}\n64 63 0:54 / /mnt/shares/NAS rw - cifs //nas/y rw\n");
    assert_eq!(count(&twice, "/mnt/shares/NAS"), 2);
    let shares: Vec<_> = shares_in_mount_info(mounts.as_bytes())
        .iter()
        .map(text)
        .collect();
    assert_eq!(shares, ["/mnt/shares/My Music", "/mnt/shares/NAS"]);
}

#[test]
fn mount_table_escapes() {
    // proc(5): a backslash and three octal digits is one byte; any other backslash is itself.
    let mounts = br"70 60 0:60 / /mnt/shares/Tab\011and\134slash rw - cifs //x/y rw
71 60 0:61 / /mnt/shares/odd\9x rw - cifs //x/z rw
72 60 0:62 / /mnt/shares/big\400 rw - cifs //x/v rw
73 60 0:63 / /mnt/shares/end\04 rw - cifs //x/w rw
not a mountinfo line
";
    for path in [
        "/mnt/shares/Tab\tand\\slash",
        r"/mnt/shares/odd\9x",
        r"/mnt/shares/big\400",
        r"/mnt/shares/end\04",
    ] {
        assert_eq!(mount_count(mounts, path.as_bytes()), 1, "{path}");
    }
    assert_eq!(shares_in_mount_info(mounts).len(), 4);
}

const ROUTES: &str =
    "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n";
const WLAN_ROUTE: &str = "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n";

fn all_up(_: &[u8]) -> Vec<u8> {
    b"up".into()
}

fn wlan_down(interface: &[u8]) -> Vec<u8> {
    if interface == b"wlan0" {
        b"down".into()
    } else {
        b"up".into()
    }
}

fn unknown(_: &[u8]) -> Vec<u8> {
    Vec::new()
}

type Operstate = fn(&[u8]) -> Vec<u8>;

/// The network from these routes, after their header.
fn by_route(routes: &str, operstate: Operstate) -> NetState {
    let routes = format!("{ROUTES}{routes}");
    network_from(Some(routes.as_bytes()), None, operstate)
}

#[test]
fn network() {
    let lo_only = "lo\t0000007F\t00000000\t0001\t0\t0\t0\t000000FF\t0\t0\t0\n";
    let not_up = "wlan0\t00000000\t0101A8C0\t0002\t0\t0\t600\t00000000\t0\t0\t0\n";
    assert_eq!(by_route(WLAN_ROUTE, all_up), NetState::Up);
    assert_eq!(by_route(WLAN_ROUTE, unknown), NetState::Up); // no operstate: the route counts
    assert_eq!(by_route(WLAN_ROUTE, wlan_down), NetState::Down);
    assert_eq!(by_route(lo_only, all_up), NetState::Down);
    assert_eq!(by_route(not_up, all_up), NetState::Down);
    assert_eq!(by_route("", all_up), NetState::Down);
    assert_eq!(network_from(None, None, all_up), NetState::Unknown);
    let local = "00000000000000000000000000000001 01 80 10 80       lo\n\
                 fe800000000000000000000000000001 03 40 20 80    wlan0\n";
    let global = format!("{local}20010db8000000000000000000000001 03 40 00 00    wlan0\n");
    let routes = format!("{ROUTES}{lo_only}");
    let with_v6 =
        |addresses: &str| network_from(Some(routes.as_bytes()), Some(addresses.as_bytes()), all_up);
    assert_eq!(with_v6(local), NetState::Down); // link-local only
    assert_eq!(with_v6(&global), NetState::Up);
    let down = network_from(None, Some(global.as_bytes()), wlan_down);
    assert_eq!(down, NetState::Down);
}

/// With USB Debugging on and the cable in a computer, the shares missed Wi-Fi's going and coming back.
#[test]
fn the_usb_debugging_link_is_no_network() {
    let link = "\t0000490A\t00000000\t0001\t0\t0\t0\tFCFFFFFF\t0\t0\t0      \n";
    let cable = format!("usb0{link}");
    assert_eq!(by_route(&cable, all_up), NetState::Down);
    // An adapter had the name usb0.
    assert_eq!(by_route(&format!("usb1{link}"), all_up), NetState::Down);
    let both = format!("{cable}{WLAN_ROUTE}");
    assert_eq!(by_route(&both, all_up), NetState::Up);
    assert_eq!(by_route(&both, wlan_down), NetState::Down);
    // The link's own IPv6 address is a link-local one.
    let v6 = b"fe800000000000000000000000000001 05 40 20 80     usb0\n";
    let routes = format!("{ROUTES}{cable}");
    let state = network_from(Some(routes.as_bytes()), Some(v6), all_up);
    assert_eq!(state, NetState::Down);
}

#[test]
fn a_phone_or_an_adapter_on_usb_is_a_network() {
    let phone = "usb0\t002AA8C0\t00000000\t0001\t0\t0\t0\t00FFFFFF\t0\t0\t0\n";
    assert_eq!(by_route(phone, all_up), NetState::Up);
    // A home network that begins as the debug link's does, but is larger.
    let lan = "eth0\t0000490A\t00000000\t0001\t0\t0\t0\t00FFFFFF\t0\t0\t0\n";
    assert_eq!(by_route(lan, all_up), NetState::Up);
}

// ---- The planner ----------------------------------------------------------------------------------------------------

/// The one step due, a mount: the slot as it is mounted.
#[track_caller]
fn mount_due(p: &mut Planner, now: Ms) -> Config {
    match &p.due(now)[..] {
        [ShareStep::Mount(config)] => config.clone(),
        steps => panic!("not one mount: {steps:?}"),
    }
}

/// The one step due, an unmount: the folder.
#[track_caller]
fn unmount_due(p: &mut Planner, now: Ms) -> String {
    match &p.due(now)[..] {
        [ShareStep::Unmount { mount_point, .. }] => text(mount_point),
        steps => panic!("not one unmount: {steps:?}"),
    }
}

/// A planner whose share is being tried at [`SETTLE_MS`].
#[track_caller]
fn trying(c: Config) -> Planner {
    let mut p = Planner::new(true);
    p.update(c, 0);
    mount_due(&mut p, SETTLE_MS);
    p
}

/// A planner whose share is mounted at [`SETTLE_MS`].
#[track_caller]
fn mounted(c: Config) -> Planner {
    let slot = c.slot;
    let mut p = trying(c);
    p.mount_done(slot, Ok(()), SETTLE_MS);
    p
}

const FAILED: Option<ShareError> = Some(ShareError::Failed);

#[test]
fn mounts_after_the_keys_settle_and_clears_the_error() {
    let mut p = Planner::new(false);
    let now = 1000;
    p.update(smb(1), now);
    assert!(p.any_enabled());
    assert_eq!(p.next_deadline(), now + SETTLE_MS);
    assert!(p.due(now).is_empty());
    let now = now + SETTLE_MS;
    let step = mount_due(&mut p, now);
    assert_eq!(step.slot, 1);
    assert_eq!(text(step.mount_point()), "/mnt/shares/NAS");
    assert_eq!(text(step.host), "192.168.1.10");
    assert!(p.busy(1));
    assert!(p.due(now).is_empty()); // one attempt at a time
    assert_eq!(p.next_deadline(), NEVER);
    p.mount_done(1, Ok(()), now + 300);
    assert!(p.mounted(1));
    assert!(!p.busy(1));
    assert_eq!(p.error(1), None);
    assert_eq!(p.next_deadline(), NEVER);

    // Switched off: down, and nothing to report.
    p.update(off(&smb(1)), now + 1000);
    assert!(!p.any_enabled());
    assert_eq!(unmount_due(&mut p, now + 1000), "/mnt/shares/NAS");
    assert!(!p.mounted(1));
    assert_eq!(p.error(1), None);
}

#[test]
fn failures_back_off_and_a_change_tries_at_once() {
    let mut p = trying(smb(1));
    let refused = Err(ShareError::SignIn);
    let mut now = SETTLE_MS;
    p.mount_done(1, refused, now);
    assert_eq!(p.error(1), Some(ShareError::SignIn));
    assert_eq!(p.next_deadline(), now + 5000);
    assert!(p.due(now + 4999).is_empty());
    now += 5000;
    mount_due(&mut p, now);
    p.mount_done(1, refused, now);
    assert_eq!(p.next_deadline(), now + 10000);
    now += 10000;
    mount_due(&mut p, now);
    p.mount_done(1, refused, now);
    assert_eq!(p.next_deadline(), now + 30000);
    // The password is fixed: tried once the keys settle, the count starts again.
    let fixed = with(smb(1), |c| c.password = Some(b"right".into()));
    p.update(fixed.clone(), now + 100);
    assert_eq!(p.error(1), None);
    assert_eq!(p.next_deadline(), now + 100 + SETTLE_MS);
    now += 100 + SETTLE_MS;
    let step = mount_due(&mut p, now);
    assert_eq!(step.password.as_deref(), Some(&b"right"[..]));
    p.mount_done(1, Err(ShareError::Unreachable), now);
    assert_eq!(p.next_deadline(), now + 5000); // the first failure of the new config
    // A write that changes nothing the mount uses keeps the back-off.
    p.update(fixed, now + 1);
    assert_eq!(p.next_deadline(), now + 5000);
}

/// Each field of a share that failed is worth a new try at once when the user changes it; one that same_share forgets
/// would wait out a back-off of up to two minutes under the old error.
#[test]
fn a_change_of_any_field_tries_at_once() {
    type Edit = fn(&mut Config);
    let edits: [(&str, Edit); 11] = [
        ("name", |c| c.name = b"Other".into()),
        ("type", |c| c.kind = Kind::Ftp),
        ("host", |c| c.host = b"nas2".into()),
        ("port", |c| c.port = 5005),
        ("path", |c| c.path = b"/dav/Other".into()),
        ("user", |c| c.user = b"other".into()),
        ("password", |c| c.password = Some(b"other".into())),
        ("domain", |c| c.domain = b"HOME".into()),
        ("read only", |c| c.read_only = true),
        ("tls", |c| c.use_tls = false),
        ("self-signed", |c| c.allow_self_signed = false),
    ];
    for (field, edit) in edits {
        let mut p = trying(webdav(3));
        p.mount_done(3, Err(ShareError::Certificate), SETTLE_MS);
        assert_eq!(p.error(3), Some(ShareError::Certificate));
        p.update(with(webdav(3), edit), 1000);
        assert_eq!(p.error(3), None, "{field}");
        assert_eq!(p.next_deadline(), 1000 + SETTLE_MS, "{field}");
    }
}

#[test]
fn a_config_problem_is_failed_and_not_retried() {
    let mut p = Planner::new(false);
    p.update(with(smb(1), |c| c.kind = Kind::Webdav), 0);
    assert_eq!(p.error(1), FAILED);
    assert!(p.due(100000).is_empty());
    assert_eq!(p.next_deadline(), NEVER);
    // Fixed: tried.
    p.update(smb(1), 10);
    assert_eq!(p.error(1), None);
    mount_due(&mut p, 10 + SETTLE_MS);
}

#[test]
fn a_webdav_share_needs_the_client() {
    let mut p = Planner::new(false);
    assert!(!p.has_fuse_client());
    p.update(webdav(3), 0);
    assert_eq!(p.error(3), FAILED);
    assert!(p.due(60000).is_empty());
    let mut q = Planner::new(true);
    q.update(webdav(3), 0);
    assert_eq!(q.error(3), None);
    let step = mount_due(&mut q, SETTLE_MS);
    assert_eq!(text(step.mount_point()), "/mnt/shares/Dav");
    assert_eq!(step.kind, Kind::Webdav);
}

#[test]
fn a_client_that_ends_is_taken_down_and_tried_again() {
    let dav = b"/mnt/shares/Dav";
    let mut p = trying(webdav(3));
    p.mount_done(3, Ok(()), 1000);
    assert!(p.mounted(3));
    // Another folder's client, or a slot that is not mounted there: nothing.
    p.lost(3, b"/mnt/shares/Old", FAILED, 2000);
    p.lost(1, dav, FAILED, 2000);
    p.lost(9, dav, FAILED, 2000);
    assert!(p.mounted(3));
    // Its own client crashed: the dead mount comes down, the reason shows, tried again after 5 s.
    p.lost(3, dav, None, 2000);
    assert!(!p.mounted(3));
    assert_eq!(p.error(3), FAILED);
    assert_eq!(unmount_due(&mut p, 2000), "/mnt/shares/Dav");
    assert_eq!(p.next_deadline(), 2000 + 5000);
    mount_due(&mut p, 7000);
    // A second loss right after the next mount backs off further, though that mount succeeded.
    p.mount_done(3, Ok(()), 7100);
    p.lost(3, dav, Some(ShareError::Unreachable), 7200);
    assert_eq!(p.error(3), Some(ShareError::Unreachable));
    assert_eq!(p.next_deadline(), 0); // the unmount first
    p.due(7200);
    assert_eq!(p.next_deadline(), 7200 + 10000);
    // Switched off while it waits: no retry, no error.
    p.update(off(&webdav(3)), 8000);
    assert_eq!(p.error(3), None);
    assert!(p.due(100000).is_empty());
}

#[test]
fn the_network_goes_and_comes_back() {
    let mut p = Planner::new(false);
    p.update(smb(1), 0);
    p.update(nfs(2), 0);
    let now = SETTLE_MS;
    assert_eq!(p.due(now).len(), 2);
    p.mount_done(1, Ok(()), now);
    p.mount_done(2, Err(ShareError::NotFound), now);
    p.set_network(false, now + 10);
    assert!(!p.network_up());
    // The mounted one goes.
    let gone = ShareStep::Unmount {
        slot: Some(1),
        mount_point: b"/mnt/shares/NAS".into(),
    };
    assert_eq!(p.due(now + 10), [gone]);
    assert_eq!(p.error(1), Some(ShareError::Unreachable));
    assert_eq!(p.error(2), Some(ShareError::Unreachable));
    assert_eq!(p.next_deadline(), NEVER); // nothing is tried while it is away
    assert!(p.due(now + 60000).is_empty());
    p.set_network(true, now + 70000);
    assert_eq!(p.error(1), None);
    assert_eq!(p.due(now + 70000).len(), 2);
}

#[test]
fn sleep_and_wake() {
    let mut p = mounted(smb(1));
    p.sleep();
    unmount_due(&mut p, SETTLE_MS);
    assert_eq!(p.error(1), None); // a sleep is no error
    assert!(p.due(1000000).is_empty());
    p.wake(2000000);
    mount_due(&mut p, 2000000);
    // An attempt cut short by a sleep is not a failure: the wake tries again at once.
    p.sleep();
    p.mount_done(1, Err(ShareError::Unreachable), 2000001);
    assert_eq!(p.error(1), None);
    p.wake(2000002);
    mount_due(&mut p, 2000002);
}

#[test]
fn changes_during_an_attempt() {
    let mut p = trying(smb(1));
    // Renamed while it connects: the mount it made is taken down, and the new name is mounted.
    let renamed = with(smb(1), |c| c.name = b"Media".into());
    p.update(renamed.clone(), 600);
    p.mount_done(1, Ok(()), 700);
    assert_eq!(unmount_due(&mut p, 700), "/mnt/shares/NAS");
    let step = mount_due(&mut p, 700 + SETTLE_MS);
    assert_eq!(text(step.mount_point()), "/mnt/shares/Media");
    // A failed attempt whose keys changed meanwhile is tried again with the new keys, uncounted.
    let other = with(renamed, |c| c.host = b"192.168.1.11".into());
    p.update(other.clone(), 1300);
    p.mount_done(1, Err(ShareError::Unreachable), 1400);
    assert_eq!(p.error(1), None);
    assert_eq!(p.next_deadline(), 1400 + SETTLE_MS);
    // Switched off while it connects: a mount that then succeeds is taken down.
    mount_due(&mut p, 1400 + SETTLE_MS);
    p.update(off(&other), 2000);
    p.mount_done(1, Ok(()), 2100);
    unmount_due(&mut p, 2100);
    assert_eq!(p.error(1), None);
}

/// The server is corrected while the wrong one still answers: its files never stay under the new address.
#[test]
fn a_server_edited_while_it_connects_is_the_one_mounted() {
    let mut p = trying(smb(1));
    p.update(with(smb(1), |c| c.host = b"192.168.1.11".into()), 600);
    p.mount_done(1, Ok(()), 700);
    assert!(!p.mounted(1));
    unmount_due(&mut p, 700);
    assert_eq!(p.next_deadline(), 700 + SETTLE_MS);
    let step = mount_due(&mut p, 700 + SETTLE_MS);
    assert_eq!(text(step.host), "192.168.1.11");
    p.mount_done(1, Ok(()), 1500);
    assert!(p.mounted(1));
    assert!(p.due(100000).is_empty());
}

/// Each field of a connected share: the old server is let go at once, and the new keys are used once they have rested.
#[test]
fn an_edit_of_a_mounted_share_is_used_at_once() {
    let edits: [fn(&mut Config); 7] = [
        |c| c.host = b"192.168.1.11".into(),
        |c| c.port = 4455,
        |c| c.path = b"music".into(),
        |c| c.user = b"guest".into(),
        |c| c.password = Some(b"new".into()),
        |c| c.domain = b"HOME".into(),
        |c| c.name = b"Media".into(),
    ];
    for (i, edit) in edits.into_iter().enumerate() {
        let mut p = mounted(smb(1));
        let c = with(smb(1), edit);
        p.update(c.clone(), 2000);
        assert!(!p.mounted(1), "{i}");
        assert_eq!(p.error(1), None, "{i}"); // "Connecting..."
        assert_eq!(unmount_due(&mut p, 2000), "/mnt/shares/NAS", "{i}");
        assert_eq!(p.next_deadline(), 2000 + SETTLE_MS, "{i}");
        assert_eq!(mount_due(&mut p, 2000 + SETTLE_MS), c, "{i}");
    }
}

/// Nano saves key by key. The server is written well before the password: nothing is tried with the new server and the
/// old password, however the session's reads fall between the writes.
#[test]
fn an_edit_written_key_by_key_connects_once() {
    let mut p = mounted(smb(1));
    let c = with(smb(1), |c| c.host = b"192.168.1.11".into());
    p.update(c.clone(), 2000);
    unmount_due(&mut p, 2000); // the old mount goes
    assert!(p.due(2400).is_empty());
    let c = with(c, |c| c.password = Some(b"new".into()));
    p.update(c.clone(), 2400);
    assert!(p.due(2000 + SETTLE_MS).is_empty());
    assert_eq!(mount_due(&mut p, 2400 + SETTLE_MS), c);
    // A new sign-in the server refuses is reported as ever.
    p.mount_done(1, Err(ShareError::SignIn), 3000);
    assert_eq!(p.error(1), Some(ShareError::SignIn));
}

#[test]
fn an_attempt_with_old_keys_is_taken_once() {
    let mut none = Planner::new(false);
    assert!(!none.take_outdated_attempt(1)); // none runs
    let mut p = trying(smb(1));
    assert!(!p.take_outdated_attempt(1)); // it has the slot's keys
    let other = with(smb(1), |c| c.host = b"192.168.1.11".into());
    p.update(other.clone(), 600);
    assert!(p.take_outdated_attempt(1));
    assert!(!p.take_outdated_attempt(1));
    assert!(p.busy(1)); // until it has ended
    assert!(p.due(100000).is_empty());
    // Changed back meanwhile: still no failure of the share's.
    p.update(smb(1), 700);
    p.mount_done(1, Err(ShareError::Failed), 800);
    assert_eq!(p.error(1), None);
    assert_eq!(p.next_deadline(), 800 + SETTLE_MS);
    // Switched off, the attempt is left to end by itself.
    mount_due(&mut p, 800 + SETTLE_MS);
    p.update(off(&other), 1400);
    assert!(!p.take_outdated_attempt(1));
}

#[test]
fn a_read_only_change_mounts_again() {
    let mut p = mounted(smb(1));
    // Nano writes ro, then enabled 0 and 1; the session can see only ro change, enabled still 1.
    let ro = with(smb(1), |c| c.read_only = true);
    p.update(ro.clone(), 2000);
    assert!(!p.mounted(1));
    assert_eq!(unmount_due(&mut p, 2000), "/mnt/shares/NAS");
    assert_eq!(p.next_deadline(), 2000 + SETTLE_MS);
    assert!(mount_due(&mut p, 2000 + SETTLE_MS).read_only);
    p.mount_done(1, Ok(()), 3000);
    assert!(p.mounted(1));
    // The same keys written again change nothing.
    p.update(ro.clone(), 4000);
    assert!(p.mounted(1));
    assert!(p.due(10000).is_empty());
    // Read Only changed while an attempt runs: the mount it made is taken down and made again.
    p.update(smb(1), 11000);
    unmount_due(&mut p, 11000); // the ro mount goes
    mount_due(&mut p, 11000 + SETTLE_MS); // the rw attempt starts
    p.update(ro, 11600);
    p.mount_done(1, Ok(()), 11700);
    assert!(!p.mounted(1));
    unmount_due(&mut p, 11700);
    assert!(mount_due(&mut p, 11700 + SETTLE_MS).read_only);
}

/// Nano restarts a connected share for these switches too. Missed, "Use HTTPS" would read On while the password still
/// goes out in the clear, and a certificate no longer trusted would go on being accepted.
#[test]
fn an_encryption_change_of_a_webdav_share_mounts_again() {
    let edits: [fn(&mut Config); 2] = [|c| c.use_tls = false, |c| c.allow_self_signed = false];
    for (i, edit) in edits.into_iter().enumerate() {
        let mut p = mounted(webdav(3));
        let c = with(webdav(3), edit);
        p.update(c.clone(), 2000);
        unmount_due(&mut p, 2000);
        assert_eq!(mount_due(&mut p, 2000 + SETTLE_MS), c, "{i}");
    }
    // The kernel's SMB client takes neither: a connected share is left alone.
    let mut p = mounted(smb(1));
    p.update(with(smb(1), |c| c.use_tls = true), 2000);
    assert!(p.mounted(1));
    assert!(p.due(100000).is_empty());
}

#[test]
fn a_mounted_share_edited_into_a_problem_is_taken_down() {
    let mut p = mounted(smb(1));
    p.update(with(smb(1), |c| c.host.clear()), 2000);
    assert!(!p.mounted(1));
    assert_eq!(p.error(1), FAILED);
    unmount_due(&mut p, 2000);
    p.sleep();
    p.wake(4000);
    assert!(p.due(4000).is_empty());
    assert_eq!(p.next_deadline(), NEVER);
    assert_eq!(p.error(1), FAILED); // not "Connecting..." for ever
    p.set_network(false, 5000);
    p.set_network(true, 6000);
    assert_eq!(p.error(1), FAILED);
    p.update(smb(1), 7000); // fixed: tried
    assert_eq!(p.error(1), None);
    mount_due(&mut p, 7000 + SETTLE_MS);
}

/// Two switched-on shares of one name would be one folder: one mount, never one over the other.
#[test]
fn two_shares_of_one_name_are_one_mount() {
    let mut p = Planner::new(false);
    let second = with(nfs(2), |c| c.name = b"NAS".into());
    p.update(smb(1), 0);
    p.update(second.clone(), 0);
    assert_eq!(mount_due(&mut p, SETTLE_MS).slot, 1);
    assert_eq!(p.error(1), None);
    assert_eq!(p.error(2), FAILED);
    assert!(p.name_taken(2));
    assert!(!p.name_taken(1));
    p.mount_done(1, Ok(()), 600);
    assert!(p.due(100000).is_empty());
    assert_eq!(p.next_deadline(), NEVER);
    // The one that waits is switched off: the mount, which is the other's, stays.
    p.update(off(&second), 100000);
    assert!(p.due(100000).is_empty());
    assert!(p.mounted(1));
    assert_eq!(p.error(2), None);
    // Both on, and the mounted one is switched off: down first, then the other goes up in its place.
    p.update(second, 200000);
    p.update(off(&smb(1)), 300000);
    assert_eq!(p.error(2), None);
    match &p.due(300000)[..] {
        [ShareStep::Unmount { mount_point, .. }, ShareStep::Mount(c)] => {
            assert_eq!(text(mount_point), "/mnt/shares/NAS");
            assert_eq!(c.slot, 2);
        }
        steps => panic!("{steps:?}"),
    }
    p.mount_done(2, Ok(()), 300100);
    // The lower slot is switched on again: the higher one is there, and keeps the folder.
    p.update(smb(1), 400000);
    assert!(p.due(500000).is_empty());
    assert!(p.mounted(2));
    assert_eq!(p.error(1), FAILED);
    // A new name frees it.
    p.update(with(smb(1), |c| c.name = b"Media".into()), 600000);
    assert_eq!(p.error(1), None);
    let step = mount_due(&mut p, 600000 + SETTLE_MS);
    assert_eq!(text(step.mount_point()), "/mnt/shares/Media");
}

/// A share renamed while it connects still has the old folder until its attempt ends: another share that takes the old
/// name waits for it.
#[test]
fn a_folder_is_free_only_once_its_attempt_ended() {
    let mut p = trying(smb(1));
    p.update(with(smb(1), |c| c.name = b"Media".into()), 600);
    p.update(with(nfs(2), |c| c.name = b"NAS".into()), 600);
    assert!(p.due(2000).is_empty());
    p.mount_done(1, Ok(()), 3000);
    match &p.due(3000)[..] {
        [ShareStep::Unmount { mount_point, .. }, ShareStep::Mount(c)] => {
            assert_eq!(text(mount_point), "/mnt/shares/NAS");
            assert_eq!(text(c.mount_point()), "/mnt/shares/NAS");
            assert_eq!(c.slot, 2);
        }
        steps => panic!("{steps:?}"),
    }
    let step = mount_due(&mut p, 3000 + SETTLE_MS);
    assert_eq!(text(step.mount_point()), "/mnt/shares/Media");
}

#[test]
fn mounts_from_a_session_before() {
    let mut p = Planner::new(false);
    p.update(smb(1), 0);
    p.stray(b"/mnt/shares/NAS".into());
    p.stray(b"/mnt/shares/Old".into());
    let folder = |step: &ShareStep| match step {
        ShareStep::Unmount { mount_point, .. } => text(mount_point),
        ShareStep::Mount(_) => "a mount".into(),
    };
    let steps: Vec<_> = p.due(0).iter().map(folder).collect();
    assert_eq!(steps, ["/mnt/shares/NAS", "/mnt/shares/Old"]);
    let step = mount_due(&mut p, SETTLE_MS);
    assert_eq!(text(step.mount_point()), "/mnt/shares/NAS");
}
