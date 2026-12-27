use crate::error::{Code, EngineError};
#[cfg(unix)]
use crate::events::Event;
use crate::events::{MemorySink, Reporter};
use crate::tools::{self, Invocation};
use std::sync::Arc;

fn inv(tool: &str, args: &[&str], stdin: &[&str], prompt: Option<&str>) -> Invocation {
    Invocation {
        tool: tool.into(),
        args: args.iter().map(|s| s.to_string()).collect(),
        stdin: stdin.iter().map(|s| s.to_string()).collect(),
        answer_prompt: prompt.map(str::to_string),
    }
}

#[test]
fn invocation_display_quotes_spaces() {
    assert_eq!(
        inv("spd_dump", &["a", "b c"], &[], None).display(),
        "spd_dump a \"b c\""
    );
}

#[test]
fn missing_tool_is_tool_missing() {
    let err = tools::locate("definitely-not-a-thimsy-tool").unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::ToolMissing);
}

#[cfg(unix)]
fn script(dir: &std::path::Path, name: &str, body: &str) -> std::path::PathBuf {
    use std::os::unix::fs::PermissionsExt;
    let p = dir.join(name);
    std::fs::write(&p, body).unwrap();
    std::fs::set_permissions(&p, std::fs::Permissions::from_mode(0o755)).unwrap();
    p
}

fn quiet() -> (Reporter, Arc<MemorySink>) {
    let sink = Arc::new(MemorySink::default());
    (Reporter::new(sink.clone()), sink)
}

#[cfg(unix)]
#[test]
fn runs_a_tool_feeding_stdin_and_reading_lines() {
    let dir = tempfile::tempdir().unwrap();
    script(
        dir.path(),
        "thimsy-echo-tool",
        "#!/bin/sh\nread a\necho \"got:$a\"\necho to-stderr >&2\n[ \"$1\" = fail ] && exit 3\nexit 0\n",
    );
    // Found through the tools folder (per-thread test hook; no env changes).
    tools::test::TOOLS_DIR.with(|d| *d.borrow_mut() = Some(dir.path().to_path_buf()));
    let (rep, sink) = quiet();
    let mut lines = Vec::new();
    // Without a prompt, answers are written up front as before.
    let i = inv("thimsy-echo-tool", &[], &["yes"], None);
    tools::run(&i, dir.path(), &rep, |l| {
        lines.push(l.to_string());
        Ok(())
    })
    .unwrap();
    // Both streams reach the callback (spd_dump logs progress on stderr).
    lines.sort();
    assert_eq!(lines, ["got:yes", "to-stderr"]);
    assert!(sink
        .0
        .lock()
        .unwrap()
        .iter()
        .any(|e| matches!(e, Event::Log { message, .. } if message == "to-stderr")));
    let i = inv("thimsy-echo-tool", &["fail"], &["x"], None);
    let err = tools::run(&i, dir.path(), &rep, |_| Ok(())).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::ToolFailed);
    assert!(err.to_string().contains("to-stderr"));
}

/// Asks like spd_dump (no newline after the question) up to three times,
/// after checking whether anything was written to stdin before it asked.
#[cfg(unix)]
const ASKS_THREE_TIMES: &str = r#"#!/usr/bin/env bash
if read -r -t 1 early; then echo "early:$early"; fi
for i in 1 2 3; do
  printf 'Answer "yes" to confirm the "write partition" command: '
  if read -r a; then echo "got$i:$a"; else echo "operation is not confirmed ($i)" >&2; exit 1; fi
done
"#;

#[cfg(unix)]
#[test]
fn answers_only_when_asked_and_closes_stdin_when_they_run_out() {
    let dir = tempfile::tempdir().unwrap();
    let exe = script(dir.path(), "asker", ASKS_THREE_TIMES);
    let (rep, _) = quiet();
    let mut lines = Vec::new();
    let mut asked = Vec::new();
    let i = inv(
        "asker",
        &[],
        &["yes", "yes"],
        Some(crate::flash::SPD_PROMPT),
    );
    let err = tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            lines.push(l.to_string());
            Ok(())
        },
        |n| {
            asked.push(n);
            Ok(())
        },
    )
    .unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::ToolFailed);
    assert!(!lines.iter().any(|l| l.starts_with("early")), "{lines:?}");
    assert!(lines.contains(&"got1:yes".to_string()), "{lines:?}");
    assert!(lines.contains(&"got2:yes".to_string()), "{lines:?}");
    // The third question finds stdin closed: not confirmed, not answered.
    assert!(
        lines.iter().any(|l| l.contains("not confirmed (3)")),
        "{lines:?}"
    );
    assert_eq!(asked, [0, 1]);
}

