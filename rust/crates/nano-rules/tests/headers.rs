// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

//! This crate against Nano's headers (nano/): headers.cpp, compiled here with the computer's g++ (CXX names another),
//! is asked what the crate is asked, some hundred thousand questions, the same ones at every run. A rule that changed
//! on one side alone fails here with the question and both answers.

use std::fmt::Write;
use std::fs::File;
use std::path::Path;
use std::process::Command;

use nano_rules::shade_compile::{self as shade, Ended};
use nano_rules::swap_plan::{self as plan, AgeClock, HourBudget};
use nano_rules::{auto_state, keep_rule, launch_guard, low_mem, proxy_key};
use nano_rules::{write_buffer_cap as wbuf, write_buffer_cap::MIB};

/// Questions and this crate's answers, line by line.
#[derive(Default)]
struct Asked {
    questions: String,
    answers: Vec<String>,
}

impl Asked {
    fn ask(&mut self, question: impl AsRef<str>, answer: impl Into<String>) {
        self.questions += question.as_ref();
        self.questions.push('\n');
        self.answers.push(answer.into().trim_end().to_owned());
    }
}

fn hex(text: impl AsRef<[u8]>) -> String {
    text.as_ref().iter().fold("x".to_owned(), |mut out, c| {
        let _ = write!(out, "{c:02x}");
        out
    })
}

fn yes(value: bool) -> &'static str {
    if value { "1" } else { "0" }
}

fn joined<T: ToString>(list: impl IntoIterator<Item = T>) -> String {
    let list: Vec<String> = list.into_iter().map(|v| v.to_string()).collect();
    list.join(" ")
}

/// The same numbers at every run (xorshift).
struct Random(u64);

impl Random {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0
    }
    fn below(&mut self, n: usize) -> usize {
        (self.next() % n as u64) as usize
    }
    fn chance(&mut self) -> bool {
        self.next() & 0x100 != 0
    }
    fn pick<'a, T: ?Sized>(&mut self, from: &[&'a T]) -> &'a T {
        from[self.below(from.len())]
    }
    /// A size up to 64 TB, often on or beside a mark that a rule may have, now and then below 0.
    fn size(&mut self) -> i64 {
        let near = self.below(5) as i64 - 2;
        match self.below(8) {
            0 => near,
            1 => (1 << self.below(46)) + near,
            2 | 3 => (self.below(80) as i64) * 64 * MIB + near,
            4 => (self.below(600) as i64) * MIB,
            5 => (self.below(20_000) as i64) * 4096 + near,
            6 => (self.next() >> (18 + self.below(40))) as i64,
            _ => -((self.next() >> (18 + self.below(40))) as i64),
        }
    }
    /// Up to `most` pieces, one after the other.
    fn text(&mut self, pieces: &[&[u8]], most: usize) -> Vec<u8> {
        (0..self.below(most + 1))
            .flat_map(|_| self.pick(pieces).to_vec())
            .collect()
    }
}

fn constants(to: &mut Asked) {
    let numbers = [
        plan::KIB,
        plan::MIB,
        plan::GIB,
        plan::PAGE,
        plan::STEP_BYTES,
        plan::STEP_PAGES,
        plan::WINDOW_PAGES,
        plan::SWAPPINESS_CALM.into(),
        plan::SWAPPINESS_SHORT.into(),
        plan::FOLD_HOME_MS,
        plan::FOLD_AGAIN_MS,
        wbuf::MIB,
        wbuf::IDLE_CAP,
        wbuf::MIN_CAP,
        wbuf::MAX_CAP,
        low_mem::LOW_MEM_KB,
        keep_rule::MAX_PARTS as i64,
        launch_guard::START_WATCH_MS,
        shade::MAX_ROOTS as i64,
        shade::JOB_ID_MAX.into(),
        shade::TIMEOUT_MS,
        shade::NICE.into(),
    ];
    let names = [
        plan::SETTING_KEY,
        plan::SETTING_AUTO,
        wbuf::DIRTY_BYTES,
        wbuf::DIRTY_BACKGROUND_BYTES,
        wbuf::CAP_REQUEST_KEY,
        wbuf::CAP_APPLIED_KEY,
        wbuf::CAP_ERROR,
        proxy_key::PROXY_KEY,
        keep_rule::BACKGROUND_PKGS_KEY,
        auto_state::SAVED_RECORD,
        shade::VERB,
        shade::RUN_DIR,
        shade::JOB_FILE,
        shade::STATUS_FILE,
        shade::STDERR_FILE,
        shade::RESULT_KEY,
        shade::CACHE_DIR,
        shade::BINARY,
    ];
    let numbers = numbers.iter().chain(&plan::AGES);
    to.ask(
        "constants",
        format!("{} {}", joined(numbers), joined(names.map(hex))),
    );
}

