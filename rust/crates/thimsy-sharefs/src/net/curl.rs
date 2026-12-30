// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! One libcurl handle for a share, whose connections to the server are reused (a big WebDAV upload has a handle and a
//! connection of its own), and the options every request shares: the sign-in (CURLOPT_USERNAME and CURLOPT_PASSWORD,
//! never in a URL or a log), TLS and its check, the protocols allowed (only the share's own), the time limits (10 s to
//! connect; a transfer that moves less than a byte a second for 30 s is ended, but the answer to a big WebDAV upload may
//! take longer: options.rs), and no signals (curl's resolver would otherwise use SIGALRM).
//!
//! The one file of the crate that calls libcurl, declared here by hand (rust/README.md, no outside crates): the numbers
//! are curl.h's, which its ABI never changes, and rust/abi.sh has a C compiler hold them against that header.

use std::ffi::{CStr, CString, c_char, c_int, c_long, c_uint, c_void};
use std::fs::File;
use std::io;
use std::os::unix::fs::FileExt;
use std::ptr::{null, null_mut};
use std::rc::Rc;
use std::slice;
use std::time::{Duration, Instant};

use thimsy_base::sys::{EACCES, EFBIG, EHOSTUNREACH, EIO, ENOENT, ENOSPC, ETIMEDOUT};
use thimsy_base::until_nul;

use crate::bytes;
use crate::core::options::{Options, Protocol};
use crate::core::types::{Error, classify_http_status};

/// A CURLcode.
pub type Code = c_int;
pub const OK: Code = 0;
const UNSUPPORTED_PROTOCOL: Code = 1;
const FAILED_INIT: Code = 2;
const COULDNT_RESOLVE_PROXY: Code = 5;
const COULDNT_RESOLVE_HOST: Code = 6;
const COULDNT_CONNECT: Code = 7;
pub const WEIRD_SERVER_REPLY: Code = 8;
pub const REMOTE_ACCESS_DENIED: Code = 9;
const FTP_WEIRD_PASV_REPLY: Code = 13;
const FTP_WEIRD_227_FORMAT: Code = 14;
pub const PARTIAL_FILE: Code = 18;
pub const QUOTE_ERROR: Code = 21;
const WRITE_ERROR: Code = 23;
pub const UPLOAD_FAILED: Code = 25;
const OUT_OF_MEMORY: Code = 27;
const OPERATION_TIMEDOUT: Code = 28;
const SSL_CONNECT_ERROR: Code = 35;
pub const BAD_DOWNLOAD_RESUME: Code = 36;
const ABORTED_BY_CALLBACK: Code = 42;
const TOO_MANY_REDIRECTS: Code = 47;
const GOT_NOTHING: Code = 52;
pub const SEND_ERROR: Code = 55;
const SSL_CERTPROBLEM: Code = 58;
const SSL_CIPHER: Code = 59;
const PEER_FAILED_VERIFICATION: Code = 60;
const FILESIZE_EXCEEDED: Code = 63;
const USE_SSL_FAILED: Code = 64;
const LOGIN_DENIED: Code = 67;
pub const REMOTE_DISK_FULL: Code = 70;
const SSL_CACERT_BADFILE: Code = 77;
pub const REMOTE_FILE_NOT_FOUND: Code = 78;