#[cfg(unix)]
#[test]
fn a_refused_answer_closes_stdin_and_returns_the_reason() {
    let dir = tempfile::tempdir().unwrap();
    let exe = script(dir.path(), "asker", ASKS_THREE_TIMES);
    let (rep, _) = quiet();
    let mut lines = Vec::new();
    let i = inv(
        "asker",
        &[],
        &["yes", "yes", "yes"],
        Some(crate::flash::SPD_PROMPT),
    );
    let err = tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            lines.push(l.to_string());
            Ok(())
        },
        |_| -> anyhow::Result<()> {
            Err(EngineError::new(Code::WrongDevice, "not this one").into())
        },
    )
    .unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::WrongDevice);
    assert!(!lines.iter().any(|l| l.starts_with("got")), "{lines:?}");
    assert!(
        lines.iter().any(|l| l.contains("not confirmed (1)")),
        "{lines:?}"
    );
}

#[cfg(unix)]
#[test]
fn a_question_split_across_writes_is_still_seen() {
    let dir = tempfile::tempdir().unwrap();
    let exe = script(
        dir.path(),
        "slow-asker",
        "#!/usr/bin/env bash\nprintf 'Answer \"y'\nsleep 0.3\nprintf 'es\" to confirm the \"erase partition\" command: '\nread -r a || exit 1\necho \"got:$a\"\n",
    );
    let (rep, _) = quiet();
    let mut lines = Vec::new();
    let i = inv("slow-asker", &[], &["yes"], Some(crate::flash::SPD_PROMPT));
    tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            lines.push(l.to_string());
            Ok(())
        },
        |_| Ok(()),
    )
    .unwrap();
    assert!(lines.contains(&"got:yes".to_string()), "{lines:?}");
}

#[cfg(unix)]
#[test]
fn bytes_that_arent_utf8_dont_stop_the_output() {
    let dir = tempfile::tempdir().unwrap();
    // Lots of output after the bad bytes: if a reader stopped, the tool
    // would block on a full pipe or die of SIGPIPE.
    let exe = script(
        dir.path(),
        "noisy",
        "#!/bin/sh\nprintf '\\377\\376 bad bytes\\n' >&2\nseq 1 50000\nseq 1 50000 >&2\necho done\n",
    );
    let (rep, _) = quiet();
    let mut lines = Vec::new();
    let i = inv("noisy", &[], &[], None);
    tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            lines.push(l.to_string());
            Ok(())
        },
        |_| Ok(()),
    )
    .unwrap();
    assert_eq!(lines.len(), 1 + 50_000 * 2 + 1);
    assert!(lines
        .iter()
        .any(|l| l.contains('\u{fffd}') && l.ends_with("bad bytes")));
    assert!(lines.contains(&"done".to_string()));
    assert_eq!(lines.iter().filter(|l| *l == "50000").count(), 2);
}

#[test]
fn flashing_tools_never_come_from_path() {
    let path = std::env::join_paths(["/somewhere/on/path"]).unwrap();
    let on_path = std::path::PathBuf::from("/somewhere/on/path");
    for tool in ["spd_dump", crate::drivers::UNISOC_DRIVER_DIR] {
        assert!(
            !tools::search_dirs(tool, Some(path.clone())).contains(&on_path),
            "{tool} must only be the bundled one"
        );
    }
    // The installer's own folders come first.
    assert_eq!(
        tools::search_dirs("fastboot", Some(path)).last(),
        Some(&on_path)
    );
}

