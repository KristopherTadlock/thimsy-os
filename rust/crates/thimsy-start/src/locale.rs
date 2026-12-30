// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project

//! The system's locale ("en-US", "zh-Hant-TW", "iw-IL") to the code of Nano's translation file for it ("en", "zh-tw",
//! "he"), as nano/NanoLocaleCode.h's i18nCodeForLocale has it. Whatever names no language is English.

pub fn code_for(locale: &[u8]) -> String {
    let locale = String::from_utf8_lossy(locale).to_ascii_lowercase();
    // A region with no language names no language: its first part is empty.
    let language = locale.split(['-', '_']).next().unwrap_or_default();
    if !(2..=3).contains(&language.len()) || !language.bytes().all(|c| c.is_ascii_lowercase()) {
        return "en".into();
    }
    let has = |any: &[&str]| locale.split(['-', '_']).any(|part| any.contains(&part));
    // The script says it where there is one, whatever the region; else the regions that write it.
    let traditional = has(&["hant"]) || !has(&["hans"]) && has(&["tw", "hk", "mo"]);
    match language {
        "iw" => "he",
        "no" => "nb",
        "zh" if traditional => "zh-tw",
        "zh" => "zh-cn",
        other => other,
    }
    .into()
}

#[test]
fn the_codes_of_locales() {
    for (locale, code) in [
        ("en-US", "en"),
        ("de_DE", "de"),
        ("DE", "de"),
        ("fil-PH", "fil"),
        ("iw-IL", "he"),
        ("he-IL", "he"),
        ("no-NO", "nb"),
        ("zh", "zh-cn"),
        ("zh-CN", "zh-cn"),
        ("zh-TW", "zh-tw"),
        ("zh_HK", "zh-tw"),
        ("zh-Hant", "zh-tw"),
        ("zh-Hans-HK", "zh-cn"),
        ("es-419", "es"),
        ("", "en"),
        ("-DE", "en"),
        ("_", "en"),
        ("e", "en"),
        ("engl", "en"),
        ("../x", "en"),
        ("d1", "en"),
        ("d\u{e9}", "en"),
    ] {
        assert_eq!(code_for(locale.as_bytes()), code, "{locale}");
    }
}
