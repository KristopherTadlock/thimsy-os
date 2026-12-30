// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Bluetooth media buttons: a remote's buttons become Nano's commands, and Nano's player keys become the MPRIS player
//! BlueZ shows on the remote.

use std::cell::RefCell;
use std::fs::{self, Permissions};
use std::io::Write;
use std::ops::{Deref, DerefMut};
use std::os::unix::fs::{PermissionsExt, chown, lchown, symlink};
use std::path::{Path, PathBuf};
use std::process::Command;
use std::rc::Rc;

use super::FakeWorld;
use crate::core::Ms;
use crate::core::media::*;

#[derive(Default)]
struct FakeBus {
    told: RefCell<Vec<(Player, Change)>>,
}

impl MediaBus for FakeBus {
    fn player_changed(&self, player: &Player, what: Change) {
        self.told.borrow_mut().push((player.clone(), what));
    }
}

struct Rig {
    world: Rc<FakeWorld>,
    bus: Rc<FakeBus>,
    file: Rc<RefCell<Option<String>>>,
    reads: Rc<RefCell<Vec<String>>>,
    media: Media,
}

impl Deref for Rig {
    type Target = Media;
    fn deref(&self) -> &Media {
        &self.media
    }
}

impl DerefMut for Rig {
    fn deref_mut(&mut self) -> &mut Media {
        &mut self.media
    }
}

impl Rig {
    fn new() -> Self {
        let world = Rc::new(FakeWorld::default());
        world.now.set(1000);
        let bus = Rc::new(FakeBus::default());
        let file: Rc<RefCell<Option<String>>> = Rc::default();
        let reads: Rc<RefCell<Vec<String>>> = Rc::default();
        let (text, log) = (file.clone(), reads.clone());
        let read = move |path: &str| {
            log.borrow_mut().push(path.into());
            text.borrow().clone().map(String::into_bytes)
        };
        let media = Media::new(world.clone(), bus.clone(), Box::new(read));
        Self {
            world,
            bus,
            file,
            reads,
            media,
        }
    }

    /// Nano changes some of its keys.
    fn nano(&mut self, keys: &[(&str, &str)]) {
        for (key, value) in keys {
            self.world.put(key, value);
        }
        self.keys_changed();
    }

    /// Nano starts a track: the file first, then the keys (the generation last), as Nano does.
    fn play(&mut self, generation: &str, title: &str) {
        self.play_this(generation, title, "200", "music");
    }

    fn play_this(&mut self, generation: &str, title: &str, dur: &str, kind: &str) {
        *self.file.borrow_mut() = Some(format!(
            r#"{{"title":"{title}","artist":"Band","album":"LP","kind":"{kind}","dur":{dur}}}"#
        ));
        self.nano(&[
            (keys::STATE, "playing"),
            (keys::KIND, kind),
            (keys::POS, "0"),
            (keys::DUR, dur),
            (keys::META, generation),
        ]);
    }

    fn told(&self) -> usize {
        self.bus.told.borrow().len()
    }

    /// What the bus was told last.
    fn last(&self) -> (Player, Change) {
        self.bus.told.borrow().last().unwrap().clone()
    }

    fn reads(&self) -> usize {
        self.reads.borrow().len()
    }

    fn pass(&self, time: Ms) {
        self.world.pass(time);
    }
}

fn change(status: bool, metadata: bool, position: bool) -> Change {
    Change {
        status,
        metadata,
        position,
    }
}

const NOTHING_LOADED: [(&str, &str); 2] = [(keys::KIND, "none"), (keys::STATE, "stopped")];

#[test]
fn methods_map_to_nanos_commands() {
    for (method, command) in [
        ("Play", Some("play")),
        ("Pause", Some("pause")),
        ("PlayPause", Some("playpause")),
        ("Stop", Some("stop")),
        ("Next", Some("next")),
        ("Previous", Some("prev")),
        ("Seek", None),
        ("SetPosition", None),
        ("OpenUri", None),
        ("play", None),
    ] {
        assert_eq!(nano_command(method), command, "{method}");
    }
}