#[test]
fn tools_dir_variable_only_counts_in_test_hook_builds_and_never_for_the_driver() {
    // Process-wide, but only ever adds a folder that doesn't exist.
    std::env::set_var("THIMSY_TOOLS_DIR", "/thimsy-test-tools-dir");
    let dir = std::path::PathBuf::from("/thimsy-test-tools-dir");
    assert_eq!(
        tools::search_dirs("spd_dump", None).contains(&dir),
        cfg!(feature = "test-hooks")
    );
    assert!(!tools::search_dirs(crate::drivers::UNISOC_DRIVER_DIR, None).contains(&dir));
}

#[test]
fn hashes_a_file_and_its_ranges_in_one_pass() {
    let dir = tempfile::tempdir().unwrap();
    let p = dir.path().join("f");
    let data: Vec<u8> = (0..20_000_000u32).map(|i| (i % 253) as u8).collect();
    std::fs::write(&p, &data).unwrap();
    let ranges = [(0, 10), (8_388_000, 2_000), (100, 19_999_900), (5, 5)];
    let (whole, parts) = crate::util::sha256_with_ranges(&p, &ranges, &mut |_, _| {}).unwrap();
    assert_eq!(whole, crate::util::sha256_hex(&data));
    for ((off, len), h) in ranges.iter().zip(parts) {
        assert_eq!(
            h,
            crate::util::sha256_hex(&data[*off as usize..(*off + *len) as usize])
        );
    }
    assert!(crate::util::sha256_with_ranges(&p, &[(19_999_999, 2)], &mut |_, _| {}).is_err());
    assert_eq!(crate::util::base64(b"ab"), "YWI=");
    assert_eq!(crate::util::base64(b"abc"), "YWJj");
    assert_eq!(crate::util::base64(b"a"), "YQ==");
}

#[cfg(unix)]
#[test]
fn a_question_followed_by_a_newline_is_still_answered() {
    let dir = tempfile::tempdir().unwrap();
    // Question and newline in one write; the tool gives up after 5 s.
    let exe = script(
        dir.path(),
        "newline-asker",
        "#!/usr/bin/env bash\nprintf 'Answer \"yes\" to confirm the \"write partition\" command: \\n'\nread -r -t 5 a || exit 1\necho \"got:$a\"\n",
    );
    let (rep, _) = quiet();
    let mut lines = Vec::new();
    let i = inv(
        "newline-asker",
        &[],
        &["yes"],
        Some(crate::flash::SPD_PROMPT),
    );
    tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            lines.push(l.to_string());
            Ok(())
        },
        |_| Ok(()),
    )
    .unwrap();
    assert!(lines.contains(&"got:yes".to_string()), "{lines:?}");
}

#[cfg(unix)]
#[test]
fn a_fatal_line_stops_answering_and_kills_the_tool() {
    let dir = tempfile::tempdir().unwrap();
    let exe = script(
        dir.path(),
        "breaks",
        "#!/usr/bin/env bash\necho 'unexpected response (0x00fe)' >&2\nsleep 30\nprintf 'Answer \"yes\" to confirm: '\nread -r a && echo \"got:$a\"\n",
    );
    let (rep, _) = quiet();
    let mut asked = 0;
    let i = inv("breaks", &[], &["yes"], Some(crate::flash::SPD_PROMPT));
    let started = std::time::Instant::now();
    let err = tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            if l.contains("unexpected response") {
                return Err(EngineError::new(Code::ToolFailed, "the write broke off").into());
            }
            Ok(())
        },
        |_| {
            asked += 1;
            Ok(())
        },
    )
    .unwrap_err();
    assert!(err.to_string().contains("broke off"), "{err}");
    assert!(
        started.elapsed() < std::time::Duration::from_secs(20),
        "killed, not waited for"
    );
    assert_eq!(asked, 0);
}