fn swap_plan(to: &mut Asked, r: &mut Random) {
    for _ in 0..40_000 {
        let v = r.size();
        let sizes = [
            plan::area_bytes(v),
            plan::reserve_bytes(v),
            plan::grow_bytes(v),
            plan::low_bytes(v),
        ];
        to.ask(format!("area {v}"), joined(sizes));

        let (file, area, total, gave_back) = (r.size(), r.size(), r.size(), r.chance());
        // About as much as must stay free, or anything.
        let free = if r.chance() {
            plan::reserve_bytes(total) + r.size() / 1024
        } else {
            r.size()
        };
        let next = plan::next_file_bytes(file, area, free, total, gave_back);
        let next = next.map_or("none".into(), |n| n.to_string());
        to.ask(
            format!("next {file} {area} {free} {total} {}", yes(gave_back)),
            format!("{next} {}", yes(plan::drive_short(free, total))),
        );

        let file = plan::area_bytes(r.size());
        let blocks = file / plan::PAGE;
        let near = |r: &mut Random| (blocks - r.below(3000) as i64).max(0);
        let (used, peak) = (near(r) * r.below(2) as i64, near(r));
        let step = r.below(1025) as i64;
        let area = if r.chance() {
            file
        } else {
            file + r.size().abs()
        };
        let answer = [
            yes(plan::step_fits(used, step, file, area)).to_owned(),
            plan::peak_after(peak, used, step, file).to_string(),
            plan::trimmed_bytes(used, peak, file).to_string(),
        ];
        to.ask(
            format!("blocks {peak} {used} {step} {file} {area}"),
            joined(answer),
        );

        let area = r.size();
        let low = plan::low_bytes(area);
        // On both sides of each mark, or anything.
        let beside = |r: &mut Random| low / 4 * r.below(12) as i64 + r.below(3) as i64 - 1;
        let avail = if r.chance() { beside(r) } else { r.size() };
        let mem = if r.chance() { beside(r) } else { r.size() };
        let took = r.below(12_000) as i64 - 100;
        let now = *r.pick(&[&10, &100, &60, &-1]);
        let level = plan::level_of(avail, area);
        let answer = [
            level as i64,
            plan::enough(avail, area).into(),
            plan::worth_writing(level, mem, area).into(),
            plan::look_ms(false, avail, area),
            plan::look_ms(true, avail, area),
            plan::swappiness_for(avail, area, now).into(),
            plan::pause_ms(level, took),
            plan::ages_for(level) as i64,
        ];
        to.ask(
            format!("when {avail} {area} {mem} {took} {now}"),
            joined(answer),
        );

        let (stored, used, file, short) =
            (r.size(), r.below(70_000) as i64 - 9, r.size(), r.chance());
        let avail = if r.chance() {
            stored + low + r.below(3) as i64 - 1
        } else {
            r.size()
        };
        let wanted = plan::fold_wanted(stored, avail, used, file, area, short);
        to.ask(
            format!("fold {stored} {avail} {used} {file} {area} {}", yes(short)),
            yes(wanted),
        );
    }
    for _ in 0..1000 {
        to.ask("clock-new", "new");
        to.ask("budget-new", "new");
        let (mut clock, mut budget) = (AgeClock::default(), HourBudget::default());
        let (mut awake, mut asleep) = (r.below(20_000) as i64, r.below(3) as i64 * 5000);
        // Looks close together, so that more sleeps are kept than there is room for, or far apart.
        let (step, sleep) = (
            *r.pick(&[&3, &40, &400, &5000]),
            *r.pick(&[&3, &400, &50_000]),
        );
        for _ in 0..80 {
            awake += r.below(step) as i64;
            if r.chance() {
                asleep += r.below(sleep) as i64;
            }
            let boot = awake + asleep;
            clock.look(awake, boot);
            // The C++ says 0 for none.
            let ages = plan::AGES.map(|age| clock.kernel_age(age, awake, boot).unwrap_or(0));
            to.ask(format!("clock-look {awake} {boot}"), joined(ages));

            let (bytes, area) = (r.size().abs(), r.size().abs());
            let later = awake + r.below(8000) as i64 - 700;
            budget.add(awake, bytes);
            let left = [false, true].map(|urgent| budget.left(later, area, urgent));
            to.ask(
                format!("budget-add {awake} {bytes} {later} {area}"),
                joined(left),
            );
        }
    }
    for value in ["", "0", "00", "auto", "256", "10", "01", "off", " 0", "0 "] {
        to.ask(
            format!("setting {}", hex(value)),
            yes(plan::setting_on(value.as_bytes())),
        );
    }
}

