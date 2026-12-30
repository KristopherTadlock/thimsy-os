// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

//! nano/shade/ShadeCompile.h: what thimsy-session shares with Nano of a custom shader's compile (docs/linux/
//! slang-global-shaders.md 4.10 and 4.11, OA-73; linux/docs/session.md "Shader compiles").
//!
//! Nano writes [`JOB_FILE`] and asks the session for the verb [`VERB`]. The session reads the job ([`job_parse`]), adds
//! what it alone decides (the cache, the user files, the status file and every limit: [`linux_job`]), runs shaderc in
//! its own cgroup as Nano's user with its stderr in [`STDERR_FILE`], answers the request at the start, and at the end
//! writes [`RESULT_KEY`] ([`result_value`]). The job's id ties the result to the job, so an old result is never read as
//! a new one. When a preset is compiled, how a cached bundle is found and what an end means is Nano's alone.

pub const VERB: &str = "shaderc";
pub const RUN_DIR: &str = "/run/thimsy/shaderc";
pub const JOB_FILE: &str = "/run/thimsy/shaderc/job";
pub const STATUS_FILE: &str = "/run/thimsy/shaderc/status";
pub const STDERR_FILE: &str = "/run/thimsy/shaderc/stderr";
pub const RESULT_KEY: &str = "sys.thimsy.shaderc.result";
pub const CACHE_DIR: &str = "/storage/.cache/thimsy/shaders";
/// In GammaShader as Nano names it (the path links resolve it on Linux); shaderc writes .shader_target beside it.
pub const META_FILE: &str = "/data/media/0/GammaShader/.shader_param_meta";
pub const BINARY: &str = "/usr/bin/thimsy-shaderc";
pub const MAX_ROOTS: usize = 16;
/// A job's id has nine digits at most, which both sides read. Nano takes it from its clock, modulo a number that keeps
/// it so.
pub const JOB_ID_MAX: u32 = 999_999_999;

/// Wall time, then killed.
pub const TIMEOUT_MS: i64 = 60_000;
/// And SCHED_IDLE while a game runs.
pub const NICE: i32 = 10;
/// Above 1.5 GiB: the larger limit.
const BIG_RAM_BYTES: u64 = 1536 << 20;
/// ShadeBundle.h's SB_PATH_MAX, its NUL counted.
const PATH_MAX: usize = 1024;

/// memory.max for one compile: 256 MB on a device with more than 1.5 GiB of RAM, else 128 MB (4.10's guesses, measured
/// in check SL-8). 0 RAM (unknown): 128.
pub fn memory_limit_mb(ram_bytes: u64) -> u32 {
    if ram_bytes > BIG_RAM_BYTES { 256 } else { 128 }
}

/// What Nano chooses of a compile: all that its job file has beside the id.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Wanted {
    /// canonical
    pub preset: Vec<u8>,
    pub roots: Vec<Vec<u8>>,
    /// None when the image has no built-in bundles
    pub builtin_dir: Option<Vec<u8>>,
    /// width and height
    pub panel: Option<(u32, u32)>,
}

/// One compile, as the session runs it ([`shaderc_args`]). The session applies the limits itself; the arguments only
/// name the work.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CompileJob {
    /// thimsy-shaderc
    pub binary: Vec<u8>,
    pub wanted: Wanted,
    pub cache_dir: Vec<u8>,
    pub meta_path: Vec<u8>,
    pub status_path: Vec<u8>,
    pub memory_mb: u32,
    pub timeout_ms: i64,
    pub nice: i32,
}

/// How a compile ended.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Ended {
    /// with this exit status
    Exited(i32),
    /// a crash, by this signal
    Signalled(i32),
    /// killed at the time limit
    TimedOut,
    /// killed by the memory limit
    OutOfMemory,
    /// The session could not run it (no binary, refused). With the exit status of a child that failed before or at its
    /// exec, else 0.
    NotStarted(i32),
}

/// shaderc's argument list, without the binary (4.2). --max-mem is shaderc's own refusal; the cgroup is the real limit.
pub fn shaderc_args(job: &CompileJob) -> Vec<Vec<u8>> {
    let wanted = &job.wanted;
    let mut args: Vec<Vec<u8>> = vec![];
    let mut add = |name: &str, value: &[u8]| args.extend([name.into(), value.to_vec()]);
    add("--preset", &wanted.preset);
    add("--cache", &job.cache_dir);
    add("--meta", &job.meta_path);
    add("--status", &job.status_path);
    for root in &wanted.roots {
        add("--root", root);
    }
    if let Some(dir) = &wanted.builtin_dir {
        add("--builtin-dir", dir);
    }
    if let Some((width, height)) = wanted.panel {
        add("--panel", format!("{width}x{height}").as_bytes());
    }
    add("--max-mem", job.memory_mb.to_string().as_bytes());
    args
}