/// A tool killed after a fatal line: what it printed up to then is still
/// logged, its last line without a newline too.
#[cfg(unix)]
#[test]
fn a_killed_tool_s_last_output_is_logged() {
    let dir = tempfile::tempdir().unwrap();
    // One write (cat of a small file), so the tool can't be killed between
    // the fatal line and the rest.
    std::fs::write(
        dir.path().join("out.txt"),
        "unexpected response (0x00fe)\nlast words",
    )
    .unwrap();
    let exe = script(
        dir.path(),
        "breaks-mid-line",
        "#!/usr/bin/env bash\ncat out.txt >&2\nexec sleep 30\n",
    );
    let (rep, sink) = quiet();
    let i = inv(
        "breaks-mid-line",
        &[],
        &["yes"],
        Some(crate::flash::SPD_PROMPT),
    );
    let err = tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            if l.contains("unexpected response") {
                return Err(EngineError::new(Code::ToolFailed, "the write broke off").into());
            }
            Ok(())
        },
        |_| Ok(()),
    )
    .unwrap_err();
    assert!(err.to_string().contains("broke off"), "{err}");
    let ev = sink.0.lock().unwrap();
    assert!(
        ev.iter()
            .any(|e| matches!(e, Event::Log { message, .. } if message == "last words")),
        "{ev:?}"
    );
}

#[cfg(unix)]
#[test]
fn a_tool_that_never_asks_fails_even_if_it_exits_0() {
    let dir = tempfile::tempdir().unwrap();
    // Like an old or forked spd_dump that writes without asking.
    let exe = script(
        dir.path(),
        "never-asks",
        "#!/bin/sh\necho 'load_partition: super, target: 0x10, written: 0x10' >&2\nexit 0\n",
    );
    let (rep, _) = quiet();
    let i = inv(
        "never-asks",
        &[],
        &["yes", "yes"],
        Some(crate::flash::SPD_PROMPT),
    );
    let err = tools::run_exe(&exe, &i, dir.path(), &rep, |_| Ok(()), |_| Ok(())).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::ToolFailed);
    assert!(
        err.to_string()
            .contains("without asking to confirm 2 of its 2 operations"),
        "{err}"
    );
}

/// Asks twice, with a pause after "connecting" and after the first answer.
#[cfg(unix)]
const ASKS_TWICE_SLOWLY: &str = r#"#!/usr/bin/env bash
echo connected >&2
sleep 1
printf 'Answer "yes" to confirm the "write partition" command: '
read -r a || exit 1
echo "got1:$a"
sleep 1
printf 'Answer "yes" to confirm the "write partition" command: '
read -r a || exit 1
echo "got2:$a"
"#;

#[cfg(unix)]
#[test]
fn the_app_going_away_before_the_first_answer_kills_the_tool() {
    let dir = tempfile::tempdir().unwrap();
    let exe = script(dir.path(), "asker", ASKS_TWICE_SLOWLY);
    let (rep, _) = quiet();
    let mut lines = Vec::new();
    let i = inv(
        "asker",
        &[],
        &["yes", "yes"],
        Some(crate::flash::SPD_PROMPT),
    );
    let err = tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            if l == "connected" {
                tools::test::PARENT_GONE.with(|g| g.set(true));
            }
            lines.push(l.to_string());
            Ok(())
        },
        |_| Ok(()),
    )
    .unwrap_err();
    tools::test::PARENT_GONE.with(|g| g.set(false));
    assert_eq!(crate::error::code_of(&err).0, Code::Cancelled, "{err:#}");
    assert!(!lines.iter().any(|l| l.starts_with("got")), "{lines:?}");
    // And a tool isn't even started once the app is gone.
    tools::test::PARENT_GONE.with(|g| g.set(true));
    let err = tools::run_exe(&exe, &i, dir.path(), &rep, |_| Ok(()), |_| Ok(())).unwrap_err();
    tools::test::PARENT_GONE.with(|g| g.set(false));
    assert_eq!(crate::error::code_of(&err).0, Code::Cancelled);
}

#[cfg(unix)]
#[test]
fn the_app_going_away_after_the_first_answer_lets_the_tool_finish() {
    let dir = tempfile::tempdir().unwrap();
    let exe = script(dir.path(), "asker", ASKS_TWICE_SLOWLY);
    let (rep, _) = quiet();
    let mut lines = Vec::new();
    let i = inv(
        "asker",
        &[],
        &["yes", "yes"],
        Some(crate::flash::SPD_PROMPT),
    );
    let r = tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            if l == "got1:yes" {
                tools::test::PARENT_GONE.with(|g| g.set(true));
            }
            lines.push(l.to_string());
            Ok(())
        },
        |_| Ok(()),
    );
    tools::test::PARENT_GONE.with(|g| g.set(false));
    r.unwrap();
    assert!(lines.contains(&"got2:yes".to_string()), "{lines:?}");
}