fn write_buffer(to: &mut Asked, r: &mut Random) {
    for _ in 0..5000 {
        let (cap, was) = (r.size(), if r.chance() { r.size().abs() } else { -1 });
        let first = wbuf::background_first(cap, (was >= 0).then_some(was));
        let answer = [
            wbuf::cap_ok(cap).into(),
            wbuf::background_for(cap),
            first.into(),
        ];
        to.ask(format!("cap {cap} {was}"), joined(answer));
    }
    let largest = [
        "9223372036854775806",
        "9223372036854775807",
        "9223372036854775808",
        "9223372036854775807\n",
    ];
    let pieces = [
        "0",
        "7",
        "33554432",
        "\n",
        " ",
        "-",
        "+",
        "x",
        "92233720368547758",
    ]
    .map(str::as_bytes);
    let mut texts = largest.map(|t| t.as_bytes().to_vec()).to_vec();
    texts.extend((0..5000).map(|_| r.text(&pieces, 4)));
    for text in texts {
        let answer = wbuf::parse_cap(&text).map_or("none".into(), |n| n.to_string());
        to.ask(format!("cap-text {}", hex(&text)), answer);
    }
}

fn low_memory(to: &mut Asked, r: &mut Random) {
    let pieces = [
        "MemTotal",
        "MemTotal:",
        "MemAvailable:",
        "MemFree: 1 kB\n",
        "MemTotal: 1300000 kB\n",
        "MemTotal:\t1300001 kB\n",
        "MemAvailable: 5",
        "MemTotal: 1099511627776",
        "MemTotal: 1099511627777",
        "0 kB\n",
        "0",
        " ",
        "\t",
        "kB",
        "KB",
        "-",
        "\n",
        "\0",
        "x",
    ]
    .map(str::as_bytes);
    for _ in 0..30_000 {
        let text = r.text(&pieces, 9);
        let total = low_mem::mem_total_kb(&text);
        let available = low_mem::mem_available_kb(&text);
        let answer = [
            total.unwrap_or(-1),
            available.unwrap_or(-1),
            low_mem::low_memory(total).into(),
        ];
        to.ask(format!("meminfo {}", hex(&text)), joined(answer));
    }
}

fn proxy(to: &mut Asked, r: &mut Random) {
    let pieces: [&[u8]; 18] = [
        b" ",
        b"\t",
        b"\n",
        b"\r",
        b"://",
        b":",
        b"/",
        b"[",
        b"]",
        b"http://",
        b"socks5",
        b"proxy.lan",
        b"3128",
        b"fd00::1",
        b"user@",
        b"\0",
        b"\x7f",
        b"\xc3\xa9",
    ];
    for _ in 0..30_000 {
        let value = r.text(&pieces, 7);
        let url = proxy_key::url_from_key(&value).unwrap_or_default();
        let environment = proxy_key::environment_for(&value);
        let environment = environment
            .iter()
            .flat_map(|(name, value)| [hex(name), hex(value)]);
        to.ask(
            format!("proxy {}", hex(&value)),
            joined(std::iter::once(hex(url)).chain(environment)),
        );
    }
}