/// CURLoptions. By 10,000s: a long, a pointer, a function, a curl_off_t.
const OPT_LOW_SPEED_LIMIT: c_int = 19;
const OPT_LOW_SPEED_TIME: c_int = 20;
const OPT_NOPROGRESS: c_int = 43;
const OPT_NOBODY: c_int = 44;
const OPT_UPLOAD: c_int = 46;
const OPT_FOLLOWLOCATION: c_int = 52;
const OPT_SSL_VERIFYPEER: c_int = 64;
const OPT_MAXREDIRS: c_int = 68;
const OPT_FILETIME: c_int = 69;
const OPT_FRESH_CONNECT: c_int = 74;
const OPT_SSL_VERIFYHOST: c_int = 81;
const OPT_NOSIGNAL: c_int = 99;
const OPT_HTTPAUTH: c_int = 107;
const OPT_USE_SSL: c_int = 119;
const OPT_FTP_FILEMETHOD: c_int = 138;
const OPT_TIMEOUT_MS: c_int = 155;
const OPT_CONNECTTIMEOUT_MS: c_int = 156;
const OPT_POSTREDIR: c_int = 161;
const OPT_TCP_KEEPALIVE: c_int = 213;
const OPT_TCP_KEEPIDLE: c_int = 214;
const OPT_TCP_KEEPINTVL: c_int = 215;
const OPT_WRITEDATA: c_int = 10001;
const OPT_URL: c_int = 10002;
const OPT_RANGE: c_int = 10007;
const OPT_READDATA: c_int = 10009;
const OPT_ERRORBUFFER: c_int = 10010;
const OPT_POSTFIELDS: c_int = 10015;
const OPT_USERAGENT: c_int = 10018;
const OPT_HTTPHEADER: c_int = 10023;
const OPT_HEADERDATA: c_int = 10029;
const OPT_CUSTOMREQUEST: c_int = 10036;
const OPT_XFERINFODATA: c_int = 10057;
const OPT_PREQUOTE: c_int = 10093;
const OPT_SEEKDATA: c_int = 10168;
const OPT_USERNAME: c_int = 10173;
const OPT_PASSWORD: c_int = 10174;
const OPT_PROTOCOLS_STR: c_int = 10318;
const OPT_REDIR_PROTOCOLS_STR: c_int = 10319;
const OPT_WRITEFUNCTION: c_int = 20011;
const OPT_READFUNCTION: c_int = 20012;
const OPT_HEADERFUNCTION: c_int = 20079;
const OPT_SEEKFUNCTION: c_int = 20167;
const OPT_XFERINFOFUNCTION: c_int = 20219;
const OPT_INFILESIZE_LARGE: c_int = 30115;
const OPT_POSTFIELDSIZE_LARGE: c_int = 30120;

const AUTH_BASIC: c_long = 1;
const AUTH_DIGEST: c_long = 2;
/// All but the Digest of old Internet Explorers.
const AUTH_ANY: c_long = !16;
const FTPMETHOD_SINGLECWD: c_long = 3;
const USESSL_ALL: c_long = 3;
const REDIR_POST_ALL: c_long = 7;
const READFUNC_ABORT: usize = 0x1000_0000;
const SEEKFUNC_OK: c_int = 0;
const SEEKFUNC_FAIL: c_int = 1;
const ERROR_SIZE: usize = 256;

const INFO_EFFECTIVE_URL: c_int = 0x10_0001;
const INFO_RESPONSE_CODE: c_int = 0x20_0002;
const INFO_HTTPAUTH_AVAIL: c_int = 0x20_0017;
const INFO_FILETIME_T: c_int = 0x60_000e;
const INFO_CONTENT_LENGTH_DOWNLOAD_T: c_int = 0x60_000f;

const UPART_URL: c_int = 0;
const UPART_SCHEME: c_int = 1;
const UPART_HOST: c_int = 5;
const UPART_PORT: c_int = 6;
const U_DEFAULT_PORT: c_uint = 1;

/// A struct curl_slist, which only curl looks into.
type List = *mut c_void;

#[link(name = "curl")]
unsafe extern "C" {
    fn curl_easy_cleanup(h: *mut c_void);
    fn curl_easy_getinfo(h: *mut c_void, info: c_int, ...) -> Code;
    fn curl_easy_init() -> *mut c_void;
    fn curl_easy_perform(h: *mut c_void) -> Code;
    fn curl_easy_reset(h: *mut c_void);
    fn curl_easy_setopt(h: *mut c_void, option: c_int, ...) -> Code;
    fn curl_easy_strerror(code: Code) -> *const c_char;
    fn curl_free(p: *mut c_void);
    fn curl_slist_append(list: List, text: *const c_char) -> List;
    fn curl_slist_free_all(list: List);
    fn curl_url() -> *mut c_void;
    fn curl_url_cleanup(u: *mut c_void);
    fn curl_url_get(u: *const c_void, part: c_int, out: *mut *mut c_char, flags: c_uint) -> c_int;
    fn curl_url_set(u: *mut c_void, part: c_int, text: *const c_char, flags: c_uint) -> c_int;
}

