// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The session's start: what it reads once, the folders it shares, what an earlier session left, and the order of it
//! all. Nano comes first: everything else can wait for it.

use std::cell::{Cell, RefCell};
use std::fs;
use std::os::fd::AsRawFd;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::symlink;
use std::rc::Rc;
use std::time::Duration;

use thimsy_base::boot_marks;
use thimsy_base::json::{self, Value};
use thimsy_base::process::{
    self, SIGCHLD, SIGHUP, SIGINT, SIGKILL, SIGPIPE, SIGTERM, SignalSet, send_signal,
};
use thimsy_base::sys::{code, monotonic_ms, strerror};
use thimsy_base::{atomic_file, config, padd, path, show, users};

use super::event_loop::Source;
use super::inputs::Inputs;
use super::keys::Keys;
use super::levels::{self, Levels};
use super::nano::{self, KEY_FIRST_FRAME, KEY_SCRAPE_SERVICE};
use super::requests::{Asked, KEY_PADD_REQUEST, KEY_REQUEST, KEY_TAKEN};
use super::shutdown::KEY_SHUTDOWN_STARTED;
use super::sleep::Sleep;
use super::volumes::{self, FSCK_DIR, MEDIA_RW_DIR, Volumes};
use super::watches::{Deferred, KEY_DEFERRED_DONE, KEY_DRIVES_SCANNED, Watches};
use super::{LOG_DIR, Log, Options, PROPS_DIR, RUN_DIR, STATE_DIR, Session};
use crate::core::Ms;
use crate::core::accounts::{Accounts, NANO};
use crate::core::audio_route::{AudioCards, KEY_VOLUME_RESTORE, RESTORE_OWN};
use crate::core::bytes::contains;
use crate::core::deferred_watch::deferred_give_up_in;
use crate::core::gpu_env::{add_mesa_cache_limit, gpu_env_from_json};
use crate::core::host::ModuleHost;
use crate::core::launch_views::STORAGE_DIR;
use crate::core::module::Services;
use crate::core::node_policy::{
    Kind, NODE_RULES_DIR, NODE_SUBSYSTEMS, NodeRule, Owner, RealNodeOps, load_node_rules, set_owner,
};
use crate::core::power_watch;
use crate::core::requests::{last_request, taken_value};
use crate::core::volume_policy::{BootDisk, parse_kept_read_only};
use crate::io::cgroup::CgroupTree;
use crate::io::deep_sleep_guard::{DeepSleepGuard, NOTE_WAIT_MS};
use crate::io::netlink::{SubsystemFilter, UeventSink, UeventSource, parse_text_uevents};
use crate::io::proc::{alive, cmdline, read_pid_file};
use crate::io::run_paths::{own_dir, read_regular_in, trusted_dir};
use crate::io::sys::{MS_REC, MS_SHARED, mount_at, space};
use crate::io::sysfs::{Sysfs, text};
use crate::modules::{self, sleep_notice};

const DEVICE_JSON: &str = "/usr/share/thimsy/device.json";
const GPU_JSON: &str = "/usr/share/thimsy/gpu.json";
/// S03modules' marks: the GPU's driver loads beside this session's start, and it has (or could not).
const GPU_MODULE: &str = "/run/thimsy/boot/gpudriver";
const GPU_MODULE_DONE: &str = "/run/thimsy/boot/gpudriver-done";
const GPU_MODULE_WAIT: Ms = 3000;
/// The overlay's heartbeat for thimsy-rescue (overlay.md 8.1): NanoRescueShm.h keeps Android's
/// /dev/nano/overlay_hb, so /dev/nano links to this tmpfs folder, which the overlay (Nano's uid) writes.
const NANO_SHM_DIR: &str = "/run/thimsy/nano";
const NANO_SHM_LINK: &str = "/dev/nano";
/// The marker of the session that started rcD in this boot
pub(super) const DEFERRED_MARKER: &str = "/run/thimsy/session/deferred-started";
/// Fake hardware's FIFOs
const FAKE_HW_DIR: &str = "/run/fake-hw";

