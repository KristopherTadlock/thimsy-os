// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The requests: Nano's, which it writes to the store and waits for, padd's, and those that modules make
//! (core/requests.rs).

use std::cell::RefCell;

use thimsy_base::sys::monotonic_ms;
use thimsy_base::{padd, show};

use super::shutdown::Goal;
use super::{Session, remove_file};
use crate::core::launch_again::PENDING_LAUNCH_JSON;
use crate::core::requests::{
    Request, RequestFilter, Verb, done_value, last_request, new_requests, parse_request,
    taken_value,
};
use crate::io::sysfs::parse_int;

pub(super) const KEY_REQUEST: &str = "sys.thimsy.session.request";
pub(super) const KEY_DONE: &str = "sys.thimsy.session.done";
pub(super) const KEY_TAKEN: &str = "sys.thimsy.session.taken";
pub(super) const KEY_PADD_REQUEST: &str = padd::REQUEST_KEY;

pub(super) struct Asked {
    filter: RefCell<RequestFilter>,
    /// The last line of the request key as it was read (new_requests)
    pub last: RefCell<Vec<u8>>,
    /// The same of padd's
    last_of_padd: RefCell<Vec<u8>>,
}

impl Asked {
    pub fn new(last: Vec<u8>, last_of_padd: Vec<u8>) -> Self {
        Self {
            filter: RefCell::default(),
            last: RefCell::new(last),
            last_of_padd: RefCell::new(last_of_padd),
        }
    }
}

impl Session {
    // ---- The keys ----

    pub(super) fn take_requests(&self) {
        let value = self.get(KEY_REQUEST);
        let last = self.asked.last.replace(last_request(&value));
        // Said before they are carried out: a sleep or a mount takes seconds, and what Nano asks meanwhile is to wait
        // behind nothing that was read.
        let taken = taken_value(&value);
        if self.get(KEY_TAKEN) != taken {
            self.set(KEY_TAKEN, taken);
        }
        if value.is_empty() {
            self.asked.filter.borrow_mut().forget();
        }
        for one in new_requests(&value, &last) {
            self.take_request(&one);
        }
    }

    fn take_request(&self, value: &[u8]) {
        let read = parse_request(value, Some(&self.modules.verbs()));
        match read {
            Ok(request) => {
                let accepted = self.asked.filter.borrow_mut().accept(&request);
                if accepted {
                    self.carry_out(request);
                }
            }
            // Anything but a numbered request starts Nano's numbers again (RequestFilter), a value that is no request
            // included.
            Err(why) => {
                self.asked.filter.borrow_mut().forget();
                self.log(format!("bad request '{}': {why}", show(value)));
                let digits = value.iter().take_while(|c| c.is_ascii_digit()).count();
                if digits > 0 && value.get(digits) == Some(&b':') {
                    let bad = Request {
                        seq: show(&value[..digits]).into_owned(),
                        ..Request::default()
                    };
                    self.set(KEY_DONE, done_value(&bad, &format!("error:{why}")));
                }
            }
        }
    }

    /// padd's own key (thimsy_base::padd). Its numbers are not Nano's, so RequestFilter never sees them, and nobody
    /// waits for an answer: the done key is left to Nano's.
    pub(super) fn take_requests_of_padd(&self) {
        let value = self.get(KEY_PADD_REQUEST);
        let newest = last_request(&value);
        let last = self.asked.last_of_padd.replace(newest.clone());
        if newest == last {
            return; // the same write seen twice
        }
        for one in new_requests(&value, &last) {
            let read = parse_request(&one, Some(&self.modules.verbs()));
            match read {
                Ok(request) => self.carry_out(Request {
                    unanswered: true,
                    ..request
                }),
                Err(why) => self.log(format!("padd's bad request '{}': {why}", show(&one))),
            }
        }
    }

    // ---- What they ask for ----

    pub(super) fn carry_out(&self, request: Request) {
        let name = match request.verb {
            Verb::Module => &request.name,
            verb => verb.name(),
        };
        let mut said = format!("request: {name}");
        if !request.arg.is_empty() {
            said += &format!(" {}", show(&request.arg));
        }
        if !request.seq.is_empty() {
            said += &format!(" (#{})", request.seq);
        }
        self.log(said);
        let done = |result: &str| {
            if !request.unanswered {
                self.set(KEY_DONE, done_value(&request, result));
            }
        };
        let ends_device = matches!(request.verb, Verb::PowerOff | Verb::Reboot);
        if self.supervisor.borrow().shutting_down() && !ends_device {
            self.log("refused: a power-off or reboot is under way");
            return done("error:shutting down");
        }
        let result = match request.verb {
            Verb::Sleep => {
                done("ok"); // before the device sleeps
                return self.do_sleep();
            }
            Verb::PowerOff => {
                done("ok");
                return self.shut_down(Goal::PowerOff, None);
            }
            Verb::Reboot => {
                done("ok");
                return self.shut_down(Goal::Reboot, None);
            }
            Verb::Module => {
                // Nano has asked for its launch, or says there is none: taken or refused, no other Nano asks again. Not
                // for launch:close:<n>, which comes before it asks.
                if request.name == "launch" && matches!(&request.arg[..], b"" | b"failed") {
                    remove_file(&self.path(PENDING_LAUNCH_JSON));
                }
                // Its answer, or None when it answers later (Context::answer, which writes the done key only for a
                // request Nano is waiting on).
                let Some(answer) = self.modules.request(&request) else {
                    return;
                };
                answer
            }
            _ => match self.do_built_in(&request) {
                Ok(()) => "ok".into(),
                Err(why) => format!("error:{why}"),
            },
        };
        if !request.unanswered {
            done(&result);
        } else if result != "ok" {
            self.log(format!("not done: {result}"));
        }
    }

    fn do_built_in(&self, request: &Request) -> Result<(), String> {
        let arg = &request.arg;
        // A percentage that parse_request has checked
        let percent = || parse_int(arg).map_or(0, |n| n as i32);
        match request.verb {
            Verb::QuitGame => {
                let game = self.game_group().ok_or("no game")?;
                self.supervise(|s| s.quit_game(monotonic_ms(), game));
            }
            Verb::Scrape => self.supervise(|s| s.scrape_requested()),
            Verb::RestartNano => {
                self.nano.home_asked.set(true);
                self.nano.launch_again.set(None);
                self.supervise(|s| s.restart_nano(monotonic_ms()));
            }
            Verb::Brightness => self.set_brightness(percent())?,
            Verb::Volume => self.set_volume_level(percent()),
            Verb::Eject => self.eject(arg)?,
            Verb::TakeOwnership => self.take_drive_ownership(arg)?,
            Verb::KeepReadOnly => self.keep_drive_read_only(arg)?,
            // carry_out's
            Verb::Sleep | Verb::PowerOff | Verb::Reboot | Verb::Module => {}
        }
        Ok(())
    }
}