#[test]
fn status_and_seconds() {
    assert_eq!(mpris_status(b"playing"), "Playing");
    assert_eq!(mpris_status(b"paused"), "Paused");
    assert_eq!(mpris_status(b"stopped"), "Stopped");
    assert_eq!(mpris_status(b""), "Stopped");
    assert_eq!(microseconds(b"12"), 12_000_000);
    assert_eq!(microseconds(b"0"), 0);
    assert_eq!(microseconds(b""), 0);
    assert_eq!(microseconds(b"-3"), 0);
    assert_eq!(microseconds(b"1.5"), 0);
    assert_eq!(microseconds(b"9999999999"), 0);
}

#[test]
fn meta_file_as_nano_writes_it() {
    let text = br#"{"title":"A \"B\" \\ C","artist":"X","album":"Y","kind":"music","dur":61}"#;
    let tags = Tags {
        title: r#"A "B" \ C"#.into(),
        artist: "X".into(),
        album: "Y".into(),
    };
    assert_eq!(parse_meta(text), Some(tags));
    assert_eq!(parse_meta(b""), None);
    assert_eq!(parse_meta(b"[1]"), None);
    assert_eq!(parse_meta(br#"{"title":"#), None);
}

#[test]
fn nothing_loaded_forwards_nothing() {
    let mut r = Rig::new();
    r.keys_changed();
    assert_eq!(r.told(), 0); // Stopped, as it started
    assert!(r.method("Play"));
    assert!(r.world.writes.borrow().is_empty());
    r.nano(&[(keys::KIND, "none"), (keys::STATE, "playing")]); // a stale state with nothing loaded
    assert!(!r.state().active);
    assert_eq!(r.state().status, "Stopped");
    assert_eq!(r.told(), 0);
    assert!(!r.method("Seek"));
}

#[test]
fn buttons_reach_nano_while_loaded() {
    let mut r = Rig::new();
    r.play("1", "Song");
    for method in ["Play", "Pause", "PlayPause", "Stop", "Next", "Previous"] {
        assert!(r.method(method));
    }
    assert!(!r.method("Seek"));
    let commands = ["play", "pause", "playpause", "stop", "next", "prev"];
    assert_eq!(
        *r.world.writes.borrow(),
        commands.map(|c| format!("sys.gammaos.nano.media={c}"))
    );
}

#[test]
fn a_track_shows_on_the_remote() {
    let mut r = Rig::new();
    r.play("1", "Song");
    assert_eq!(r.told(), 1);
    let song = Player {
        active: true,
        status: "Playing",
        tags: Tags {
            title: "Song".into(),
            artist: "Band".into(),
            album: "LP".into(),
        },
        length: 200_000_000,
        position: 0,
    };
    assert_eq!(r.last(), (song, change(true, true, true)));
    assert_eq!(*r.reads.borrow(), ["/data/system/nano_media_meta.json"]);

    // The next track: a new generation, the file read again.
    r.pass(5000);
    r.play_this("2", "Other", "90", "music");
    assert_eq!(r.told(), 2);
    let (player, what) = r.last();
    assert_eq!(what, change(false, true, true));
    assert_eq!(player.tags.title, "Other");
    assert_eq!(player.length, 90_000_000);
    assert_eq!(r.reads(), 2);
}

#[test]
fn the_file_is_read_only_for_a_new_generation() {
    let mut r = Rig::new();
    r.play("1", "Song");
    r.nano(&[(keys::STATE, "paused")]);
    assert_eq!(r.reads(), 1);
    assert_eq!(r.told(), 2);
    let (player, what) = r.last();
    assert_eq!(what, change(true, false, true));
    assert_eq!(player.status, "Paused");
    assert_eq!(player.tags.title, "Song");
}

#[test]
fn position_only_on_a_seek() {
    let mut r = Rig::new();
    r.play("1", "Song");
    // Nano's once-a-second .pos keeps pace with BlueZ's own count: nothing is sent.
    for second in 1..=10 {
        r.pass(1000);
        r.nano(&[(keys::POS, &second.to_string())]);
    }
    assert_eq!(r.told(), 1);
    // A seek forward to 60 s: sent.
    r.pass(1000);
    r.nano(&[(keys::POS, "60")]);
    assert_eq!(r.told(), 2);
    assert_eq!(r.last().1, change(false, false, true));
    assert_eq!(r.last().0.position, 60_000_000);
    // Paused, the count stops: a pause sends the position, and .pos standing still sends nothing.
    r.pass(1000);
    r.nano(&[(keys::STATE, "paused"), (keys::POS, "61")]);
    assert_eq!(r.told(), 3);
    assert_eq!(r.last().0.position, 61_000_000);
    r.pass(30_000);
    r.keys_changed();
    assert_eq!(r.told(), 3);
    // A seek back while paused: sent.
    r.nano(&[(keys::POS, "5")]);
    assert_eq!(r.told(), 4);
    assert_eq!(r.last().0.position, 5_000_000);
}

#[test]
fn unloading_clears_the_player() {
    let mut r = Rig::new();
    r.play("1", "Song");
    r.nano(&NOTHING_LOADED);
    assert_eq!(r.told(), 2);
    let (player, _) = r.last();
    assert!(!player.active);
    assert_eq!(player.status, "Stopped");
    assert_eq!(player.tags, Tags::default());
    assert_eq!(player.length, 0);
    assert!(r.method("Play"));
    assert!(r.world.writes.borrow().is_empty());
    // Loaded again under the generation read before: the file is read again. (This expected no read, on the ground that
    // Nano bumps the number on every title or kind change. It does, but only within one Nano process: see
    // the_first_track_after_a_game_shows_its_title.) Not at once: the number has not moved yet, so the title may still be
    // on its way.
    r.nano(&[(keys::KIND, "radio"), (keys::STATE, "playing")]);
    assert_eq!(r.last().0.status, "Playing");
    assert_eq!(r.reads(), 1);
    r.pass(TITLE_WAIT);
    r.tick();
    assert_eq!(r.reads(), 2);
    assert_eq!(r.last().0.tags.title, "Song");
    assert_eq!(r.next_deadline(), None);
}

/// Review round 2 (B1): Nano's generation counts from 1 again in every Nano process, and Nano exits at each game launch.
/// The bridge kept the last number it read while nothing was loaded, so the first track after a game, carrying a number
/// seen before, showed no title until the next change.
#[test]
fn the_first_track_after_a_game_shows_its_title() {
    let mut r = Rig::new();
    // The first Nano: its start publishes "nothing loaded" as generation 1, a track is generation 2.
    r.world.put(keys::META, "1");
    r.nano(&NOTHING_LOADED);
    r.play("2", "Before");
    assert_eq!(r.state().tags.title, "Before");
    // A game: that Nano exits; the next one starts with nothing loaded, generation 1 again.
    r.pass(600_000);
    r.world.put(keys::POS, "0");
    r.world.put(keys::META, "1");
    r.nano(&NOTHING_LOADED);
    assert_eq!(r.state().tags.title, "");
    // Its first track is generation 2 again.
    r.pass(5000);
    r.play("2", "After");
    assert_eq!(r.state().tags.title, "After");
    assert!(r.last().1.metadata);
    assert_eq!(r.last().0.tags.title, "After");
}

/// Review round 2 (B2): what BlueZ asks for itself (the registration's properties, Get, GetAll) got the position last
/// sent; after a late registration the remote stayed behind by the delay.
#[test]
fn the_position_now_for_what_bluez_asks_itself() {
    let mut r = Rig::new();
    r.play("1", "Song"); // 200 s long, sent at position 0
    for second in 1..=60 {
        r.pass(1000);
        r.nano(&[(keys::POS, &second.to_string())]);
    }
    assert_eq!(r.told(), 1); // nothing sent meanwhile
    assert_eq!(r.state().position, 0); // as last sent
    assert_eq!(r.state_now().position, 60_000_000);
    assert_eq!(r.state_now().tags.title, "Song");
    // Half a second on, between two of Nano's updates.
    r.pass(500);
    assert_eq!(r.state_now().position, 60_500_000);
    // Paused, it stands: the pause sent 61 s.
    r.pass(500);
    r.nano(&[(keys::STATE, "paused"), (keys::POS, "61")]);
    r.pass(30_000);
    assert_eq!(r.state_now().position, 61_000_000);
    // Never past the track's length (Nano's keys not read yet at the track's end).
    r.nano(&[(keys::STATE, "playing")]);
    r.pass(500_000);
    assert_eq!(r.state_now().position, 200_000_000);
    // Nothing loaded: 0, as state() has it.
    let idle = Rig::new();
    idle.pass(5000);
    assert_eq!(idle.state_now().position, 0);
    assert_eq!(idle.state_now().status, "Stopped");
}

const SONG: &str = r#"{"title":"Song"}"#;

/// A folder of the test's own in /tmp (root's and sticky), 0700, gone at the end.
struct Folder(PathBuf);

impl Folder {
    fn new(name: &str) -> Self {
        let path = PathBuf::from(format!("/tmp/btagent-{name}-{}", std::process::id()));
        fs::create_dir(&path).unwrap();
        fs::set_permissions(&path, Permissions::from_mode(0o700)).unwrap();
        Self(path)
    }

    fn at(&self, name: &str) -> PathBuf {
        self.0.join(name)
    }

    fn make(&self, name: &str, mode: u32) -> PathBuf {
        let path = self.at(name);
        fs::create_dir(&path).unwrap();
        fs::set_permissions(&path, Permissions::from_mode(mode)).unwrap();
        path
    }

    fn read(&self, name: &str) -> String {
        read(&self.at(name))
    }
}

impl Drop for Folder {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

/// "" when the reader refuses the path.
fn read(path: &Path) -> String {
    let text = read_meta_file(path.as_os_str().as_encoded_bytes());
    String::from_utf8(text.unwrap_or_default()).unwrap()
}

/// Review round 2 (P7): the agent is root and the file's folder is user nano's. The reader was a blocking stream: a FIFO at
/// the name stopped the agent's one thread for good, and a link there made root read another file.
#[test]
fn the_meta_file_reader_trusts_nothing_at_the_name() {
    let dir = Folder::new("media");
    let file = dir.at("meta.json");
    fs::write(&file, SONG).unwrap();
    assert_eq!(read(&file), SONG);
    assert_eq!(dir.read("none.json"), "");
    // A link at the name is not followed, even to a file that could be read.
    symlink(&file, dir.at("link.json")).unwrap();
    assert_eq!(dir.read("link.json"), "");
    // A FIFO with no writer: the old reader's open never came back. This one returns at once.
    let fifo = dir.at("fifo.json");
    assert!(
        Command::new("mkfifo")
            .arg(&fifo)
            .status()
            .unwrap()
            .success()
    );
    assert_eq!(read(&fifo), "");
    // A FIFO with a writer and data waiting is refused all the same.
    let mut both_ends = fs::File::options()
        .read(true)
        .write(true)
        .open(&fifo)
        .unwrap();
    both_ends.write_all(SONG.as_bytes()).unwrap();
    assert_eq!(read(&fifo), "");
    dir.make("dir.json", 0o755);
    assert_eq!(dir.read("dir.json"), "");
    // At most META_MOST of a large file.
    let most = usize::try_from(META_MOST).unwrap();
    fs::write(dir.at("big.json"), "x".repeat(most + 4096)).unwrap();
    assert_eq!(dir.read("big.json").len(), most);
}

/// Review round 2, what CU-REVIEW-32 left (CU-REVIEW-47): only the name itself was protected, and /data/system is nano's
/// folder, so nano could put a link in place of a folder on the way and take root's read to a file of that name anywhere.
/// A link on the way is followed only when no other user can have made it or can swap it, as /data (root's link in "/").
#[test]
fn the_meta_file_reader_follows_no_link_another_user_can_make() {
    let dir = Folder::new("path");
    dir.make("real", 0o755);
    let system = dir.make("real/system", 0o755);
    fs::write(system.join("meta.json"), SONG).unwrap();
    let secret = dir.make("secret", 0o700);
    fs::write(secret.join("meta.json"), r#"{"title":"root's file"}"#).unwrap();
    // The reader's own links in its own folder, as /data is root's in "/": followed, absolute or not.
    symlink(dir.at("real"), dir.at("data")).unwrap();
    symlink("real", dir.at("rel")).unwrap();
    assert_eq!(dir.read("real/system/meta.json"), SONG);
    assert_eq!(dir.read("data/system/meta.json"), SONG);
    assert_eq!(dir.read("rel/system/meta.json"), SONG);
    let doubled = format!("{}//data/./system/meta.json", dir.0.display());
    assert_eq!(read(Path::new(&doubled)), SONG);
    // A folder anyone can write to and that is not sticky: whoever put a link there may have made it.
    let open = dir.make("open", 0o777);
    symlink(&secret, open.join("system")).unwrap();
    assert_eq!(dir.read("open/system/meta.json"), "");
    // Reached through a trusted link, the untrusted one is still refused.
    symlink(&open, dir.at("via")).unwrap();
    assert_eq!(dir.read("via/system/meta.json"), "");
    // A sticky folder: only the link's owner (here the reader) or the folder's can swap it.
    let sticky = dir.make("sticky", 0o1777);
    symlink(&system, sticky.join("system")).unwrap();
    assert_eq!(dir.read("sticky/system/meta.json"), SONG);
    // A file where a folder should be, a loop of links, "..": nothing is read.
    assert_eq!(dir.read("real/system/meta.json/x"), "");
    symlink("loop", dir.at("loop")).unwrap();
    assert_eq!(dir.read("loop/meta.json"), "");
    assert_eq!(dir.read("real/../real/system/meta.json"), "");
    assert_eq!(read(Path::new("")), "");
}

/// The case the walk is there for: the agent is root, and user nano owns the folder or the link. Only root can set that
/// up, so GitHub runs this test a second time as root (host-tests.yml).
#[test]
fn root_follows_no_link_of_another_user() {
    if thimsy_base::sys::effective_ids().0 != 0 {
        return println!("needs root");
    }
    let dir = Folder::new("root");
    let real = dir.make("real", 0o755);
    fs::write(real.join("meta.json"), SONG).unwrap();
    let folder = dir.make("data", 0o755);
    let link = folder.join("system");
    symlink(&real, &link).unwrap();
    assert_eq!(dir.read("data/system/meta.json"), SONG); // all root's
    // Another user's link, even in a sticky folder of root's.
    fs::set_permissions(&folder, Permissions::from_mode(0o1777)).unwrap();
    lchown(&link, Some(1000), Some(1000)).unwrap();
    assert_eq!(dir.read("data/system/meta.json"), "");
    // Root's link in a folder another user owns.
    lchown(&link, Some(0), Some(0)).unwrap();
    fs::set_permissions(&folder, Permissions::from_mode(0o755)).unwrap();
    chown(&folder, Some(1000), Some(1000)).unwrap();
    assert_eq!(dir.read("data/system/meta.json"), "");
    // The other user's own folder and file, with no link on the way: read.
    fs::remove_file(&link).unwrap();
    let file = folder.join("meta.json");
    fs::write(&file, SONG).unwrap();
    chown(&file, Some(1000), Some(1000)).unwrap();
    assert_eq!(read(&file), SONG);
}

/// Review of #72: a new generation whose file cannot be read kept the last track's title, artist and album on the remote
/// for the new track.
#[test]
fn a_track_whose_file_cannot_be_read_does_not_show_the_last_tracks() {
    let mut r = Rig::new();
    r.play("1", "Song");
    r.pass(5000);
    *r.file.borrow_mut() = Some(r#"{"title":"#.into()); // cut short
    r.nano(&[(keys::DUR, "90"), (keys::META, "2")]);
    assert_eq!(r.told(), 2);
    let (player, what) = r.last();
    assert!(what.metadata);
    assert_eq!(player.status, "Playing");
    assert_eq!(player.tags, Tags::default());
    assert_eq!(player.length, 90_000_000);
    assert_eq!(r.world.logs.borrow().len(), 1);
    // The same for a file that is gone, and the next track that can be read shows again.
    r.play("3", "Third");
    *r.file.borrow_mut() = None;
    r.nano(&[(keys::META, "4")]);
    assert_eq!(r.state().tags, Tags::default());
    r.play("5", "Fifth");
    assert_eq!(r.state().tags.title, "Fifth");
    assert_eq!(r.state().tags.artist, "Band");
}

#[test]
fn a_missing_file_keeps_the_status() {
    let mut r = Rig::new();
    r.nano(&[
        (keys::KIND, "video"),
        (keys::STATE, "playing"),
        (keys::META, "7"),
    ]);
    assert_eq!(r.told(), 1);
    assert_eq!(r.last().0.status, "Playing");
    assert_eq!(r.last().0.tags.title, "");
    assert_eq!(r.world.logs.borrow().len(), 1);
    assert!(r.world.logs.borrow()[0].contains("nano_media_meta.json"));
}

/// Nano writes a new track's .pos and .dur in one frame and its title from another thread, a moment later. The old title
/// went out with the new length and then the new title: two "track changed", and a remote still busy with the first is not
/// told of the second (it kept the old title all song long).
#[test]
fn a_new_tracks_length_waits_for_its_title() {
    let mut r = Rig::new();
    r.play("1", "Song");
    r.pass(5000);
    r.nano(&[(keys::POS, "0"), (keys::DUR, "90")]);
    assert_eq!(r.told(), 2);
    assert_eq!(r.last().1, change(false, false, true)); // back at the start
    assert_eq!(r.last().0.length, 200_000_000);
    assert_eq!(r.next_deadline(), Some(r.world.now.get() + TITLE_WAIT));
    r.pass(40);
    r.play_this("2", "Other", "90", "music");
    assert_eq!(r.told(), 3);
    let (player, what) = r.last();
    assert!(what.metadata);
    assert_eq!(player.tags.title, "Other");
    assert_eq!(player.length, 90_000_000);
    assert_eq!(r.next_deadline(), None);
}

/// The first track: Nano says "playing, music" before its title is written. The number still is the one of "nothing
/// loaded", whose file has no title.
#[test]
fn the_first_track_is_told_once_with_its_title() {
    let mut r = Rig::new();
    r.world.put(keys::META, "1");
    r.nano(&NOTHING_LOADED);
    r.nano(&[(keys::KIND, "music"), (keys::STATE, "playing")]);
    r.pass(40);
    r.nano(&[(keys::DUR, "200")]); // the song is open
    assert_eq!(r.told(), 1);
    assert_eq!(r.last().1, change(true, false, true));
    assert_eq!(r.reads(), 0);
    r.pass(40);
    r.play("2", "Song");
    assert_eq!(r.told(), 2);
    let (player, what) = r.last();
    assert_eq!(what, change(false, true, true));
    assert_eq!(player.tags.title, "Song");
    assert_eq!(player.length, 200_000_000);
}

/// A length found late, or the next track with the same tags: no new number comes, and the length is told after the wait.
#[test]
fn a_length_that_comes_alone_is_still_told() {
    let mut r = Rig::new();
    r.play_this("1", "Film", "0", "stream");
    r.pass(500);
    r.nano(&[(keys::DUR, "5400")]);
    assert_eq!(r.told(), 1);
    r.pass(TITLE_WAIT - 1);
    r.tick();
    assert_eq!(r.told(), 1);
    r.pass(1);
    r.tick();
    assert_eq!(r.told(), 2);
    let (player, what) = r.last();
    assert!(what.metadata);
    assert_eq!(player.tags.title, "Film");
    assert_eq!(player.length, 5_400_000_000);
    assert_eq!(r.reads(), 1);
    assert_eq!(r.next_deadline(), None);
}

/// The names as nano/NanoMenuMedia.cpp writes them: the agent has its own copy (nothing of Nano is linked), and one that
/// differs, or that is not watched, leaves the remote empty.
#[test]
fn the_keys_nano_writes_are_watched() {
    let names = ["state", "kind", "pos", "dur", "meta"];
    assert_eq!(
        WATCHED.map(String::from),
        names.map(|name| format!("sys.gammaos.nano.media.{name}"))
    );
}
