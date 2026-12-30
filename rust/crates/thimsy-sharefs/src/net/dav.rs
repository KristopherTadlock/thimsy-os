// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! WebDAV (RFC 4918): PROPFIND for attributes and listings, GET with a Range for reads, PUT for a whole file, MKCOL,
//! DELETE, and MOVE with Overwrite: T, so a file saved as a temporary one and renamed over the old one replaces it.
//! Quota (RFC 4331) when the server gives it.
//!
//! A file that is there is not PUT over: many servers empty it first and write what comes, so when the connection breaks
//! they keep a part of the new content and nothing of the old. As on FTP the content goes beside it and a MOVE gives it
//! its name (store_beside.rs). Not on Nextcloud, ownCloud and OpenCloud, which put a whole file in place themselves and
//! keep a file's older versions: a MOVE would throw the old one in their trash at every save.

use std::rc::Rc;

use thimsy_base::sys::{EEXIST, EIO, ENOENT, ENOSPC};

use crate::bytes;
use crate::core::backend::{Backend, Space, Unreached, Upload};
use crate::core::dav_xml::{
    DavEntry, Multistatus, PROPFIND_BODY, PROPFIND_QUOTA_BODY, dav_children, dav_refusal,
    parse_multistatus,
};
use crate::core::options::Options;
use crate::core::store_beside::{Step, StoreBeside, StoreSteps, Undone};
use crate::core::types::{
    Entry, Error, Result, classify_http_status, errno_for_http_status, http_may_refuse_name,
    http_not_now,
};
use crate::core::url::{Endpoint, base_name, href_path, keeps_versions, parent_path};
use crate::net::curl::{self, Curl, Request, Response};

const MULTI_STATUS: i64 = 207;
/// The longest listing read, some 90,000 files: a server that sends without an end must not fill the device's memory. A
/// longer one is cut, which is an error.
const LONGEST_LISTING: usize = 64 << 20;

fn describe(r: &Response) -> Vec<u8> {
    if r.code != curl::OK {
        return r.error.clone();
    }
    format!("HTTP {}", r.status).into_bytes()
}

/// A failed request as an errno.
fn failure(r: &Response) -> i32 {
    if r.code != curl::OK {
        return curl::errno_for(r.code);
    }
    errno_for_http_status(r.status).unwrap_or(EIO) // a 2xx where a 207 was due
}

fn success(r: &Response) -> bool {
    r.code == curl::OK && (200..300).contains(&r.status)
}

/// A PROPFIND's entries.
fn multistatus(r: &Response) -> Option<Multistatus> {
    if !success(r) || r.status != MULTI_STATUS {
        return None;
    }
    parse_multistatus(&r.body)
}

/// Gone where it was a moment ago is a server that fails.
fn not_gone(error: i32) -> i32 {
    if error == ENOENT { EIO } else { error }
}

/// How a DELETE or a MOVE ended. A 207 is a success only to HTTP: it lists what of the folder, or that the file itself,
/// was not deleted or moved (RFC 4918, 9.6.1 and 9.9.4).
fn done(r: &Response) -> Result<()> {
    if !success(r) {
        return Err(failure(r));
    }
    if r.status != MULTI_STATUS {
        return Ok(());
    }
    let listed = parse_multistatus(&r.body).ok_or(EIO)?;
    match listed.entries.iter().find_map(|e| e.refused) {
        Some(status) => Err(not_gone(dav_refusal(status))),
        None => Ok(()),
    }
}

pub struct DavBackend {
    endpoint: Endpoint,
    curl: Curl,
    /// the server keeps the old file until the new one is whole by itself
    keeps_old_itself: bool,
    beside: StoreBeside,
}

impl DavBackend {
    pub fn new(o: Rc<Options>) -> Self {
        let endpoint = Endpoint::new(&o);
        Self {
            keeps_old_itself: keeps_versions(&endpoint.server_path(b"/"), &o.user),
            endpoint,
            curl: Curl::new(o),
            beside: StoreBeside::default(),
        }
    }

    /// `folder`: the path is known to be one, which its URL says with a "/" at the end (the share's own always has it).
    fn propfind(&mut self, path: &[u8], depth: u8, folder: bool, body: &'static str) -> Response {
        self.curl.perform(&Request {
            url: self.endpoint.url(path, folder),
            method: "PROPFIND",
            headers: vec![
                format!("Depth: {depth}").into_bytes(),
                b"Content-Type: application/xml; charset=utf-8".to_vec(),
            ],
            body: Some(body),
            limit: Some(LONGEST_LISTING),
            ..Request::default()
        })
    }

    fn ask(&mut self, path: &[u8]) -> Response {
        self.propfind(path, 0, false, PROPFIND_BODY)
    }

    fn simple(&mut self, method: &'static str, url: Vec<u8>, headers: Vec<Vec<u8>>) -> Response {
        self.curl.perform(&Request {
            url,
            method,
            headers,
            ..Request::default()
        })
    }

