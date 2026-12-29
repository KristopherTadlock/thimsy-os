//! Downloads against a tiny local HTTP server: resume with Range, servers
//! that ignore Range, errors, and size limits.

use crate::catalog::{Artifact, Package};
use crate::events::{MemorySink, Reporter};
use crate::fetch::{cached_package, Cache, OnServer};
use crate::testutil::pattern;
use crate::util::sha256_hex;
use crate::Code;
use std::io::{BufRead, BufReader, Write};
use std::net::TcpListener;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Arc;

#[derive(Clone, Copy)]
enum Mode {
    Ranges,
    IgnoreRanges,
    CutAfter(usize),
    NotFound,
    /// The first response sends this much, then goes quiet (connection
    /// left open); later ones serve ranges.
    StallAfter(usize),
    /// Every answer ends after this much, and this many requests after each
    /// are refused (HTTP 503).
    Pieces(usize, usize),
    /// Each version is a whole response, headers included (see [`reply`]).
    Raw,
}

/// Serves `data` at any path. Returns the base URL and a request counter.
fn serve(data: Vec<u8>, mode: Mode) -> (String, Arc<AtomicUsize>) {
    let (url, hits, _) = serve_versions(vec![data], mode);
    (url, hits)
}

/// Like [`serve`], serving `versions[n]` to the nth request (the last one
/// from then on): a file that changes on the server. Also returns every
/// request's header lines.
fn serve_versions(
    versions: Vec<Vec<u8>>,
    mode: Mode,
) -> (String, Arc<AtomicUsize>, Arc<std::sync::Mutex<Vec<String>>>) {
    let l = TcpListener::bind("127.0.0.1:0").unwrap();
    let url = format!("http://{}", l.local_addr().unwrap());
    let hits = Arc::new(AtomicUsize::new(0));
    let h = hits.clone();
    let seen = Arc::new(std::sync::Mutex::new(Vec::new()));
    let seen2 = seen.clone();
    std::thread::spawn(move || {
        for (n, s) in l.incoming().enumerate() {
            let Ok(mut s) = s else { continue };
            h.fetch_add(1, Ordering::SeqCst);
            let data = versions[n.min(versions.len() - 1)].clone();
            let mut r = BufReader::new(s.try_clone().unwrap());
            let mut range = None;
            loop {
                let mut line = String::new();
                if r.read_line(&mut line).unwrap_or(0) == 0 || line == "\r\n" {
                    break;
                }
                seen2.lock().unwrap().push(line.trim().to_ascii_lowercase());
                if let Some(v) = line.to_ascii_lowercase().strip_prefix("range: bytes=") {
                    range = v.trim().trim_end_matches('-').parse::<usize>().ok();
                }
            }
            let mode = match mode {
                // Only the first response is cut or stalls.
                Mode::CutAfter(_) if n > 0 => Mode::Ranges,
                Mode::StallAfter(_) if n > 0 => Mode::Ranges,
                Mode::StallAfter(cut) => {
                    let head = format!(
                        "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                        data.len()
                    );
                    let _ = s
                        .write_all(head.as_bytes())
                        .and_then(|_| s.write_all(&data[..cut]));
                    let _ = s.flush();
                    std::thread::spawn(move || {
                        std::thread::sleep(std::time::Duration::from_secs(20));
                        drop(s);
                    });
                    continue;
                }
                m => m,
            };
            let _ = match (mode, range) {
                (Mode::Raw, _) => s.write_all(&data),
                (Mode::Pieces(_, refused), _) if !n.is_multiple_of(refused + 1) => s.write_all(
                    b"HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                ),
                (Mode::Pieces(cut, _), from) => {
                    let from = from.unwrap_or(0);
                    let status = match from {
                        0 => "200 OK",
                        _ => "206 Partial Content",
                    };
                    let head = format!(
                        "HTTP/1.1 {status}\r\nContent-Length: {}\r\nContent-Range: bytes {from}-{}/{}\r\nConnection: close\r\n\r\n",
                        data.len() - from,
                        data.len() - 1,
                        data.len()
                    );
                    let end = data.len().min(from + cut);
                    s.write_all(head.as_bytes())
                        .and_then(|_| s.write_all(&data[from..end]))
                }
                (Mode::NotFound, _) => s.write_all(
                    b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                ),
                (Mode::Ranges, Some(from)) | (Mode::CutAfter(_), Some(from)) => {
                    let body = &data[from..];
                    let head = format!(
                        "HTTP/1.1 206 Partial Content\r\nContent-Length: {}\r\nContent-Range: bytes {}-{}/{}\r\nConnection: close\r\n\r\n",
                        body.len(),
                        from,
                        data.len() - 1,
                        data.len()
                    );
                    s.write_all(head.as_bytes()).and_then(|_| s.write_all(body))
                }
                (Mode::CutAfter(cut), None) => {
                    let head = format!(
                        "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                        data.len()
                    );
                    s.write_all(head.as_bytes())
                        .and_then(|_| s.write_all(&data[..cut]))
                }
                _ => {
                    let head = format!(
                        "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                        data.len()
                    );
                    s.write_all(head.as_bytes())
                        .and_then(|_| s.write_all(&data))
                }
            };
        }
    });
    (url, hits, seen)
}

/// What each request asked for, from its lines in `seen`: the `Range`, or
/// nothing for the whole file. Most slips in resuming still end with the
/// right file, only downloaded again.
fn asked(seen: &std::sync::Mutex<Vec<String>>) -> Vec<String> {
    let mut asked = Vec::new();
    for line in seen.lock().unwrap().iter() {
        if line.starts_with("get ") {
            asked.push(String::new());
        } else if let Some(range) = line.strip_prefix("range: ") {
            *asked.last_mut().unwrap() = range.to_string();
        }
    }
    asked
}

fn art(data: &[u8], url: &str) -> Artifact {
    Artifact {
        id: "x".into(),
        file: "x.bin".into(),
        size: data.len() as u64,
        sha256: sha256_hex(data),
        urls: vec![format!("{url}/x.bin")],
        note: None,
    }
}

fn rep() -> Reporter {
    Reporter::new(Arc::new(MemorySink::default()))
}

/// A cache that gives up on a quiet server quickly and retries at once.
fn quick_cache(dir: &std::path::Path) -> Cache {
    let mut c = Cache::new(dir.to_path_buf(), vec![]).unwrap();
    c.read_timeout = std::time::Duration::from_secs(1);
    c.retry_delay = std::time::Duration::from_millis(10);
    c
}

/// `<file>.partial.json` as the engine writes it for `url`.
fn sidecar_for(a: &Artifact, url: &str) -> String {
    serde_json::json!({"url": url, "sha256": a.sha256, "size": a.size, "etag": null, "last_modified": null})
        .to_string()
}

#[test]
fn a_stalled_download_times_out_and_resumes() {
    let data = pattern(400_000, 8);
    let (url, hits, seen) = serve_versions(vec![data.clone()], Mode::StallAfter(100_000));
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(&ws.path().join("c"));
    let started = std::time::Instant::now();
    let p = cache.get(&art(&data, &url), &rep()).unwrap();
    assert_eq!(std::fs::read(p).unwrap(), data);
    assert_eq!(hits.load(Ordering::SeqCst), 2, "one stall, one resume");
    assert!(asked(&seen)[1].starts_with("bytes="), "then resumed");
    assert!(started.elapsed() < std::time::Duration::from_secs(10));
}

#[test]
fn a_file_that_changed_between_pieces_is_downloaded_again_once() {
    let old = pattern(300_000, 9);
    let new = pattern(300_000, 10);
    // The first request gets the old file, cut off; later ones the new one.
    let mut cut = old.clone();
    cut.truncate(120_000);
    let (url, hits, seen) = serve_versions(vec![old, new.clone()], Mode::CutAfter(120_000));
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(&ws.path().join("c"));
    let p = cache.get(&art(&new, &url), &rep()).unwrap();
    assert_eq!(std::fs::read(p).unwrap(), new);
    // Cut, resumed (wrong mix, refused), then once more from the start.
    assert_eq!(hits.load(Ordering::SeqCst), 3);
    let seen = seen.lock().unwrap();
    assert!(
        seen.iter().any(|l| l == "accept-encoding: identity"),
        "{seen:?}"
    );
    assert!(!ws.path().join("c/x.bin.partial.json").exists());
}

#[test]
fn a_stale_or_foreign_partial_download_starts_over() {
    let data = pattern(200_000, 11);
    let (url, hits, seen) = serve_versions(vec![data.clone()], Mode::Ranges);
    let ws = tempfile::tempdir().unwrap();
    let dir = ws.path().join("c");
    let cache = quick_cache(&dir);
    let a = art(&data, &url);
    // Longer than the file (an older, bigger version), recorded as ours.
    std::fs::write(dir.join("x.bin.partial"), pattern(250_000, 12)).unwrap();
    std::fs::write(dir.join("x.bin.partial.json"), sidecar_for(&a, &a.urls[0])).unwrap();
    assert_eq!(std::fs::read(cache.get(&a, &rep()).unwrap()).unwrap(), data);
    assert_eq!(hits.load(Ordering::SeqCst), 1);
    // One without a record of where it came from isn't resumed, nor one of
    // another address, or of another file an earlier installer's catalog had
    // under this name.
    let ours: serde_json::Value = serde_json::from_str(&sidecar_for(&a, &a.urls[0])).unwrap();
    let mut records = vec![None];
    for (key, other) in [
        ("url", serde_json::json!("http://127.0.0.1:1/x.bin")),
        ("sha256", serde_json::json!("0".repeat(64))),
        ("size", serde_json::json!(200_001)),
    ] {
        let mut record = ours.clone();
        record[key] = other;
        records.push(Some(record.to_string()));
    }
    for record in records {
        std::fs::remove_file(dir.join("x.bin")).unwrap();
        std::fs::remove_file(dir.join("x.bin.ok")).unwrap();
        std::fs::write(dir.join("x.bin.partial"), pattern(50_000, 13)).unwrap();
        if let Some(record) = record {
            std::fs::write(dir.join("x.bin.partial.json"), record).unwrap();
        }
        assert_eq!(std::fs::read(cache.get(&a, &rep()).unwrap()).unwrap(), data);
    }
    assert_eq!(asked(&seen), [""; 5], "each time the whole file, once");
}

#[test]
fn a_resume_answered_from_the_wrong_offset_starts_over() {
    let data = pattern(200_000, 14);
    let later = "206 Partial Content\r\nContent-Range: bytes 100000-199999/200000";
    let whole = "200 OK\r\nContent-Length: 200000";
    let replies = vec![reply(later, &data[100_000..]), reply(whole, &data)];
    let (url, _, seen) = serve_versions(replies, Mode::Raw);
    let ws = tempfile::tempdir().unwrap();
    let dir = ws.path().join("c");
    let cache = quick_cache(&dir);
    let a = art(&data, &url);
    std::fs::write(dir.join("x.bin.partial"), &data[..80_000]).unwrap();
    std::fs::write(dir.join("x.bin.partial.json"), sidecar_for(&a, &a.urls[0])).unwrap();
    assert_eq!(std::fs::read(cache.get(&a, &rep()).unwrap()).unwrap(), data);
    assert_eq!(asked(&seen), ["bytes=80000-", ""]);
}

#[test]
fn downloads_and_verifies() {
    let data = pattern(300_000, 1);
    let (url, _) = serve(data.clone(), Mode::Ranges);
    let ws = tempfile::tempdir().unwrap();
    let cache = Cache::new(ws.path().join("c"), vec![]).unwrap();
    let p = cache.get(&art(&data, &url), &rep()).unwrap();
    assert_eq!(std::fs::read(p).unwrap(), data);
}

#[test]
fn resumes_a_partial_download_with_range() {
    let data = pattern(500_000, 2);
    let (url, _, seen) = serve_versions(vec![data.clone()], Mode::Ranges);
    let ws = tempfile::tempdir().unwrap();
    let cache = Cache::new(ws.path().join("c"), vec![]).unwrap();
    // Leave the first 200 KB behind as if a previous run was interrupted.
    let a = art(&data, &url);
    std::fs::write(ws.path().join("c/x.bin.partial"), &data[..200_000]).unwrap();
    std::fs::write(
        ws.path().join("c/x.bin.partial.json"),
        sidecar_for(&a, &a.urls[0]),
    )
    .unwrap();
    let p = cache.get(&a, &rep()).unwrap();
    assert_eq!(std::fs::read(p).unwrap(), data);
    assert_eq!(asked(&seen), ["bytes=200000-"]);
}

/// The app goes away at the first piece of a download.
struct AppGoneWhileDownloading;
impl crate::events::Sink for AppGoneWhileDownloading {
    fn emit(&self, event: &crate::events::Event) {
        if matches!(event, crate::events::Event::Progress { .. }) {
            crate::tools::test::PARENT_GONE.with(|g| g.set(true));
        }
    }
}

#[test]
fn a_download_whose_app_is_gone_stops_and_the_next_goes_on() {
    // More than one read's worth (1 MiB).
    let data = pattern(3_000_000, 15);
    let (url, _, seen) = serve_versions(vec![data.clone()], Mode::Ranges);
    let ws = tempfile::tempdir().unwrap();
    let dir = ws.path().join("c");
    let cache = quick_cache(&dir);
    let a = art(&data, &url);
    let gone = Reporter::new(Arc::new(AppGoneWhileDownloading));
    let err = cache.get(&a, &gone).unwrap_err();
    // Nor does one start, or try again, for nobody.
    let again = cache.get(&a, &gone).unwrap_err();
    crate::tools::test::PARENT_GONE.with(|g| g.set(false));
    // As it is, not as a download that failed.
    for err in [err, again] {
        assert_eq!(crate::error::code_of(&err).0, Code::Cancelled, "{err:#}");
    }
    let have = std::fs::metadata(dir.join("x.bin.partial")).unwrap().len();
    assert!(have > 0 && have < a.size, "{have}");
    assert_eq!(std::fs::read(cache.get(&a, &rep()).unwrap()).unwrap(), data);
    assert_eq!(asked(&seen), [String::new(), format!("bytes={have}-")]);
}

/// The connection is lost first, then the app: no more tries, which would
/// take minutes.
#[test]
fn a_download_that_waits_for_the_connection_stops_when_its_app_is_gone() {
    struct AppGoneAtWarning;
    impl crate::events::Sink for AppGoneAtWarning {
        fn emit(&self, event: &crate::events::Event) {
            if matches!(event, crate::events::Event::Log { level, .. } if level == "warn") {
                crate::tools::test::PARENT_GONE.with(|g| g.set(true));
            }
        }
    }
    let data = pattern(300_000, 16);
    let (url, hits, _) = serve_versions(vec![data.clone()], Mode::CutAfter(100_000));
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(&ws.path().join("c"));
    let gone = Reporter::new(Arc::new(AppGoneAtWarning));
    let r = cache.get(&art(&data, &url), &gone);
    crate::tools::test::PARENT_GONE.with(|g| g.set(false));
    let err = r.unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::Cancelled, "{err:#}");
    assert_eq!(hits.load(Ordering::SeqCst), 1);
    assert!(ws.path().join("c/x.bin.partial").exists());
}