/// What is asked of the server.
#[derive(Default)]
pub struct Request<'a> {
    pub url: Vec<u8>,
    /// "" for GET (HTTP) or the transfer (FTP)
    pub method: &'static str,
    pub headers: Vec<Vec<u8>>,
    /// sent as the request body (PROPFIND)
    pub body: Option<&'static str>,
    /// PUT (HTTP) or STOR (FTP): so many bytes from the file's start
    pub upload: Option<(&'a File, u64)>,
    /// no transfer: FTP commands only, an HTTP request without a body back
    pub no_body: bool,
    /// The first byte and the last. From an HTTP server that ignores it and sends the whole file, the part is taken.
    pub range: Option<(u64, u64)>,
    /// keep at most this much of the answer
    pub limit: Option<usize>,
    /// FTP commands, sent once curl is in the URL's folder (CURLOPT_PREQUOTE). Not CURLOPT_QUOTE, which sends them before
    /// that: a kept connection is then still in the last request's folder.
    pub commands: Vec<Vec<u8>>,
    /// FTP: the server's reply lines into `Response::replies`
    pub keep_replies: bool,
    /// FTP, with `no_body`: the file's size and time into `Response`
    pub attributes: bool,
    /// 0: only the low-speed limit
    pub timeout_ms: c_long,
}

/// Where redirects led: "https://nas:443".
pub struct Moved {
    pub to: Vec<u8>,
    /// the scheme and the port are the URL's own
    pub only_host: bool,
}

#[derive(Default)]
pub struct Response {
    pub code: Code,
    /// HTTP status, or FTP's last reply code
    pub status: i64,
    pub body: Vec<u8>,
    /// with `keep_replies`
    pub replies: Vec<u8>,
    /// with `attributes`, when the server said it
    pub size: Option<u64>,
    /// with `attributes`; 0 or less: not known
    pub mtime: i64,
    /// WebDAV: set when redirects led to another scheme, host or port than the URL's: curl leaves the sign-in out there.
    pub moved: Option<Moved>,
    /// curl's message, for the log
    pub error: Vec<u8>,
    /// the sign-in methods the server offered
    offered: c_long,
}

/// Where an answer goes: past what a server that ignored the range sent before it, and no more than the limit (the
/// transfer is then ended).
struct Sink {
    handle: *mut c_void,
    out: Vec<u8>,
    /// a range was asked for of an HTTP server, and nothing came yet
    unchecked_from: Option<u64>,
    skip: u64,
    limit: usize,
    full: bool,
}

/// What curl hands a callback; for no bytes its pointer may be null.
///
/// # Safety
///
/// `length` bytes at `data`, there for as long as the slice is used.
unsafe fn lent<'a>(data: *const u8, length: usize) -> &'a [u8] {
    if length == 0 {
        return &[];
    }
    // SAFETY: the caller's.
    unsafe { slice::from_raw_parts(data, length) }
}

/// # Safety
///
/// As curl calls it: `count` bytes at `data`, and `sink` is a Sink.
unsafe extern "C" fn on_data(
    data: *const u8,
    size: usize,
    count: usize,
    sink: *mut c_void,
) -> usize {
    // SAFETY: the caller's; perform lends it to curl alone until the transfer is over.
    let (sink, data) = unsafe { (&mut *sink.cast::<Sink>(), lent(data, size * count)) };
    if let Some(start) = sink.unchecked_from.take()
        // SAFETY: the handle that this transfer runs on; curl allows getinfo in a callback.
        && unsafe { long_info(sink.handle, INFO_RESPONSE_CODE) } == 200
    {
        sink.skip = start; // 200 to a Range request: the whole file follows
    }
    let skipped = sink.skip.min(data.len() as u64) as usize;
    sink.skip -= skipped as u64;
    let wanted = &data[skipped..];
    let room = sink.limit.saturating_sub(sink.out.len());
    if wanted.len() > room {
        sink.out.extend_from_slice(&wanted[..room]);
        sink.full = true;
        return 0; // enough: curl ends the transfer (WRITE_ERROR, read as done)
    }
    sink.out.extend_from_slice(wanted);
    data.len()
}