/// What the session reads once, at its start.
pub(super) struct Facts {
    /// device.json, for the modules
    pub device: Value,
    /// Empty when it is not known
    pub family: String,
    /// device.json's power.mem_sleep
    pub mem_sleep: String,
    pub dev_image: bool,
    /// device.json's sound cards: the built-in one (the volume keys' mixer) and the HDMI one, which External Display >
    /// Audio Output may give Nano instead (core/audio_route.rs)
    pub audio_cards: AudioCards,
    /// gpu.json's "env", for Nano, the games and the stage (its overlay)
    pub gpu_env: Vec<Vec<u8>>,
    pub boot: BootDisk,
    /// The device-node policy (core/node_policy.rs): /etc/mdev.d's rules and the root's accounts
    pub node_rules: Vec<NodeRule>,
    pub accounts: Accounts,
}

/// /run/thimsy and its config store, group nano (OA-27; nonroot_nano_plan.md 4.2, L1). S00base sets them at boot; set
/// again here for a session started on a /run made without it. /run/thimsy is root:nano 1775: Nano's user binds the
/// stage's and the overlay's sockets there and makes the updater's folder, and the sticky bit keeps it from removing or
/// renaming what root made (S00base also sets fs.protected_regular and fs.protected_fifos to 2, so a root O_CREAT never
/// opens a file or FIFO nano made in it). The store's run dir is root:nano 2770: Nano is the store's other writer, and
/// new keys take group nano (thimsy_base::config's run_key_mode). Not in a test root, whose user may not own group
/// 1000.
fn own_run_dirs(options: &Options, accounts: &Accounts, log: &Log) {
    if !options.root.is_empty() {
        return;
    }
    let Some(gid) = accounts.gid(NANO.as_bytes()) else {
        log.line("no group nano in /etc/group: /run/thimsy stays root's");
        return;
    };
    for (dir, mode) in [(RUN_DIR, 0o1775), (PROPS_DIR, 0o2770)] {
        let want = Owner { uid: 0, gid, mode };
        if let Err(why) = set_owner(&RealNodeOps, dir.as_bytes(), Kind::Folder, want) {
            log.line(&why);
        }
    }
}

/// overlay.md 8.1 (D13c): Android's init makes /dev/nano (gammaos-nano.rc); here /dev is devtmpfs, so the session links
/// it to a folder on /run every boot. A /dev/nano that is something else is left alone and logged: the overlay then has
/// no heartbeat, and from kFirstHeartbeatMs (RescueLinux.h) into a game thimsy-rescue answers every Quick Menu request
/// with the CPU menu.
fn link_heartbeat_dir(sysfs: &Sysfs, log: &Log) {
    // The overlay writes the heartbeat as Nano's user, nano since OA-27's switch (W40-D14c). The folder is nano's from
    // then on, and /run/thimsy lets nano replace a folder it owns, so a session that starts again gives it through its
    // own descriptor (io/run_paths.rs): a link nano left in its place is refused, never followed by a chown.
    let want = Owner {
        uid: users::UID_NANO,
        gid: users::GID_NANO,
        mode: 0o755,
    };
    if let Err(why) = own_dir(&sysfs.path(NANO_SHM_DIR), want) {
        log.line(&format!("{NANO_SHM_DIR}: {why}"));
    }
    let link = sysfs.path(NANO_SHM_LINK);
    let _ = atomic_file::make_dirs(&sysfs.path("/dev"), 0o755);
    if fs::symlink_metadata(path(&link)).is_ok() {
        let target = fs::read_link(path(&link));
        if target.map_or(true, |t| {
            t.as_os_str().as_bytes() != NANO_SHM_DIR.as_bytes()
        }) {
            log.line(&format!(
                "{NANO_SHM_LINK} is not a link to {NANO_SHM_DIR}: left as it is"
            ));
        }
        return;
    }
    if let Err(e) = symlink(NANO_SHM_DIR, path(&link)) {
        log.line(&format!("link {NANO_SHM_LINK}: {}", strerror(code(&e))));
    }
}

/// The family: S02props' file, else ro.thimsy.family, else the only family on the root.
fn read_family(sysfs: &Sysfs, get: &dyn Fn(&str) -> Vec<u8>) -> Vec<u8> {
    let said = sysfs.read_line("/run/thimsy/family").unwrap_or_default();
    if !said.is_empty() {
        return said;
    }
    let said = get("ro.thimsy.family");
    if !said.is_empty() {
        return said;
    }
    match &sysfs.list("/usr/share/thimsy/family")[..] {
        [only] => only.clone(),
        _ => Vec::new(),
    }
}

