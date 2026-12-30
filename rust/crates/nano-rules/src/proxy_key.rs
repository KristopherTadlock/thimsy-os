// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

//! nano/NanoProxyKey.h: the Wi-Fi network's HTTP proxy as persist.thimsy.net.proxy keeps it, and what a program is
//! given for it (DECISIONS.md CU-NET-WIFI-5, CU-HTTP-SEAM-4, CU-W40-D15-1).
//!
//! NET-WIFI's action script writes the key at each connection ("host:port", "host", or "" for a network without a
//! proxy). Nano's fetches use it, and the session turns it into the environment of the scraper and of each game it
//! launches, read when the program starts.

pub const PROXY_KEY: &str = "persist.thimsy.net.proxy";
/// The port a host given alone gets: the one Android's proxy dialog suggests.
const DEFAULT_PORT: &[u8] = b":8080";
/// Never sent through the proxy: the device itself.
const NO_PROXY: &str = "localhost,127.0.0.1,::1";

fn find(text: &[u8], what: &[u8]) -> Option<usize> {
    text.windows(what.len()).position(|w| w == what)
}

/// The key's value as a proxy URL: "host:port", "host" (port 8080) or a full "scheme://host:port". None for a blank
/// value (spaces, tabs, a line end): no proxy.
pub fn url_from_key(value: &[u8]) -> Option<Vec<u8>> {
    // A line end counts at the end alone.
    let from = value.iter().position(|c| !b" \t".contains(c))?;
    let to = value.iter().rposition(|c| !b" \t\r\n".contains(c))?;
    let value = &value[from..=to];
    let mut url = match find(value, b"://") {
        Some(_) => value.to_vec(),
        None => [b"http://", value].concat(),
    };
    let start = find(&url, b"://")? + 3;
    let end = find(&url[start..], b"/").map_or(url.len(), |n| start + n);
    let host_port = &url[start..end];
    let has_port = if host_port.starts_with(b"[") {
        // [v6] or [v6]:port
        find(host_port, b"]").is_some_and(|at| host_port.get(at + 1) == Some(&b':'))
    } else {
        host_port.contains(&b':')
    };
    if !has_port && !host_port.is_empty() {
        url.splice(end..end, DEFAULT_PORT.iter().copied());
    }
    Some(url)
}

/// The environment a program started with the key's value gets: the variables libcurl, wget and most HTTP libraries
/// read (libcurl reads only the lower-case http_proxy, so the upper-case HTTP_PROXY, which a CGI program cannot trust,
/// is not set), and the device left out. Empty for a blank value, or one that is not a single line of printable text.
pub fn environment_for(value: &[u8]) -> Vec<(&'static str, Vec<u8>)> {
    let Some(url) = url_from_key(value) else {
        return vec![];
    };
    if url.iter().any(|c| *c < 0x21 || *c == 0x7f) {
        return vec![];
    }
    vec![
        ("http_proxy", url.clone()),
        ("https_proxy", url.clone()),
        ("HTTPS_PROXY", url),
        ("no_proxy", NO_PROXY.into()),
        ("NO_PROXY", NO_PROXY.into()),
    ]
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn urls() {
        for (key, url) in [
            ("", None),
            (" \t\n", None),
            ("10.0.0.2:3128", Some("http://10.0.0.2:3128")),
            ("proxy.lan", Some("http://proxy.lan:8080")),
            (" proxy.lan:81\n", Some("http://proxy.lan:81")),
            ("http://p:1", Some("http://p:1")),
            ("[fd00::1]", Some("http://[fd00::1]:8080")),
            ("[fd00::1]:3128", Some("http://[fd00::1]:3128")),
        ] {
            assert_eq!(
                url_from_key(key.as_bytes()),
                url.map(|u| u.as_bytes().to_vec()),
                "{key:?}"
            );
        }
    }

    #[test]
    fn environment_for_a_proxy() {
        let url = b"http://proxy.lan:3128".to_vec();
        let none = b"localhost,127.0.0.1,::1".to_vec();
        // httpoxy: HTTP_PROXY is never set.
        assert_eq!(
            environment_for(b"proxy.lan:3128"),
            [
                ("http_proxy", url.clone()),
                ("https_proxy", url.clone()),
                ("HTTPS_PROXY", url),
                ("no_proxy", none.clone()),
                ("NO_PROXY", none),
            ]
        );
    }

    #[test]
    fn no_environment_without_a_proxy_or_for_bad_text() {
        for bad in ["", "  ", "proxy lan", "proxy\nlan", "proxy\0lan"] {
            assert!(environment_for(bad.as_bytes()).is_empty(), "{bad:?}");
        }
    }
}