/// Far more replies than any request here gets are dropped.
const MOST_REPLIES: usize = 64 * 1024;

/// FTP's replies, a line a call.
///
/// # Safety
///
/// As curl calls it: `count` bytes at `data`, and `replies` is a Vec<u8>.
unsafe extern "C" fn on_reply(
    data: *const u8,
    size: usize,
    count: usize,
    replies: *mut c_void,
) -> usize {
    // SAFETY: the caller's; perform lends it to curl alone until the transfer is over.
    let (replies, data) = unsafe { (&mut *replies.cast::<Vec<u8>>(), lent(data, size * count)) };
    if replies.len() + data.len() <= MOST_REPLIES {
        replies.extend_from_slice(data);
    }
    data.len()
}

/// An upload's source: the spool file from its start.
struct Source<'a> {
    file: &'a File,
    off: u64,
    size: u64,
    /// The rest is a big upload's, for `on_progress`.
    quiet: Duration,
    moved_at: Instant,
    sent: i64,
    stalled: bool,
}

/// # Safety
///
/// As curl calls it: room for `count` bytes at `buffer`, and `source` is a Source.
unsafe extern "C" fn on_upload(
    buffer: *mut u8,
    size: usize,
    count: usize,
    source: *mut c_void,
) -> usize {
    // SAFETY: the caller's; perform lends it to curl alone until the transfer is over. The buffer is curl's own, never
    // null, and only the read below writes it.
    let (source, buffer) = unsafe {
        (
            &mut *source.cast::<Source>(),
            slice::from_raw_parts_mut(buffer, size * count),
        )
    };
    let left = source.size.saturating_sub(source.off);
    if left == 0 {
        return 0;
    }
    let want = left.min(buffer.len() as u64) as usize;
    loop {
        match source.file.read_at(&mut buffer[..want], source.off) {
            Ok(n) => {
                source.off += n as u64;
                return n;
            }
            Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
            Err(_) => return READFUNC_ABORT,
        }
    }
}

/// Back to where curl asks: a kept connection the server closed just as the upload began, or a redirect, makes it send
/// the body once more. Without this such an upload (a save) fails.
///
/// # Safety
///
/// As curl calls it: `source` is a Source.
unsafe extern "C" fn on_seek(source: *mut c_void, offset: i64, origin: c_int) -> c_int {
    const SEEK_SET: c_int = 0;
    // SAFETY: the caller's; perform lends it to curl alone until the transfer is over.
    let source = unsafe { &mut *source.cast::<Source>() };
    match u64::try_from(offset) {
        Ok(offset) if origin == SEEK_SET => {
            source.off = offset;
            SEEKFUNC_OK
        }
        _ => SEEKFUNC_FAIL,
    }
}

/// Called about once a second, also while nothing moves. The longer wait of a big upload is for the answer alone: a
/// server that stops in the middle of the file is gone after the usual time.
///
/// # Safety
///
/// As curl calls it: `source` is a Source.
unsafe extern "C" fn on_progress(source: *mut c_void, _: i64, _: i64, _: i64, sent: i64) -> c_int {
    // SAFETY: the caller's; perform lends it to curl alone until the transfer is over.
    let source = unsafe { &mut *source.cast::<Source>() };
    if sent != source.sent || source.off >= source.size {
        source.sent = sent;
        source.moved_at = Instant::now();
        return 0;
    }
    if source.moved_at.elapsed() < source.quiet {
        return 0;
    }
    source.stalled = true;
    1 // curl ends the transfer (ABORTED_BY_CALLBACK, read as a time-out)
}

/// 0 when curl has no answer.
///
/// # Safety
///
/// `h` is an easy handle, and `info` one that gives a long.
unsafe fn long_info(h: *mut c_void, info: c_int) -> c_long {
    let mut value: c_long = 0;
    // SAFETY: the caller's; curl writes one long.
    unsafe { curl_easy_getinfo(h, info, &raw mut value) };
    value
}

