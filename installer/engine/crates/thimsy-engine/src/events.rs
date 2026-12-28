//! Progress and status events, written as JSON Lines for the app or as text
//! for a terminal.

use serde::Serialize;
use std::io::{IsTerminal, Write};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

/// Set once the app that runs the engine is gone: writing an event to it
/// failed, or (Unix) the engine was handed to another parent.
static PARENT_GONE: AtomicBool = AtomicBool::new(false);

/// Whether the app that started the engine has gone away.
pub fn parent_gone() -> bool {
    PARENT_GONE.load(Ordering::SeqCst)
}

/// Records that the app is gone (see [`parent_gone`]).
pub fn set_parent_gone() {
    PARENT_GONE.store(true, Ordering::SeqCst);
}

/// For a command with nothing to say for a long time: writes an empty line,
/// so that a closed pipe is noticed (see [`parent_gone`]). On Windows
/// nothing else tells that the app is gone. The app skips empty lines; a
/// terminal gets none.
pub fn check_app() {
    let mut out = std::io::stdout().lock();
    if !out.is_terminal() && writeln!(out).and_then(|_| out.flush()).is_err() {
        set_parent_gone();
    }
}

#[derive(Debug, Clone, Serialize, PartialEq)]
#[serde(tag = "type", rename_all = "snake_case")]
pub enum Event {
    Stage {
        stage: String,
        title: String,
    },
    Progress {
        stage: String,
        label: String,
        done: u64,
        total: u64,
    },
    Log {
        level: String,
        message: String,
    },
    Prompt {
        id: String,
        title: String,
        body: String,
        image: Option<String>,
    },
    Error {
        code: String,
        message: String,
        hint: Option<String>,
    },
    /// Where this run's log is (the first event of a logged run).
    LogFile {
        path: String,
    },
}

pub trait Sink: Send + Sync {
    fn emit(&self, event: &Event);
}

/// JSON Lines on stdout.
pub struct JsonSink;
impl Sink for JsonSink {
    fn emit(&self, event: &Event) {
        let line = serde_json::to_string(event).expect("event serializes");
        let mut out = std::io::stdout().lock();
        if writeln!(out, "{line}").and_then(|_| out.flush()).is_err() {
            set_parent_gone();
        }
    }
}

/// Human-readable text on stderr, for a run started by hand: no app reads
/// it, so a write that fails (its terminal was closed) ends nothing.
pub struct TextSink;
impl Sink for TextSink {
    fn emit(&self, event: &Event) {
        let mut err = std::io::stderr().lock();
        let _ = match event {
            Event::Stage { title, .. } => writeln!(err, "== {title}"),
            Event::Progress {
                label, done, total, ..
            } => {
                if *total > 0 {
                    writeln!(
                        err,
                        "   {label}: {:.1}%",
                        *done as f64 * 100.0 / *total as f64
                    )
                } else {
                    writeln!(err, "   {label}: {done}")
                }
            }
            Event::Log { level, message } => writeln!(err, "   [{level}] {message}"),
            Event::Prompt { title, body, .. } => writeln!(err, ">> {title}\n   {body}"),
            Event::Error {
                code,
                message,
                hint,
            } => match hint {
                Some(h) => writeln!(err, "error ({code}): {message}\n   hint: {h}"),
                None => writeln!(err, "error ({code}): {message}"),
            },
            Event::LogFile { path } => writeln!(err, "Log: {path}"),
        };
    }
}

/// Collects events in memory (tests).
#[derive(Default)]
pub struct MemorySink(pub Mutex<Vec<Event>>);
impl Sink for MemorySink {
    fn emit(&self, event: &Event) {
        self.0.lock().unwrap().push(event.clone());
    }
}

/// Cheap, cloneable handle used throughout the engine.
#[derive(Clone)]
pub struct Reporter {
    sink: Arc<dyn Sink>,
    stage: Arc<Mutex<String>>,
    /// When the last progress event went out, and its label.
    last_progress: Arc<Mutex<Option<(Instant, String)>>>,
}

