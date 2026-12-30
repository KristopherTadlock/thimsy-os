// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Programs that are files on the games drive (linux/docs/programs.md): the list, which programs a command needs, each
//! reason one cannot run.

use thimsy_base::config::MAX_VALUE_LENGTH;
use thimsy_base::json;

use crate::core::programs::*;
use crate::testing::programs::list_text;

fn list() -> Vec<Program> {
    parse_list(list_text().as_bytes()).expect("the list")
}

/// A replacement in the text of the list, which has to be there
fn changed(from: &str, to: &str) -> String {
    let text = list_text();
    assert!(text.contains(from), "{from}");
    text.replacen(from, to, 1)
}

fn words(words: &[&str]) -> Vec<Vec<u8>> {
    words.iter().map(|word| word.as_bytes().to_vec()).collect()
}

/// "id" for a required one, "(id)" for one that comes along
fn names_of(needs: &[Need]) -> String {
    let name = |need: &Need| match need.required {
        true => need.program.id.clone(),
        false => format!("({})", need.program.id),
    };
    needs.iter().map(name).collect::<Vec<_>>().join(" ")
}

fn needs(list: &[Program], argv: &[&str], there: impl Fn(&str) -> bool) -> String {
    names_of(&needed(list, &words(argv), there))
}

fn all(_: &str) -> bool {
    true
}

fn none(_: &str) -> bool {
    false
}

// ---- The list ----

#[test]
fn program_list_reads() {
    let l = list();
    assert_eq!(l.len(), 5);
    assert_eq!(l[2].folder, "retroarch/cores");
    assert_eq!(l[2].size, 12288);
    assert_eq!(l[2].data_blocks, 2);
    assert!(by_id(&l, "core-fceumm").is_some_and(|p| std::ptr::eq(p, &l[2])));
    assert!(by_id(&l, "core").is_none());
    let t = l[0].verity_target("/dev/loop3");
    assert_eq!((&t.kind[..], t.start, t.length), ("verity", 0, 16));
    let root = "a".repeat(64);
    assert_eq!(
        t.params,
        format!("1 /dev/loop3 /dev/loop3 4096 4096 2 2 sha256 {root} -")
    );
}