#[test]
fn restarts_when_the_server_ignores_range() {
    let data = pattern(100_000, 3);
    let (url, _, seen) = serve_versions(vec![data.clone()], Mode::IgnoreRanges);
    let ws = tempfile::tempdir().unwrap();
    let cache = Cache::new(ws.path().join("c"), vec![]).unwrap();
    let a = art(&data, &url);
    std::fs::write(ws.path().join("c/x.bin.partial"), &data[..50_000]).unwrap();
    std::fs::write(
        ws.path().join("c/x.bin.partial.json"),
        sidecar_for(&a, &a.urls[0]),
    )
    .unwrap();
    let p = cache.get(&a, &rep()).unwrap();
    assert_eq!(
        std::fs::read(p).unwrap(),
        data,
        "a 200 reply must replace, not append"
    );
    assert_eq!(asked(&seen), ["bytes=50000-"], "and is used at once");
}

#[test]
fn retries_a_cut_connection_and_resumes() {
    let data = pattern(400_000, 4);
    let (url, _, seen) = serve_versions(vec![data.clone()], Mode::CutAfter(150_000));
    let ws = tempfile::tempdir().unwrap();
    let cache = Cache::new(ws.path().join("c"), vec![]).unwrap();
    let p = cache.get(&art(&data, &url), &rep()).unwrap();
    assert_eq!(std::fs::read(p).unwrap(), data);
    assert!(asked(&seen)[1].starts_with("bytes="), "then resumed");
}