/// The GPU pack's environment (core/gpu_env.rs): read once, as the root is read-only.
fn read_gpu_env(sysfs: &Sysfs, log: &Log) -> Vec<Vec<u8>> {
    const NONE: &str = "Nano gets no GPU environment of a pack";
    let pack = match sysfs.read_all(GPU_JSON) {
        None => {
            log.line(&format!("no gpu.json: {NONE}"));
            Default::default()
        }
        Some(text) => gpu_env_from_json(&text).unwrap_or_else(|why| {
            log.line(&format!("{why}: {NONE}"));
            Default::default()
        }),
    };
    let mut env = pack.entries;
    let storage = space(&sysfs.path(STORAGE_DIR)).map_or(0, |(size, _)| size);
    add_mesa_cache_limit(storage, &mut env);
    for name in &pack.skipped {
        log.line(&format!(
            "gpu.json: env \"{}\" left out (bad name or value)",
            show(name)
        ));
    }
    let all: String = env.iter().map(|e| format!(" {}", show(e))).collect();
    log.line(&format!("GPU environment for Nano:{all}"));
    env
}

fn read_boot_disk(sysfs: &Sysfs, log: &Log) -> BootDisk {
    let mut said = sysfs.read_uevent("/run/thimsy/bootdisk");
    let boot = BootDisk {
        disk: said.remove(&b"BOOT_DISK"[..]).unwrap_or_default(),
        emmc: said.get(&b"BOOT_EMMC"[..]).is_some_and(|v| v == b"1"),
    };
    if boot.disk.is_empty() {
        log.line(
            "no boot disk in /run/thimsy/bootdisk: drives are told apart by partition type only",
        );
    } else {
        let emmc = if boot.emmc { " (eMMC)" } else { "" };
        log.line(&format!("boot disk {}{emmc}", show(&boot.disk)));
    }
    boot
}

/// Ends what an earlier session left running: SIGTERM to the process and its group, then SIGKILL.
fn end_left_over(pid: i32, polite: u32) {
    let ends = |tries: u32| {
        for _ in 0..tries {
            if !alive(pid) {
                return true;
            }
            std::thread::sleep(Duration::from_millis(50));
        }
        !alive(pid)
    };
    for (signal, tries) in [(SIGTERM, polite), (SIGKILL, 20)] {
        let _ = send_signal(-pid, signal);
        let _ = send_signal(pid, signal);
        if ends(tries) {
            return;
        }
    }
}