/// A text for C, which would end it at a NUL.
fn c_text(text: &[u8]) -> CString {
    CString::new(until_nul(text)).unwrap_or_default()
}

/// "https://nas:443", with the port also where the URL leaves it out, and the same without the host. None for what is no
/// URL.
fn origin(url: &CStr) -> Option<(Vec<u8>, Vec<u8>)> {
    // SAFETY: a new URL handle or null, which every use below is checked for, and which is freed once at the end. A part
    // that curl_url_get gives is a string of its own that is freed after it was copied.
    unsafe {
        let u = curl_url();
        if u.is_null() {
            return None;
        }
        let get = |part, flags| {
            let mut text: *mut c_char = null_mut();
            if curl_url_get(u, part, &raw mut text, flags) != 0 || text.is_null() {
                return None;
            }
            let copy = CStr::from_ptr(text).to_bytes().to_vec();
            curl_free(text.cast());
            Some(copy)
        };
        let parts = (curl_url_set(u, UPART_URL, url.as_ptr(), 0) == 0)
            .then(|| {
                Some((
                    get(UPART_SCHEME, 0)?,
                    get(UPART_HOST, 0)?,
                    get(UPART_PORT, U_DEFAULT_PORT)?,
                ))
            })
            .flatten();
        curl_url_cleanup(u);
        let (scheme, host, port) = parts?;
        Some((
            bytes!(scheme, "://", host, ":", port),
            bytes!(scheme, ":", port),
        ))
    }
}

/// Whether a redirect took the sign-in's place away: another scheme, host or port at the end than at the start.
fn moved(from: &CStr, last: &CStr) -> Option<Moved> {
    if from == last {
        return None;
    }
    let (start, service) = origin(from).unwrap_or_default();
    let (to, end_service) = origin(last).unwrap_or_default();
    (!to.eq_ignore_ascii_case(&start)).then(|| Moved {
        only_host: end_service.eq_ignore_ascii_case(&service),
        to,
    })
}

/// A handle with one request's options. When it goes, curl forgets them, and with them its pointers into the request's
/// texts and buffers; its connections stay.
struct Setup {
    handle: *mut c_void,
    lists: Vec<List>,
}

impl Setup {
    fn number(&mut self, option: c_int, value: c_long) {
        // SAFETY: an easy handle, and an option (below 10,000) that takes a long.
        unsafe { curl_easy_setopt(self.handle, option, value) };
    }

    fn size(&mut self, option: c_int, value: u64) {
        // SAFETY: an easy handle, and an option (30,000 on) that takes a curl_off_t, 64 bits.
        unsafe { curl_easy_setopt(self.handle, option, value as i64) };
    }

    /// Of an option whose text curl copies.
    fn text(&mut self, option: c_int, value: &CStr) {
        // SAFETY: an easy handle, and an option that takes a string with its NUL.
        unsafe { curl_easy_setopt(self.handle, option, value.as_ptr()) };
    }

    /// False when there is no memory for it.
    fn list(&mut self, option: c_int, texts: &[Vec<u8>]) -> bool {
        let mut list: List = null_mut();
        for text in texts {
            // SAFETY: null or a list that curl made; it copies the text.
            let longer = unsafe { curl_slist_append(list, c_text(text).as_ptr()) };
            if longer.is_null() {
                // SAFETY: as above, and nothing has it.
                unsafe { curl_slist_free_all(list) };
                return false;
            }
            list = longer;
        }
        if !list.is_null() {
            // SAFETY: an easy handle and a list, which is freed only once curl has forgotten it (the drop).
            unsafe { curl_easy_setopt(self.handle, option, list) };
            self.lists.push(list);
        }
        true
    }
}

impl Drop for Setup {
    fn drop(&mut self) {
        // SAFETY: an easy handle that no transfer runs on; after the reset nothing has the lists.
        unsafe {
            curl_easy_reset(self.handle);
            for list in &self.lists {
                curl_slist_free_all(*list);
            }
        }
    }
}

