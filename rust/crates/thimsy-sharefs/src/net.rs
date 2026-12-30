// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The two kinds of server, on libcurl. The tests have real servers to talk to.

pub mod curl;
pub mod dav;
pub mod ftp;

use std::rc::Rc;

use crate::core::backend::Backend;
use crate::core::options::{Options, Protocol};

pub fn backend(o: Rc<Options>) -> Box<dyn Backend> {
    match o.protocol {
        Protocol::Webdav => Box::new(dav::DavBackend::new(o)),
        Protocol::Ftp => Box::new(ftp::FtpBackend::new(o)),
    }
}

#[cfg(test)]
mod tests;
