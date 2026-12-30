// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use std::collections::HashMap;

use super::*;
use crate::testing::Folder;

/// A server. Every address has its answers in turn; the last one stays. An answer is a text, or curl's code.
struct Server<'a> {
    ring: &'a Ring,
    answers: HashMap<&'static str, Vec<Result<&'static str, i32>>>,
    asked: Vec<String>,
    warned: Vec<String>,
}

impl Server<'_> {
    fn answer(&mut self, url: &[u8]) -> Result<&'static str, i32> {
        let url = String::from_utf8(url.to_vec()).unwrap();
        let answers = self.answers.get_mut(&url[..]);
        self.asked.push(url);
        match answers {
            None => Err(CODE_REFUSED),
            Some(answers) if answers.len() == 1 => answers[0],
            Some(answers) => answers.remove(0),
        }
    }
}

impl Http for Server<'_> {
    fn stopped(&self) -> bool {
        false
    }
    fn text(&mut self, url: &[u8], _: bool) -> Text {
        let body = self.answer(url).unwrap_or_default().into();
        Text {
            body,
            url: url.to_vec(),
            is_whole: true,
        }
    }
    fn stream(&mut self, request: &Request) -> Ended {
        let code = match self.answer(&request.url) {
            Ok(text) => {
                self.ring.write(text.as_bytes()).unwrap();
                CODE_OK
            }
            Err(code) => code,
        };
        Ended {
            code,
            is_lost: code == 7,
        }
    }
    fn warn(&mut self, line: &[u8]) {
        self.warned.push(String::from_utf8(line.to_vec()).unwrap());
    }
}

const TIMES: RetryTimes = RetryTimes {
    limit: Duration::from_millis(200),
    pause: Duration::from_millis(1),
};

/// What came, what was asked for, and what was warned of.
fn play(
    wish: Wish,
    pages: &[(&'static str, &[Result<&'static str, i32>])],
) -> (String, Vec<String>, Vec<String>) {
    let folder = Folder::new();
    let ring = Ring::new(&folder.at(""), wish.is_radio).unwrap();
    let answers = pages
        .iter()
        .map(|(url, answers)| (*url, answers.to_vec()))
        .collect();
    let mut server = Server {
        ring: &ring,
        answers,
        asked: Vec::new(),
        warned: Vec::new(),
    };
    fetch(
        &Wish {
            times: TIMES,
            ..wish
        },
        &ring,
        &mut server,
    );
    assert!(ring.is_over());
    let mut came = vec![0; ring.produced() as usize];
    ring.read(0, &mut came, || false);
    (
        String::from_utf8(came).unwrap(),
        server.asked,
        server.warned,
    )
}

fn channel(url: &str) -> Wish {
    Wish {
        url: url.into(),
        ..Wish::default()
    }
}

fn station(url: &str) -> Wish {
    Wish {
        is_radio: true,
        ..channel(url)
    }
}

const FILM: &str =
    "#EXTM3U\n#EXT-X-MAP:URI=\"h\"\n#EXTINF:1\n1\n#EXTINF:1\n2\n#EXTINF:1\n3\n#EXT-X-ENDLIST\n";

#[test]
fn a_masters_playlist_is_played_behind_its_header() {
    let master =
        "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=9\nhi\n#EXT-X-STREAM-INF:BANDWIDTH=1\nd/lo\n";
    let pages: &[(_, &[_])] = &[
        ("http://h/m", &[Ok(master)]),
        ("http://h/d/lo", &[Ok(FILM)]),
        ("http://h/d/h", &[Ok("H")]),
        ("http://h/d/1", &[Ok("a")]),
        ("http://h/d/3", &[Ok("c")]),
    ];
    let (came, asked, _) = play(channel("http://h/m"), pages);
    assert_eq!(came, "Hac", "a refused segment is left out");
    assert_eq!(asked.len(), 6, "the header came once: {asked:?}");
}