#[test]
fn http_errors_become_download_failed_with_a_hint() {
    let data = pattern(1000, 5);
    let (url, hits) = serve(data.clone(), Mode::NotFound);
    let ws = tempfile::tempdir().unwrap();
    let cache = Cache::new(ws.path().join("c"), vec![]).unwrap();
    let mut a = art(&data, &url);
    a.note = Some("Get it from the release page.".into());
    let started = std::time::Instant::now();
    let err = cache.get(&a, &rep()).unwrap_err();
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::DownloadFailed);
    assert_eq!(hint.as_deref(), Some("Get it from the release page."));
    // A missing file (a draft release) says so and isn't retried.
    assert!(
        format!("{err:#}").contains("may still be a draft"),
        "{err:#}"
    );
    assert_eq!(hits.load(Ordering::SeqCst), 1);
    assert!(started.elapsed() < std::time::Duration::from_secs(2));
}

#[test]
fn wrong_content_is_a_hash_mismatch_and_leaves_no_file() {
    let data = pattern(2000, 6);
    let (url, _) = serve(pattern(2000, 7), Mode::Ranges);
    let ws = tempfile::tempdir().unwrap();
    let cache = Cache::new(ws.path().join("c"), vec![]).unwrap();
    let err = cache.get(&art(&data, &url), &rep()).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::HashMismatch);
    assert!(!ws.path().join("c/x.bin").exists());
    assert!(!ws.path().join("c/x.bin.partial").exists());
}

