// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What needs neither a server nor a mount: everything here is tested as it is.

pub mod attr_cache;
pub mod backend;
pub mod dav_xml;
pub mod fs_core;
pub mod ftp_links;
pub mod ftp_list;
pub mod options;
pub mod secret;
pub mod store_beside;
pub mod text;
pub mod types;
pub mod url;

#[cfg(test)]
pub mod tests;