impl Session {
    /// Everything up to the loop. None when the session cannot run, which it has logged.
    pub(super) fn start(options: Options) -> Option<Rc<Self>> {
        let signals = SignalSet::new(&[SIGCHLD, SIGTERM, SIGINT, SIGHUP]);
        signals.block();
        process::ignore(SIGPIPE);
        let signals = signals.descriptor();

        let sysfs = Sysfs::new(&options.root[..]);
        let log = Log::new(&options);
        for dir in [
            RUN_DIR,
            PROPS_DIR,
            STATE_DIR,
            FSCK_DIR,
            LOG_DIR,
            MEDIA_RW_DIR,
        ] {
            let _ = atomic_file::make_dirs(&sysfs.path(dir), 0o755);
        }
        let accounts = Accounts::read(&options.root);
        own_run_dirs(&options, &accounts, &log);
        link_heartbeat_dir(&sysfs, &log);
        log.open(&sysfs.path(format!("{LOG_DIR}/session.log")));
        log_panics(&log);
        let fake = if options.fake_hw {
            " (fake hardware)"
        } else {
            ""
        };
        let root = match &options.root[..] {
            b"" => String::new(),
            root => format!(", root {}", show(root)),
        };
        log.line(&format!("thimsy-session starting{fake}{root}"));
        nano::own_logs(&options, &log);

        let roots = config::Roots {
            persist_file: sysfs.path(volumes::PERSIST_FILE),
            run_dir: sysfs.path(PROPS_DIR),
        };
        let store = match config::ConfigStore::open(&roots) {
            Ok(store) => store,
            Err(why) => {
                log.line(&format!("cannot open the config store: {}", show(&why)));
                return None;
            }
        };
        let get = |key: &str| store.get(key.as_bytes()).unwrap_or_default();
        let set = |key: &str, value: &[u8]| {
            let _ = store.set(key.as_bytes(), value);
        };

        // ---- The device's facts ----
        let device = match sysfs.read_all(DEVICE_JSON).map(|text| {
            json::parse(&text, Default::default())
                .inspect_err(|why| log.line(&format!("device.json: {why}")))
        }) {
            Some(Ok(device)) => device,
            _ => Value::Null,
        };
        let power = &device["power"];
        let dev_image = get("ro.thimsy.build.type") == b"dev";
        let image = text([
            &get("ro.thimsy.build.version"),
            b" ",
            &get("ro.thimsy.build.date.utc"),
        ]);
        let wait = if options.fake_hw {
            60_000
        } else {
            NOTE_WAIT_MS
        };
        let (deep_sleep, said) = DeepSleepGuard::start(sysfs.clone(), &image, wait);
        if let Some(said) = said {
            log.line(&said);
        }
        if deep_sleep.turned_off() {
            set(sleep_notice::DEEP_FAILED_KEY, b"1");
        }
        let family = read_family(&sysfs, &get);
        let audio_cards = AudioCards::from_device(&device);
        let levels = Levels::new(&store, &audio_cards, &power["brightness_steps"]);
        // Nano's volume bar starts from the level the session keeps (Y-2b).
        levels::write_volume_mirror(&store, levels.volume());
        // The power chip's own long-press cut-off (a Phase 0 fact per device): at or under the 7 s hold the orderly
        // shutdown never gets its turn.
        if let Some(cutoff) = power["pmic_cutoff_ms"].as_int()
            && (1..=power_watch::ORDERLY).contains(&cutoff)
        {
            log.line(&format!(
                "device.json power.pmic_cutoff_ms {cutoff}: the power chip cuts the power before the 7 s hold's \
                 orderly shutdown"
            ));
        }
        let gpu_env = read_gpu_env(&sysfs, &log);
        let boot = read_boot_disk(&sysfs, &log);
        if !family.is_empty() {
            log.line(&format!("family {}", show(&family)));
        }
        let mut notes = Vec::new();
        let node_rules = load_node_rules(&sysfs.path(NODE_RULES_DIR), &mut notes);
        for note in notes {
            log.line(&format!("node rules: {note}"));
        }
        let mem_sleep = power["mem_sleep"].as_bytes().unwrap_or_default();
        let facts = Facts {
            mem_sleep: show(mem_sleep).into_owned(),
            family: show(&family).into_owned(),
            device,
            dev_image,
            audio_cards,
            gpu_env,
            boot,
            node_rules,
            accounts,
        };

        // ---- The keys that speak for a session ----
        set(KEY_SCRAPE_SERVICE, b"stopped"); // this session runs no scraper yet
        // A shutdown an earlier session of this boot had begun ended with it: left at "1", Nano and the long Power hold
        // would take this session for one that is powering off.
        if !get(KEY_SHUTDOWN_STARTED).is_empty() {
            set(KEY_SHUTDOWN_STARTED, b"");
        }
        // What the key holds was an earlier session's to carry out: Nano is not to ask for it again.
        let last = last_request(&get(KEY_REQUEST));
        set(KEY_TAKEN, &taken_value(&last));

        // ---- The loop's descriptors ----
        let (Ok(poll), Ok(signals)) = (thimsy_base::poll::Epoll::new(), signals) else {
            log.line("epoll or signalfd failed");
            return None;
        };
        let watches = match Watches::new(&sysfs.path(PROPS_DIR)) {
            Ok(watches) => watches,
            Err(e) => {
                let why = strerror(code(&e));
                log.line(&format!("cannot watch the config store: {why}"));
                return None;
            }
        };
        // padd's too: a quit or a command from before this session is not to run now. Read once the key is watched: one
        // written before that would run late, with padd's next one.
        let last_of_padd = last_request(&get(KEY_PADD_REQUEST));

        let session = Rc::new(Self {
            modules: ModuleHost::new(modules::all()),
            volumes: Volumes::new(&options, &sysfs),
            inputs: Inputs::new(&options, &sysfs),
            sleep: Sleep::new(&sysfs, dev_image, deep_sleep),
            asked: Asked::new(last, last_of_padd),
            keys: Keys::default(),
            nano: nano::Nano::default(),
            shutdown: super::shutdown::Shutdown::default(),
            supervisor: RefCell::default(),
            children: RefCell::default(),
            sources: RefCell::default(),
            quit: Cell::new(false),
            levels,
            watches,
            signals,
            poll,
            facts,
            store,
            sysfs,
            log,
            options,
        });
        session.set_up();
        Some(session)
    }

