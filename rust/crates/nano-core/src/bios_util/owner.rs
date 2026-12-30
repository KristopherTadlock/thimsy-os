// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Whose a file is that the BIOS installer makes, by the place it is made in.

use std::fs::{File, Metadata, Permissions};
use std::os::fd::{AsFd, OwnedFd};
use std::os::unix::fs::{MetadataExt, PermissionsExt, fchown};
use std::sync::{Mutex, PoisonError};

use nano_sys::{errno, label};

use super::{APP_DATA, CARDS, MEDIA, holder, is_inside, part_after};
use crate::files::is_under;

/// Android's group for what is in Android/data (private/android_filesystem_config.h).
pub const AID_EXT_DATA_RW: u32 = 1078;

/// NanoBiosUtil.h's OWN_ numbers.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Owner {
    /// It keeps the owner and mode it gets: on a card.
    None,
    /// The app's own folder in Android/data: the app, and the group for it.
    AppExternal,
    /// The app's own folder in /data/data: as that folder is.
    AppData,
    /// Other shared storage: as the folder it is in.
    Shared,
    /// Another app's folders, and anywhere else: nothing is made there.
    Refused,
}
crate::wire_enum!(Owner {
    None = 0,
    AppExternal = 1,
    AppData = 2,
    Shared = 3,
    Refused = 4
});

/// Folders where what is made keeps its owner, as on a card: the platform's.
static PLAIN: Mutex<Vec<Vec<u8>>> = Mutex::new(Vec::new());

pub fn set_plain_roots(roots: Vec<Vec<u8>>) {
    *PLAIN.lock().unwrap_or_else(PoisonError::into_inner) = roots;
}

fn is_plain(place: &[u8]) -> bool {
    let plain = PLAIN.lock().unwrap_or_else(PoisonError::into_inner);
    plain
        .iter()
        .any(|root| !root.is_empty() && is_under(place, root))
}

/// Whose a file at this real path is, made for the app `package`.
pub fn owner_for(path: &[u8], package: &[u8], root: &[u8]) -> Owner {
    let Some(place) = path.strip_prefix(root) else {
        return Owner::Refused;
    };
    let (external, obb) = (b"/data/media/0/Android/data", b"/data/media/0/Android/obb");
    let own = |folder: &[u8], owner| {
        let own =
            is_inside(place, folder) && !package.is_empty() && part_after(place, folder) == package;
        if own { owner } else { Owner::Refused }
    };
    if is_under(place, obb) {
        Owner::Refused
    } else if is_under(place, external) {
        own(external, Owner::AppExternal)
    } else if is_under(place, APP_DATA) {
        own(APP_DATA, Owner::AppData)
    } else if is_inside(place, MEDIA) {
        Owner::Shared
    } else if is_inside(place, CARDS) || is_plain(place) {
        Owner::None
    } else {
        Owner::Refused
    }
}

/// Who makes files, for which app.
#[derive(Clone, Copy)]
pub struct Maker<'a> {
    pub package: &'a [u8],
    /// The app's user, where packages.list has it.
    pub user: Option<u32>,
    pub root: &'a [u8],
    /// Writes a line to the log.
    pub warn: &'a dyn Fn(&str),
}

impl Maker<'_> {
    /// Owner, mode and label for a file or folder that was just made in the folder `parent`. False when it must not be
    /// there. A drive that refuses one of the three is only logged.
    pub fn give(&self, file: &File, owner: Owner, parent: &OwnedFd) -> bool {
        if matches!(owner, Owner::None | Owner::Refused) {
            return owner == Owner::None;
        }
        let (Ok(is_folder), Ok(above)) = (
            file.metadata().map(|m| m.is_dir()),
            parent.try_clone().and_then(|p| File::from(p).metadata()),
        ) else {
            return false;
        };
        let mode = |folder, file| if is_folder { folder } else { file };
        let (who, mode) = match owner {
            Owner::AppExternal => (
                (
                    Some(self.user.unwrap_or(above.uid())),
                    Some(AID_EXT_DATA_RW),
                ),
                mode(0o2770, 0o660),
            ),
            Owner::AppData => match self.app_folder() {
                Some(app) => (holder(&app), mode(0o771, 0o660)),
                None => return false,
            },
            _ => (
                holder(&above),
                mode(above.mode() & 0o7777, above.mode() & 0o666),
            ),
        };
        if let Err(e) = fchown(file, who.0, who.1) {
            let why = errno::text(errno::number(&e));
            (self.warn)(&format!("bios: chown failed: {why}"));
        }
        let _ = file.set_permissions(Permissions::from_mode(mode));
        self.label(file, parent);
        true
    }

    fn app_folder(&self) -> Option<Metadata> {
        let path = [self.root, APP_DATA, b"/", self.package].concat();
        std::fs::metadata(crate::path(&path)).ok()
    }

    /// The folder's SELinux label. restorecon does not go into an app's data folders, and without the app's label an app
    /// cannot open the file where SELinux is enforced.
    fn label(&self, file: &File, parent: &OwnedFd) {
        const LABEL: &std::ffi::CStr = c"security.selinux";
        let Ok(label) = label::attribute(parent.as_fd(), LABEL, 256) else {
            return;
        };
        if label.is_empty() {
            return;
        }
        if let Err(e) = label::set_attribute(file.as_fd(), LABEL, &label) {
            let why = errno::text(errno::number(&e));
            (self.warn)(&format!("bios: label failed: {why}"));
        }
    }
}
