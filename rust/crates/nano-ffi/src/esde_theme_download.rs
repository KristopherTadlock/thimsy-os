// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoEsdeThemeDownload.h's calls.

use nano_core::esde_theme_download::{self, Failure, Fetched, Listed, Work};

use crate::bridge::Host;

/// The header's Ops. Its answers() has the same numbers.
struct Ops(Host);

impl Work for Ops {
    fn download(&mut self, url: &[u8], path: &[u8]) -> i32 {
        self.0.ask(0, (url, path))
    }
    fn extract(&mut self, zip: &[u8], folder: &[u8]) -> bool {
        self.0.ask(1, (zip, folder))
    }
    fn make_folders(&mut self, folder: &[u8]) -> bool {
        self.0.ask(2, folder)
    }
    fn remove_tree(&mut self, path: &[u8]) -> bool {
        self.0.ask(3, path)
    }
    fn move_to(&mut self, from: &[u8], to: &[u8]) -> bool {
        self.0.ask(4, (from, to))
    }
    fn fix_ownership(&mut self, path: &[u8]) -> bool {
        self.0.ask(5, path)
    }
    fn remove_file(&mut self, path: &[u8]) -> bool {
        self.0.ask(6, path)
    }
    fn file_size(&mut self, path: &[u8]) -> i64 {
        self.0.ask(7, path)
    }
    fn read_file(&mut self, path: &[u8]) -> Vec<u8> {
        self.0.ask(8, path)
    }
    fn find_theme(&mut self, folder: &[u8]) -> Vec<u8> {
        self.0.ask(9, folder)
    }
    fn progress(&mut self, percent: i32) {
        self.0.ask(10, percent)
    }
}

/// The header's Failure.
fn number(result: Result<(), Failure>) -> i32 {
    match result {
        Ok(()) => 0,
        Err(Failure::BadName) => 1,
        Err(Failure::Download) => 2,
        Err(Failure::Extract) => 3,
        Err(Failure::NoTheme) => 4,
        Err(Failure::Move) => 5,
    }
}

crate::ffi! {
    fn nano_ffi_esde_download_zip_urls(git: &[u8]) -> Vec<Vec<u8>> {
        esde_theme_download::zip_urls(git).into()
    }
    fn nano_ffi_esde_download_find_theme(base: &[u8]) -> Vec<u8> {
        esde_theme_download::find_theme(base).unwrap_or_default()
    }
    fn nano_ffi_esde_download_read_list(text: &[u8]) -> Option<Vec<Listed>> {
        esde_theme_download::read_list(text)
    }
    fn nano_ffi_esde_download_installed(folder: &[u8], roots: Vec<&[u8]>) -> bool {
        esde_theme_download::is_installed(folder, &roots)
    }
    fn nano_ffi_esde_download_staging(root: &[u8]) -> Vec<u8> {
        esde_theme_download::staging_folder(root)
    }
    fn nano_ffi_esde_download_list_file(root: &[u8]) -> Vec<u8> {
        esde_theme_download::list_file(root)
    }
    fn nano_ffi_esde_download_fetch(host; url: &[u8], root: &[u8]) -> Fetched {
        esde_theme_download::fetch_list(url, root, &mut Ops(host))
    }
    fn nano_ffi_esde_download_install(host; name: &[u8], git: &[u8], root: &[u8]) -> i32 {
        number(esde_theme_download::install(name, git, root, &mut Ops(host)))
    }
}
