// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The ES-DE menu's theme downloader (nano/NanoEsdeThemeDownload.h): the list of themes, ES-DE's themes.json, and the
//! install of a theme set from its git host's zip. The steps, their order and their checks are here. The work is the
//! platform's ([`Work`]).

use std::os::fd::AsFd;

use nano_sys::dir;

use crate::json::{self, Value};

/// A download counts when the file is larger than this, whatever the helper's exit status: an error page is smaller.
const MIN_ZIP_BYTES: i64 = 1000;

/// What the menu's bar shows at each step, up to 100.
const STARTED: i32 = 5;
const DOWNLOADED: i32 = 50;
const EXTRACTED: i32 = 80;
const DONE: i32 = 100;

/// One theme set of the list.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Listed {
    pub name: Vec<u8>,
    /// The folder it is installed in.
    pub folder: Vec<u8>,
    pub url: Vec<u8>,
    pub author: Vec<u8>,
    pub variants: i32,
    pub color_schemes: i32,
    pub aspect_ratios: i32,
    pub font_sizes: i32,
}
crate::wire_struct!(Listed {
    name,
    folder,
    url,
    author,
    variants,
    color_schemes,
    aspect_ratios,
    font_sizes
});

/// The platform's work (the header's Ops). A step that answers yes or no says whether it was done.
pub trait Work {
    /// Gives the transport's code. The file decides, not the code.
    fn download(&mut self, url: &[u8], path: &[u8]) -> i32;
    /// Unpacks the zip into a folder that is there.
    fn extract(&mut self, zip: &[u8], folder: &[u8]) -> bool;
    fn make_folders(&mut self, folder: &[u8]) -> bool;
    fn remove_tree(&mut self, path: &[u8]) -> bool;
    fn move_to(&mut self, from: &[u8], to: &[u8]) -> bool;
    /// Gives it the bundled sets' owner and label.
    fn fix_ownership(&mut self, path: &[u8]) -> bool;
    /// One that is not there is fine.
    fn remove_file(&mut self, path: &[u8]) -> bool;
    /// -1 for none.
    fn file_size(&mut self, path: &[u8]) -> i64;
    /// Nothing for none.
    fn read_file(&mut self, path: &[u8]) -> Vec<u8>;
    /// [`find_theme`].
    fn find_theme(&mut self, folder: &[u8]) -> Vec<u8>;
    fn progress(&mut self, percent: i32);
}

/// Whether a name is a plain folder name: the installer removes and replaces the folder.
fn is_folder_name(name: &[u8]) -> bool {
    let plain = |c: &u8| c.is_ascii_alphanumeric() || matches!(c, b'.' | b'_' | b'-');
    (1..=64).contains(&name.len()) && name[0] != b'.' && name.iter().all(plain)
}

/// Where the zip of a theme's git repository may be: Nano has no git, and GitHub and GitLab give a branch as a zip.
/// master, then main, since that varies. A slash at the end of the address is no part of the repository's name.
pub fn zip_urls(git: &[u8]) -> [Vec<u8>; 2] {
    let end = git.iter().rposition(|&c| c != b'/').map_or(0, |i| i + 1);
    let url = &git[..end];
    let url = match url.strip_suffix(b".git") {
        Some(url) if !url.is_empty() => url,
        _ => url,
    };
    let name = url.rsplit(|&c| c == b'/').next().unwrap_or_default();
    let on_gitlab = url.windows(10).any(|part| part == b"gitlab.com");
    [b"master".as_slice(), b"main"].map(|branch| {
        if on_gitlab {
            [
                url,
                b"/-/archive/",
                branch,
                b"/",
                name,
                b"-",
                branch,
                b".zip",
            ]
            .concat()
        } else {
            [url, b"/archive/refs/heads/", branch, b".zip"].concat()
        }
    })
}

fn has_capabilities(folder: &[u8]) -> bool {
    let file = [folder, b"/capabilities.xml"].concat();
    crate::path(&file).exists()
}

/// The folder that holds a theme set: `base` itself or one in it, as a repository's zip has everything in
/// <repository>-<branch>/. Those that start with a dot are left out.
pub fn find_theme(base: &[u8]) -> Option<Vec<u8>> {
    if has_capabilities(base) {
        return Some(base.to_vec());
    }
    let mut found = None;
    let folder = dir::hold(base).ok()?;
    let _ = dir::each_name(folder.as_fd(), |name, _| {
        if !name.starts_with(b".") {
            let inside = [base, b"/", name].concat();
            found = has_capabilities(&inside).then_some(inside);
        }
        found.is_none()
    });
    found
}