#[test]
fn program_list_refuses_what_is_not_as_it_has_to_be() {
    let root = "a".repeat(64);
    let short_root = "a".repeat(63) + " ";
    let cases = [
        (r#""format":1"#, r#""format":2"#),
        (r#""id":"ppsspp""#, r#""id":"../x""#),
        (r#""id":"ppsspp""#, r#""id":"retroarch""#), // twice
        (r#""kind":"program""#, r#""kind":"script""#),
        (r#""folder":"ppsspp""#, r#""folder":"../ppsspp""#),
        (r#""folder":"ppsspp""#, r#""folder":"a/b/c""#),
        ("ppsspp-111111111111.img", "ppsspp-11111111111.img"),
        ("ppsspp-111111111111.img", "other-111111111111.img"),
        (r#""size":12288"#, r#""size":8192"#), // no room for its hash tree
        (r#""data_blocks":2"#, r#""data_blocks":0"#),
        (&root, &short_root), // it goes to the kernel as one word
    ];
    for (from, to) in cases {
        let why = parse_list(changed(from, to).as_bytes()).expect_err(to);
        assert!(!why.is_empty(), "{to}");
    }
    assert!(parse_list(br#"{"format":1,"programs":[]}"#).is_err());
    assert!(parse_list(b"not json").is_err());
}

/// What a second list of the same id gives, the numbers that no file has, and what else a name could break out with.
#[test]
fn program_list_says_which_entry_is_wrong() {
    for (from, to, why) in [
        (
            r#""id":"retroarch""#,
            r#""id":"ppsspp""#,
            "a bad or second id: ppsspp",
        ),
        (r#""id":"ppsspp""#, r#""id":"""#, "a bad or second id: "),
        (r#""id":"ppsspp""#, r#""id":7"#, "a bad or second id: "),
        (
            r#""group":"ppsspp""#,
            r#""group":"PPSSPP""#,
            "ppsspp: its group",
        ),
        (
            r#""folder":"ppsspp""#,
            r#""folder":"ppsspp/""#,
            "ppsspp: its file",
        ),
        (
            r#""folder":"ppsspp""#,
            r#""folder":"/ppsspp""#,
            "ppsspp: its file",
        ),
        (
            r#""folder":"ppsspp""#,
            r#""folder":"a\u0000b""#,
            "ppsspp: its file",
        ),
        (r#""size":12288"#, r#""size":-1"#, "ppsspp: its size"),
        (r#""size":12288"#, r#""size":12288.5"#, "ppsspp: its size"),
        (
            r#""data_blocks":2"#,
            r#""data_blocks":9223372036854775807"#,
            "ppsspp: its size",
        ),
        (
            r#""data_blocks":2"#,
            r#""data_blocks":99999999999999999999"#,
            "ppsspp: its size",
        ),
    ] {
        assert_eq!(
            parse_list(changed(from, to).as_bytes()),
            Err(why.into()),
            "{to}"
        );
    }
    assert_eq!(
        parse_list(br#"{"format":1}"#),
        Err("it names no program".into())
    );
    assert_eq!(parse_list(b"[]"), Err("its format is not 1".into()));
    // The largest numbers a file could have
    let most = changed(r#""size":12288"#, r#""size":9223372036854775807"#);
    let most = most.replacen(r#""data_blocks":2"#, r#""data_blocks":2251799813685246"#, 1);
    let list = parse_list(most.as_bytes()).expect("a large one");
    assert_eq!(list[0].verity_target("x").length, 2_251_799_813_685_246 * 8);
}

#[test]
fn program_list_file_names() {
    assert!(is_file_of("ppsspp", b"ppsspp-0123456789ab.img"));
    assert!(!is_file_of("ppsspp", b"ppsspp-0123456789ab.img.part"));
    assert!(is_file_or_part_of(
        "ppsspp",
        b"ppsspp-0123456789ab.img.part"
    ));
    assert!(is_file_or_part_of("ppsspp", b"ppsspp-0123456789ab.img"));
    assert!(!is_file_or_part_of("ppsspp", b".part"));
    assert!(!is_file_of("ppsspp", b"ppsspp-0123456789AB.img"));
    assert!(!is_file_of("ppsspp", b"ppsspp2-0123456789ab.img"));
    assert!(!is_file_of("ppsspp", b"my notes.txt"));
    // An id that begins as another's does.
    assert!(!is_file_of(
        "retroarch",
        b"retroarch-shaders-0123456789ab.img"
    ));
}

// ---- What a command needs ----

#[test]
fn program_needs_one_program() {
    let l = list();
    let game = ["/usr/bin/PPSSPPSDL", "/storage/X/ROMs/psp/a.iso"];
    assert_eq!(needs(&l, &game, none), "ppsspp");
    assert_eq!(needs(&l, &["/usr/bin/PPSSPPSDL2"], all), "");
    assert_eq!(needs(&l, &[], all), "");
    // A program of the system's own gets nothing, the shared data neither.
    assert_eq!(needs(&l, &["/usr/bin/foot"], all), "");
}

#[test]
fn program_needs_a_core_in_any_word_and_the_data_that_is_there() {
    let l = list();
    let game = [
        "/usr/bin/retroarch",
        "-L",
        "/usr/lib/libretro/fceumm_libretro.so",
        "a.nes",
    ];
    assert_eq!(
        needs(&l, &game, all),
        "retroarch core-fceumm (retroarch-shaders)"
    );
    assert_eq!(needs(&l, &game[..3], none), "retroarch core-fceumm");
}

#[test]
fn program_needs_retroarch_alone_gets_all_cores_that_are_there() {
    let l = list();
    let there = |id: &str| id == "core-gambatte";
    assert_eq!(
        needs(&l, &["/usr/bin/retroarch", "--menu"], there),
        "retroarch (core-gambatte)"
    );
}

#[test]
fn program_needs_what_comes_with_it() {
    let without = r#""/usr/bin/PPSSPPSDL"],"with":["#;
    let text = changed(without, &format!(r#"{without}"retroarch-shaders""#));
    let l = parse_list(text.as_bytes()).expect("the list");
    assert_eq!(
        needs(&l, &["/usr/bin/PPSSPPSDL"], all),
        "ppsspp (retroarch-shaders)"
    );
    assert_eq!(needs(&l, &["/usr/bin/PPSSPPSDL"], none), "ppsspp");
    // The tool's: the shared data that nobody named stays out.
    assert_eq!(
        names_of(&with_its_own(&l, &l[0], all)),
        "ppsspp (retroarch-shaders)"
    );
    assert_eq!(names_of(&with_its_own(&l, &l[0], none)), "ppsspp");
    assert_eq!(names_of(&with_its_own(&l, &l[1], all)), "retroarch");
}

// ---- Why not ----

#[test]
fn program_trouble_each_why() {
    let l = list();
    let argv = words(&["/usr/bin/retroarch", "/usr/lib/libretro/fceumm_libretro.so"]);
    let needs = needed(&l, &argv, all);
    let mut look = Look {
        state: DriveState::Preparing,
        ..Look::default()
    };
    let says = |look: &Look| look.trouble_of(&needs).unwrap_or_default();
    assert_eq!(says(&look), "program:preparing:retroarch");
    look.state = DriveState::NoDrive;
    assert_eq!(says(&look), "program:nodrive:retroarch");
    look.state = DriveState::Ready;
    for id in ["retroarch", "core-fceumm"] {
        look.programs.insert(id.into(), FileState::Ok);
    }
    assert_eq!(look.trouble_of(&needs), None); // the shaders are missing: it runs without
    for (state, why) in [
        (FileState::Missing, "missing"),
        (FileState::Other, "other"),
        (FileState::Damaged, "damaged"),
    ] {
        look.programs.insert("core-fceumm".into(), state);
        assert_eq!(says(&look), format!("program:{why}:core-fceumm"));
        assert!(is_trouble(says(&look).as_bytes()));
    }
    look.state = DriveState::None;
    look.programs.clear();
    assert_eq!(says(&look), "program:missing:retroarch");
    assert_eq!(look.trouble_of(&[]), None);
    assert!(!is_trouble(b"app"));
    // The store takes 91 bytes.
    let longest = trouble("preparing", &"x".repeat(48));
    assert!("launch_failed:".len() + longest.len() <= MAX_VALUE_LENGTH.min(91));
}

#[test]
fn program_look_json() {
    let look = Look {
        state: DriveState::Ready,
        drive: b"/storage/1234-ABCD".to_vec(),
        programs: [("ppsspp", FileState::Ok), ("retroarch", FileState::Other)]
            .map(|(id, state)| (id.to_owned(), state))
            .into(),
    };
    let v = json::parse(&look.json(), Default::default()).expect("its JSON");
    assert_eq!(v["format"].as_int(), Some(1));
    assert_eq!(v["state"].as_bytes(), Some(&b"ready"[..]));
    assert_eq!(v["drive"].as_bytes(), Some(&b"/storage/1234-ABCD"[..]));
    assert_eq!(v["programs"]["ppsspp"].as_bytes(), Some(&b"ok"[..]));
    assert_eq!(v["programs"]["retroarch"].as_bytes(), Some(&b"other"[..]));
}

#[test]
fn program_drive_the_boot_cards_only() {
    let away = GamesDrive::Away;
    assert_eq!(GamesDrive::in_volumes(b""), away);
    let other = br#"{"volumes":[{"id":"A","state":"mounted","path":"/storage/A"}]}"#;
    assert_eq!(GamesDrive::in_volumes(other), away);
    let with = |state: &str| {
        let text = format!(
            r#"{{"volumes":[{{"id":"A","state":"mounted","path":"/storage/A","boot_disk":false}},
            {{"id":"B","state":"{state}","path":"/storage/B","boot_disk":true,"read_only":true}}]}}"#
        );
        GamesDrive::in_volumes(text.as_bytes())
    };
    let mounted = GamesDrive::Mounted {
        id: b"B".to_vec(),
        path: b"/storage/B".to_vec(),
        writable: false,
    };
    assert_eq!(with("mounted"), mounted);
    assert_eq!(with("checking"), GamesDrive::Checking);
    assert_eq!(with("ejected"), away);
}
