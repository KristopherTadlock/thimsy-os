//! Small I/O helpers shared by the container code.

use anyhow::{bail, Context, Result};
use sha2::{Digest, Sha256};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::Path;

pub const CHUNK: usize = 8 << 20;

/// `YYYYMMDD-HHMMSS` (UTC) for a time in seconds since 1970.
pub fn utc_stamp(secs: u64) -> String {
    let days = (secs / 86400) as i64;
    let rest = secs % 86400;
    // Days to civil date (Howard Hinnant's algorithm).
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + i64::from(m <= 2);
    format!(
        "{y:04}{m:02}{d:02}-{:02}{:02}{:02}",
        rest / 3600,
        rest / 60 % 60,
        rest % 60
    )
}

/// `YYYY-MM-DDTHH:MM:SSZ` for a time in seconds since 1970.
pub fn utc_iso(secs: u64) -> String {
    let s = utc_stamp(secs);
    format!(
        "{}-{}-{}T{}:{}:{}Z",
        &s[0..4],
        &s[4..6],
        &s[6..8],
        &s[9..11],
        &s[11..13],
        &s[13..15]
    )
}

/// Seconds since 1970 now.
pub fn now_secs() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |d| d.as_secs())
}

/// A sha256 as 64 lowercase hex digits, or `None` if `s` isn't one
/// (upper-case hex is accepted and lowered).
pub fn normalize_sha256(s: &str) -> Option<String> {
    (s.len() == 64 && s.bytes().all(|b| b.is_ascii_hexdigit())).then(|| s.to_ascii_lowercase())
}

pub fn sha256_hex(data: &[u8]) -> String {
    hex::encode(Sha256::digest(data))
}

/// sha256 of a whole file, with progress.
pub fn sha256_file(path: &Path, mut progress: impl FnMut(u64, u64)) -> Result<String> {
    let mut f = File::open(path).with_context(|| format!("opening {}", path.display()))?;
    let total = f.metadata()?.len();
    sha256_range(&mut f, 0, total, &mut progress)
}

/// sha256 of `len` bytes of `f` starting at `offset`.
pub fn sha256_range(
    f: &mut File,
    offset: u64,
    len: u64,
    progress: &mut dyn FnMut(u64, u64),
) -> Result<String> {
    f.seek(SeekFrom::Start(offset))?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; CHUNK];
    let mut left = len;
    while left > 0 {
        let n = (left as usize).min(buf.len());
        f.read_exact(&mut buf[..n])
            .context("reading for checksum")?;
        h.update(&buf[..n]);
        left -= n as u64;
        progress(len - left, len);
    }
    Ok(hex::encode(h.finalize()))
}

/// sha256 of a whole file and, in the same pass, of each `(offset, len)`
/// range in it (ranges may overlap). Fails if a range runs past the end.
pub fn sha256_with_ranges(
    path: &Path,
    ranges: &[(u64, u64)],
    progress: &mut dyn FnMut(u64, u64),
) -> Result<(String, Vec<String>)> {
    let mut f = File::open(path).with_context(|| format!("opening {}", path.display()))?;
    let total = f.metadata()?.len();
    for &(off, len) in ranges {
        if add(off, len)? > total {
            bail!(
                "a range ({off}+{len}) runs past the end of {}",
                path.display()
            );
        }
    }
    let mut whole = Sha256::new();
    let mut parts: Vec<Sha256> = ranges.iter().map(|_| Sha256::new()).collect();
    let mut buf = vec![0u8; CHUNK];
    let mut pos = 0u64;
    while pos < total {
        let n = ((total - pos) as usize).min(buf.len());
        f.read_exact(&mut buf[..n])
            .context("reading for checksum")?;
        let chunk = &buf[..n];
        whole.update(chunk);
        let end = pos + n as u64;
        for (h, &(off, len)) in parts.iter_mut().zip(ranges) {
            let (a, b) = (off.max(pos), (off + len).min(end));
            if a < b {
                h.update(&chunk[(a - pos) as usize..(b - pos) as usize]);
            }
        }
        pos = end;
        progress(pos, total);
    }
    Ok((
        hex::encode(whole.finalize()),
        parts
            .into_iter()
            .map(|h| hex::encode(h.finalize()))
            .collect(),
    ))
}

/// Standard base64 (with padding).
pub fn base64(data: &[u8]) -> String {
    const T: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(data.len().div_ceil(3) * 4);
    for c in data.chunks(3) {
        let b = [c[0], *c.get(1).unwrap_or(&0), *c.get(2).unwrap_or(&0)];
        let n = (u32::from(b[0]) << 16) | (u32::from(b[1]) << 8) | u32::from(b[2]);
        for i in 0..4 {
            if i <= c.len() {
                out.push(T[(n >> (18 - 6 * i) & 63) as usize] as char);
            } else {
                out.push('=');
            }
        }
    }
    out
}