#[test]
fn a_films_segment_is_asked_for_until_it_comes() {
    let pages: &[(_, &[_])] = &[
        ("http://h/m", &[Ok(FILM)]),
        ("http://h/h", &[Err(7), Ok("H")]),
        ("http://h/1", &[Ok("a")]),
        ("http://h/2", &[Err(7), Err(7), Ok("b")]),
        ("http://h/3", &[Ok("c")]),
    ];
    assert_eq!(play(channel("http://h/m"), pages).0, "Habc");
}

#[test]
fn a_film_ends_where_the_network_stays_away() {
    let pages: &[(_, &[_])] = &[
        ("http://h/m", &[Ok(FILM), Ok("")]),
        ("http://h/h", &[Ok("H")]),
        ("http://h/1", &[Ok("a")]),
        ("http://h/2", &[Err(7)]),
        ("http://h/3", &[Ok("c")]),
    ];
    let (came, _, warned) = play(channel("http://h/m"), pages);
    assert_eq!(came, "Ha");
    assert_eq!(warned, ["the network stays away, the film ends here"]);
}

#[test]
fn a_live_channel_goes_on_with_the_next_segments() {
    let list = |text| Ok(text);
    let pages: &[(_, &[_])] = &[
        (
            "http://h/m",
            &[
                list("#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:7\n#EXTINF:1\n7\n#EXTINF:1\n8\n"),
                list(
                    "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:8\n#EXTINF:1\n8\n#EXTINF:1\n9\n#EXT-X-ENDLIST\n",
                ),
            ],
        ),
        ("http://h/7", &[Ok("a")]),
        ("http://h/8", &[Ok("b")]),
        ("http://h/9", &[Ok("c")]),
    ];
    assert_eq!(play(channel("http://h/m"), pages).0, "abc");
}

#[test]
fn what_cannot_be_played_is_told_without_its_login() {
    let locked = "#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n#EXTINF:1\n1\n";
    let (came, _, warned) = play(channel("http://h/m"), &[("http://h/m", &[Ok(locked)])]);
    assert_eq!(
        (&came[..], &warned[..]),
        ("", &["AES-encrypted stream unsupported".to_owned()][..])
    );
    let (_, asked, warned) = play(channel("http://user:secret@h/m"), &[]);
    assert_eq!(asked, ["http://user:secret@h/m"]);
    assert!(
        warned[0].starts_with("empty fetch for ") && !warned[0].contains("secret"),
        "{warned:?}"
    );
}

#[test]
fn a_station_is_asked_for_again_after_a_drop() {
    let pages: &[(_, &[_])] = &[
        ("http://h/a.pls", &[Ok("File1=http://h/s\n")]),
        ("http://h/s", &[Err(18), Err(7), Ok("sound")]),
    ];
    assert_eq!(play(station("http://h/a.pls"), pages).0, "sound");
    let (_, asked, _) = play(station("http://h/s"), &[("http://h/s", &[Err(7)])]);
    assert_eq!(asked.len(), STATION_TRIES as usize, "it never played");
    let (_, asked, _) = play(station("http://h/s"), &[]);
    assert_eq!(asked.len(), 1, "refused");
}

#[test]
fn a_radio_takes_the_sound_of_a_list() {
    let master = "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"g\",DEFAULT=YES,URI=\"s\"\n\
        #EXT-X-STREAM-INF:BANDWIDTH=1,AUDIO=\"g\"\nv\n";
    let list = "#EXTM3U\n#EXTINF:1\n1\n#EXT-X-ENDLIST\n";
    let pages: &[(_, &[_])] = &[
        ("http://h/m.m3u8", &[Ok(master)]),
        ("http://h/s", &[Ok(list)]),
        ("http://h/1", &[Ok("a")]),
    ];
    assert_eq!(play(station("http://h/m.m3u8"), pages).0, "a");
}
