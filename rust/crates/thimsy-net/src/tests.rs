// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The rules, and what a stranger's text can do to them: nothing. The programs themselves, with the commands they run
//! and the files they leave, are tested in linux/tests/test_net_scripts.py.

use crate::lease::{mtu, name_servers};
use crate::net::{is_plain_name, is_wired, metric, plain, subnet};
use crate::wpa_action::Settings;

/// Texts that a shell, a path or a file of lines would take for more than a value.
const HOSTILE: &[&[u8]] = &[
    b"$(reboot)",
    b"`reboot`",
    b"; reboot",
    b"&& reboot",
    b"| sh",
    b"> /etc/passwd",
    b"\nnameserver 6.6.6.6",
    b"lan\nnameserver 6.6.6.6\n",
    b"lan\rnameserver 6.6.6.6",
    b"../../../etc/shadow",
    b"/etc/shadow",
    b"--help",
    b"*",
    b"/*",
    b"'\"\\",
    b"\0",
    b"\xff\xfe\x80",
    "café ünï 日本".as_bytes(),
    b"%s%n",
    b"\x1b[2J",
];

/// Bytes that look like what the programs read, cut and mixed at random.
struct Noise(u64);

impl Noise {
    fn next(&mut self, below: usize) -> usize {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        (self.0 % below as u64) as usize
    }

    fn text(&mut self) -> Vec<u8> {
        let mut text = Vec::new();
        for _ in 0..self.next(8) {
            match self.next(4) {
                0 => text.extend(HOSTILE[self.next(HOSTILE.len())]),
                1 => text.extend(b"192.168.1.1"),
                2 => text.push(b" \n\t=.\r0/"[self.next(8)]),
                _ => text.push(self.next(256) as u8),
            }
        }
        text
    }
}

#[test]
fn a_wired_network_is_eth0_to_eth9() {
    for name in ["eth0", "eth9"] {
        assert!(is_wired(name.as_bytes()));
    }
    for name in [
        "eth10", "eth", "ethx", "usb0", "wlan0", "../eth0", "eth0 ", "",
    ] {
        assert!(!is_wired(name.as_bytes()), "{name}");
    }
    let metrics = ["eth0", "eth7", "wlan0", "usb0"].map(|name| metric(name.as_bytes()));
    assert_eq!(metrics, ["100", "107", "600", "600"]);
}

#[test]
fn the_subnet_of_an_address() {
    for (ip, prefix, network) in [
        ("10.1.2.3", "8", "10.0.0.0/8"),
        ("172.16.99.7", "20", "172.16.96.0/20"),
        ("192.168.1.130", "25", "192.168.1.128/25"),
        ("192.168.1.131", "30", "192.168.1.128/30"),
        ("192.168.1.7", "31", "192.168.1.6/31"),
        ("255.255.255.255", "1", "128.0.0.0/1"),
    ] {
        assert_eq!(
            subnet(ip.as_bytes(), prefix.as_bytes()).as_deref(),
            Some(network)
        );
    }
    for (ip, prefix) in [
        ("10.0.0.7", "32"),
        ("10.0.0.7", "0"),
        ("10.0.0.7", ""),
        ("10.0.0.7", "024"),
        ("10.0.0.7", " 24"),
        ("10.0.0.7", "24;x"),
        ("10.0.0.7", "4294967320"),
        ("192.168.001.9", "24"),
        ("10.0.0.256", "24"),
        ("10.1.7", "24"),
        ("10.0.0.1.2", "24"),
        ("", "24"),
    ] {
        assert_eq!(
            subnet(ip.as_bytes(), prefix.as_bytes()),
            None,
            "{ip}/{prefix}"
        );
    }
}

#[test]
fn the_mtu_of_a_lease_as_android_takes_it() {
    assert_eq!(mtu(b"1280"), Some(1280));
    assert_eq!(mtu(b"1500"), Some(1500));
    for text in [
        "",
        "576",
        "1279",
        "1501",
        "1 2",
        "+1400",
        "-1400",
        "99999999999999999999",
    ] {
        assert_eq!(mtu(text.as_bytes()), None, "{text}");
    }
}

#[test]
fn a_networks_settings() {
    let settings = Settings::parse(
        b"# a comment\nip=static\naddress=10.0.0.9\nprefix=8\ngateway=10.0.0.1\ndns1=1.1.1.1\ndns2=9.9.9.9\n\
          proxy=[fe80::1]:3128\nmtu=1400\nmtu=cut",
    );
    assert_eq!(
        settings.lines(b"wlan0", b"486f6d65"),
        b"iface=wlan0\nid=486f6d65\nip=static\naddress=10.0.0.9\nprefix=8\ngateway=10.0.0.1\ndns1=1.1.1.1\n\
          dns2=9.9.9.9\nproxy=[fe80::1]:3128\nmtu=1400\n"
    );
}