/// Copies `len` bytes from `src` (at its current position) to `dst`. An error
/// tells a short input from one that can't be read; the files are the
/// caller's to name.
pub fn copy_exact(
    src: &mut dyn Read,
    dst: &mut dyn Write,
    len: u64,
    progress: &mut dyn FnMut(u64),
) -> Result<()> {
    let mut buf = vec![0u8; CHUNK];
    let mut left = len;
    while left > 0 {
        let n = (left as usize).min(buf.len());
        if let Err(e) = src.read_exact(&mut buf[..n]) {
            let what = if e.kind() == std::io::ErrorKind::UnexpectedEof {
                "unexpected end of input"
            } else {
                "reading the input"
            };
            return Err(e).context(what);
        }
        dst.write_all(&buf[..n])?;
        left -= n as u64;
        progress(len - left);
    }
    Ok(())
}

pub fn read_at(f: &mut File, offset: u64, len: usize) -> Result<Vec<u8>> {
    f.seek(SeekFrom::Start(offset))?;
    let mut buf = vec![0u8; len];
    f.read_exact(&mut buf)
        .with_context(|| format!("reading {len} bytes at {offset}"))?;
    Ok(buf)
}

pub fn write_at(f: &mut File, offset: u64, data: &[u8]) -> Result<()> {
    f.seek(SeekFrom::Start(offset))?;
    f.write_all(data)?;
    Ok(())
}

/// Decodes a NUL-terminated UTF-16LE field.
pub fn utf16_field(raw: &[u8]) -> String {
    let units: Vec<u16> = raw
        .as_chunks::<2>()
        .0
        .iter()
        .map(|c| u16::from_le_bytes([c[0], c[1]]))
        .take_while(|&u| u != 0)
        .collect();
    String::from_utf16_lossy(&units)
}

pub fn u32_at(b: &[u8], off: usize) -> u32 {
    u32::from_le_bytes(b[off..off + 4].try_into().unwrap())
}
pub fn u64_at(b: &[u8], off: usize) -> u64 {
    u64::from_le_bytes(b[off..off + 8].try_into().unwrap())
}
pub fn u16_at(b: &[u8], off: usize) -> u16 {
    u16::from_le_bytes(b[off..off + 2].try_into().unwrap())
}

/// Checked `a + b` for offsets read from untrusted headers.
pub fn add(a: u64, b: u64) -> Result<u64> {
    match a.checked_add(b) {
        Some(v) => Ok(v),
        None => bail!("offset overflow ({a} + {b})"),
    }
}

/// What reading a small file on the card found.
pub(crate) enum SmallRead {
    Missing,
    Text(String),
    /// A link, FIFO, device or folder: never followed, never blocked on.
    NotRegular,
    TooLarge,
}

/// Reads a small file on the card in one open: `O_NOFOLLOW |
/// O_NONBLOCK` (a reparse point opened as itself on Windows), then
/// the handle itself must be a regular file within `cap`. Checking
/// with `symlink_metadata` and then reading by path would follow a
/// link planted after the check (or already there, for the marker)
/// and block on a FIFO; the data partition is user-writable, so
/// neither is trusted.
pub(crate) fn read_small_regular(path: &Path, cap: u64) -> std::io::Result<SmallRead> {
    let mut open = std::fs::OpenOptions::new();
    open.read(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        open.custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK);
    }
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        // FILE_FLAG_OPEN_REPARSE_POINT: open the link itself, so the
        // regular-file check below refuses it instead of following it.
        open.custom_flags(0x0020_0000);
    }
    let mut f = match open.open(path) {
        Ok(f) => f,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(SmallRead::Missing),
        // O_NOFOLLOW on a link is ELOOP: a non-regular file, not an
        // unreadable one.
        #[cfg(unix)]
        Err(e) if e.raw_os_error() == Some(libc::ELOOP) => return Ok(SmallRead::NotRegular),
        Err(e) => return Err(e),
    };
    let meta = f.metadata()?;
    if !meta.is_file() {
        return Ok(SmallRead::NotRegular);
    }
    if meta.len() > cap {
        return Ok(SmallRead::TooLarge);
    }
    let mut text = String::new();
    // The cap is checked again by the read itself: the file may grow
    // between the metadata and the read.
    std::io::Read::by_ref(&mut f)
        .take(cap + 1)
        .read_to_string(&mut text)?;
    if text.len() as u64 > cap {
        return Ok(SmallRead::TooLarge);
    }
    Ok(SmallRead::Text(text))
}