fn package(url: &str) -> Package {
    Package {
        file: "p.tar".into(),
        urls: vec![format!("{url}/p.tar")],
        parts: vec![],
        approx_size: 1,
        note: Some("Get it from the release page.".into()),
    }
}

/// A package's size and hash aren't known before it's downloaded: it's
/// fetched whole (resuming after a cut) and kept for the next run.
#[test]
fn a_package_is_downloaded_without_a_known_size_and_kept() {
    let data = pattern(400_000, 15);
    let (url, hits, seen) = serve_versions(vec![data.clone()], Mode::CutAfter(150_000));
    let ws = tempfile::tempdir().unwrap();
    let dir = ws.path().join("c");
    let cache = quick_cache(&dir);
    let pkg = package(&url);
    assert!(crate::fetch::cached_package(&dir, &pkg).is_none());
    let paths = cache.download_package(&pkg, &rep()).unwrap();
    assert_eq!(std::fs::read(&paths[0]).unwrap(), data);
    let n = hits.load(Ordering::SeqCst);
    assert!(asked(&seen)[1].starts_with("bytes="), "cut, then resumed");
    assert_eq!(
        crate::fetch::cached_package(&dir, &pkg),
        Some(paths.clone())
    );
    assert_eq!(cache.download_package(&pkg, &rep()).unwrap(), paths);
    assert_eq!(hits.load(Ordering::SeqCst), n, "not downloaded again");
    // Forgotten (it failed its checks): downloaded again next time.
    cache.forget_package(&pkg).unwrap();
    assert!(crate::fetch::cached_package(&dir, &pkg).is_none());
    cache.download_package(&pkg, &rep()).unwrap();
    assert!(hits.load(Ordering::SeqCst) > n);
}

#[test]
fn a_missing_package_is_a_download_failure_with_the_catalogs_note() {
    let (url, hits) = serve(vec![], Mode::NotFound);
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(&ws.path().join("c"));
    let err = cache.download_package(&package(&url), &rep()).unwrap_err();
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::DownloadFailed);
    assert_eq!(hint.as_deref(), Some("Get it from the release page."));
    assert_eq!(hits.load(Ordering::SeqCst), 1);
    assert!(crate::fetch::cached_package(&ws.path().join("c"), &package(&url)).is_none());
}

/// A response for [`Mode::Raw`]: the status and headers, then `body`.
fn reply(head: &str, body: &[u8]) -> Vec<u8> {
    let mut r = format!("HTTP/1.1 {head}\r\nConnection: close\r\n\r\n").into_bytes();
    r.extend_from_slice(body);
    r
}