pub struct Curl {
    /// null when curl could not start
    handle: *mut c_void,
    options: Rc<Options>,
    auth: c_long,
    /// made for one big upload
    own: bool,
    /// The last request was a read that had nothing to send, at a file's end or past it. curl then gives the transfer up
    /// (ABOR) and keeps the connection without waiting for the server's reply to that, which the next request could take
    /// for its own and fail.
    reply_due: bool,
}

impl Curl {
    pub fn new(options: Rc<Options>) -> Self {
        Self {
            // SAFETY: it starts the library too the first time, as the program has one thread.
            handle: unsafe { curl_easy_init() },
            options,
            auth: AUTH_ANY,
            own: false,
            reply_due: false,
        }
    }

    pub fn works(&self) -> bool {
        !self.handle.is_null()
    }

    /// After the first answer that asked for a sign-in method: use just the server's own (Basic when it offers it, else
    /// Digest, else what curl chooses), so later requests do not each try first without one.
    pub fn settle_auth(&mut self, first: &Response) {
        for method in [AUTH_BASIC, AUTH_DIGEST] {
            if first.offered & method != 0 {
                self.auth = method;
                return;
            }
        }
    }

    pub fn perform(&mut self, r: &Request) -> Response {
        if self.handle.is_null() {
            return Response {
                code: FAILED_INIT,
                error: b"curl_easy_init failed".to_vec(),
                ..Response::default()
            };
        }
        let o = Rc::clone(&self.options);
        let ftp = o.protocol == Protocol::Ftp;
        // FTP needs no more: its server writes the file as it comes, and curl waits a minute for the reply.
        let more = match r.upload {
            Some((_, size)) if !ftp => size / o.quiet_step,
            _ => 0,
        };
        if more > 0 && !self.own {
            // On a connection of its own, for the keepalive below: curl sets that only on a new one, and an idle share
            // must not send probes. CURLOPT_FRESH_CONNECT is not enough: with Digest the server refuses the first try,
            // and curl sends the file over a connection it kept from before.
            let mut own = Self::new(o);
            own.auth = self.auth;
            own.own = true;
            return own.perform(r);
        }

        // What curl is lent. All of it is dropped after `s`, as it is declared before.
        let mut message: [c_char; ERROR_SIZE] = [0; ERROR_SIZE];
        let mut replies: Vec<u8> = vec![];
        let mut source = r.upload.map(|(file, size)| Source {
            file,
            off: 0,
            size,
            quiet: Duration::from_secs(o.quiet_s.into()),
            moved_at: Instant::now(),
            sent: 0,
            stalled: false,
        });
        let mut sink = Sink {
            handle: self.handle,
            out: vec![],
            unchecked_from: r.range.filter(|_| !ftp).map(|(first, _)| first),
            skip: 0,
            limit: r.limit.unwrap_or(usize::MAX),
            full: false,
        };
        let url = c_text(&r.url);
        let mut s = Setup {
            handle: self.handle,
            lists: vec![],
        };

        s.text(OPT_URL, &url);
        s.number(OPT_NOSIGNAL, 1);
        s.text(OPT_USERAGENT, c"thimsy-sharefs/1");
        s.number(OPT_CONNECTTIMEOUT_MS, 10000);
        s.number(OPT_LOW_SPEED_LIMIT, 1);
        s.number(
            OPT_LOW_SPEED_TIME,
            i64::from(o.quiet_s).saturating_add_unsigned(more),
        );
        if r.timeout_ms > 0 {
            s.number(OPT_TIMEOUT_MS, r.timeout_ms);
        }
        // Only the share's own protocols, redirects included.
        let protocols = if ftp { c"ftp,ftps" } else { c"http,https" };
        s.text(OPT_PROTOCOLS_STR, protocols);
        s.text(OPT_REDIR_PROTOCOLS_STR, protocols);
        if !o.user.is_empty() {
            s.text(OPT_USERNAME, &c_text(&o.user));
            s.text(OPT_PASSWORD, o.password.as_c_str());
            if !ftp {
                s.number(OPT_HTTPAUTH, self.auth);
            }
        }
        if ftp {
            // One CWD to the folder, then the command on the name.
            s.number(OPT_FTP_FILEMETHOD, FTPMETHOD_SINGLECWD);
            if self.reply_due {
                // Once the reply is there, curl sees that the connection is of no use.
                s.number(OPT_FRESH_CONNECT, 1);
            }
        } else {
            s.number(OPT_FOLLOWLOCATION, 1);
            s.number(OPT_MAXREDIRS, 3);
            // A PROPFIND sent to a folder's name without its "/" is often redirected to it: keep the method's body on
            // the second request.
            s.number(OPT_POSTREDIR, REDIR_POST_ALL);
        }
        if o.tls {
            // FTP on any port but 990: AUTH TLS before the sign-in, required for the whole session.
            if ftp && o.port != 990 {
                s.number(OPT_USE_SSL, USESSL_ALL);
            }
            s.number(OPT_SSL_VERIFYPEER, if o.insecure { 0 } else { 1 });
            s.number(OPT_SSL_VERIFYHOST, if o.insecure { 0 } else { 2 });
        }
        if !r.method.is_empty() {
            s.text(OPT_CUSTOMREQUEST, &c_text(r.method.as_bytes()));
        }
        if !s.list(OPT_HTTPHEADER, &r.headers) || !s.list(OPT_PREQUOTE, &r.commands) {
            return Response {
                code: OUT_OF_MEMORY,
                error: b"out of memory".to_vec(),
                ..Response::default()
            };
        }
        if r.no_body {
            s.number(OPT_NOBODY, 1);
        }
        if r.attributes {
            s.number(OPT_FILETIME, 1); // MDTM, beside the SIZE it asks anyway
        }
        if let Some((first, last)) = r.range {
            s.text(OPT_RANGE, &c_text(format!("{first}-{last}").as_bytes()));
        }
        // SAFETY: an easy handle; each option takes what it is given here, a pointer or a function that curl calls as
        // the function's own comment says. The memory behind each pointer lives until `s` is dropped, when curl forgets
        // it, and is not touched before the transfer is over.
        let (code, last) = unsafe {
            let h = s.handle;
            type Transfer = unsafe extern "C" fn(*const u8, usize, usize, *mut c_void) -> usize;
            curl_easy_setopt(h, OPT_ERRORBUFFER, message.as_mut_ptr());
            if r.keep_replies {
                curl_easy_setopt(h, OPT_HEADERFUNCTION, on_reply as Transfer);
                curl_easy_setopt(h, OPT_HEADERDATA, &raw mut replies);
            }
            if let Some(body) = r.body {
                curl_easy_setopt(h, OPT_POSTFIELDS, body.as_ptr());
                s.size(OPT_POSTFIELDSIZE_LARGE, body.len() as u64);
            }
            if let Some(source) = &mut source {
                let size = source.size;
                let source: *mut Source = source;
                s.number(OPT_UPLOAD, 1);
                curl_easy_setopt(
                    h,
                    OPT_READFUNCTION,
                    on_upload as unsafe extern "C" fn(*mut u8, usize, usize, *mut c_void) -> usize,
                );
                curl_easy_setopt(h, OPT_READDATA, source);
                curl_easy_setopt(
                    h,
                    OPT_SEEKFUNCTION,
                    on_seek as unsafe extern "C" fn(*mut c_void, i64, c_int) -> c_int,
                );
                curl_easy_setopt(h, OPT_SEEKDATA, source);
                s.size(OPT_INFILESIZE_LARGE, size);
                if more > 0 {
                    s.number(OPT_NOPROGRESS, 0);
                    curl_easy_setopt(
                        h,
                        OPT_XFERINFOFUNCTION,
                        on_progress
                            as unsafe extern "C" fn(*mut c_void, i64, i64, i64, i64) -> c_int,
                    );
                    curl_easy_setopt(h, OPT_XFERINFODATA, source);
                    // While the answer is awaited the kernel asks the server's whether it is still there: one that was
                    // switched off, or Wi-Fi that went, ends the wait after about a minute (10 s, then the kernel's 9
                    // probes 5 s apart).
                    s.number(OPT_TCP_KEEPALIVE, 1);
                    s.number(OPT_TCP_KEEPIDLE, 10);
                    s.number(OPT_TCP_KEEPINTVL, 5);
                }
            }
            curl_easy_setopt(h, OPT_WRITEFUNCTION, on_data as Transfer);
            curl_easy_setopt(h, OPT_WRITEDATA, &raw mut sink);

            let code = curl_easy_perform(h);
            let mut last: *const c_char = null();
            curl_easy_getinfo(h, INFO_EFFECTIVE_URL, &raw mut last);
            // curl's own string until the next transfer or the reset.
            let last = (!last.is_null()).then(|| CStr::from_ptr(last).to_owned());
            (code, last)
        };
        let code = match code {
            WRITE_ERROR if sink.full => OK,
            ABORTED_BY_CALLBACK if source.as_ref().is_some_and(|s| s.stalled) => OPERATION_TIMEDOUT,
            other => other,
        };
        let (mut size, mut mtime) = (-1i64, -1i64);
        // SAFETY: an easy handle, and infos that give a long or a curl_off_t.
        let (status, offered) = unsafe {
            if r.attributes && code == OK {
                curl_easy_getinfo(s.handle, INFO_CONTENT_LENGTH_DOWNLOAD_T, &raw mut size);
                curl_easy_getinfo(s.handle, INFO_FILETIME_T, &raw mut mtime);
            }
            (
                long_info(s.handle, INFO_RESPONSE_CODE),
                long_info(s.handle, INFO_HTTPAUTH_AVAIL),
            )
        };
        drop(s);
        self.reply_due = ftp
            && r.range.is_some()
            && matches!(code, OK | BAD_DOWNLOAD_RESUME)
            && sink.out.is_empty();
        // SAFETY: curl ends its message with a NUL within the buffer, which began as zeros; strerror's is a constant.
        let error = unsafe {
            if message[0] != 0 {
                CStr::from_ptr(message.as_ptr())
            } else {
                CStr::from_ptr(curl_easy_strerror(code))
            }
        };
        Response {
            code,
            status,
            body: sink.out,
            replies,
            size: u64::try_from(size).ok(),
            mtime,
            moved: last.filter(|_| !ftp).and_then(|last| moved(&url, &last)),
            error: error.to_bytes().to_vec(),
            offered,
        }
    }
}