fn clean_path(path: &[u8]) -> bool {
    path.starts_with(b"/") && !path.contains(&b'\n') && !path.contains(&0) && path.len() < PATH_MAX
}

/// Up to nine digits and nothing else.
fn number(text: &[u8]) -> Option<u32> {
    let fits = (1..=9).contains(&text.len()) && text.iter().all(u8::is_ascii_digit);
    fits.then(|| text.iter().fold(0, |n, c| n * 10 + u32::from(c - b'0')))
}

fn panel(text: &[u8]) -> Option<(u32, u32)> {
    let x = text.iter().position(|c| *c == b'x')?;
    let side = |digits| number(digits).filter(|n| (1..=16384).contains(n));
    Some((side(&text[..x])?, side(&text[x + 1..])?))
}

/// Reads a job file: "id <n>", "preset <path>", one "root <path>" each, then "builtin-dir <path>" and "panel <w>x<h>"
/// when set. The id and the job, or why not: an unknown or repeated line, a relative path, no id or no preset, too many
/// roots, a bad panel. Only what Nano may choose is known here, so a job cannot name another cache or lift a limit.
pub fn job_parse(text: &[u8]) -> Result<(u32, Wanted), Vec<u8>> {
    let (mut id, mut preset, mut builtin_dir, mut size) = (None, None, None, None);
    let mut roots = vec![];
    let path = |value: &[u8], why: &str| {
        let known = clean_path(value).then(|| value.to_vec());
        known.ok_or_else(|| why.as_bytes().to_vec())
    };
    for line in text.split(|c| *c == b'\n').filter(|line| !line.is_empty()) {
        let space = line.iter().position(|c| *c == b' ');
        let word = &line[..space.unwrap_or(line.len())];
        let value = space.map_or(&line[..0], |at| &line[at + 1..]);
        match word {
            b"id" if id.is_none() => id = Some(number(value).ok_or("bad id")?),
            b"preset" if preset.is_none() => preset = Some(path(value, "bad preset path")?),
            b"root" => {
                let root = path(value, "bad root")?;
                if roots.len() >= MAX_ROOTS {
                    return Err("too many roots".into());
                }
                roots.push(root);
            }
            b"builtin-dir" if builtin_dir.is_none() => {
                builtin_dir = Some(path(value, "bad builtin-dir")?);
            }
            b"panel" if size.is_none() => size = Some(panel(value).ok_or("bad panel")?),
            _ => return Err([b"unknown line: ", word].concat()),
        }
    }
    let wanted = |preset| Wanted {
        preset,
        roots,
        builtin_dir,
        panel: size,
    };
    Ok((id.ok_or("no id")?, wanted(preset.ok_or("no preset")?)))
}

/// The whole job the session runs: Nano's choices, the rest fixed here.
pub fn linux_job(wanted: Wanted, binary: &[u8], ram_bytes: u64) -> CompileJob {
    CompileJob {
        binary: binary.to_vec(),
        wanted,
        cache_dir: CACHE_DIR.into(),
        meta_path: META_FILE.into(),
        status_path: STATUS_FILE.into(),
        memory_mb: memory_limit_mb(ram_bytes),
        timeout_ms: TIMEOUT_MS,
        nice: NICE,
    }
}