/// Leaves `have` in `dir` as an interrupted download of `file` from `url`:
/// 200000 bytes in all, last modified on 1 January.
fn leave_partial(dir: &std::path::Path, file: &str, url: &str, sha256: &str, have: &[u8]) {
    std::fs::write(dir.join(format!("{file}.partial")), have).unwrap();
    let info = serde_json::json!({"url": url, "sha256": sha256, "size": 200_000, "etag": null, "last_modified": JANUARY});
    std::fs::write(dir.join(format!("{file}.partial.json")), info.to_string()).unwrap();
}

const JANUARY: &str = "Thu, 01 Jan 2026 00:00:00 GMT";
const JUNE: &str = "Mon, 01 Jun 2026 00:00:00 GMT";

#[test]
fn a_resume_goes_on_when_the_server_does_not_say_the_total() {
    let data = pattern(200_000, 16);
    let part = reply(
        "206 Partial Content\r\nContent-Length: 120000\r\nContent-Range: bytes 80000-199999/*",
        &data[80_000..],
    );
    let (url, hits, _) = serve_versions(vec![part], Mode::Raw);
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(ws.path());
    let a = art(&data, &url);
    let have = &data[..80_000];
    leave_partial(ws.path(), "x.bin", &a.urls[0], &a.sha256, have);
    assert_eq!(std::fs::read(cache.get(&a, &rep()).unwrap()).unwrap(), data);
    assert_eq!(hits.load(Ordering::SeqCst), 1);
}

/// The answer to a resume is a whole file of another size (an error page, or
/// another release): refused unread, and the download can still go on later.
#[test]
fn a_file_of_another_size_is_refused_and_the_partial_download_kept() {
    let data = pattern(200_000, 17);
    let page = reply("200 OK\r\nContent-Length: 5000", &data[..5000]);
    let (url, hits, _) = serve_versions(vec![page], Mode::Raw);
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(ws.path());
    let a = art(&data, &url);
    let have = &data[..80_000];
    leave_partial(ws.path(), "x.bin", &a.urls[0], &a.sha256, have);
    let err = cache.get(&a, &rep()).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::DownloadFailed);
    assert!(err.to_string().contains("5000 bytes"), "{err}");
    assert_eq!(hits.load(Ordering::SeqCst), 3);
    let kept = std::fs::read(ws.path().join("x.bin.partial")).unwrap();
    assert_eq!(kept, have);
}

/// Connection losses far apart don't add up: only attempts in a row that
/// get nothing end a download.
#[test]
fn a_long_download_survives_many_interruptions() {
    let data = pattern(200_000, 18);
    let (url, hits) = serve(data.clone(), Mode::Pieces(40_000, 1));
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(ws.path());
    let a = art(&data, &url);
    assert_eq!(std::fs::read(cache.get(&a, &rep()).unwrap()).unwrap(), data);
    assert!(hits.load(Ordering::SeqCst) >= 9, "five pieces");
}

/// The connection is gone for a while in the middle of a download: that is
/// waited for longer than a server that never sent anything, and what is
/// here is kept.
#[test]
fn a_download_under_way_outlasts_a_short_outage() {
    let data = pattern(200_000, 34);
    let ws = tempfile::tempdir().unwrap();
    let (url, hits) = serve(data.clone(), Mode::Pieces(150_000, 7));
    let cache = quick_cache(&ws.path().join("back"));
    let p = cache.get(&art(&data, &url), &rep()).unwrap();
    assert_eq!(std::fs::read(p).unwrap(), data);
    assert_eq!(hits.load(Ordering::SeqCst), 9);

    // It doesn't come back: over in the end, for the next run to go on.
    let (url, hits) = serve(data.clone(), Mode::Pieces(150_000, 99));
    let dir = ws.path().join("gone");
    let cache = quick_cache(&dir);
    let err = cache.get(&art(&data, &url), &rep()).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::DownloadFailed);
    assert_eq!(hits.load(Ordering::SeqCst), 9);
    let kept = std::fs::read(dir.join("x.bin.partial")).unwrap();
    assert!(!kept.is_empty() && data.starts_with(&kept));
}

/// The connection goes away between two files, while the first is checked:
/// waited for as in the middle of one. A server that refuses the file isn't,
/// nor one that never answered.
#[test]
fn an_outage_between_two_files_is_outlasted() {
    let (one, two) = (pattern(50_000, 35), pattern(60_000, 36));
    let whole = |d: &[u8]| reply(&format!("200 OK\r\nContent-Length: {}", d.len()), d);
    let refused = reply("503 Service Unavailable\r\nContent-Length: 0", b"");
    // An empty reply: the connection ends without an answer.
    let silence: Vec<u8> = Vec::new();
    let mut back = vec![silence.clone(); 5];
    back.push(whole(&two));
    for (what, later, arrives, requests) in [
        ("it comes back", back, true, 7),
        ("it doesn't", vec![silence.clone()], false, 9),
        ("the file is refused", vec![refused], false, 4),
    ] {
        let mut replies = vec![whole(&one)];
        replies.extend(later);
        let (url, hits, _) = serve_versions(replies, Mode::Raw);
        let ws = tempfile::tempdir().unwrap();
        let cache = quick_cache(ws.path());
        cache.get(&art(&one, &url), &rep()).unwrap();
        let mut next = art(&two, &url);
        next.file = "y.bin".into();
        assert_eq!(cache.get(&next, &rep()).is_ok(), arrives, "{what}");
        assert_eq!(hits.load(Ordering::SeqCst), requests, "{what}");
    }

    let (url, hits, _) = serve_versions(vec![silence], Mode::Raw);
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(ws.path());
    cache.get(&art(&one, &url), &rep()).unwrap_err();
    assert_eq!(hits.load(Ordering::SeqCst), 3, "never a connection");
}

