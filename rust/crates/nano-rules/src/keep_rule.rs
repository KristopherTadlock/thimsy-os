// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

//! nano/NanoKeepRule.h: Keep Running in Background's rule (parity item 19; docs/linux/DECISIONS.md KEEPRUN-1,
//! CU-GROUP-PARITY-B-1): which packages are on its list, which are never kept whatever the list says, and what a launch
//! means for the apps parked behind the home.
//!
//! A per-app package list is a comma-separated value in BASE, continued in BASE_1, BASE_2, ... so a long list fits the
//! ~91-character value cap (NanoPkgList.h writes them). The store is read at a launch or an event, never per frame.

use crate::trimmed;

/// Keep Running in Background's list, written by an app's options.
pub const BACKGROUND_PKGS_KEY: &str = "persist.gammaos.nano.background_pkgs";

/// Continuations read at most (a few hundred packages), so a store that answers every key ends too.
pub const MAX_PARTS: usize = 64;

/// The list's packages in order, trimmed, empty items left out. The first empty continuation ends it; an empty base
/// does not (its continuations are read, as Nano always has). `get`: the store's value of a key.
pub fn list_read(get: impl Fn(&str) -> Option<Vec<u8>>, base: &str) -> Vec<Vec<u8>> {
    let more = (1..=MAX_PARTS)
        .map(|part| get(&format!("{base}_{part}")).unwrap_or_default())
        .take_while(|value| !value.is_empty());
    std::iter::once(get(base).unwrap_or_default())
        .chain(more)
        .flat_map(|value| {
            let items = value
                .split(|c| *c == b',')
                .map(|item| trimmed(item, b" \t"));
            let named = items.filter(|item| !item.is_empty()).map(<[u8]>::to_vec);
            named.collect::<Vec<_>>()
        })
        .collect()
}

/// Whether a package is on the list by its whole name (an empty one never is).
pub fn list_has(get: impl Fn(&str) -> Option<Vec<u8>>, base: &str, package: &[u8]) -> bool {
    !package.is_empty() && list_read(get, base).iter().any(|p| p == package)
}

/// RetroArch is never kept running behind the home: it quits and saves on ESC. Its package names contain "retroarch",
/// in any case.
pub fn never_kept(package: &[u8]) -> bool {
    let name = b"retroarch";
    package
        .windows(name.len())
        .any(|w| w.eq_ignore_ascii_case(name))
}

/// An app parked behind the home.
#[derive(Clone, Copy, Debug)]
pub struct Parked<'a> {
    /// its launch's number
    pub n: i32,
    pub package: &'a [u8],
    pub rom: &'a [u8],
    pub closing: bool,
}

/// What a launch means for the parked apps. The number is the parked launch's.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ParkedUse {
    /// This package is not parked, or its parked copy is closing, whose end the launch waits for; another package's
    /// stays parked.
    Launch,
    /// The same package with the same content, or none asked (Applications): it comes back as it was.
    Resume(i32),
    /// The same package with other content, or any page for a browser (the user may have browsed away from the one it
    /// started on): no Linux program takes a new game or page while it runs, so the parked one is closed by its ladder
    /// (it saves; the browser keeps its tabs), then the new launch starts.
    Replace(i32),
}

