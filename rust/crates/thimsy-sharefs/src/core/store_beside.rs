// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! How new content takes a file's place on a server without the old content being lost on the way, for both protocols:
//! which step comes next, and when the old file may be written over after all. The requests are the backends' own
//! ([`StoreSteps`]), so the tests drive this with a fake server.
//!
//! The content goes to `part_path` beside the old file and takes its name when it is whole. The old file is stored over
//! only where nothing else can work:
//!   - the server takes no other name: it refuses the part, even an empty one, and none is there. One that is there and
//!     cannot be removed is in use (Windows servers, while the connection that broke is still open to them): busy, tried
//!     again.
//!   - it renames nothing. The whole content stays beside until the store in place has worked, unless the part takes the
//!     room that store needs.
//!
//! Never for want of room: a server with snapshots gets none back from the file it empties.
//!
//! A part that is whole is used again when the same content is sent again: by then it can be the only whole copy on the
//! server. For the same reason it gets its name before newer content is stored, when the old file is gone.

use std::collections::BTreeMap;

use thimsy_base::sys::{EBUSY, ENOENT};

use crate::core::backend::Upload;
use crate::core::types::Result;
use crate::core::url::{parent_path, part_path};

/// How a step went that was not done; the number is an errno.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Undone {
    /// no answer, or not now: what the server has is not known, or it is tried again later
    Failed(i32),
    /// for good, without a change
    Refused(i32),
    /// a store the server ended itself: a part of it can be there
    CutShort(i32),
    NoRoom(i32),
}

impl Undone {
    pub fn error(self) -> i32 {
        match self {
            Self::Failed(e) | Self::Refused(e) | Self::CutShort(e) | Self::NoRoom(e) => e,
        }
    }
}

pub type Step = std::result::Result<(), Undone>;

pub trait StoreSteps {
    /// Stores the content under a name, over what is there.
    fn put(&mut self, path: &[u8], u: Upload) -> Step;
    /// Renames a file, over one that is there. Refused when the server answered but did not do it.
    fn move_over(&mut self, from: &[u8], to: &[u8]) -> Step;
    fn drop_file(&mut self, path: &[u8]) -> Step;
    /// The size when a file is there, ENOENT when none is, else why that is not known.
    fn look(&mut self, path: &[u8]) -> Result<u64>;
}

/// Parts that could neither be renamed nor deleted, one store after the other: a virus scanner that has a new file open
/// does that once or twice, a server that allows neither does it every time.
#[derive(Default)]
struct Left {
    /// the last of them
    part: Vec<u8>,
    times: u32,
}

const TIMES_LEFT: u32 = 2;

#[derive(Default)]
pub struct StoreBeside {
    /// parts stored whole and not renamed yet, and their content
    whole: BTreeMap<Vec<u8>, u64>,
    /// by folder
    left: BTreeMap<Vec<u8>, Left>,
}

impl StoreBeside {
    pub fn store(&mut self, steps: &mut dyn StoreSteps, path: &[u8], u: Upload) -> Result<()> {
        let dir = parent_path(path);
        if self.only_in_place(steps, &dir) {
            return steps.put(path, u).map_err(Undone::error);
        }
        let part = part_path(path);
        let mut whole = false;
        if let Some(known) = self.whole.get(&part) {
            let same = u.content != 0 && u.content == *known;
            let there = match steps.look(if same { &part } else { path }) {
                Ok(size) => Some(size),
                Err(ENOENT) => None,
                Err(e) => return Err(e),
            };
            if same {
                // Else it has its name by now, and only the answer was lost.
                whole = there == Some(u.size);
            } else if there.is_none()
                && let Err(Undone::Failed(e)) = steps.move_over(&part, path)
            {
                // Newer content, and the part is all there is: the old file went for a rename that broke.
                return Err(e);
            }
        }
        if !whole {
            self.whole.remove(&part);
            if !put_part(steps, path, &part, u)? {
                return Ok(());
            }
            self.whole.insert(part.clone(), u.content);
        }
        match steps.move_over(&part, path) {
            Ok(()) => {
                self.whole.remove(&part);
                self.left.remove(&dir);
                return Ok(());
            }
            Err(Undone::Refused(_)) => {}
            Err(other) => return Err(other.error()),
        }
        let mut stored = steps.put(path, u);
        if let Err(Undone::NoRoom(_)) = stored
            && steps.drop_file(&part).is_ok()
        {
            // The old file is cut by now, and there was room for the part beside it: with that away the content fits.
            self.whole.remove(&part);
            stored = steps.put(path, u);
        }
        stored.map_err(Undone::error)?;
        self.whole.remove(&part);
        match steps.drop_file(&part) {
            Ok(()) => {
                self.left.remove(&dir);
            }
            Err(Undone::Refused(_)) if steps.look(&part).is_ok() => {
                let left = self.left.entry(dir).or_default();
                left.part = part;
                left.times += 1;
            }
            Err(_) => {}
        }
        Ok(())
    }

    /// Whether a part would stay beside every file of the folder. Asked of the server each time, by the part that was
    /// left there: once it can be deleted, the safe way is taken again.
    fn only_in_place(&mut self, steps: &mut dyn StoreSteps, dir: &[u8]) -> bool {
        let Some(left) = self.left.get(dir).filter(|l| l.times >= TIMES_LEFT) else {
            return false;
        };
        let stays = matches!(steps.drop_file(&left.part), Err(Undone::Refused(_)))
            && steps.look(&left.part).is_ok();
        if !stays {
            self.left.remove(dir);
        }
        stays
    }
}

/// Stores the part. True: it is there whole. False: the content was stored in place, as the server takes no such name.
fn put_part(steps: &mut dyn StoreSteps, path: &[u8], part: &[u8], u: Upload) -> Result<bool> {
    let mut again = false;
    let refused = loop {
        let refused = match steps.put(part, u) {
            Ok(()) => return Ok(true),
            Err(Undone::Refused(e)) => e,
            Err(Undone::Failed(e)) => return Err(e),
            Err(Undone::CutShort(e) | Undone::NoRoom(e)) => {
                let _ = steps.drop_file(part); // it would hold the room the next save needs
                return Err(e);
            }
        };
        match steps.look(part) {
            Err(ENOENT) => break refused,
            Err(e) => return Err(e),
            Ok(_) => {}
        }
        // Left from a store that broke, which some servers refuse to store onto, or what this one left.
        match steps.drop_file(part) {
            Ok(()) => {}
            Err(Undone::Failed(e)) => return Err(e),
            Err(_) => return Err(EBUSY),
        }
        if again {
            return Err(refused);
        }
        again = true;
    };
    // Refused, and nothing is there: the name, or the content (a server that is full and takes away what it could not
    // finish)? An empty file under that name tells.
    let nothing = Upload {
        size: 0,
        content: 0,
        ..u
    };
    match steps.put(part, nothing) {
        Err(Undone::Refused(_)) => steps.put(path, u).map(|()| false).map_err(Undone::error),
        Ok(()) => {
            let _ = steps.drop_file(part);
            Err(refused)
        }
        Err(other) => Err(other.error()),
    }
}
