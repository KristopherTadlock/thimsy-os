//! Downloads against a tiny local HTTP server: resume with Range, servers
//! that ignore Range, errors, and size limits.

use crate::catalog::{Artifact, Package};
use crate::events::{MemorySink, Reporter};
use crate::fetch::Cache;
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
    /// Resumes are answered from the wrong offset.
    WrongRange,
    /// Every answer ends after this much, and every other request is
    /// refused (HTTP 503).
    Pieces(usize),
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
                (Mode::WrongRange, Some(_)) => {
                    let head = format!(
                        "HTTP/1.1 206 Partial Content\r\nContent-Length: {}\r\nContent-Range: bytes 0-{}/{}\r\nConnection: close\r\n\r\n",
                        data.len(),
                        data.len() - 1,
                        data.len()
                    );
                    s.write_all(head.as_bytes())
                        .and_then(|_| s.write_all(&data))
                }
                (Mode::Raw, _) => s.write_all(&data),
                (Mode::Pieces(_), _) if n % 2 == 1 => s.write_all(
                    b"HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                ),
                (Mode::Pieces(cut), from) => {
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
    c.read_timeout = std::time::Duration::from_millis(300);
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
    let (url, hits) = serve(data.clone(), Mode::StallAfter(100_000));
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(&ws.path().join("c"));
    let started = std::time::Instant::now();
    let p = cache.get(&art(&data, &url), &rep()).unwrap();
    assert_eq!(std::fs::read(p).unwrap(), data);
    assert_eq!(hits.load(Ordering::SeqCst), 2, "one stall, one resume");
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
    let (url, hits) = serve(data.clone(), Mode::Ranges);
    let ws = tempfile::tempdir().unwrap();
    let dir = ws.path().join("c");
    let cache = quick_cache(&dir);
    let a = art(&data, &url);
    // Longer than the file (an older, bigger version), recorded as ours.
    std::fs::write(dir.join("x.bin.partial"), pattern(250_000, 12)).unwrap();
    std::fs::write(dir.join("x.bin.partial.json"), sidecar_for(&a, &a.urls[0])).unwrap();
    assert_eq!(std::fs::read(cache.get(&a, &rep()).unwrap()).unwrap(), data);
    assert_eq!(hits.load(Ordering::SeqCst), 1);
    // A partial without a record of where it came from isn't resumed.
    std::fs::remove_file(dir.join("x.bin")).unwrap();
    std::fs::remove_file(dir.join("x.bin.ok")).unwrap();
    std::fs::write(dir.join("x.bin.partial"), pattern(50_000, 13)).unwrap();
    assert_eq!(std::fs::read(cache.get(&a, &rep()).unwrap()).unwrap(), data);
}

#[test]
fn a_resume_answered_from_the_wrong_offset_starts_over() {
    let data = pattern(200_000, 14);
    let (url, _) = serve(data.clone(), Mode::WrongRange);
    let ws = tempfile::tempdir().unwrap();
    let dir = ws.path().join("c");
    let cache = quick_cache(&dir);
    let a = art(&data, &url);
    std::fs::write(dir.join("x.bin.partial"), &data[..80_000]).unwrap();
    std::fs::write(dir.join("x.bin.partial.json"), sidecar_for(&a, &a.urls[0])).unwrap();
    assert_eq!(std::fs::read(cache.get(&a, &rep()).unwrap()).unwrap(), data);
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
    assert!(seen
        .lock()
        .unwrap()
        .iter()
        .any(|l| l == "range: bytes=200000-"));
}

#[test]
fn restarts_when_the_server_ignores_range() {
    let data = pattern(100_000, 3);
    let (url, _) = serve(data.clone(), Mode::IgnoreRanges);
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
}

#[test]
fn retries_a_cut_connection_and_resumes() {
    let data = pattern(400_000, 4);
    let (url, hits) = serve(data.clone(), Mode::CutAfter(150_000));
    let ws = tempfile::tempdir().unwrap();
    let cache = Cache::new(ws.path().join("c"), vec![]).unwrap();
    let p = cache.get(&art(&data, &url), &rep()).unwrap();
    assert_eq!(std::fs::read(p).unwrap(), data);
    assert!(hits.load(Ordering::SeqCst) >= 2);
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
    let (url, hits) = serve(data.clone(), Mode::CutAfter(150_000));
    let ws = tempfile::tempdir().unwrap();
    let dir = ws.path().join("c");
    let cache = quick_cache(&dir);
    let pkg = package(&url);
    assert!(crate::fetch::cached_package(&dir, &pkg).is_none());
    let paths = cache.download_package(&pkg, &rep()).unwrap();
    assert_eq!(std::fs::read(&paths[0]).unwrap(), data);
    let n = hits.load(Ordering::SeqCst);
    assert!(n >= 2, "cut, then resumed");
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

/// Connection losses far apart don't add up: only three attempts in a row
/// that get nothing end a download.
#[test]
fn a_long_download_survives_many_interruptions() {
    let data = pattern(200_000, 18);
    let (url, hits) = serve(data.clone(), Mode::Pieces(40_000));
    let ws = tempfile::tempdir().unwrap();
    let cache = quick_cache(ws.path());
    let a = art(&data, &url);
    assert_eq!(std::fs::read(cache.get(&a, &rep()).unwrap()).unwrap(), data);
    assert!(hits.load(Ordering::SeqCst) >= 9, "five pieces");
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
