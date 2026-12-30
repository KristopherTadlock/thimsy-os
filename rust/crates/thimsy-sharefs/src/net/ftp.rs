// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! FTP and FTPS: MLSD for listings (LIST where the server does not know it), RETR from an offset (REST) for reads, STOR
//! for a whole file, and MKD, DELE, RMD, RNFR and RNTO as commands. Paths are relative to the folder the server signs
//! the user in to. A name with a line break is refused (EINVAL): it would end the command early.
//!
//! A file that is there is not stored over: a STOR empties it first, and has no length, so when the connection breaks
//! the server takes the part it got for the whole file. The new content goes into ".<name>.thimsy-part" beside it, which
//! then takes its name (store_beside.rs). One that never got there whole stays for the next store of that file to write
//! over.
//!
//! A link is shown as what it points to, which takes a request or two for each link and none for anything else. DELE,
//! RNFR and RNTO act on the link itself; RETR and STOR go through it.

use std::ffi::c_long;
use std::rc::Rc;
use std::time::{SystemTime, UNIX_EPOCH};

use thimsy_base::sys::{EACCES, EBUSY, EINVAL, EIO, ENOENT, ENOSPC};

use crate::bytes;
use crate::core::backend::{Backend, Space, Unreached, Upload};
use crate::core::ftp_links::{FtpLinks, pwd_folder};
use crate::core::ftp_list::{Padding, has_reply, parse_list, parse_mlsd};
use crate::core::options::Options;
use crate::core::store_beside::{Step, StoreBeside, StoreSteps, Undone};
use crate::core::types::{Entry, Error, Result, ftp_refuses_name, ftp_says_full};
use crate::core::url::{Endpoint, base_name, child_path, parent_path, split_path};
use crate::net::curl::{self, Code, Curl, Request, Response};

/// How long a server may take to say what one link points to.
const LINK_MS: c_long = 10000;

/// Whether the names of a path can be in a command.
fn good(path: &[u8]) -> Result<()> {
    if path.iter().any(|c| matches!(c, b'\r' | b'\n')) {
        return Err(EINVAL);
    }
    Ok(())
}

/// A refused command's reply as an errno.
fn errno_for_reply(reply: i64) -> i32 {
    match reply {
        450 => EBUSY,        // file unavailable (busy)
        530 | 550 => EACCES, // not signed in; not allowed (or no such file: checked before)
        452 | 552 => ENOSPC, // storage exceeded
        553 => EINVAL,       // name not allowed
        _ => EIO,
    }
}

fn refused(code: Code) -> bool {
    matches!(
        code,
        curl::REMOTE_FILE_NOT_FOUND | curl::REMOTE_ACCESS_DENIED
    )
}

/// What commands came to.
fn result(r: &Response) -> Result<()> {
    match r.code {
        curl::OK => Ok(()),
        curl::QUOTE_ERROR => Err(errno_for_reply(r.status)),
        other => Err(curl::errno_for(other)),
    }
}

/// The same for a step of a store.
fn step(r: &Response) -> Step {
    result(r).map_err(|e| {
        if r.code == curl::QUOTE_ERROR {
            Undone::Refused(e)
        } else {
            Undone::Failed(e)
        }
    })
}

pub struct FtpBackend {
    endpoint: Endpoint,
    curl: Curl,
    /// None: not known yet
    knows_mlsd: Option<bool>,
    /// LIST's blanks before every name
    padding: Padding,
    links: FtpLinks,
    beside: StoreBeside,
}

impl FtpBackend {
    pub fn new(o: Rc<Options>) -> Self {
        Self {
            endpoint: Endpoint::new(&o),
            curl: Curl::new(o),
            knows_mlsd: None,
            padding: None,
            links: FtpLinks::default(),
            beside: StoreBeside::default(),
        }
    }

    /// A command with the path it is about.
    fn command(&self, verb: &str, path: &[u8]) -> Vec<u8> {
        bytes!(verb, " ", self.endpoint.ftp_command_path(path))
    }

    /// Commands only, no transfer, from the sign-in folder: the URL names no folder, so curl first goes back there from
    /// wherever the last request was. The commands' paths are relative to it.
    fn commands(&mut self, commands: Vec<Vec<u8>>, keep_replies: bool) -> Response {
        self.curl.perform(&Request {
            url: bytes!(self.endpoint.server(), "/"),
            commands,
            no_body: true,
            keep_replies,
            ..Request::default()
        })
    }

    fn one_command(&mut self, verb: &str, path: &[u8]) -> Result<()> {
        good(path)?;
        let command = self.command(verb, path);
        result(&self.commands(vec![command], false))
    }

