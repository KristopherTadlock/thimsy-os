// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Radios: Nano's Wi-Fi and Bluetooth switches and a Wi-Fi network's settings, run as root for Nano (OA-27, OA-30;
//! nonroot_nano_plan.md "New session verbs"; DECISIONS.md CU-W40-D14-7). Nano runs as user nano, which cannot start
//! wpa_supplicant, udhcpc, D-Bus or bluetoothd, set an address or write /etc/resolv.conf, so Linux's platform layer
//! asks for them here:
//!
//!   wifi:on | wifi:off           sh D30net start | stop
//!   wifi:follow                  sh D30net follow, asked by the Wlan module (modules/wlan.rs)
//!   wifi:apply:<iface>:<id>      wpa-action <iface> APPLY <id>, for a wireless interface only
//!                                (/sys/class/net/<iface>/wireless)
//!   bt:on | bt:off               sh D35bluetooth start | stop; bt:on answers error:none when the device has no
//!                                Bluetooth (the script's status 3, or no script)
//!
//! Each request is answered when its program ends ("ok" or "error:<why>"; core/radio_verbs.rs). They run one at a time,
//! in the order asked, as Nano's own worker ran them; one still running after 30 s is ended and answered error:timed
//! out. Nothing runs unless Nano or the Wlan module asks, but for one thing: a wlan interface that appears after Nano's
//! first frame while the Wi-Fi switch is on runs D30net start at once, which had given up waiting for it. The Wlan
//! module's follow comes half a second later and then finds Wi-Fi running; it is what stops Wi-Fi when an interface
//! goes.

use std::collections::VecDeque;

use thimsy_base::boot_marks::DEFERRED_DONE_KEY;
use thimsy_base::process::{SIGKILL, send_signal};
use thimsy_base::show;
use thimsy_base::uevent::Uevent;

use crate::core::Ms;
use crate::core::module::{Answer, Context, Declarations, Module, Request, SpawnSpec, ok, refuse};
use crate::core::radio_verbs::{self, BT_SCRIPT, End, Job};
use crate::io::proc::exit_code;

/// How long a script may run before the session ends it (D30net start waits for wpa_supplicant's socket and udhcpc;
/// D35bluetooth start waits up to 5 s for the controller; APPLY may wait for udhcpc to end). Nano's own deadlines were
/// 20 s and 30 s.
pub const SCRIPT_TIME: Ms = 30_000;
/// The Wi-Fi switch D30net follows, and Nano's first frame, after which rcD runs it.
pub const WIFI_SWITCH_KEY: &str = "persist.thimsy.wifi.enabled";
pub const FIRST_FRAME_KEY: &str = "sys.thimsy.nano.first_frame";
/// What the network's and the radios' programs say.
pub const TOOLS_LOG: &str = "/run/thimsy/log/session-tools.log";

const TIMEOUT: i32 = 1;

pub fn make() -> Box<dyn Module> {
    Box::new(Radios::default())
}

/// A job, and Nano's request that gets its answer; None for the module's own.
struct Pending {
    job: Job,
    request: Option<Request>,
}

struct Running {
    pending: Pending,
    pid: i32,
    /// Which run it is: one that ends after its time ran out was answered then.
    run: u32,
}

#[derive(Default)]
struct Radios {
    queue: VecDeque<Pending>,
    running: Option<Running>,
    runs: u32,
}

fn answer(ctx: &Context, pending: &Pending, result: &str) {
    if let Some(request) = &pending.request {
        ctx.answer(request, result);
    }
}

impl Radios {
    fn add(&mut self, ctx: &Context, pending: Pending) {
        self.queue.push_back(pending);
        if self.running.is_none() {
            self.next(ctx);
        }
    }