/// sys.thimsy.shaderc.result: "<id> <exited|signalled|timed_out|out_of_memory|not_started> <code>".
pub fn result_value(id: u32, end: Ended) -> String {
    let (how, code) = match end {
        Ended::Exited(status) => ("exited", status),
        Ended::Signalled(signal) => ("signalled", signal),
        Ended::TimedOut => ("timed_out", 0),
        Ended::OutOfMemory => ("out_of_memory", 0),
        Ended::NotStarted(status) => ("not_started", status),
    };
    format!("{id} {how} {}", code.max(0))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn wanted() -> Wanted {
        Wanted {
            preset: "/p.slangp".into(),
            roots: vec!["/r1".into(), "/r2".into()],
            ..Default::default()
        }
    }

    #[test]
    fn memory_limit_follows_the_ram() {
        assert_eq!(memory_limit_mb(0), 128);
        assert_eq!(memory_limit_mb(1024 << 20), 128);
        assert_eq!(memory_limit_mb(1536 << 20), 128); // at 1.5 GiB: the smaller one
        assert_eq!(memory_limit_mb((1536 << 20) + 1), 256);
        assert_eq!(memory_limit_mb(4096 << 20), 256);
    }

    #[test]
    fn arguments_name_the_work_in_shadercs_order() {
        let mut job = CompileJob {
            cache_dir: "/c".into(),
            meta_path: "/g/.shader_param_meta".into(),
            status_path: "/s".into(),
            memory_mb: 256,
            ..linux_job(wanted(), b"", 0)
        };
        let line =
            |job: &CompileJob| String::from_utf8_lossy(&shaderc_args(job).join(&b' ')).into_owned();
        assert_eq!(
            line(&job),
            "--preset /p.slangp --cache /c --meta /g/.shader_param_meta --status /s --root /r1 --root /r2 --max-mem 256"
        );
        job.wanted.builtin_dir = Some("/b".into());
        job.wanted.panel = Some((1280, 720));
        assert_eq!(
            line(&job),
            "--preset /p.slangp --cache /c --meta /g/.shader_param_meta --status /s --root /r1 --root /r2 \
             --builtin-dir /b --panel 1280x720 --max-mem 256"
        );
    }

    #[test]
    fn the_job_file_carries_only_nanos_choices() {
        // A space is fine: the value is the rest of the line.
        let text = "id 7\npreset /data/media/0/GammaShader/crt guest/crt.slangp\nroot /data/media/0/GammaShader\n\
                    root /usr/share/retroarch/shaders\nbuiltin-dir /usr/share/thimsy/shaders/builtin\npanel 1920x1152\n";
        let want = Wanted {
            preset: "/data/media/0/GammaShader/crt guest/crt.slangp".into(),
            roots: vec![
                "/data/media/0/GammaShader".into(),
                "/usr/share/retroarch/shaders".into(),
            ],
            builtin_dir: Some("/usr/share/thimsy/shaders/builtin".into()),
            panel: Some((1920, 1152)),
        };
        assert_eq!(job_parse(text.as_bytes()), Ok((7, want)));
    }

    #[test]
    fn the_session_refuses_a_job_it_cannot_vouch_for() {
        for (text, why) in [
            ("", "no id"),
            ("id 1\n", "no preset"),
            ("id x\npreset /p\n", "bad id"),
            ("id 1\npreset p\n", "bad preset path"), // relative
            ("id 1\npreset /p\ncache /tmp\n", "unknown line: cache"), // the cache is the session's
            ("id 1\npreset /p\nmax-mem 9000\n", "unknown line: max-mem"), // so are the limits
            ("id 1\npreset /p\npreset /q\n", "unknown line: preset"), // twice
            ("id 1\npreset /p\npanel 0x720\n", "bad panel"),
            ("id 1\npreset /p\npanel 1280\n", "bad panel"),
            ("id 1\npreset /p\nroot etc\n", "bad root"),
        ] {
            assert_eq!(job_parse(text.as_bytes()), Err(why.into()), "{text:?}");
        }
        let roots = |n: usize| "id 1\npreset /p\n".to_owned() + &"root /r\n".repeat(n);
        assert!(job_parse(roots(MAX_ROOTS).as_bytes()).is_ok());
        assert_eq!(
            job_parse(roots(MAX_ROOTS + 1).as_bytes()),
            Err("too many roots".into())
        );
    }

    /// Nano's clock in milliseconds has ten digits after 11.6 days of uptime, which the session refuses.
    #[test]
    fn a_jobs_id_has_nine_digits_at_most() {
        let parse = |id: u64| job_parse(format!("id {id}\npreset /p.slangp\n").as_bytes());
        assert_eq!(parse(12 * 24 * 3600 * 1000), Err("bad id".into()));
        assert_eq!(parse(JOB_ID_MAX.into()).map(|(id, _)| id), Ok(JOB_ID_MAX));
    }

    #[test]
    fn the_session_fixes_the_cache_the_files_and_the_limits() {
        let job = linux_job(wanted(), BINARY.as_bytes(), 1024 << 20);
        assert_eq!(job.binary, b"/usr/bin/thimsy-shaderc");
        assert_eq!(job.wanted, wanted());
        assert_eq!(job.cache_dir, b"/storage/.cache/thimsy/shaders");
        assert_eq!(
            job.meta_path,
            b"/data/media/0/GammaShader/.shader_param_meta"
        );
        assert_eq!(job.status_path, b"/run/thimsy/shaderc/status");
        assert_eq!(job.memory_mb, 128);
        assert_eq!(job.timeout_ms, TIMEOUT_MS);
        assert_eq!(job.nice, NICE);
    }

    #[test]
    fn the_results_text() {
        for (end, text) in [
            (Ended::Exited(2), "5 exited 2"),
            (Ended::Signalled(11), "5 signalled 11"),
            (Ended::TimedOut, "5 timed_out 0"),
            (Ended::OutOfMemory, "5 out_of_memory 0"),
            (Ended::NotStarted(0), "5 not_started 0"),
            (Ended::NotStarted(127), "5 not_started 127"),
        ] {
            assert_eq!(result_value(5, end), text);
        }
        // The store keeps 91 bytes at most.
        assert!(result_value(JOB_ID_MAX, Ended::OutOfMemory).len() <= 91);
    }
}
