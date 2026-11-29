use crate::events::{Event, MemorySink, Reporter};
use std::sync::Arc;

#[test]
fn progress_is_rate_limited_but_final_progress_always_arrives() {
    let sink = Arc::new(MemorySink::default());
    let rep = Reporter::new(sink.clone());
    rep.stage("fetch", "Downloading");
    for i in 0..10_000u64 {
        rep.progress("file", i, 10_000);
    }
    rep.progress("file", 10_000, 10_000);
    let ev = sink.0.lock().unwrap();
    let progress: Vec<_> = ev
        .iter()
        .filter(|e| matches!(e, Event::Progress { .. }))
        .collect();
    assert!(progress.len() < 20, "{} progress events", progress.len());
    assert!(
        matches!(progress.last().unwrap(), Event::Progress { done: 10_000, total: 10_000, stage, .. } if stage == "fetch")
    );
}

#[test]
fn each_new_label_shows_at_once() {
    let sink = Arc::new(MemorySink::default());
    let rep = Reporter::new(sink.clone());
    rep.stage("flash", "Installing Thimsy");
    rep.progress_for("Backing up {partition}", "prodnv", 1, 100);
    rep.progress_for("Backing up {partition}", "prodnv", 2, 100);
    rep.progress_for("Reading {partition}", "boot_a", 3, 100);
    rep.progress_for("Reading {partition}", "boot_a", 4, 100);
    let ev = sink.0.lock().unwrap();
    let labels: Vec<&str> = ev
        .iter()
        .filter_map(|e| match e {
            Event::Progress { label, .. } => Some(label.as_str()),
            _ => None,
        })
        .collect();
    assert_eq!(labels, ["Backing up prodnv", "Reading boot_a"]);
}

#[test]
fn events_serialize_to_the_protocol_shape() {
    let e = Event::Error {
        code: "hash_mismatch".into(),
        message: "m".into(),
        hint: None,
        drive_after: None,
    };
    assert_eq!(
        serde_json::to_string(&e).unwrap(),
        r#"{"type":"error","code":"hash_mismatch","message":"m","hint":null}"#
    );
    let e = Event::Prompt {
        id: "x".into(),
        title: "t".into(),
        body: "b".into(),
        image: None,
    };
    assert!(serde_json::to_string(&e)
        .unwrap()
        .starts_with(r#"{"type":"prompt","id":"x""#));
}

#[test]
fn errors_carry_code_hint_and_full_chain() {
    let sink = Arc::new(MemorySink::default());
    let rep = Reporter::new(sink.clone());
    let err: anyhow::Error = crate::EngineError::new(crate::Code::DeviceNotFound, "no device")
        .hint("plug it in")
        .into();
    let err = err.context("flashing");
    rep.error(&err);
    let ev = sink.0.lock().unwrap();
    match &ev[0] {
        Event::Error {
            code,
            message,
            hint,
            ..
        } => {
            assert_eq!(code, "device_not_found");
            assert_eq!(message, "flashing: no device");
            assert_eq!(hint.as_deref(), Some("plug it in"));
        }
        e => panic!("{e:?}"),
    }
    // Plain errors map to internal.
    assert_eq!(
        crate::error::code_of(&anyhow::anyhow!("x")).0,
        crate::Code::Internal
    );
}

#[test]
fn card_write_codes_serialize_as_their_protocol_names() {
    use crate::Code;
    for (code, name) in [
        (Code::DriveChanged, "drive_changed"),
        (Code::DriveProtected, "drive_protected"),
        (Code::DriveTooSmall, "drive_too_small"),
        (Code::DriveBusy, "drive_busy"),
        (Code::DriveFakeCapacity, "drive_fake_capacity"),
        (Code::ElevationDeclined, "elevation_declined"),
        (Code::WriteFailed, "write_failed"),
        (Code::VerifyFailed, "verify_failed"),
    ] {
        assert_eq!(code.as_str(), name);
        assert_eq!(serde_json::to_value(code).unwrap(), name);
    }
}

#[test]
fn errors_carry_drive_after_only_when_set() {
    let sink = Arc::new(MemorySink::default());
    let rep = Reporter::new(sink.clone());
    let mut e = crate::EngineError::new(crate::Code::VerifyFailed, "bad read");
    e.drive_after = Some(serde_json::json!({"path": "/dev/sdb", "fingerprint": "f"}));
    let err: anyhow::Error = e.into();
    rep.error(&err.context("writing the card"));
    rep.error(&anyhow::anyhow!("plain"));
    let ev = sink.0.lock().unwrap();
    let with = serde_json::to_value(&ev[0]).unwrap();
    assert_eq!(with["drive_after"]["fingerprint"], "f");
    let without = serde_json::to_string(&ev[1]).unwrap();
    assert!(!without.contains("drive_after"), "{without}");
}