    fn set_up(self: &Rc<Self>) {
        let _ = self.wait_for(self.signals.as_raw_fd(), Source::Signals, false);
        let _ = self.wait_for(self.watches.changes.fd(), Source::Store, false);
        self.wake_after_a_crash();
        self.start_modules();
        if !self.options.fake_hw {
            // Mounts made later must reach Nano's namespace, a slave of this one.
            match mount_at(b"", b"/", "", MS_REC | MS_SHARED, "") {
                Ok(()) => self.nano.root_shared.set(true),
                // Without it a namespace of Nano's own would not see drives mounted later, so with no eMMC to mask Nano
                // shares this namespace and the directories stay visible (jail_dirs_for).
                Err(e) => self.kmsg(format!(
                    "making / shared failed: {}; with no eMMC Nano keeps this namespace and /sys/class/typec and \
                     /sys/kernel/config are not hidden",
                    strerror(code(&e))
                )),
            }
        }
        self.watch_input_list();

        // Nano first: everything else can wait for it. Its nodes' groups before it opens them.
        self.wait_for_gpu();
        self.apply_node_policy();
        // A launch an earlier session left runs until its module ends it (modules/launch.rs): a device it may have made
        // is not Nano's until then.
        let cgroups = CgroupTree::new(self.path("/sys/fs/cgroup"), self.options.fake_hw);
        let port_runs = !cgroups.launches().is_empty();
        self.inputs.nodes.borrow_mut().set_port_runs(port_runs);
        self.update_input_nodes(true);
        self.end_left_over_nano();
        self.end_left_over_checks();
        // Before Nano starts, so the staging point's own bind reaches no namespace of Nano's (W8-IDMAP-14).
        if let Err(why) = self.volumes.mounter.prepare_for_nano() {
            self.log(format!(
                "no private staging point, so ext2/3/4 drives will not mount: {why}"
            ));
        }
        let deferred_ran = self.sysfs.exists(DEFERRED_MARKER);
        if !deferred_ran {
            // rcD has not run this boot, and this is before it can run D20sound (core/audio_route.rs,
            // KEY_VOLUME_RESTORE).
            let multi = self.levels.multi_volume();
            if multi || !self.get(KEY_VOLUME_RESTORE).is_empty() {
                self.set(KEY_VOLUME_RESTORE, if multi { RESTORE_OWN } else { "" });
            }
            self.set(KEY_DEFERRED_DONE, "0");
            self.set(KEY_DRIVES_SCANNED, "0");
        }
        let padd = self.running_padd();
        self.nano.padd_pid.set(padd);
        self.supervise(|s| s.start(monotonic_ms(), deferred_ran, padd.is_some()));
        if let Some(pid) = padd {
            self.watch_padd(pid);
            self.log(format!("thimsy-padd runs as {pid}"));
        }

        self.open_uevents();
        self.update_input_nodes(true);
        self.know_present_inputs();
        self.check_nano_jail(); // an eMMC that appeared between Nano's start and the uevent socket

        self.read_kept_read_only();
        self.adopt_mounts();
        self.publish_volumes(); // the file exists from the start, so Nano can read it at once

        if self.is(KEY_FIRST_FRAME, "1") {
            self.supervise(|s| s.first_frame(monotonic_ms()));
        }
        if deferred_ran {
            self.go_on_after_a_session();
        }
        if self.options.fake_hw
            && let Some(mut replay) = self.sysfs.read_all(format!("{FAKE_HW_DIR}/uevent.replay"))
        {
            for event in parse_text_uevents(&mut replay, true) {
                self.on_uevent(&event);
            }
        }
        self.kmsg("started");
    }