impl Reporter {
    pub fn new(sink: Arc<dyn Sink>) -> Self {
        Reporter {
            sink,
            stage: Arc::new(Mutex::new(String::new())),
            last_progress: Arc::new(Mutex::new(None)),
        }
    }
    pub fn json() -> Self {
        Self::new(Arc::new(JsonSink))
    }
    pub fn text() -> Self {
        Self::new(Arc::new(TextSink))
    }
    /// Where this reporter's events go.
    pub fn sink(&self) -> Arc<dyn Sink> {
        self.sink.clone()
    }
    /// The same reporter (sharing its stage and rate limit) with its sink
    /// replaced by `wrap(sink)`.
    pub fn wrapped(&self, wrap: impl FnOnce(Arc<dyn Sink>) -> Arc<dyn Sink>) -> Reporter {
        Reporter {
            sink: wrap(self.sink.clone()),
            stage: self.stage.clone(),
            last_progress: self.last_progress.clone(),
        }
    }
    pub fn emit(&self, event: Event) {
        self.sink.emit(&event);
    }
    pub fn stage(&self, stage: &str, title: &str) {
        *self.stage.lock().unwrap() = stage.to_string();
        *self.last_progress.lock().unwrap() = None;
        self.emit(Event::Stage {
            stage: stage.into(),
            title: crate::i18n::tr(title),
        });
    }
    /// Progress, rate-limited to ~5 events a second except the final one
    /// and the first of each label. `label` is English source text,
    /// translated here.
    pub fn progress(&self, label: &str, done: u64, total: u64) {
        self.progress_inner(|| crate::i18n::tr(label), done, total);
    }

    /// Progress for one file or partition: `label` (English source text with
    /// a `{file}` or `{partition}` placeholder) is translated, then `name` is
    /// filled in, so a few translated labels cover every file.
    pub fn progress_for(&self, label: &str, name: &str, done: u64, total: u64) {
        self.progress_inner(
            || {
                crate::i18n::tr(label)
                    .replace("{file}", name)
                    .replace("{partition}", name)
            },
            done,
            total,
        );
    }

    fn progress_inner(&self, label: impl FnOnce() -> String, done: u64, total: u64) {
        let now = Instant::now();
        let label = {
            let mut last = self.last_progress.lock().unwrap();
            let finished = total > 0 && done >= total;
            let label = match &*last {
                Some((t, _))
                    if finished || now.duration_since(*t) >= Duration::from_millis(200) =>
                {
                    label()
                }
                Some((_, shown)) => {
                    // Too soon, unless it's about something new.
                    let label = label();
                    if label == *shown {
                        return;
                    }
                    label
                }
                None => label(),
            };
            *last = Some((now, label.clone()));
            label
        };
        let stage = self.stage.lock().unwrap().clone();
        self.emit(Event::Progress {
            stage,
            label,
            done,
            total,
        });
    }
    pub fn info(&self, message: impl Into<String>) {
        self.emit(Event::Log {
            level: "info".into(),
            message: message.into(),
        });
    }
    pub fn warn(&self, message: impl Into<String>) {
        self.emit(Event::Log {
            level: "warn".into(),
            message: message.into(),
        });
    }
    pub fn prompt(&self, id: &str, title: &str, body: &str, image: Option<&str>) {
        self.emit(Event::Prompt {
            id: id.into(),
            title: crate::i18n::tr(title),
            body: crate::i18n::tr(body),
            image: image.map(str::to_string),
        });
    }
    pub fn error(&self, err: &anyhow::Error) {
        let (code, _) = crate::error::code_of(err);
        let message = err
            .chain()
            .map(|c| c.to_string())
            .collect::<Vec<_>>()
            .join(": ");
        self.emit(Event::Error {
            code: code.as_str().into(),
            message,
            hint: crate::error::shown_hint(err),
        });
    }
}