    fn delete(&mut self, path: &[u8], dir: bool) -> Response {
        self.simple("DELETE", self.endpoint.url(path, dir), vec![])
    }

    fn move_to(&mut self, from: &[u8], to: &[u8], dir: bool, replace: bool) -> Response {
        let headers = vec![
            bytes!("Destination: ", self.endpoint.url(to, dir)),
            bytes!("Overwrite: ", if replace { "T" } else { "F" }),
        ];
        self.simple("MOVE", self.endpoint.url(from, dir), headers)
    }

    /// "Not there" is believed only while the share's own folder is: with the server behind it stopped or still starting,
    /// a proxy can answer 404 to everything, and a save that seems gone is made anew.
    fn not_there(&mut self, path: &[u8], error: i32) -> i32 {
        if error != ENOENT {
            return error;
        }
        if path == b"/" {
            return EIO;
        }
        let r = self.ask(b"/");
        if success(&r) && r.status == MULTI_STATUS {
            ENOENT
        } else {
            EIO
        }
    }

    /// The probe's answer from the server's.
    fn judge(&self, r: &Response) -> std::result::Result<(), Unreached> {
        let failed = |error, detail| Err(Unreached { error, detail });
        if let Err(error) = curl::classify(r.code, r.status) {
            let mut detail = bytes!(describe(r), " from ", self.endpoint.url(b"/", true));
            let Some(moved) = &r.moved else {
                return failed(error, detail);
            };
            detail.extend(bytes!(", redirected to ", moved.to));
            let error = match error {
                // curl does not take the sign-in along to there, so a 401 says nothing about it: the share's port or
                // encryption setting is wrong, which Nano's text for Protocol names, or only its server address, which
                // the text for Failed names.
                Error::SignIn if moved.only_host => Error::Failed,
                Error::SignIn => Error::Protocol,
                // A certificate, when HTTPS is off: only with HTTPS on can the player allow a self-signed one.
                Error::Certificate if self.endpoint.scheme == "http" => Error::Protocol,
                other => other,
            };
            return failed(error, detail);
        }
        let own = multistatus(r).and_then(|m| m.entries.into_iter().next());
        let Some(own) = own else {
            // A web server, but not WebDAV (or not at this path).
            let detail = bytes!(
                "PROPFIND answered ",
                describe(r),
                " without a WebDAV multistatus"
            );
            return failed(Error::Protocol, detail);
        };
        if let Some(status) = own.refused {
            let detail = format!("PROPFIND answered HTTP {status} in its multistatus").into_bytes();
            return classify_http_status(status).map_err(|error| Unreached { error, detail });
        }
        if !own.collection {
            let detail = b"the share's path is a file, not a folder".to_vec();
            return failed(Error::NotFound, detail);
        }
        Ok(())
    }
}

/// The one path a PROPFIND of depth 0 names; an errno when the server's answer has none.
fn only(r: &Response) -> Result<DavEntry> {
    multistatus(r)
        .and_then(|m| m.entries.into_iter().next())
        .ok_or(EIO)
}

impl StoreSteps for DavBackend {
    fn put(&mut self, path: &[u8], u: Upload) -> Step {
        let r = self.curl.perform(&Request {
            url: self.endpoint.url(path, false),
            upload: Some((u.file, u.size)),
            ..Request::default()
        });
        if success(&r) {
            return Ok(());
        }
        let error = failure(&r);
        Err(match (r.code, r.status) {
            (curl::SEND_ERROR, _) => Undone::CutShort(error),
            (curl::OK, 507) => Undone::NoRoom(ENOSPC),
            (curl::OK, status) if http_may_refuse_name(status) => Undone::Refused(error),
            _ => Undone::Failed(error),
        })
    }

    /// One behind a proxy often answers 502 to every MOVE. After a 504 the server may still be at it.
    fn move_over(&mut self, from: &[u8], to: &[u8]) -> Step {
        let r = self.move_to(from, to, false, true);
        if success(&r) && r.status != MULTI_STATUS {
            return Ok(()); // 207 lists what failed
        }
        let error = failure(&r);
        if r.code != curl::OK || http_not_now(r.status) {
            return Err(Undone::Failed(error));
        }
        if r.status == 404 && self.look(from).is_err() {
            return Err(Undone::Failed(EIO)); // done by an earlier one
        }
        Err(Undone::Refused(error))
    }

    fn drop_file(&mut self, path: &[u8]) -> Step {
        let r = self.delete(path, false);
        let error = failure(&r);
        if r.code != curl::OK {
            return Err(Undone::Failed(error));
        }
        if success(&r) && r.status != MULTI_STATUS || matches!(r.status, 404 | 410) {
            return Ok(());
        }
        // A 5xx is a server in trouble, but for "not implemented".
        let for_good = !http_not_now(r.status) && (r.status < 500 || r.status == 501);
        Err(if for_good {
            Undone::Refused(error)
        } else {
            Undone::Failed(error)
        })
    }