    /// RNFR and RNTO. The answer to the last command that was sent.
    fn move_to(&mut self, from: &[u8], to: &[u8], replace: bool) -> Response {
        let old_name = self.command("RNFR", from);
        let new_name = self.command("RNTO", to);
        let r = self.commands(vec![old_name.clone(), new_name.clone()], true);
        // Some servers refuse to rename onto a file that exists: take it away, then rename. If the rename still fails,
        // the file being renamed is still there under its old name. Only when the server took the old name (350) and
        // refused the new one: with the old name gone, or no answer to the rename (it may be done), the file taken away
        // could be the only one. All in one go, so there is no file under that name for as short as can be; a refused
        // command ends it.
        if !replace || r.code != curl::QUOTE_ERROR || !has_reply(&r.replies, "350") {
            return r;
        }
        let away = self.command("DELE", to);
        self.commands(vec![away, old_name, new_name], true)
    }

    /// As the server has it, links not followed yet.
    fn listing(&mut self, dir: &[u8]) -> std::result::Result<Vec<Entry>, Box<Response>> {
        let mut request = Request {
            url: self.endpoint.url(dir, true),
            ..Request::default()
        };
        if self.knows_mlsd != Some(false) {
            request.method = "MLSD";
            let r = self.curl.perform(&request);
            if r.code == curl::OK {
                self.knows_mlsd = Some(true);
                return Ok(parse_mlsd(&r.body));
            }
            let other_reason = matches!(
                curl::classify(r.code, r.status),
                Err(Error::Unreachable
                    | Error::SignIn
                    | Error::Tls
                    | Error::Certificate
                    | Error::NotFound)
            );
            if self.knows_mlsd == Some(true) || other_reason {
                return Err(r.into());
            }
            self.knows_mlsd = Some(false); // LIST from now on
            request.method = "";
        }
        let r = self.curl.perform(&request);
        if r.code != curl::OK {
            return Err(r.into());
        }
        let now = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(0, |t| t.as_secs() as i64);
        Ok(parse_list(&r.body, now, &mut self.padding))
    }

    /// Makes a link's entry that of the file or folder it points to. ENOENT when there is none to show: it points to
    /// nothing, leads round in a circle, or the server refuses it. No answer at all is an error, for the listing too:
    /// were the link of a save left out then, a program would take the save for missing and start a new one over it.
    fn follow(&mut self, dir: &[u8], e: &mut Entry) -> Result<()> {
        let path = child_path(dir, &e.name);
        let place = match self.enter(&path) {
            Err(ENOENT) => return self.attributes(&path, e),
            other => other?,
        };
        if self.links.base.is_none() {
            self.links.base = self.enter(b"/")?;
        }
        if !self.links.follow(dir, &e.name, place.as_deref()) {
            return Err(ENOENT);
        }
        e.dir = true;
        e.size = 0;
        Ok(())
    }

    /// A file's size and time, asked by its name. ENOENT: the server has none there, refuses it, or does not say its
    /// size.
    fn attributes(&mut self, path: &[u8], e: &mut Entry) -> Result<()> {
        let r = self.curl.perform(&Request {
            url: self.endpoint.url(path, false),
            no_body: true,
            attributes: true,
            timeout_ms: LINK_MS,
            ..Request::default()
        });
        if refused(r.code) {
            return Err(ENOENT);
        }
        if r.code != curl::OK {
            return Err(curl::errno_for(r.code));
        }
        e.size = r.size.ok_or(ENOENT)?; // with no size it would read as an empty file
        // The target's time: by it a program, and the kernel's cache, see that the file changed.
        if r.mtime > 0 {
            e.mtime = r.mtime;
        }
        Ok(())
    }

    /// Goes into a folder and asks where that is on the server (None when it does not say). ENOENT: not a folder, or not
    /// one the server lets the user into.
    fn enter(&mut self, path: &[u8]) -> Result<Option<Vec<u8>>> {
        let r = self.curl.perform(&Request {
            url: self.endpoint.url(path, true),
            no_body: true,
            commands: vec![b"PWD".to_vec()],
            keep_replies: true,
            timeout_ms: LINK_MS,
            ..Request::default()
        });
        match r.code {
            curl::OK => Ok(pwd_folder(&r.replies)),
            curl::QUOTE_ERROR => Ok(None),
            curl::REMOTE_ACCESS_DENIED => Err(ENOENT),
            other => Err(curl::errno_for(other)),
        }
    }
}

impl StoreSteps for FtpBackend {
    fn put(&mut self, path: &[u8], u: Upload) -> Step {
        let r = self.curl.perform(&Request {
            url: self.endpoint.url(path, false),
            upload: Some((u.file, u.size)),
            keep_replies: true,
            ..Request::default()
        });
        // The server's own no, before the content (UPLOAD_FAILED) or after it. When it closes the data connection in the
        // middle, curl does not wait for the reply that says why.
        let to_the_name = r.code == curl::UPLOAD_FAILED;
        let to_the_content = matches!(r.code, curl::PARTIAL_FILE | curl::WEIRD_SERVER_REPLY);
        let full = || matches!(r.status, 452 | 552) || ftp_says_full(&r.replies);
        Err(match r.code {
            curl::OK => return Ok(()),
            curl::REMOTE_DISK_FULL => Undone::NoRoom(ENOSPC),
            _ if (to_the_name || to_the_content) && full() => Undone::NoRoom(ENOSPC),
            _ if to_the_name && ftp_refuses_name(r.status) => {
                Undone::Refused(errno_for_reply(r.status))
            }
            _ if to_the_name => Undone::Failed(errno_for_reply(r.status)),
            _ if to_the_content || r.code == curl::SEND_ERROR => {
                Undone::CutShort(curl::errno_for(r.code))
            }
            _ => Undone::Failed(curl::errno_for(r.code)),
        })
    }

