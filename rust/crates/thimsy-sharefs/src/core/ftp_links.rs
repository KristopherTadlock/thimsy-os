// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Where an FTP share's linked folders really are, so that no listing leads round in a circle. A server's MLSD and LIST
//! name a link but not what it points to; entering it and asking PWD does.
//!
//! A linked folder that is, or holds, a folder on the way to it is left out: following it would come back to where one
//! already is, and a library scan would never end. Every circle has such a link, so none is left, however it is made (a
//! link to its own folder, or two that point at each other's).

use std::collections::BTreeMap;

use crate::bytes;
use crate::core::url::{base_name, child_path, parent_path, within};

/// The folder in a PWD answer (257 "/a ""b""" is /a "b"), the last one when there are more; None when there is none or
/// it is no absolute path.
pub fn pwd_folder(replies: &[u8]) -> Option<Vec<u8>> {
    let reply = replies
        .split(|c| *c == b'\n')
        .rfind(|line| line.starts_with(b"257 "))?;
    let reply = reply.split(|c| *c == b'\r').next()?;
    let open = reply.iter().position(|c| *c == b'"')?;
    let mut rest = &reply[open + 1..];
    let mut folder = vec![];
    loop {
        match rest {
            [] => return None, // not closed
            [b'"', b'"', after @ ..] => {
                folder.push(b'"');
                rest = after;
            }
            [b'"', ..] => break,
            [c, after @ ..] => {
                folder.push(*c);
                rest = after;
            }
        }
    }
    if !folder.starts_with(b"/") {
        return None;
    }
    while folder.len() > 1 && folder.ends_with(b"/") {
        folder.pop();
    }
    Some(folder)
}

/// Whether the folder `outer` is `inner`, or holds it (both the server's).
fn holds(outer: &[u8], inner: &[u8]) -> bool {
    outer == inner || outer == b"/" || within(inner, outer)
}

/// A mounted path and each folder it is in, the share's own last.
fn upwards(path: &[u8]) -> impl Iterator<Item = Vec<u8>> {
    std::iter::successors(Some(path.to_vec()), |p| (p != b"/").then(|| parent_path(p)))
}

#[derive(Default)]
pub struct FtpLinks {
    /// Where the share's own folder is on the server; until it is set no link can be judged.
    pub base: Option<Vec<u8>>,
    /// a linked folder's mounted path: its place
    places: BTreeMap<Vec<u8>, Vec<u8>>,
}

impl FtpLinks {
    /// A link in the mounted folder `dir` leads to the server's folder `place`. True: it can be shown (and is
    /// remembered, for the folders below it). False: it would lead round in a circle, or nothing says that it would not.
    pub fn follow(&mut self, dir: &[u8], name: &[u8], place: Option<&[u8]>) -> bool {
        let link = child_path(dir, name);
        self.places.remove(&link);
        let (Some(_), Some(place)) = (&self.base, place) else {
            return false;
        };
        if upwards(dir).any(|p| holds(place, &self.place_of(&p))) {
            return false;
        }
        // A server that answers PWD with the way it was asked for hides where the link leads. One such link is
        // followed, but none below it, so a circle ends after its first round.
        if place == self.place_of(&link) && self.through_a_link(dir) {
            return false;
        }
        self.places.insert(link, place.to_vec());
        true
    }

    /// Before `dir` is listed again.
    pub fn forget_in(&mut self, dir: &[u8]) {
        self.places.retain(|path, _| parent_path(path) != dir);
    }

    /// Where the mounted path is on the server.
    pub fn place_of(&self, path: &[u8]) -> Vec<u8> {
        let mut rest = vec![];
        let mut place = self.base.as_deref().unwrap_or_default();
        for p in upwards(path) {
            if let Some(known) = self.places.get(&p) {
                place = known;
                break;
            }
            if p != b"/" {
                rest = bytes!("/", base_name(&p), rest);
            }
        }
        let place = if place == b"/" { b"" } else { place };
        let place = bytes!(place, rest);
        if place.is_empty() {
            b"/".to_vec()
        } else {
            place
        }
    }

    fn through_a_link(&self, path: &[u8]) -> bool {
        upwards(path).any(|p| self.places.contains_key(&p))
    }
}