/// The checks before the first answer read whole partitions: an app that
/// goes away meanwhile must not get its first write confirmed.
#[cfg(unix)]
#[test]
fn the_app_going_away_during_the_checks_gets_no_answer() {
    let dir = tempfile::tempdir().unwrap();
    let exe = script(dir.path(), "asker", ASKS_TWICE_SLOWLY);
    let (rep, _) = quiet();
    let mut lines = Vec::new();
    let i = inv(
        "asker",
        &[],
        &["yes", "yes"],
        Some(crate::flash::SPD_PROMPT),
    );
    let r = tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            lines.push(l.to_string());
            Ok(())
        },
        |_| {
            tools::test::PARENT_GONE.with(|g| g.set(true));
            Ok(())
        },
    );
    tools::test::PARENT_GONE.with(|g| g.set(false));
    let err = r.unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::Cancelled, "{err:#}");
    assert!(!lines.iter().any(|l| l.starts_with("got")), "{lines:?}");
}

#[cfg(unix)]
#[test]
fn an_answer_may_take_the_place_of_the_planned_one() {
    let dir = tempfile::tempdir().unwrap();
    // Told "more", it asks twice more than it was going to.
    let exe = script(
        dir.path(),
        "asker",
        r#"#!/usr/bin/env bash
ask() { printf 'Answer "yes" to go on: '; read -r a || exit 1; echo "got:$a"; }
ask
[ "$a" = "more please" ] && { ask; ask; }
exit 0
"#,
    );
    let (rep, _) = quiet();
    let i = inv("asker", &[], &["yes"], Some(crate::flash::SPD_PROMPT));
    let run = |first: tools::Answer| {
        let mut got = Vec::new();
        let mut asked = Vec::new();
        let ran = tools::run_exe(
            &exe,
            &i,
            dir.path(),
            &rep,
            |l| {
                if let Some((_, answer)) = l.split_once("got:") {
                    got.push(answer.to_string());
                }
                Ok(())
            },
            |n| {
                asked.push(n);
                Ok(if n == 0 {
                    first.clone()
                } else {
                    tools::Answer::Planned
                })
            },
        );
        (ran, got, asked)
    };
    let (ran, got, asked) = run(tools::Answer::Planned);
    ran.unwrap();
    assert_eq!((got, asked), (vec!["yes".to_string()], vec![0]));
    let instead = |more| tools::Answer::Instead {
        line: "more please".to_string(),
        more,
    };
    // Each further question is approved and answered too.
    let (ran, got, asked) = run(instead(2));
    ran.unwrap();
    assert_eq!(got, ["more please", "yes", "yes"]);
    assert_eq!(asked, [0, 1, 2]);
    // One question more than was said: it isn't answered.
    let (ran, got, _) = run(instead(1));
    assert!(ran.is_err());
    assert_eq!(got, ["more please", "yes"]);
}

#[cfg(unix)]
#[test]
fn a_failing_tick_stops_a_quiet_tool() {
    let dir = tempfile::tempdir().unwrap();
    let exe = script(dir.path(), "quiet", "#!/usr/bin/env bash\nsleep 30\n");
    let (rep, _) = quiet();
    let i = inv("quiet", &[], &[], None);
    let mut ticks = 0;
    let started = std::time::Instant::now();
    let err = tools::run_exe_ticking(
        &exe,
        &i,
        dir.path(),
        &rep,
        |_| Ok(()),
        |_| Ok(()),
        || {
            ticks += 1;
            if ticks == 3 {
                anyhow::bail!("stop now")
            }
            Ok(())
        },
    )
    .unwrap_err();
    assert!(err.to_string().contains("stop now"), "{err}");
    assert_eq!(ticks, 3);
    assert!(started.elapsed() < std::time::Duration::from_secs(10));
}