impl Drop for Curl {
    fn drop(&mut self) {
        if !self.handle.is_null() {
            // SAFETY: made by curl_easy_init, and not used after this.
            unsafe { curl_easy_cleanup(self.handle) };
        }
    }
}

/// What a request means while reaching the share (curl's code, then the HTTP status).
pub fn classify(code: Code, status: i64) -> Result<(), Error> {
    Err(match code {
        OK => return classify_http_status(status),
        COULDNT_RESOLVE_HOST | COULDNT_RESOLVE_PROXY | COULDNT_CONNECT | OPERATION_TIMEDOUT => {
            Error::Unreachable
        }
        LOGIN_DENIED => Error::SignIn,
        PEER_FAILED_VERIFICATION => Error::Certificate,
        SSL_CONNECT_ERROR | USE_SSL_FAILED | SSL_CERTPROBLEM | SSL_CIPHER | SSL_CACERT_BADFILE => {
            Error::Tls
        }
        // FTP: the folder could not be entered.
        REMOTE_ACCESS_DENIED | REMOTE_FILE_NOT_FOUND => Error::NotFound,
        WEIRD_SERVER_REPLY | UNSUPPORTED_PROTOCOL | GOT_NOTHING | FTP_WEIRD_PASV_REPLY
        | FTP_WEIRD_227_FORMAT | TOO_MANY_REDIRECTS => Error::Protocol,
        _ => Error::Failed,
    })
}

/// An errno for a request that failed.
pub fn errno_for(code: Code) -> i32 {
    match code {
        COULDNT_RESOLVE_HOST | COULDNT_CONNECT => EHOSTUNREACH,
        OPERATION_TIMEDOUT => ETIMEDOUT,
        LOGIN_DENIED | REMOTE_ACCESS_DENIED => EACCES,
        REMOTE_FILE_NOT_FOUND => ENOENT,
        REMOTE_DISK_FULL => ENOSPC,
        FILESIZE_EXCEEDED => EFBIG,
        _ => EIO,
    }
}