/// The sets of themes.json. One without a name, or whose folder would not be a plain name, is left out. None when the
/// text is no object with a list of "themes".
pub fn read_list(text: &[u8]) -> Option<Vec<Listed>> {
    let root = json::parse(text, usize::MAX)?;
    let themes = root.find("themes").filter(|themes| themes.is_array())?;
    let listed = |theme: &Value| {
        let text = |key| theme.get_str(key, b"").to_vec();
        let count = |key| {
            let count = theme.find(key).map_or(0, |list| list.elements().len());
            i32::try_from(count).unwrap_or(i32::MAX)
        };
        Listed {
            name: text("name"),
            folder: text("reponame"),
            url: text("url"),
            author: text("author"),
            variants: count("variants"),
            color_schemes: count("colorSchemes"),
            aspect_ratios: count("aspectRatios"),
            font_sizes: count("fontSizes"),
        }
    };
    let all = themes.elements().iter().map(listed);
    Some(
        all.filter(|one| !one.name.is_empty() && is_folder_name(&one.folder))
            .collect(),
    )
}

/// Whether the set is installed under any of these folders.
pub fn is_installed(folder: &[u8], roots: &[&[u8]]) -> bool {
    roots
        .iter()
        .any(|root| has_capabilities(&[root, b"/".as_slice(), folder].concat()))
}

/// The folder an install works in. One for the home and the overlay: they never run at once, and what one left the next
/// one removes.
pub fn staging_folder(root: &[u8]) -> Vec<u8> {
    [root, b"/.dl_stage"].concat()
}

pub fn list_file(root: &[u8]) -> Vec<u8> {
    [root, b"/.themes.json"].concat()
}

/// What came of fetching the list.
#[derive(Debug, Default, PartialEq, Eq)]
pub struct Fetched {
    pub themes: Vec<Listed>,
    /// The download's code, for the line about an error.
    pub code: i32,
    /// The size of the file as it was read.
    pub bytes: usize,
}
crate::wire_struct!(Fetched {
    themes,
    code,
    bytes
});

/// Fetches the list into the folder and reads it. The folder is made first: on a fresh install nothing has made it.
/// What an install left when Nano ended under it, which can be hundreds of megabytes, goes too, and so does the old
/// list, so that a failed fetch never shows it. The file counts when it can be read, whatever the download's code.
pub fn fetch_list(url: &[u8], root: &[u8], work: &mut dyn Work) -> Fetched {
    work.remove_tree(&staging_folder(root));
    work.make_folders(root);
    let file = list_file(root);
    work.remove_file(&file);
    let code = work.download(url, &file);
    let text = work.read_file(&file);
    Fetched {
        themes: read_list(&text).unwrap_or_default(),
        code,
        bytes: text.len(),
    }
}

/// Why nothing was installed.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Failure {
    /// The folder's name is not a plain one. Nothing was touched.
    BadName,
    /// No empty folder to work in, or no zip from either address.
    Download,
    /// The zip could not be unpacked.
    Extract,
    /// There is no theme at the top of it or one level down.
    NoTheme,
    /// The old set could not be removed, or the new one not moved into its place.
    Move,
}

/// Installs a set from its repository. Any failure leaves a set that was installed as it was, but for
/// [`Failure::Move`], which has removed it or a part of it.
pub fn install(name: &[u8], git: &[u8], root: &[u8], work: &mut dyn Work) -> Result<(), Failure> {
    if !is_folder_name(name) {
        return Err(Failure::BadName);
    }
    let staging = staging_folder(root);
    let target = [root, b"/", name].concat();
    let done = replace(&target, git, &staging, work);
    work.remove_tree(&staging);
    done?;
    work.fix_ownership(&target);
    work.progress(DONE);
    Ok(())
}

fn replace(target: &[u8], git: &[u8], staging: &[u8], work: &mut dyn Work) -> Result<(), Failure> {
    let ok = |done: bool, or: Failure| if done { Ok(()) } else { Err(or) };
    // Beside the zip, not where the zip is: a set with its files at the zip's top would take the zip along.
    let zip = [staging, b"/theme.zip"].concat();
    let tree = [staging, b"/tree"].concat();

    // Unpacking keeps files that are there, so an old set's would mix with the new one's.
    let empty = work.remove_tree(staging) && work.make_folders(&tree);
    ok(empty, Failure::Download)?;
    work.progress(STARTED);
    let got = zip_urls(git).iter().any(|url| {
        work.download(url, &zip);
        work.file_size(&zip) > MIN_ZIP_BYTES
    });
    ok(got, Failure::Download)?;
    work.progress(DOWNLOADED);
    ok(work.extract(&zip, &tree), Failure::Extract)?;
    work.progress(EXTRACTED);
    let theme = work.find_theme(&tree);
    ok(!theme.is_empty(), Failure::NoTheme)?;
    // With the old set still there, Android's mv would put the new one inside it and say that it went well.
    let moved = work.remove_tree(target) && work.move_to(&theme, target);
    ok(moved, Failure::Move)
}

#[cfg(test)]
mod tests;