/// A package's bytes aren't checked until all are here, so two versions of
/// it must never be joined: a newer date on the server starts it over.
#[test]
fn a_package_that_changed_on_the_server_is_not_continued() {
    let old = pattern(200_000, 19);
    let new = pattern(200_000, 20);
    let tail = format!(
        "206 Partial Content\r\nContent-Length: 120000\r\nContent-Range: bytes 80000-199999/200000\r\nLast-Modified: {JUNE}"
    );
    let whole = format!("200 OK\r\nContent-Length: 200000\r\nLast-Modified: {JUNE}");
    let replies = vec![reply(&tail, &new[80_000..]), reply(&whole, &new)];
    let (url, hits, _) = serve_versions(replies, Mode::Raw);
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(ws.path());
    let pkg = package(&url);
    leave_partial(ws.path(), "p.tar", &pkg.urls[0], "", &old[..80_000]);
    let paths = cache.download_package(&pkg, &rep()).unwrap();
    assert_eq!(std::fs::read(&paths[0]).unwrap(), new);
    assert_eq!(hits.load(Ordering::SeqCst), 2);
}

/// The old version's bytes couldn't be removed: what is recorded about them
/// must stay the old version's, or the next run would continue them as the
/// new one's.
#[test]
fn a_partial_download_is_never_recorded_as_a_newer_version() {
    let new = pattern(200_000, 21);
    let whole = format!("200 OK\r\nContent-Length: 200000\r\nLast-Modified: {JUNE}");
    let (url, _, _) = serve_versions(vec![reply(&whole, &new)], Mode::Raw);
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(ws.path());
    let pkg = package(&url);
    leave_partial(ws.path(), "p.tar", &pkg.urls[0], "", &[1; 80_000]);
    let kept = ws.path().join("p.tar.partial");
    let mut perms = std::fs::metadata(&kept).unwrap().permissions();
    perms.set_readonly(true);
    std::fs::set_permissions(&kept, perms).unwrap();
    if std::fs::File::options().append(true).open(&kept).is_ok() {
        return; // root may write anything
    }
    cache.download_package(&pkg, &rep()).unwrap_err();
    let info = std::fs::read_to_string(ws.path().join("p.tar.partial.json")).unwrap();
    assert!(info.contains(JANUARY), "{info}");
}

/// Nothing says how large a package is but the catalog's estimate: one far
/// over it is refused, whether the server says its size or not.
#[test]
fn a_package_far_larger_than_the_catalog_says_is_refused() {
    let endless = vec![7u8; (16 << 20) + 100_000];
    let huge = "200 OK\r\nContent-Length: 99000000000";
    for (answer, said) in [
        (reply(huge, b""), "99000000000 bytes"),
        (reply("200 OK", &endless), "larger than expected"),
    ] {
        let (url, _, _) = serve_versions(vec![answer], Mode::Raw);
        let ws = tempfile::tempdir().unwrap();
        let cache = quick_cache(ws.path());
        let err = cache.download_package(&package(&url), &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::DownloadFailed);
        assert!(err.to_string().contains(said), "{err}");
        assert!(!ws.path().join("p.tar.partial").exists());
    }
}

/// A full drive is told as one, not as a bad connection.
#[cfg(target_os = "linux")]
#[test]
fn a_full_drive_is_said_to_be_full() {
    let data = pattern(100_000, 22);
    let (url, hits) = serve(data.clone(), Mode::Ranges);
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(ws.path());
    std::os::unix::fs::symlink("/dev/full", ws.path().join("x.bin.partial")).unwrap();
    let err = cache.get(&art(&data, &url), &rep()).unwrap_err();
    let (code, hint) = crate::error::code_of(&err);
    assert_eq!(code, Code::NotEnoughSpace, "{err:#}");
    assert!(hint.unwrap().contains("more free space"));
    assert_eq!(hits.load(Ordering::SeqCst), 1);
}

/// Leaves `data` in `dir` as the finished package file `file`, with `marker`.
fn leave_downloaded(dir: &std::path::Path, file: &str, data: &[u8], marker: &str) {
    std::fs::write(dir.join(file), data).unwrap();
    std::fs::write(dir.join(format!("{file}.ok")), marker).unwrap();
}

/// The marker of a finished download from `url`: last modified on 1 January.
fn january_marker(url: &str) -> String {
    let info = serde_json::json!({"url": url, "sha256": "", "size": 200_000, "etag": "\"a\"", "last_modified": JANUARY});
    format!("downloaded\n{info}\n")
}

/// The server's answer when it's asked for the first byte of a file.
fn first_byte(total: &str, etag: &str, date: &str) -> Vec<u8> {
    let head = format!(
        "206 Partial Content\r\nContent-Length: 1\r\nContent-Range: bytes 0-0/{total}\r\nETag: \"{etag}\"\r\nLast-Modified: {date}"
    );
    reply(&head, b"x")
}