/// What a launch means for the parked apps, which come oldest first: the newest match wins.
///
/// The session decides by it at each launch, on its own list (CU-GROUP-PARITY-B-2). Nano asks it on the session's copy
/// of the list, only to have a copy it would replace closed before the new game's settings are written
/// (CU-SEEDLESS-LINUX-9).
pub fn parked_choice<'a>(
    parked: impl IntoIterator<Item = Parked<'a>>,
    package: &[u8],
    rom: &[u8],
    url: &[u8],
) -> ParkedUse {
    let same = |p: &Parked| !package.is_empty() && !p.closing && p.package == package;
    match parked.into_iter().filter(same).last() {
        None => ParkedUse::Launch,
        Some(p) if url.is_empty() && (rom.is_empty() || rom == p.rom) => ParkedUse::Resume(p.n),
        Some(p) => ParkedUse::Replace(p.n),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const BASE: &str = BACKGROUND_PKGS_KEY;

    /// A store with these values, each under the list's key and this ending.
    fn store(values: &[(&str, &str)]) -> impl Fn(&str) -> Option<Vec<u8>> {
        move |key| {
            let ending = key.strip_prefix(BASE)?;
            let found = values.iter().find(|(name, _)| *name == ending);
            found.map(|(_, value)| value.as_bytes().to_vec())
        }
    }

    fn read(values: &[(&str, &str)]) -> Vec<String> {
        let list = list_read(store(values), BASE);
        list.iter()
            .map(|p| String::from_utf8_lossy(p).into_owned())
            .collect()
    }

    #[test]
    fn the_lists_key_is_the_one_app_options_write() {
        assert_eq!(BASE, "persist.gammaos.nano.background_pkgs");
    }

    #[test]
    fn an_empty_store_is_an_empty_list() {
        assert!(read(&[]).is_empty());
        assert!(!list_has(store(&[]), BASE, b"org.ppsspp.ppsspp"));
    }

    #[test]
    fn spaces_and_empty_items_are_left_out() {
        assert_eq!(
            read(&[("", " org.ppsspp.ppsspp ,,\tcom.flycast.emulator\t, ,")]),
            ["org.ppsspp.ppsspp", "com.flycast.emulator"]
        );
    }

    #[test]
    fn continuations_are_read_until_a_gap() {
        let values = [
            ("", "a.a"),
            ("_1", "b.b,c.c"),
            ("_2", "d.d"),
            ("_4", "after.the.gap"),
        ];
        assert_eq!(read(&values), ["a.a", "b.b", "c.c", "d.d"]);
        assert!(list_has(store(&values), BASE, b"d.d"));
        assert!(!list_has(store(&values), BASE, b"after.the.gap"));
    }

    /// An empty base does not end the list: the one answer for Nano's rows, padd's Back hold and the session's park,
    /// which had two.
    #[test]
    fn an_empty_base_still_reads_its_continuations() {
        assert_eq!(read(&[("_1", "org.ppsspp.ppsspp")]), ["org.ppsspp.ppsspp"]);
    }

    #[test]
    fn only_a_whole_name_is_on_the_list() {
        let values = [("", "org.ppsspp.ppsspp")];
        assert!(list_has(store(&values), BASE, b"org.ppsspp.ppsspp"));
        assert!(!list_has(store(&values), BASE, b"org.ppsspp"));
        assert!(!list_has(store(&values), BASE, b"org.ppsspp.ppsspp2"));
        assert!(!list_has(store(&values), BASE, b""));
    }

    #[test]
    fn a_store_that_answers_every_key_ends() {
        assert_eq!(
            list_read(|_| Some(b"x".to_vec()), BASE).len(),
            MAX_PARTS + 1
        );
    }

    #[test]
    fn retro_arch_is_never_kept_in_any_case() {
        for package in [
            "com.retroarch.aarch64",
            "com.retroarch",
            "org.RetroArch.dev",
        ] {
            assert!(never_kept(package.as_bytes()), "{package}");
        }
        for package in [
            "org.ppsspp.ppsspp",
            "emu:portmaster-gui",
            "com.flycast.emulator",
            "com.example.dsplayer",
            "",
        ] {
            assert!(!never_kept(package.as_bytes()), "{package}");
        }
    }

    fn parked(n: i32, package: &'static str, rom: &'static str, closing: bool) -> Parked<'static> {
        Parked {
            n,
            package: package.as_bytes(),
            rom: rom.as_bytes(),
            closing,
        }
    }

    fn choice(list: &[Parked], package: &str, rom: &str, url: &str) -> ParkedUse {
        let list = list.iter().copied();
        parked_choice(list, package.as_bytes(), rom.as_bytes(), url.as_bytes())
    }

    #[test]
    fn the_same_content_comes_back_and_other_content_makes_way() {
        use ParkedUse::{Launch, Replace, Resume};
        let list = [
            parked(3, "a.b", "/x", false),
            parked(5, "emu:cog", "", false),
            parked(6, "a.b", "/y", false),
        ];
        assert_eq!(choice(&list, "a.b", "/y", ""), Resume(6));
        assert_eq!(choice(&list, "a.b", "", ""), Resume(6)); // Applications: whatever it holds
        assert_eq!(choice(&list, "a.b", "/x", ""), Replace(6)); // the newest counts
        assert_eq!(choice(&list, "emu:cog", "", ""), Resume(5));
        assert_eq!(
            choice(&list, "emu:cog", "", "https://example.org/"),
            Replace(5)
        );
        assert_eq!(choice(&list, "c.d", "/x", ""), Launch);
        assert_eq!(choice(&list, "", "", ""), Launch);
    }

    /// A copy whose ladder runs neither comes back nor is closed again, whoever had it closed; an older or newer copy
    /// that stays is still the answer.
    #[test]
    fn a_copy_that_closes_is_never_chosen() {
        use ParkedUse::{Launch, Resume};
        let closing = [parked(3, "a.b", "/x", true), parked(4, "c.d", "/x", false)];
        assert_eq!(choice(&closing, "a.b", "/x", ""), Launch);
        assert_eq!(choice(&closing, "a.b", "/y", ""), Launch);
        let old = [parked(3, "a.b", "/x", true), parked(4, "a.b", "/x", false)];
        assert_eq!(choice(&old, "a.b", "/x", ""), Resume(4));
        let new = [parked(3, "a.b", "/x", false), parked(4, "a.b", "/x", true)];
        assert_eq!(choice(&new, "a.b", "/x", ""), Resume(3));
    }
}