    /// By its folder's listing where the server says neither yes nor no: some refuse every request for a name that begins
    /// with a dot, there or not.
    fn look(&mut self, path: &[u8]) -> Result<u64> {
        let r = self.ask(path);
        if r.code != curl::OK {
            return Err(failure(&r));
        }
        if matches!(r.status, 404 | 410) {
            return Err(self.not_there(path, ENOENT));
        }
        if let Ok(own) = only(&r)
            && own.refused.is_none()
        {
            return Ok(own.length.unwrap_or(0));
        }
        let name = base_name(path);
        let all = self.list(&parent_path(path))?;
        let e = all.into_iter().find(|e| e.name == name).ok_or(ENOENT)?;
        e.described().map(|e| e.size)
    }
}

impl Backend for DavBackend {
    fn probe(&mut self) -> std::result::Result<(), Unreached> {
        if !self.curl.works() {
            return Err(Unreached {
                error: Error::Failed,
                detail: b"libcurl could not start".to_vec(),
            });
        }
        let r = self.ask(b"/");
        self.judge(&r)?;
        self.curl.settle_auth(&r);
        Ok(())
    }

    fn stat(&mut self, path: &[u8]) -> Result<Entry> {
        let r = self.ask(path);
        if !success(&r) || r.status != MULTI_STATUS {
            return Err(self.not_there(path, failure(&r)));
        }
        let own = only(&r)?;
        match own.refused {
            Some(status) => Err(dav_refusal(status)),
            None => Ok(own.entry(base_name(path))),
        }
    }

    fn list(&mut self, dir: &[u8]) -> Result<Vec<Entry>> {
        let r = self.propfind(dir, 1, true, PROPFIND_BODY);
        if !success(&r) || r.status != MULTI_STATUS {
            return Err(self.not_there(dir, failure(&r)));
        }
        let listed = parse_multistatus(&r.body).ok_or(EIO)?.entries;
        let children = dav_children(&listed, &self.endpoint.server_path(dir))?;
        if !children.alone {
            return Ok(children.entries);
        }
        // Empty, if the one path the server named is the folder's own. Asked by the listing's URL: without its "/" a
        // server may redirect to its own path, which leads past a proxy that rewrites paths.
        let r = self.propfind(dir, 0, true, PROPFIND_BODY);
        if !success(&r) || r.status != MULTI_STATUS {
            return Err(not_gone(failure(&r))); // it was there a moment ago
        }
        if href_path(&only(&r)?.href) != href_path(&listed[0].href) {
            return Err(EIO);
        }
        Ok(children.entries)
    }

    fn read(&mut self, path: &[u8], off: u64, len: usize) -> Result<Vec<u8>> {
        if len == 0 {
            return Ok(vec![]);
        }
        let r = self.curl.perform(&Request {
            url: self.endpoint.url(path, false),
            range: Some((off, off + len as u64 - 1)),
            limit: Some(len),
            ..Request::default()
        });
        match (r.code, r.status) {
            (curl::OK, 200 | 206) => Ok(r.body),
            (curl::OK, 416) => Ok(vec![]), // the range starts at or past the end
            _ => Err(failure(&r)),
        }
    }

    fn upload(&mut self, path: &[u8], u: Upload) -> Result<()> {
        if !u.keep_old || self.keeps_old_itself {
            return self.put(path, u).map_err(Undone::error);
        }
        let mut beside = std::mem::take(&mut self.beside);
        let stored = beside.store(self, path, u);
        self.beside = beside;
        stored
    }

    fn make_dir(&mut self, path: &[u8]) -> Result<()> {
        let r = self.simple("MKCOL", self.endpoint.url(path, true), vec![]);
        if success(&r) {
            return Ok(());
        }
        if r.code == curl::OK && r.status == 405 {
            return Err(EEXIST); // RFC 4918 9.3.1
        }
        Err(failure(&r))
    }

    fn remove_file(&mut self, path: &[u8]) -> Result<()> {
        done(&self.delete(path, false))
    }

    fn remove_dir(&mut self, path: &[u8]) -> Result<()> {
        done(&self.delete(path, true))
    }

    fn rename(&mut self, from: &[u8], to: &[u8], dir: bool, replace: bool) -> Result<()> {
        let r = self.move_to(from, to, dir, replace);
        if r.code == curl::OK && r.status == 412 {
            return Err(EEXIST); // Overwrite: F and something is there
        }
        done(&r)
    }

    fn space(&mut self) -> Option<Space> {
        let r = self.propfind(b"/", 0, true, PROPFIND_QUOTA_BODY);
        let quota = multistatus(&r)?.quota?;
        Some(Space {
            available: quota.available,
            total: quota.available.wrapping_add(quota.used),
        })
    }
}