    fn move_over(&mut self, from: &[u8], to: &[u8]) -> Step {
        step(&self.move_to(from, to, true))
    }

    fn drop_file(&mut self, path: &[u8]) -> Step {
        let command = self.command("DELE", path);
        let r = self.commands(vec![command], true);
        match step(&r) {
            Err(Undone::Refused(e)) if r.status < 500 => Err(Undone::Failed(e)), // a 4xx: not now
            other => other,
        }
    }

    /// SIZE first: some servers' listings leave out names that begin with a dot (vsftpd). The listing then, as SIZE can
    /// fail for a file that is in use.
    fn look(&mut self, path: &[u8]) -> Result<u64> {
        let mut e = Entry::default();
        match self.attributes(path, &mut e) {
            Err(ENOENT) => e = self.stat(path)?,
            other => other?,
        }
        Ok(e.size)
    }
}

impl Backend for FtpBackend {
    fn probe(&mut self) -> std::result::Result<(), Unreached> {
        if !self.curl.works() {
            return Err(Unreached {
                error: Error::Failed,
                detail: b"libcurl could not start".to_vec(),
            });
        }
        let Err(last) = self.listing(b"/") else {
            return Ok(());
        };
        Err(Unreached {
            error: curl::classify(last.code, last.status)
                .err()
                .unwrap_or(Error::Failed),
            detail: bytes!(
                last.error,
                format!(" (reply {}) from ", last.status),
                self.endpoint.url(b"/", true)
            ),
        })
    }

    fn stat(&mut self, path: &[u8]) -> Result<Entry> {
        good(path)?;
        if split_path(path).next().is_none() {
            return Ok(Entry {
                dir: true,
                ..Entry::default()
            });
        }
        let dir = parent_path(path);
        let name = base_name(path);
        let entries = self.listing(&dir).map_err(|r| curl::errno_for(r.code))?;
        let mut e = entries.into_iter().find(|e| e.name == name).ok_or(ENOENT)?;
        if e.link {
            self.follow(&dir, &mut e)?;
        }
        Ok(e)
    }

    fn list(&mut self, dir: &[u8]) -> Result<Vec<Entry>> {
        good(dir)?;
        let entries = self.listing(dir).map_err(|r| curl::errno_for(r.code))?;
        self.links.forget_in(dir);
        let mut out = Vec::with_capacity(entries.len());
        for mut e in entries {
            if e.link {
                match self.follow(dir, &mut e) {
                    Err(ENOENT) => continue,
                    other => other?,
                }
            }
            out.push(e);
        }
        Ok(out)
    }

    fn read(&mut self, path: &[u8], off: u64, len: usize) -> Result<Vec<u8>> {
        good(path)?;
        if len == 0 {
            return Ok(vec![]);
        }
        let r = self.curl.perform(&Request {
            url: self.endpoint.url(path, false),
            range: Some((off, off + len as u64 - 1)),
            limit: Some(len),
            ..Request::default()
        });
        match r.code {
            curl::OK => Ok(r.body),
            curl::BAD_DOWNLOAD_RESUME => Ok(vec![]), // the offset is past the end
            other => Err(curl::errno_for(other)),
        }
    }

    fn upload(&mut self, path: &[u8], u: Upload) -> Result<()> {
        good(path)?;
        if !u.keep_old {
            return self.put(path, u).map_err(Undone::error);
        }
        let mut beside = std::mem::take(&mut self.beside);
        let stored = beside.store(self, path, u);
        self.beside = beside;
        stored
    }

    fn make_dir(&mut self, path: &[u8]) -> Result<()> {
        self.one_command("MKD", path)
    }

    fn remove_file(&mut self, path: &[u8]) -> Result<()> {
        self.one_command("DELE", path)
    }

    fn remove_dir(&mut self, path: &[u8]) -> Result<()> {
        self.one_command("RMD", path)
    }

    fn rename(&mut self, from: &[u8], to: &[u8], dir: bool, replace: bool) -> Result<()> {
        good(from)?;
        good(to)?;
        result(&self.move_to(from, to, replace && !dir))
    }

    /// FTP has no standard way to ask.
    fn space(&mut self) -> Option<Space> {
        None
    }
}