/// Whether there is a newer package is asked with one request that downloads
/// nothing; anything but a clear answer leaves the one that is here.
#[test]
fn a_cached_package_is_compared_with_the_servers() {
    let data = pattern(200_000, 23);
    let page = "200 OK\r\nContent-Type: text/html\r\nContent-Length: 5000";
    let whole = "200 OK\r\nContent-Length: 300000";
    for (what, answer, want) in [
        (
            "the same file",
            first_byte("200000", "a", JANUARY),
            OnServer::Same,
        ),
        (
            "another size",
            first_byte("300000", "b", JUNE),
            OnServer::Newer(300_000),
        ),
        (
            "another of the same size",
            first_byte("200000", "b", JUNE),
            OnServer::Newer(200_000),
        ),
        (
            "the same, moved to another store",
            first_byte("200000", "b", JANUARY),
            OnServer::Same,
        ),
        ("no ranges", reply(whole, b""), OnServer::Newer(300_000)),
        ("no size", first_byte("*", "b", JUNE), OnServer::Unknown),
        ("a login page", reply(page, b""), OnServer::Unknown),
        (
            "withdrawn",
            reply("404 Not Found\r\nContent-Length: 0", b""),
            OnServer::Unknown,
        ),
        (
            "out of order",
            reply("503 Service Unavailable\r\nContent-Length: 0", b""),
            OnServer::Unknown,
        ),
    ] {
        let (url, hits, seen) = serve_versions(vec![answer], Mode::Raw);
        let ws = tempfile::tempdir().unwrap();
        let cache = Cache::new(ws.path().to_path_buf(), vec![]).unwrap();
        let pkg = package(&url);
        leave_downloaded(ws.path(), "p.tar", &data, &january_marker(&pkg.urls[0]));
        assert_eq!(cache.compare_with_server(&pkg, &rep()), want, "{what}");
        assert_eq!(hits.load(Ordering::SeqCst), 1, "{what}");
        let seen = seen.lock().unwrap();
        assert!(seen.iter().any(|l| l == "range: bytes=0-0"), "{seen:?}");
        assert!(cached_package(ws.path(), &pkg).is_some(), "{what}");
    }
}

/// A package an earlier installer downloaded has nothing recorded about it:
/// it still counts as downloaded, and its size is compared.
#[test]
fn a_package_cached_by_an_earlier_engine_is_compared_by_size() {
    let newer = OnServer::Newer(200_000);
    for (len, want) in [(200_000, OnServer::Same), (150_000, newer)] {
        let answer = first_byte("200000", "b", JUNE);
        let (url, _, _) = serve_versions(vec![answer], Mode::Raw);
        let ws = tempfile::tempdir().unwrap();
        let cache = Cache::new(ws.path().to_path_buf(), vec![]).unwrap();
        let pkg = package(&url);
        leave_downloaded(ws.path(), "p.tar", &pattern(len, 24), "downloaded");
        assert!(cached_package(ws.path(), &pkg).is_some());
        assert_eq!(cache.compare_with_server(&pkg, &rep()), want);
    }
}

/// No connection, or a server that never answers: soon over, and the package
/// that is here can be used.
#[test]
fn without_an_answer_the_cached_package_stays_usable() {
    // A port nobody listens on, and one where nobody answers.
    let silent = TcpListener::bind("127.0.0.1:0").unwrap();
    let quiet = format!("http://{}", silent.local_addr().unwrap());
    for url in ["http://127.0.0.1:1".to_string(), quiet] {
        let ws = tempfile::tempdir().unwrap();
        let cache = quick_cache(ws.path());
        let pkg = package(&url);
        let marker = january_marker(&pkg.urls[0]);
        leave_downloaded(ws.path(), "p.tar", &pattern(1000, 25), &marker);
        let started = std::time::Instant::now();
        let got = cache.compare_with_server(&pkg, &rep());
        assert_eq!(got, OnServer::Unknown);
        assert!(started.elapsed() < std::time::Duration::from_secs(5));
        assert!(cached_package(ws.path(), &pkg).is_some());
    }
}

/// The package that is here goes only when the newer one is complete and can
/// be used; that one is then known for what it is.
#[test]
fn a_package_is_replaced_only_by_one_that_can_be_used() {
    let old = pattern(200_000, 26);
    let new = pattern(200_000, 27);
    let whole = format!("200 OK\r\nContent-Length: 200000\r\nLast-Modified: {JUNE}");
    let missing = reply("404 Not Found\r\nContent-Length: 0", b"");
    let replies = vec![missing, reply(&whole, &new)];
    let (url, hits, _) = serve_versions(replies, Mode::Raw);
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(ws.path());
    let pkg = package(&url);
    leave_downloaded(ws.path(), "p.tar", &old, &january_marker(&pkg.urls[0]));
    let here = || std::fs::read(&cached_package(ws.path(), &pkg).unwrap()[0]).unwrap();

    let accept = |_: &std::path::Path| Ok(());
    let err = cache.replace_package(&pkg, &rep(), &accept).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::DownloadFailed);
    assert_eq!(here(), old);

    let refuse = |_: &std::path::Path| -> anyhow::Result<()> {
        let e = crate::EngineError::new(Code::BadPackage, "too new");
        Err(e.into())
    };
    let err = cache.replace_package(&pkg, &rep(), &refuse).unwrap_err();
    assert_eq!(crate::error::code_of(&err).0, Code::BadPackage);
    assert_eq!(hits.load(Ordering::SeqCst), 2, "not downloaded again");
    assert_eq!(here(), old);

    cache.replace_package(&pkg, &rep(), &accept).unwrap();
    assert_eq!(here(), new);
    assert_eq!(cache.compare_with_server(&pkg, &rep()), OnServer::Same);
}

