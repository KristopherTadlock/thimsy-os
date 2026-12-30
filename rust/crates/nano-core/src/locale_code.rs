// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoLocaleCode.h: what the system's locale ("en-US", "zh-Hant-TW", "iw-IL") says about the language of Nano, of
//! the games, of Android's apps and of a theme.

/// The parts of a locale in small letters ("zh-Hant-TW": zh, hant, tw; "es_ES": es, es), without empty ones.
pub fn subtags(locale: &[u8]) -> Vec<Vec<u8>> {
    locale
        .split(|c| matches!(c, b'-' | b'_'))
        .filter(|tag| !tag.is_empty())
        .map(<[u8]>::to_ascii_lowercase)
        .collect()
}

/// The region in capitals ("en-GB": GB, "zh-Hant-TW": TW, "es-419": 419), empty where there is none. Android's regional
/// preferences follow it as an extension, "en-GB-u-mu-celsius": what comes after a part of one letter is no region.
pub fn region_of(locale: &[u8]) -> Vec<u8> {
    region(&subtags(locale))
}

fn region(tags: &[Vec<u8>]) -> Vec<u8> {
    let is_region = |tag: &&Vec<u8>| match tag.len() {
        2 => tag.iter().all(u8::is_ascii_lowercase),
        3 => tag.iter().all(u8::is_ascii_digit),
        _ => false, // a script
    };
    tags.iter()
        .skip(1)
        .take_while(|tag| tag.len() > 1)
        .find(is_region)
        .map(|tag| tag.to_ascii_uppercase())
        .unwrap_or_default()
}

/// Whether Chinese with these parts is the traditional script: the script says so where it is there, whatever the region
/// ("zh-Hans-HK" is simplified), else the regions that write it.
fn is_traditional_chinese(tags: &[Vec<u8>]) -> bool {
    let has = |part: &[u8]| tags.iter().any(|tag| tag == part);
    has(b"hant") || !has(b"hans") && (has(b"tw") || has(b"hk") || has(b"mo"))
}

/// The code of the translation file: the language, Android's older names read as the new ones, Chinese by its script. It
/// names a file, so only a plain language comes through; anything else is English. One that Nano has no translation for
/// keeps its own code.
pub fn code_for(locale: &[u8]) -> Vec<u8> {
    code(locale, &subtags(locale)).to_vec()
}

fn code<'a>(locale: &[u8], tags: &'a [Vec<u8>]) -> &'a [u8] {
    // A region with no language names no language.
    if matches!(locale.first(), Some(b'-' | b'_')) {
        return b"en";
    }
    match tags.first().map(Vec::as_slice) {
        Some(b"iw") => b"he",
        Some(b"no") => b"nb",
        Some(b"zh") if is_traditional_chinese(tags) => b"zh-tw",
        Some(b"zh") => b"zh-cn",
        Some(language)
            if matches!(language.len(), 2 | 3) && language.iter().all(u8::is_ascii_lowercase) =>
        {
            language
        }
        _ => b"en",
    }
}

/// Whether a stored locale means this choice of System Language already, so that choosing it again keeps the region the
/// player has ("en-GB" for English, "zh-HK" for Traditional Chinese). Nothing stored, and what only falls back to
/// English, is no choice.
pub fn names_choice(stored: &[u8], choice: &[u8]) -> bool {
    let tags = subtags(stored);
    code(stored, &tags) == choice && (choice != b"en" || tags.first().is_some_and(|t| t == b"en"))
}

/// Android's list of languages ("en-GB,fr-FR") once `picked` was chosen as System Language. A list that starts with that
/// language stays, its region included. Else the player's own entry for it moves to the front, or `picked` is put there
/// where there is none; the others keep their order. An empty list stays empty: Android then takes the property.
pub fn list_for(list: &[u8], picked: &[u8]) -> Vec<u8> {
    let mut tags: Vec<&[u8]> = list
        .split(|&c| c == b',')
        .filter(|tag| !tag.is_empty())
        .collect();
    if tags.is_empty() || picked.is_empty() {
        return list.to_vec();
    }
    let code = code_for(picked);
    match tags.iter().position(|tag| names_choice(tag, &code)) {
        Some(0) => return list.to_vec(),
        Some(own) => tags[..=own].rotate_right(1),
        None => tags.insert(0, picked),
    }
    tags.join(&b","[..])
}

/// The locale as an ES-DE theme names its languages ("en_GB", "zh_TW"): the language and the region alone. ES-DE has two
/// Chinese ones, so every Chinese locale becomes the one that Nano's own texts are in. Nothing stored is en_US.
pub fn theme_locale(locale: &[u8]) -> Vec<u8> {
    let tags = subtags(locale);
    let region = region(&tags);
    match (code(locale, &tags), tags.first()) {
        (b"zh-tw", _) => b"zh_TW".to_vec(),
        (b"zh-cn", _) => b"zh_CN".to_vec(),
        (_, None) => b"en_US".to_vec(),
        (_, Some(language)) if region.is_empty() => language.clone(),
        (_, Some(language)) => [language, &region[..]].join(&b"_"[..]),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn what_names_no_language_is_english() {
        for locale in [
            "",
            "-",
            "_DE",
            "e",
            "engl",
            "../../etc/passwd",
            "d1",
            "d\u{e9}",
            "-iw",
            "-zh-TW",
        ] {
            assert_eq!(code_for(locale.as_bytes()), b"en", "{locale}");
        }
    }

    #[test]
    fn an_extension_is_no_region() {
        assert_eq!(region_of(b"en-u-mu-celsius"), b"");
        assert_eq!(region_of(b"zh-Hant-tw-x-gb"), b"TW");
        assert_eq!(region_of(b"-de-at"), b"AT");
    }

    #[test]
    fn the_list_keeps_the_players_own_entries() {
        assert_eq!(list_for(b"fr-FR,,en-GB,de", b"en-US"), b"en-GB,fr-FR,de");
        assert_eq!(list_for(b"fr-FR,de", b"en-US"), b"en-US,fr-FR,de");
        assert_eq!(list_for(b",en-GB,", b"en-US"), b",en-GB,");
        assert_eq!(list_for(b",", b"en"), b",");
    }
}
