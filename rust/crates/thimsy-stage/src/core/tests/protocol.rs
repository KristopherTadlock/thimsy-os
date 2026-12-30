// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use thimsy_base::process::{SIGCONT, SIGKILL, SIGSTOP, SIGTERM};
use thimsy_base::sys::{EPERM, ESRCH};

use crate::core::ladder::Step;
use crate::core::protocol::{
    self, FromSession, Lease, PeerClass, Reasons, Screen, SignalRoute, Verb, signal_message,
    spawn_message, valid_ra_command,
};

fn verb(packet: &str) -> Verb {
    Verb::parse(packet.as_bytes())
}

/// Whether stage.sock refuses the packet.
fn refused(packet: &str) -> bool {
    matches!(verb(packet), Verb::Invalid(_))
}

fn channel(packet: &str) -> FromSession {
    FromSession::parse(packet.as_bytes())
}

/// Whether the launch channel refuses the packet.
fn channel_refuses(packet: &str) -> bool {
    matches!(channel(packet), FromSession::Invalid(_))
}

#[test]
fn every_stage_sock_verb_parses() {
    assert_eq!(verb("pause"), Verb::Pause(Reasons::MENU));
    assert_eq!(verb("pause menu"), Verb::Pause(Reasons::MENU));
    assert_eq!(verb("pause clock"), Verb::Pause(Reasons::CLOCK));
    assert!(matches!(verb("resume"), Verb::Resume(_)));
    assert_eq!(verb("resume clock"), Verb::Resume(Reasons::CLOCK));
    assert_eq!(verb("pause rescue"), Verb::Pause(Reasons::RESCUE));
    assert_eq!(verb("resume rescue"), Verb::Resume(Reasons::RESCUE));
    assert_eq!(verb("close"), Verb::Close);
    assert_eq!(verb("close now"), Verb::CloseNow);
    assert_eq!(verb("close keep"), Verb::CloseKeep);
    assert_eq!(channel("next"), FromSession::Verb(Verb::Next));
    assert!(refused("next"));
    assert_eq!(verb("heartbeat"), Verb::Heartbeat);
    assert_eq!(verb("heartbeat off"), Verb::HeartbeatOff);
    assert_eq!(verb("overlay-reset"), Verb::OverlayReset);
    assert_eq!(verb("card-free"), Verb::CardFree);
    assert!(refused("card-free now"));
    assert!(!matches!(channel("card-free"), FromSession::Verb(_)));
    assert_eq!(verb("rescue-active 1"), Verb::RescueActive(true));
    assert_eq!(verb("rescue-active 0\n"), Verb::RescueActive(false));
    assert!(refused("rescue-active yes"));
    assert_eq!(verb("status"), Verb::Status);
    assert_eq!(verb("ra SAVE_STATE"), Verb::Ra("SAVE_STATE".into()));
    assert_eq!(
        verb("path none static binary"),
        Verb::Path("none", "static binary".into())
    );
    assert_eq!(verb("path a"), Verb::Path("a", String::new()));
}

#[test]
fn game_pause_messages_are_verbs() {
    // nano/platform/linux/GamePause.cpp sends exactly these.
    for m in ["pause", "resume", "close now"] {
        assert!(!refused(m), "{m}");
    }
}

#[test]
fn trailing_newline_and_spaces_are_ignored() {
    assert_eq!(verb("close now\n"), Verb::CloseNow);
    assert_eq!(verb("  status \r\n"), Verb::Status);
}

#[test]
fn bad_verbs_are_refused_with_a_reason() {
    assert!(refused(""));
    assert!(refused("pause dinner"));
    assert!(refused("close later"));
    assert!(refused("path e"));
    assert!(refused("heartbeat on"));
    assert!(refused("ra quit")); // lower case is not a command
    assert!(refused("ra QUIT\nSAVE_STATE")); // no second command
    let Verb::Invalid(why) = verb("launch") else {
        panic!("launch is no verb");
    };
    assert!(!why.is_empty());
}