/// A newer package that needs a newer installer isn't downloaded a second
/// time by that installer, unless the server has another one by then.
#[test]
fn a_package_for_a_newer_installer_is_downloaded_once() {
    let july = "Wed, 01 Jul 2026 00:00:00 GMT";
    let old = pattern(200_000, 31);
    let new = pattern(200_000, 32);
    let later = pattern(200_000, 33);
    let whole = |date: &str| format!("200 OK\r\nContent-Length: 200000\r\nLast-Modified: {date}");
    let missing = reply("404 Not Found\r\nContent-Length: 0", b"");
    for (what, asked, want, requests) in [
        ("the same", first_byte("200000", "b", JUNE), &new, 2),
        ("no answer", missing, &new, 2),
        ("another", first_byte("200000", "c", july), &later, 3),
    ] {
        let first = reply(&whole(JUNE), &new);
        let last = reply(&whole(july), &later);
        let (url, hits, _) = serve_versions(vec![first, asked, last], Mode::Raw);
        let ws = tempfile::tempdir().unwrap();
        let cache = quick_cache(ws.path());
        let pkg = package(&url);
        leave_downloaded(ws.path(), "p.tar", &old, &january_marker(&pkg.urls[0]));
        let here = || std::fs::read(&cached_package(ws.path(), &pkg).unwrap()[0]).unwrap();

        let too_old = |_: &std::path::Path| -> anyhow::Result<()> {
            let mut e = crate::EngineError::new(Code::BadPackage, "too new");
            e.newer_installer = true;
            Err(e.into())
        };
        let err = cache.replace_package(&pkg, &rep(), &too_old).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadPackage, "{what}");
        assert!(here() == old, "{what}");

        let accept = |_: &std::path::Path| Ok(());
        cache.replace_package(&pkg, &rep(), &accept).unwrap();
        assert!(here() == *want, "{what}");
        assert_eq!(hits.load(Ordering::SeqCst), requests, "{what}");
        assert!(!ws.path().join("p.tar.partial").exists(), "{what}");
    }
}

fn package_in_two(url: &str) -> Package {
    let part = |n: u32| crate::catalog::PackagePart {
        file: format!("p.tar.00{n}"),
        urls: vec![format!("{url}/p.tar.00{n}")],
    };
    Package {
        urls: vec![],
        parts: vec![part(1), part(2)],
        ..package(url)
    }
}

/// A download in parts goes on after another release came out: a part of the
/// old release isn't joined with one of the new, though it's as large.
#[test]
fn parts_of_two_releases_are_never_joined() {
    let (old1, new1) = (pattern(200_000, 28), pattern(200_000, 29));
    let new2 = pattern(70_000, 30);
    let whole = |len: usize| format!("200 OK\r\nContent-Length: {len}\r\nLast-Modified: {JUNE}");
    let part1 = reply(&whole(200_000), &new1);
    let part2 = reply(&whole(70_000), &new2);
    for (asked, first, requests) in [
        // Another release now: the first part again, too.
        (
            vec![first_byte("200000", "b", JUNE), part1.clone()],
            &new1,
            3,
        ),
        // Still the same: only what is missing.
        (vec![first_byte("200000", "a", JANUARY)], &old1, 2),
    ] {
        let mut replies = asked;
        replies.push(part2.clone());
        let (url, hits, _) = serve_versions(replies, Mode::Raw);
        let ws = tempfile::tempdir().unwrap();
        let cache = quick_cache(ws.path());
        let pkg = package_in_two(&url);
        let marker = january_marker(&pkg.parts[0].urls[0]);
        leave_downloaded(ws.path(), "p.tar.001", &old1, &marker);
        let paths = cache.download_package(&pkg, &rep()).unwrap();
        assert_eq!(&std::fs::read(&paths[0]).unwrap(), first);
        assert_eq!(std::fs::read(&paths[1]).unwrap(), new2);
        assert_eq!(hits.load(Ordering::SeqCst), requests);
    }
    // All of the old one here, and the newer one chosen: every part is
    // downloaded, and one that stops in between leaves no package.
    let missing = reply("404 Not Found\r\nContent-Length: 0", b"");
    let (url, _, _) = serve_versions(vec![part1.clone(), missing, part2], Mode::Raw);
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(ws.path());
    let pkg = package_in_two(&url);
    leave_downloaded(ws.path(), "p.tar.001", &old1, "downloaded");
    leave_downloaded(ws.path(), "p.tar.002", &new2, "downloaded");
    let accept = |_: &std::path::Path| Ok(());
    cache.replace_package(&pkg, &rep(), &accept).unwrap_err();
    assert!(cached_package(ws.path(), &pkg).is_none());
    assert_eq!(std::fs::read(ws.path().join("p.tar.001")).unwrap(), new1);
    assert!(!ws.path().join("p.tar.002").exists());
}