/// The name a temporary stands for: `<name>.tmp.<pid>` or
/// `<name>.tmp.<pid>-<n>`, the shape [`write_atomic`] and the storage job
/// give theirs. `None`: `name` is no such temporary.
pub(crate) fn strip_pid_tmp(name: &str) -> Option<&str> {
    let (base, tail) = name.rsplit_once(".tmp.")?;
    let (pid, retry) = match tail.split_once('-') {
        Some((pid, retry)) => (pid, Some(retry)),
        None => (tail, None),
    };
    let digits = |s: &str| !s.is_empty() && s.bytes().all(|b| b.is_ascii_digit());
    (!base.is_empty() && digits(pid) && retry.is_none_or(digits)).then_some(base)
}

/// Atomically writes a small file (write to `<name>.tmp.<pid>`, then
/// rename). `job::cache_kind` knows the temporary's shape, so `clean`
/// removes one an interrupted write leaves in the cache.
pub fn write_atomic(path: &Path, data: &[u8]) -> Result<()> {
    // Exclusive temporary: a pre-planted link at a predictable name
    // is never followed or truncated.
    let mut tmp = path.as_os_str().to_owned();
    tmp.push(format!(".tmp.{}", std::process::id()));
    let mut tmp = std::path::PathBuf::from(tmp);
    let mut f = None;
    for n in 0..16 {
        match std::fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&tmp)
        {
            Ok(file) => {
                f = Some(file);
                break;
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {
                let mut t = path.as_os_str().to_owned();
                t.push(format!(".tmp.{}-{n}", std::process::id()));
                tmp = std::path::PathBuf::from(t);
            }
            Err(e) => return Err(e.into()),
        }
    }
    let mut f =
        f.ok_or_else(|| anyhow::anyhow!("cannot create a temporary beside {}", path.display()))?;
    let result = (|| -> Result<()> {
        f.write_all(data)?;
        f.sync_all()?;
        drop(f);
        std::fs::rename(&tmp, path)?;
        #[cfg(unix)]
        if let Some(parent) = path.parent() {
            if let Ok(d) = File::open(parent) {
                let _ = d.sync_all();
            }
        }
        Ok(())
    })();
    if result.is_err() {
        let _ = std::fs::remove_file(&tmp);
    }
    result
}

pub fn human_bytes(n: u64) -> String {
    const UNITS: [&str; 5] = ["B", "KB", "MB", "GB", "TB"];
    let mut v = n as f64;
    let mut i = 0;
    while v >= 1000.0 && i < UNITS.len() - 1 {
        v /= 1000.0;
        i += 1;
    }
    if i == 0 {
        format!("{n} B")
    } else {
        format!("{v:.2} {}", UNITS[i])
    }
}

#[cfg(test)]
mod tests {
    use super::{copy_exact, strip_pid_tmp};

    /// A drive that stops reading isn't reported as a file that is too short.
    #[test]
    fn a_copy_tells_a_short_input_from_an_unreadable_one() {
        struct Unplugged;
        impl std::io::Read for Unplugged {
            fn read(&mut self, _: &mut [u8]) -> std::io::Result<usize> {
                Err(std::io::Error::other("unplugged"))
            }
        }
        let copy = |src: &mut dyn std::io::Read| {
            let err = copy_exact(src, &mut Vec::<u8>::new(), 10, &mut |_| {}).unwrap_err();
            format!("{err:#}")
        };
        assert_eq!(copy(&mut Unplugged), "reading the input: unplugged");
        let short = copy(&mut &b"short"[..]);
        assert!(short.starts_with("unexpected end of input"), "{short}");
    }

    #[test]
    fn a_temporarys_name_gives_the_file_it_stands_for() {
        for (name, base) in [
            ("game.gb.tmp.12", "game.gb"),
            ("game.gb.tmp.12-3", "game.gb"),
            ("a.tmp.1.tmp.2", "a.tmp.1"),
        ] {
            assert_eq!(strip_pid_tmp(name), Some(base), "{name}");
        }
        for name in [
            "game.gb",
            "game.gb.tmp",
            "game.gb.tmp.",
            "game.gb.tmp.abc",
            "game.gb.tmp.12-",
            "game.gb.tmp.12-x",
            "game.gb.tmp.-3",
            "game.gb.tmp.12.part",
            ".tmp.12",
        ] {
            assert_eq!(strip_pid_tmp(name), None, "{name}");
        }
    }
}