fn keep(to: &mut Asked, r: &mut Random) {
    let pieces = [",", " ", "\t", "a.a", "b.b", "com.retroarch", "\n"].map(str::as_bytes);
    for round in 0..15_000 {
        // Now and then more continuations than are read.
        let parts = if round % 100 == 0 { 70 } else { r.below(5) };
        let values: Vec<Vec<u8>> = (0..parts).map(|_| r.text(&pieces, 6)).collect();
        let name = r.text(&pieces[3..6], 1);
        let get = |key: &str| {
            let part = match key.strip_prefix("base")? {
                "" => 0,
                ending => ending.strip_prefix('_')?.parse().ok()?,
            };
            values.get::<usize>(part).cloned()
        };
        let has = yes(keep_rule::list_has(get, "base", &name));
        let list = joined(keep_rule::list_read(get, "base").iter().map(hex));
        to.ask(
            format!(
                "list {parts} {} {}",
                joined(values.iter().map(hex)),
                hex(&name)
            ),
            format!("{has} {list}"),
        );
    }
    let pieces = ["retro", "RETRO", "Arch", "arch", "com.", ".", "r", "\u{e9}"].map(str::as_bytes);
    for _ in 0..5000 {
        let name = r.text(&pieces, 5);
        to.ask(
            format!("never-kept {}", hex(&name)),
            yes(keep_rule::never_kept(&name)),
        );
    }
    let packages: [&[u8]; 4] = [b"", b"a.b", b"a.b.c", b"emu:cog"];
    let contents: [&[u8]; 4] = [b"", b"/x", b"/y", b"/x y"];
    for _ in 0..15_000 {
        let parked: Vec<_> = (1..=r.below(5) as i32)
            .map(|n| keep_rule::Parked {
                n,
                package: r.pick(&packages),
                rom: r.pick(&contents),
                closing: r.chance(),
            })
            .collect();
        let (package, rom, url) = (r.pick(&packages), r.pick(&contents), r.pick(&contents));
        let answer = match keep_rule::parked_choice(parked.iter().copied(), package, rom, url) {
            keep_rule::ParkedUse::Launch => "launch 0".to_owned(),
            keep_rule::ParkedUse::Resume(n) => format!("resume {n}"),
            keep_rule::ParkedUse::Replace(n) => format!("replace {n}"),
        };
        let list = parked.iter().map(|p| {
            let (package, rom) = (hex(p.package), hex(p.rom));
            format!("{package} {rom} {}", yes(p.closing))
        });
        let wanted = joined([package, rom, url].map(hex));
        to.ask(
            format!("parked {} {} {wanted}", parked.len(), joined(list)),
            answer,
        );
    }
    for (launched, now) in [(false, false), (false, true), (true, false), (true, true)] {
        let saves = auto_state::save_at_power_off(launched, now);
        to.ask(
            format!("power-off {} {}", yes(launched), yes(now)),
            yes(saves),
        );
    }
}