#[test]
fn a_value_that_is_not_of_its_kind_is_left_out() {
    let none = Settings::parse(b"");
    let mut texts: Vec<_> = HOSTILE.iter().map(|text| text.to_vec()).collect();
    texts.extend(
        [
            "",
            "10.0.0",
            "10.0.0.256",
            "10.0.0.0001",
            "1.2.3.4.5",
            "1..2.3",
            ".1.2.3",
            "1.2.3.",
            "1.2.3.4 ",
            "+1.2.3.4",
        ]
        .map(|text| text.into()),
    );
    for text in texts {
        for key in ["ip", "address", "gateway", "dns1", "dns2", "prefix", "mtu"] {
            let line = [key.as_bytes(), b"=", &text, b"\n"].concat();
            assert_eq!(Settings::parse(&line), none, "{key}={}", plain(&text));
        }
    }
    for line in [
        "prefix=0",
        "prefix=33",
        "prefix=000024",
        "mtu=575",
        "mtu=9001",
        "proxy=a b",
        "proxy=",
        "proxy=a/b",
    ] {
        assert_eq!(
            Settings::parse(format!("{line}\n").as_bytes()),
            none,
            "{line}"
        );
    }
    // One line that is wrong takes nothing from the one before it.
    let text = b"dns1=1.1.1.1\ndns1=x\nmtu=1400\nmtu=1\n";
    let settings = Settings::parse(text);
    assert_eq!(
        (&settings.dns[0][..], settings.mtu),
        (&b"1.1.1.1"[..], Some(1400))
    );
    // ip reads "08" as no number and "010" as eight: a number is written plainly.
    let settings = Settings::parse(b"prefix=08\nmtu=01400\n");
    assert_eq!((settings.prefix, settings.mtu), (8, Some(1400)));
}

#[test]
fn settings_and_ids_keep_to_their_lines() {
    let mut noise = Noise(7);
    for _ in 0..20_000 {
        let settings = Settings::parse(
            &[
                &b"proxy="[..],
                &noise.text(),
                b"\naddress=",
                &noise.text(),
                b"\n",
            ]
            .concat(),
        );
        let lines = settings.lines(b"wlan0", &noise.text());
        let keys: Vec<_> = lines
            .split_inclusive(|c| *c == b'\n')
            .map(|line| line.split(|c| *c == b'=').next().unwrap())
            .collect();
        let expected: [&[u8]; 10] = [
            b"iface", b"id", b"ip", b"address", b"prefix", b"gateway", b"dns1", b"dns2", b"proxy",
            b"mtu",
        ];
        assert_eq!(keys, expected);
    }
}

#[test]
fn a_lease_brings_no_line_of_its_own() {
    assert_eq!(
        name_servers(b"wlan0", b"lan home.arpa", b" 1.1.1.1  9.9.9.9\t8.8.8.8\n"),
        b"# udhcpc on wlan0\nsearch lan home.arpa\nnameserver 1.1.1.1\nnameserver 9.9.9.9\nnameserver 8.8.8.8\n"
    );
    let mut noise = Noise(11);
    for _ in 0..20_000 {
        let (domain, dns) = (noise.text(), noise.text());
        let text = name_servers(b"wlan0", &domain, &dns);
        let whole = text.strip_suffix(b"\n").unwrap();
        for (n, line) in whole.split(|c| *c == b'\n').enumerate() {
            let mut words = line.split(|c| matches!(c, b' ' | b'\t'));
            match words.next().unwrap() {
                b"#" => assert_eq!((n, line), (0, &b"# udhcpc on wlan0"[..])),
                b"search" => {
                    assert_eq!((n, &line[7..]), (1, &domain[..]));
                    assert!(!line.contains(&b'\r'));
                }
                b"nameserver" => assert_eq!(words.count(), 1),
                _ => panic!("{}", plain(line)),
            }
        }
    }
}

#[test]
fn a_name_is_part_of_one_file_and_a_message_is_one_line() {
    for name in ["wlan0", "eth0", "wlx00c0cab1", "br-lan.7", ""] {
        assert!(is_plain_name(name.as_bytes()), "{name}");
    }
    for name in [
        &b"a/b"[..],
        b"../x",
        b"a b",
        b"a\nb",
        b"a\tb",
        b"a\0b",
        b"a\x7fb",
    ] {
        assert!(!is_plain_name(name), "{}", plain(name));
    }
    assert_eq!(plain(b"10.0.0.1\n9.9 x: y\x1b[2J"), "10.0.0.1?9.9 x: y?[2J");
    let mut noise = Noise(3);
    for _ in 0..5_000 {
        assert!(!plain(&noise.text()).contains(char::is_control));
    }
}