    /// Before Nano starts, so their environment contributions reach the first Nano. A module's start must be quick
    /// (core/module.rs).
    fn start_modules(self: &Rc<Self>) {
        let services: Rc<dyn Services> = Rc::clone(self) as _;
        self.modules.start(&services);
        let names: String = self
            .modules
            .names()
            .iter()
            .map(|n| format!(" {n}"))
            .collect();
        self.log(format!(
            "modules:{}",
            if names.is_empty() { " none" } else { &names }
        ));
        for verb in self.modules.verbs().prefixes() {
            self.log(format!("module verb {verb}"));
        }
        self.watch_persist_file();
    }

    /// Nano needs the GPU's node, with its group set, when it starts. The driver is usually there by now; one that
    /// hangs must not keep the home away for good, so the wait ends and Nano says what it finds.
    fn wait_for_gpu(&self) {
        if !self.sysfs.exists(GPU_MODULE) {
            return; // none is loading: built in, or no such module
        }
        let from = monotonic_ms();
        while !self.sysfs.exists(GPU_MODULE_DONE) {
            if monotonic_ms() - from >= GPU_MODULE_WAIT {
                self.log(format!(
                    "the GPU's driver is still loading after {GPU_MODULE_WAIT} ms: going on"
                ));
                return;
            }
            std::thread::sleep(Duration::from_millis(2));
        }
        let waited = monotonic_ms() - from;
        if waited > 0 {
            self.log(format!("waited {waited} ms for the GPU's driver"));
        }
    }

    fn end_left_over_nano(&self) {
        let pid = read_pid_file(&self.path(nano::NANO_PID_FILE));
        let name = super::last_name(&self.options.nano);
        if pid <= 1 || !alive(pid) || !(name.is_empty() || contains(&cmdline(pid, b""), name)) {
            return;
        }
        self.log(format!("stopping Nano {pid} left by an earlier session"));
        end_left_over(pid, 40); // the card is then free for the next one
    }

    /// A check (fsck) started by an earlier session that died is still writing to its drive, and a coldplug here would
    /// check or mount that drive again under it (device-safety-4). Each check has a pid file; stop every one that still
    /// runs, as a clean stop does (SIGTERM to its group), before any drive is looked at. The drive is checked again
    /// from the start.
    fn end_left_over_checks(&self) {
        for name in self.sysfs.list(FSCK_DIR) {
            let file = self.path(text([FSCK_DIR.as_bytes(), b"/", &name]));
            let pid = read_pid_file(&file);
            if pid > 1 && alive(pid) && contains(&cmdline(pid, b""), b"fsck") {
                self.log(format!(
                    "stopping the check {pid} ({}) left by an earlier session",
                    show(&name)
                ));
                end_left_over(pid, 100);
            }
            super::remove_file(&file);
        }
    }

    /// S01padd's, when the pid is still padd's ("S01padd" too: its child before the exec). A pid file left by one that
    /// died can name another process, and taking that for padd leaves the pad dead.
    fn running_padd(&self) -> Option<i32> {
        let pid = read_pid_file(&self.path(nano::PADD_PID_FILE));
        (pid > 1 && alive(pid) && contains(&cmdline(pid, b""), b"padd")).then_some(pid)
    }

    fn open_uevents(&self) {
        let source = if self.options.fake_hw {
            let _ = atomic_file::make_dirs(&self.path(FAKE_HW_DIR), 0o755);
            let source = UeventSource::fifo(&self.path(format!("{FAKE_HW_DIR}/uevent")));
            let sink = UeventSink::Text(self.path(format!("{FAKE_HW_DIR}/udev")));
            let _ = self.inputs.programs.set(sink);
            source
        } else {
            let source = UeventSource::netlink();
            match UeventSink::udev() {
                Ok(sink) => drop(self.inputs.programs.set(sink)),
                Err(why) => self.log(format!(
                    "running programs hear of no new input device: {why}"
                )),
            }
            source
        };
        let mut source = match source {
            Ok(source) => source,
            Err(why) => return self.log(format!("no uevents: {why}")),
        };
        // The session's own subsystems and the modules' (io/netlink.rs): the rest are dropped unread.
        let mut filter = SubsystemFilter::new(self.modules.subsystems());
        filter.add("block");
        filter.add("input");
        for subsystem in NODE_SUBSYSTEMS {
            filter.add(subsystem); // the node policy's adds
        }
        source.filter = filter;
        let _ = self.wait_for(source.fd(), Source::Uevents, false);
        *self.watches.uevents.borrow_mut() = Some(source);
        self.apply_node_policy(); // a node added between the first walk and the socket
    }