#[cfg(unix)]
#[test]
fn ticks_wait_until_the_tools_lines_are_handled() {
    let dir = tempfile::tempdir().unwrap();
    let exe = script(
        dir.path(),
        "two",
        "#!/usr/bin/env bash\necho a\necho b\nsleep 30\n",
    );
    let (rep, _) = quiet();
    let i = inv("two", &[], &[], None);
    let lines = std::cell::Cell::new(0);
    let mut seen = Vec::new();
    let err = tools::run_exe_ticking(
        &exe,
        &i,
        dir.path(),
        &rep,
        |_| {
            // Slow to handle the first line: the second is queued by then.
            if lines.get() == 0 {
                std::thread::sleep(std::time::Duration::from_millis(400));
            }
            lines.set(lines.get() + 1);
            Ok(())
        },
        |_| Ok(()),
        || {
            seen.push(lines.get());
            if lines.get() == 2 {
                anyhow::bail!("stop now")
            }
            Ok(())
        },
    )
    .unwrap_err();
    assert!(err.to_string().contains("stop now"), "{err}");
    // Never between the two lines: a tick waits for the tool to go quiet.
    assert!(!seen.contains(&1), "{seen:?}");
}

/// Set to have [`pretend_tool`] play the tool.
const PRETEND: &str = "THIMSY_PRETEND_TOOL";

/// The local port the "waits" tool connects to, so that a test sees it end.
const PRETEND_PORT: &str = "THIMSY_PRETEND_PORT";

/// Has this test program run only [`pretend_tool`].
const PRETEND_ARGS: [&str; 3] = ["--exact", "tests::tools::pretend_tool", "--nocapture"];

/// Not a test itself: the tool of the tests below, which run this test
/// program again. The scripts above only run on Unix; this runs on Windows
/// too, where most people install from and a tool is started suspended, in
/// a job. Like spd_dump it logs on stderr, asks on stdout without a newline,
/// and gives up with exit code 1 when a question gets no answer.
#[test]
fn pretend_tool() {
    use std::io::Write;
    let Ok(what) = std::env::var(PRETEND) else {
        return;
    };
    if what == "engine" {
        // Not a tool but an engine running one, for the test that stops it.
        let _ = run_pretend("waits", &["yes"], |_| Ok(()), |_| Ok(()));
        return;
    }
    if what == "waits" {
        let port: u16 = std::env::var(PRETEND_PORT).unwrap().parse().unwrap();
        let _open = std::net::TcpStream::connect(("127.0.0.1", port)).unwrap();
        std::thread::sleep(std::time::Duration::from_secs(60));
        return;
    }
    if what == "breaks" {
        eprintln!("unexpected response (0x00fe)");
        std::thread::sleep(std::time::Duration::from_secs(30));
    }
    let question = "Answer \"yes\" to confirm the \"write partition\" command: ";
    for n in 1..=2 {
        let mut out = std::io::stdout();
        out.write_all(question.as_bytes()).unwrap();
        out.flush().unwrap();
        let mut answer = String::new();
        std::io::stdin().read_line(&mut answer).unwrap();
        if answer.trim_end() != "yes" {
            eprintln!("operation is not confirmed");
            std::process::exit(1);
        }
        eprintln!("written {n}");
    }
    std::process::exit(0);
}

/// Runs [`pretend_tool`], which asks twice. Returns how that went and what
/// it logged.
fn run_pretend(
    what: &str,
    answers: &[&str],
    on_line: impl Fn(&str) -> anyhow::Result<()>,
    approve: impl FnMut(usize) -> anyhow::Result<()>,
) -> (anyhow::Result<()>, Vec<String>) {
    let exe = std::env::current_exe().unwrap();
    let dir = tempfile::tempdir().unwrap();
    let (rep, _) = quiet();
    let i = inv(
        "pretend",
        &PRETEND_ARGS,
        answers,
        Some(crate::flash::SPD_PROMPT),
    );
    let env = vec![(PRETEND.to_string(), what.to_string())];
    tools::test::ENV.with(|e| *e.borrow_mut() = env);
    let mut lines = Vec::new();
    let ran = tools::run_exe(
        &exe,
        &i,
        dir.path(),
        &rep,
        |l| {
            lines.push(l.to_string());
            on_line(l)
        },
        approve,
    );
    tools::test::ENV.with(|e| e.borrow_mut().clear());
    (ran, lines)
}