#[test]
fn freeze_and_thaw_come_only_from_the_channel() {
    assert!(refused("freeze sleep"));
    assert!(refused("thaw sleep"));
    assert_eq!(
        channel("freeze sleep"),
        FromSession::Verb(Verb::FreezeSleep)
    );
    assert_eq!(channel("thaw sleep"), FromSession::Verb(Verb::ThawSleep));
}

#[test]
fn ra_commands() {
    assert!(valid_ra_command(b"QUIT"));
    assert!(valid_ra_command(b"PAUSE_TOGGLE"));
    assert!(valid_ra_command(b"SET_SHADER /storage/x.glslp"));
    assert!(!valid_ra_command(b""));
    assert!(!valid_ra_command(b"Quit"));
    assert!(!valid_ra_command(&[b'A'; 97]));
}

#[test]
fn channel_messages_from_the_session() {
    assert_eq!(channel("spawned 1234"), FromSession::Spawned(1234));
    assert!(channel_refuses("spawned 0"));
    assert!(channel_refuses("spawned x"));
    assert_eq!(
        channel("spawn-failed no such definition"),
        FromSession::SpawnFailed("no such definition".into())
    );
    assert_eq!(
        channel("exited 1234 code 0"),
        FromSession::Exited(1234, false, 0)
    );
    assert_eq!(
        channel("exited 1234 signal 9"),
        FromSession::Exited(1234, true, 9)
    );
    assert!(channel_refuses("exited 1234 stopped 9"));
    assert_eq!(channel("close now"), FromSession::Verb(Verb::CloseNow));
    assert!(channel_refuses("pause")); // the session does not pause
}

#[test]
fn closed_message() {
    let closed = |step, saved| protocol::closed_message(step, saved).unwrap_or_default();
    assert_eq!(closed(Step::Graceful, false), "closed graceful");
    assert_eq!(closed(Step::Term, false), "closed term");
    assert_eq!(closed(Step::Killed, false), "closed killed");
    assert_eq!(closed(Step::Clean, false), "");
    assert_eq!(closed(Step::Idle, false), "");
    assert_eq!(closed(Step::Graceful, true), "closed graceful saved");
    assert_eq!(closed(Step::Term, true), "closed term saved");
    assert_eq!(closed(Step::Clean, true), "");
}

/// Only the session knows that the machine goes off: the overlay and padd cannot ask for a state.
#[test]
fn close_save_comes_only_from_the_channel() {
    assert_eq!(channel("close save"), FromSession::Verb(Verb::CloseSave));
    assert!(refused("close save"));
    assert!(channel_refuses("close saved"));
}

#[test]
fn spawn_message_names_its_fds() {
    assert_eq!(spawn_message(true, true, true), "spawn stdin stdout stderr");
    assert_eq!(spawn_message(false, false, true), "spawn stderr");
}

#[test]
fn reasons_text() {
    let (menu, clock, sleep) = (Reasons::MENU, Reasons::CLOCK, Reasons::SLEEP);
    assert_eq!(Reasons::NONE.to_string(), "none");
    assert_eq!(menu.to_string(), "menu");
    assert_eq!(menu.with(clock).with(sleep).to_string(), "menu,clock,sleep");
    assert_eq!(menu.with(Reasons::RESCUE).to_string(), "menu,rescue");
}