    /// The config folder is one Nano's user can make names in: the list counts only as a regular file there. A FIFO is
    /// not waited on (a plain open held the session's start for good) and a link is not followed (io/run_paths.rs). No
    /// file is the usual case and says nothing.
    fn read_kept_read_only(&self) {
        let dir = self.path(volumes::KEEP_READ_ONLY_DIR);
        let name = volumes::KEEP_READ_ONLY_NAME;
        match read_regular_in(&dir, name.as_bytes(), volumes::KEEP_READ_ONLY_MAX) {
            Ok(text) => {
                let kept = parse_kept_read_only(&text);
                self.volumes.list.borrow_mut().set_kept_read_only(kept);
            }
            Err(why) => {
                let file = text([&dir, b"/", name.as_bytes()]);
                if fs::symlink_metadata(path(&file)).is_ok() {
                    self.log(format!("keep-read-only not read: {why}"));
                }
            }
        }
    }

    /// A respawned session: D10cards' coldplug has happened already, so it looks for drives here.
    fn go_on_after_a_session(&self) {
        self.volume_after_restore(false); // D20sound's word came while no session ran
        self.log("deferred services ran before this session; scanning drives");
        self.coldplug();
        if self.deferred_mark_is_there() || self.is(KEY_DEFERRED_DONE, "1") {
            // rcD finished before this session (its breadcrumb is there), or an earlier session already said so: it
            // reaped rcD, or rcD could not be started at all and nothing was coming. The scan above is this session's
            // own, and any announcement still queued is read before the key says the list holds it.
            self.drain_uevents();
            self.set_deferred_done();
            return;
        }
        // The marker says an earlier session started rcD, not that it finished: on a first boot D60firstboot may not
        // have made the games drive yet, and this scan cannot see a drive that does not exist. The key stays "0" and
        // the tick watches for rcD's breadcrumb, then reads the waiting uevents before setting it, as reap does.
        self.set(KEY_DEFERRED_DONE, "0");
        self.set(KEY_DRIVES_SCANNED, "0");
        self.drives_announced(); // this scan is one
        // The give-up is Nano's: 300 s after deferred-start's stamp (seconds since boot, CLOCK_BOOTTIME as Nano reads
        // it), not 300 s after this respawn, which could hold the key long past Nano's own seeding. No stamp (or one
        // that does not parse), no clock to count from: the respawn's own 300 s, so the watch still ends
        // (core/deferred_watch.rs).
        let mark = format!("{}/{}", boot_marks::DIR, boot_marks::DEFERRED_START);
        let stamp = self.sysfs.read_all(mark).unwrap_or_default();
        let boot = thimsy_base::sys::boot_ms();
        self.watches.deferred.set(Some(Deferred {
            look_at: monotonic_ms() + super::watches::DEFERRED_LOOK,
            give_up: boot + deferred_give_up_in(&stamp, boot as f64 / 1000.0),
        }));
        self.log("deferred services may still be running; waiting for rcD to finish");
    }

    /// padd's list of its own devices (core/input_nodes.rs). padd runs before the session, so the folder is there; made
    /// here only when padd could not start.
    fn watch_input_list(&self) {
        let dir = self.path(padd::INPUT_DIR);
        let watched = trusted_dir(&dir, true).and_then(|()| {
            self.inputs.list_ours.set(true);
            self.watches
                .watch_input_list(&dir)
                .map_err(|e| strerror(code(&e)))
        });
        if let Err(why) = watched {
            self.log(format!(
                "padd's list of devices is not read ({why}): games' rumble may not work"
            ));
        }
    }
}

/// A panic's message in session.log, beside the one on stderr, which nobody reads on a device.
fn log_panics(log: &Log) {
    let log = log.clone();
    let usual = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |panic| {
        log.line(&format!("{panic}"));
        usual(panic);
    }));
}