fn written(lines: &[String]) -> usize {
    lines.iter().filter(|l| l.starts_with("written")).count()
}

#[test]
fn every_system_answers_each_question() {
    let mut asked = Vec::new();
    let (ran, lines) = run_pretend(
        "asks",
        &["yes", "yes"],
        |_| Ok(()),
        |n| {
            asked.push(n);
            Ok(())
        },
    );
    ran.unwrap();
    assert_eq!(written(&lines), 2, "{lines:?}");
    assert_eq!(asked, [0, 1]);
}

#[test]
fn every_system_leaves_a_question_too_many_unanswered() {
    let (ran, lines) = run_pretend("asks", &["yes"], |_| Ok(()), |_| Ok(()));
    let err = ran.unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::ToolFailed);
    assert_eq!(written(&lines), 1, "{lines:?}");
}

#[test]
fn every_system_ends_the_tool_when_an_answer_is_refused() {
    let (ran, lines) = run_pretend(
        "asks",
        &["yes", "yes"],
        |_| Ok(()),
        |_| Err(EngineError::new(Code::WrongDevice, "not this one").into()),
    );
    let err = ran.unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::WrongDevice);
    assert_eq!(written(&lines), 0, "{lines:?}");
    assert!(
        lines.iter().any(|l| l == "operation is not confirmed"),
        "{lines:?}"
    );
}

#[test]
fn every_system_kills_the_tool_at_a_fatal_line() {
    let started = std::time::Instant::now();
    let (ran, lines) = run_pretend(
        "breaks",
        &["yes", "yes"],
        |l| {
            if l.contains("unexpected response") {
                return Err(EngineError::new(Code::ToolFailed, "the write broke off").into());
            }
            Ok(())
        },
        |_| Ok(()),
    );
    let err = ran.unwrap_err();
    assert!(err.to_string().contains("broke off"), "{err}");
    assert!(
        started.elapsed() < std::time::Duration::from_secs(20),
        "killed, not waited for"
    );
    assert_eq!(written(&lines), 0, "{lines:?}");
}

/// Stop in the app ends the engine: with SIGTERM, and on Windows outright,
/// where only the job the tool was put in ends the tool too. One left behind
/// would keep the device's port, with nobody to check what it does.
#[test]
fn every_system_ends_the_tool_when_the_engine_is_stopped() {
    use std::io::{ErrorKind, Read};
    use std::process::{Command, Stdio};
    use std::time::{Duration, Instant};
    let listener = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
    listener.set_nonblocking(true).unwrap();
    let port = listener.local_addr().unwrap().port();
    // The stopped engine can't remove its temporary folder: keep it in ours.
    let dir = tempfile::tempdir().unwrap();
    let mut engine = Command::new(std::env::current_exe().unwrap())
        .args(PRETEND_ARGS)
        .env(PRETEND, "engine")
        .env(PRETEND_PORT, port.to_string())
        .env("TMPDIR", dir.path())
        .env("TMP", dir.path())
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .unwrap();
    let started = Instant::now();
    let tool = loop {
        match listener.accept() {
            Ok((tool, _)) => break Some(tool),
            Err(_) if started.elapsed() < Duration::from_secs(30) => {
                std::thread::sleep(Duration::from_millis(20));
            }
            Err(_) => break None,
        }
    };
    #[cfg(unix)]
    // SAFETY: the engine isn't waited for yet, so the ID is still its own.
    unsafe {
        libc::kill(engine.id() as libc::pid_t, libc::SIGTERM);
    }
    #[cfg(not(unix))]
    engine.kill().unwrap();
    engine.wait().unwrap();
    let mut tool = tool.expect("the tool was started");
    tool.set_nonblocking(false).unwrap();
    let limit = Duration::from_secs(20);
    tool.set_read_timeout(Some(limit)).unwrap();
    // It sends nothing: this returns when the tool is gone, or in 20 s.
    let end = tool.read(&mut [0u8; 1]).map_err(|e| e.kind());
    assert!(
        matches!(end, Ok(0) | Err(ErrorKind::ConnectionReset)),
        "the tool outlived the engine: {end:?}"
    );
}