    fn next(&mut self, ctx: &Context) {
        while let Some(pending) = self.queue.pop_front() {
            self.runs = self.runs.wrapping_add(1);
            let run = self.runs;
            let spec = SpawnSpec {
                log_file: ctx.path(TOOLS_LOG),
                ..SpawnSpec::new(pending.job.argv(&ctx.path("")))
            };
            let started = ctx.spawn_then::<Self>(spec, move |me, ctx, _, status| {
                if me.running.as_ref().is_some_and(|r| r.run == run) {
                    let code = exit_code(status);
                    me.finish(ctx, if code < 0 { End::NotRun } else { End::Exited(code) });
                }
            });
            let Some(pid) = started else {
                ctx.log(format!("{}: could not start the script", pending.job));
                answer(ctx, &pending, &pending.job.answer(End::NotRun));
                continue;
            };
            ctx.set_timer_in(TIMEOUT, SCRIPT_TIME);
            ctx.log(pending.job.to_string());
            self.running = Some(Running { pending, pid, run });
            return;
        }
    }

    fn finish(&mut self, ctx: &Context, end: End) {
        ctx.cancel_timer(TIMEOUT);
        if let Some(Running { pending, .. }) = self.running.take() {
            let result = pending.job.answer(end);
            if end != End::TimedOut
                && let Some(why) = result.strip_prefix("error:")
            {
                ctx.log(format!("{}: {why}", pending.job));
            }
            answer(ctx, &pending, &result);
        }
        self.next(ctx);
    }
}

impl Module for Radios {
    fn name(&self) -> &'static str {
        "Radios"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.verb("wifi:").verb("bt:").uevents("net");
    }

    /// A wlan interface came (its driver loaded late, or started again): D30net waited 5 s for one at most. Before
    /// Nano's first frame rcD has still to run it. A start that finds wpa_supplicant running does nothing.
    fn on_uevent(&mut self, ctx: &Context, event: &Uevent) {
        let name = event.devpath.rsplit(|c| *c == b'/').next();
        let name = name.unwrap_or_default();
        if event.action != b"add" || !radio_verbs::is_wifi_name(name) {
            return;
        }
        let begun = ctx.is_on(FIRST_FRAME_KEY) || ctx.is_on(DEFERRED_DONE_KEY);
        if begun && ctx.is_on(WIFI_SWITCH_KEY) {
            ctx.log(format!("{} appeared, and Wi-Fi is on", show(name)));
            let (job, request) = (Job::WifiOn, None);
            self.add(ctx, Pending { job, request });
        }
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        let job = match radio_verbs::parse(&request.name, &request.arg) {
            Ok(job) => job,
            Err(why) => return refuse(why),
        };
        let about = |path: &str| std::fs::metadata(thimsy_base::path(&ctx.path(path))).ok();
        match &job {
            Job::WifiApply { iface, .. } => {
                let wireless = about(&format!("/sys/class/net/{iface}/wireless"));
                if !wireless.is_some_and(|m| m.is_dir()) {
                    return refuse("not a wireless interface");
                }
            }
            // An image without Bluetooth has no D35bluetooth either: the script's own answer for that.
            Job::BtOn | Job::BtOff if !about(BT_SCRIPT).is_some_and(|m| m.is_file()) => {
                return if job == Job::BtOn { refuse("none") } else { ok() };
            }
            _ => {}
        }
        let request = Some(request.clone());
        self.add(ctx, Pending { job, request });
        None
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        let Some(running) = &self.running else { return };
        ctx.log(format!(
            "{}: still running after {} s; ended",
            running.pending.job,
            SCRIPT_TIME / 1000
        ));
        // A fake pid under --fake-hw names no real process group of ours.
        if !ctx.fake_hw() && running.pid > 1 {
            let _ = send_signal(-running.pid, SIGKILL);
        }
        self.finish(ctx, End::TimedOut);
    }

    fn stop(&mut self, ctx: &Context) {
        for pending in self.queue.drain(..) {
            answer(ctx, &pending, "error:the session is stopping");
        }
    }
}