/// Keep Running (parity item 19): park and lease from stage.sock, unpark from the session only.
#[test]
fn park_lease_and_unpark() {
    let unpark = |output: &str, rotation| {
        let output = output.into();
        FromSession::Verb(Verb::Unpark(Some(Screen { output, rotation })))
    };
    assert_eq!(verb("park"), Verb::Park);
    assert_eq!(verb("park\n"), Verb::Park);
    assert!(matches!(verb("lease"), Verb::Lease(_)));
    assert!(refused("park now"));
    assert!(refused("lease 9"));
    assert!(refused("unpark")); // the session's only
    assert_eq!(channel("unpark"), FromSession::Verb(Verb::Unpark(None))); // the screen the game was on
    assert!(channel_refuses("park")); // only the overlay parks
    assert!(channel_refuses("unpark x"));
    assert_eq!(channel("unpark HDMI-A-1 0"), unpark("HDMI-A-1", 0));
    assert_eq!(channel("unpark - 270"), unpark("", 270)); // the built-in screen
    assert!(channel_refuses("unpark - 45"));
    assert!(channel_refuses("unpark ../x 0")); // never a path
    assert_eq!(verb("lease"), Verb::Lease(Lease::Ask));
    assert_eq!(verb("lease shown"), Verb::Lease(Lease::Shown));
    assert_eq!(verb("lease refused\n"), Verb::Lease(Lease::Refused));
    assert!(refused("lease x"));
    assert!(channel_refuses("lease shown"));
    assert_eq!(Verb::Park.name(), "park");
    assert_eq!(Verb::Lease(Lease::Ask).name(), "lease");
    assert_eq!(Verb::Unpark(None).name(), "unpark");
    assert_eq!(Reasons::PARK.with(Reasons::SLEEP).to_string(), "sleep,park");
}

/// ROOT-ORDERS-1: the game is another user than the stage, so its signals go through the session.
#[test]
fn a_games_signal_goes_through_the_session_when_the_stage_may_not_send_it() {
    for signal in [SIGTERM, SIGCONT, SIGKILL] {
        assert_eq!(SignalRoute::after(0, signal, true), SignalRoute::Done); // the stage's own kill worked
        assert_eq!(SignalRoute::after(ESRCH, signal, true), SignalRoute::Done); // the game has gone
        assert!(matches!(
            SignalRoute::after(EPERM, signal, true),
            SignalRoute::AskSession(_)
        ));
    }
    // The session is gone too: a close still ends the game, a thaw's SIGCONT has nothing to undo.
    assert_eq!(
        SignalRoute::after(EPERM, SIGTERM, false),
        SignalRoute::KillCgroup
    );
    assert_eq!(
        SignalRoute::after(EPERM, SIGKILL, false),
        SignalRoute::KillCgroup
    );
    assert_eq!(
        SignalRoute::after(EPERM, SIGCONT, false),
        SignalRoute::GiveUp
    );
    assert_eq!(
        SignalRoute::after(EPERM, SIGSTOP, true),
        SignalRoute::GiveUp
    ); // no message for it
}

#[test]
fn signal_messages() {
    assert_eq!(signal_message(SIGTERM), Some("signal term"));
    assert_eq!(signal_message(SIGCONT), Some("signal cont"));
    assert_eq!(signal_message(SIGKILL), Some("signal kill"));
    assert_eq!(signal_message(SIGSTOP), None);
    assert_eq!(signal_message(0), None);
}

#[test]
fn who_is_on_stage_sock() {
    assert_eq!(PeerClass::of(1000, 1000), PeerClass::Trusted);
    assert_eq!(PeerClass::of(0, 1000), PeerClass::Trusted);
    assert_eq!(PeerClass::of(1001, 1000), PeerClass::Launch); // a game
    assert_eq!(PeerClass::of(1002, 1000), PeerClass::Launch); // an app
    assert_eq!(PeerClass::of(1003, 1000), PeerClass::Refused);
    assert_eq!(PeerClass::of(65534, 1000), PeerClass::Refused);
}

#[test]
fn a_launched_program_may_only_ask_for_its_lease() {
    // Its lease, and whether its picture is on the screen that lease is of.
    for packet in ["lease", "lease shown", "lease refused"] {
        assert!(matches!(verb(packet), Verb::Lease(_)), "{packet}");
        assert!(PeerClass::Launch.may_send(&verb(packet)), "{packet}");
    }
    for packet in [
        "lease shown now",
        "close",
        "close now",
        "close keep",
        "pause",
        "resume",
        "ra QUIT",
        "heartbeat",
        "heartbeat off",
        "overlay-reset",
        "rescue-active 1",
        "path a",
        "status",
        "park",
        "x",
    ] {
        assert!(!PeerClass::Launch.may_send(&verb(packet)), "{packet}");
    }
}
