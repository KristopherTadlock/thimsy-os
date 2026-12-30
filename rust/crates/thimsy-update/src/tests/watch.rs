// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! For a test's own hand between two steps: it is told of every write before it is done and of every flush after it, so
//! that it can cut the power between any two and put back what was not flushed.

use std::any::Any;
use std::cell::RefCell;
use std::fs::File;
use std::panic::{AssertUnwindSafe, catch_unwind, resume_unwind};
use std::rc::Rc;

pub trait Watch {
    /// An error is the write's.
    fn before_write(&self, _: &str, _: &File, _: u64, _: &[u8]) -> Result<(), String> {
        Ok(())
    }
    fn flushed(&self, _path: &str) {}
    /// A file on the drive is about to be removed.
    fn before_remove(&self, _path: &str) {}
    /// A file on the drive is about to get another name.
    fn before_rename(&self, _from: &str, _to: &str) {}
    /// What is free on the drive; a test may say less.
    fn free(&self, bytes: u64) -> u64 {
        bytes
    }
}

struct Nobody;
impl Watch for Nobody {}

thread_local! {
    static WATCH: RefCell<Rc<dyn Watch>> = RefCell::new(Rc::new(Nobody));
}

/// Runs `step` with this watch.
pub fn with<T>(watch: Rc<dyn Watch>, step: impl FnOnce() -> T) -> T {
    let before = WATCH.replace(watch);
    let done = catch_unwind(AssertUnwindSafe(step));
    WATCH.set(before);
    done.unwrap_or_else(|why| resume_unwind(why))
}

/// Without any: for what the test itself does to a card in the middle of a step.
pub fn without<T>(step: impl FnOnce() -> T) -> T {
    with(Rc::new(Nobody), step)
}

struct Off;

/// The power goes: nothing more of the step is done, not even its way out of an error.
pub fn power_off() -> ! {
    resume_unwind(Box::new(Off))
}

/// None when the power went.
pub fn until_off<T>(step: impl FnOnce() -> T) -> Option<T> {
    catch_unwind(AssertUnwindSafe(step))
        .map_err(|why: Box<dyn Any + Send>| {
            if !why.is::<Off>() {
                resume_unwind(why)
            }
        })
        .ok()
}

fn watch() -> Rc<dyn Watch> {
    WATCH.with_borrow(Rc::clone)
}

pub fn before_write(path: &str, file: &File, offset: u64, data: &[u8]) -> Result<(), String> {
    watch().before_write(path, file, offset, data)
}

pub fn flushed(path: &str) {
    watch().flushed(path);
}

pub fn before_remove(path: &str) {
    watch().before_remove(path);
}

pub fn before_rename(from: &str, to: &str) {
    watch().before_rename(from, to);
}

pub fn free(bytes: u64) -> u64 {
    watch().free(bytes)
}