fn shader_compile(to: &mut Asked, r: &mut Random) {
    let long = |n: usize| [b"/".to_vec(), vec![b'p'; n - 1], b"\n".to_vec()].concat();
    let (fits, too_long) = (long(1023), long(1024));
    let lines: [&[u8]; 30] = [
        b"id 7\n",
        b"id 999999999\n",
        b"id 1000000000\n",
        b"id 00\n",
        b"id \n",
        b"id\n",
        b"preset /p.slangp\n",
        b"preset /a b/c.slangp\n",
        b"preset p\n",
        b"preset ",
        b"root /r\n",
        b"root /r/\0\n",
        b"root \xff\n",
        b"root /\xff\n",
        b"root ",
        b"builtin-dir /b\n",
        b"builtin-dir\n",
        b"panel 1280x720\n",
        b"panel 16384x1\n",
        b"panel 16385x1\n",
        b"panel 1x16384\n",
        b"panel 1x16385\n",
        b"panel 0x1\n",
        b"panel 1x2x3\n",
        b"panel x\n",
        b"cache /tmp\n",
        b"\n",
        b" ",
        &fits,
        &too_long,
    ];
    let good: [&[u8]; 7] = [
        lines[0], lines[6], lines[7], lines[10], lines[13], lines[15], lines[17],
    ];
    for round in 0..40_000 {
        let mut text = match round % 4 {
            0 => r.text(&lines, 8),
            1 => [lines[0], lines[6], &r.text(&lines, 4)].concat(),
            _ => r.text(&good, 7),
        };
        if round % 50 == 1 {
            text.extend(lines[10].repeat(12 + r.below(8)));
        }
        let ram = *r.pick(&[&0, &1, &(1536 << 20), &((1536 << 20) + 1), &(4 << 30)]);
        let answer = match shade::job_parse(&text) {
            Err(why) => format!("no {}", hex(why)),
            Ok((id, wanted)) => {
                let job = shade::linux_job(wanted, b"/bin/shaderc", ram);
                let args = joined(shade::shaderc_args(&job).iter().map(hex));
                let (memory, time, nice) = (job.memory_mb, job.timeout_ms, job.nice);
                format!("{id} {memory} {time} {nice} {} {args}", hex(job.binary))
            }
        };
        to.ask(format!("job {} {ram}", hex(&text)), answer);
    }
    for id in [0, 1, 5, shade::JOB_ID_MAX] {
        for code in [0, 1, 2, 9, 64, 126, 127, 255, -1] {
            for (how, end) in [
                Ended::Exited(code),
                Ended::Signalled(code),
                Ended::NotStarted(code),
            ]
            .into_iter()
            .zip([0, 1, 4])
            .map(|(end, how)| (how, end))
            {
                to.ask(
                    format!("ended {id} {how} {code}"),
                    shade::result_value(id, end),
                );
            }
        }
        to.ask(
            format!("ended {id} 2 0"),
            shade::result_value(id, Ended::TimedOut),
        );
        to.ask(
            format!("ended {id} 3 0"),
            shade::result_value(id, Ended::OutOfMemory),
        );
    }
}

#[test]
fn the_rules_are_those_of_nanos_headers() {
    let mut asked = Asked::default();
    let mut random = Random(0x5448_494d_5359);
    constants(&mut asked);
    swap_plan(&mut asked, &mut random);
    write_buffer(&mut asked, &mut random);
    low_memory(&mut asked, &mut random);
    proxy(&mut asked, &mut random);
    keep(&mut asked, &mut random);
    shader_compile(&mut asked, &mut random);

    let here = Path::new(env!("CARGO_MANIFEST_DIR"));
    let out = Path::new(env!("CARGO_TARGET_TMPDIR"));
    let program = out.join("nano-rules-headers");
    let compiler = std::env::var("CXX").unwrap_or("g++".into());
    let mut words = compiler.split_whitespace();
    let built = Command::new(words.next().expect("CXX names a compiler"))
        .args(words)
        .args(["-std=gnu++17", "-Wall", "-Wextra", "-Werror", "-I"])
        .arg(here.join("../../../nano"))
        .arg(here.join("tests/headers.cpp"))
        .arg("-o")
        .arg(&program)
        .status()
        .unwrap_or_else(|e| panic!("{compiler}: {e}: this test needs a C++ compiler"));
    assert!(
        built.success(),
        "nano/'s headers and headers.cpp do not compile"
    );

    let questions = out.join("nano-rules-questions");
    std::fs::write(&questions, &asked.questions).expect("the questions are written");
    let said = Command::new(&program)
        .stdin(File::open(&questions).expect("the questions are there"))
        .output()
        .expect("the program starts");
    assert!(
        said.status.success(),
        "{}",
        String::from_utf8_lossy(&said.stderr)
    );
    let said = String::from_utf8(said.stdout).expect("the answers are ASCII");

    let theirs: Vec<&str> = said.lines().map(str::trim_end).collect();
    assert_eq!(
        theirs.len(),
        asked.answers.len(),
        "an answer for each question"
    );
    let all = asked
        .questions
        .lines()
        .zip(asked.answers.iter().zip(theirs));
    let other: Vec<_> = all.filter(|(_, (ours, theirs))| ours != theirs).collect();
    let some = other
        .iter()
        .take(10)
        .fold(String::new(), |mut out, (question, (ours, theirs))| {
            let _ = writeln!(out, "{question}\n  here {ours}\n  nano {theirs}");
            out
        });
    assert!(
        other.is_empty(),
        "{} of {} answers differ:\n{some}",
        other.len(),
        asked.answers.len()
    );
}
