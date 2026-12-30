# thimsy-session

The Linux image's session manager: it starts and supervises Nano and every game, owns drives, the system keys and
sleep, and carries out Nano's requests. `linux/docs/session.md` is its document and its contract with Nano. MIT, Rust:
`rust/crates/thimsy-session`, which Buildroot's `thimsy-rust` builds, installed as `/usr/libexec/thimsy/session`. It was
written in C++ and is in Rust since 2026-12-30.

| Where | What |
|---|---|
| `src/core/` | the rules, with no system call: time and facts come in, decisions go out |
| `src/io/` | what they need of the system; the calls into C are in `io/sys/`, one file for each subject |
| `src/modules/` | one feature each (below) |
| `src/session.rs`, `src/session/`, `src/main.rs` | the session itself, one epoll loop, and the program |
| `src/{core,io,modules}/tests/`, `src/testing.rs` | the tests and what they share: a temporary root, a fake session, a rig that runs modules on a fake clock |

## Tests

- The unit tests run with everything else in `rust/`: `tests/run.sh rust`, or `cargo test -p thimsy-session` there.
- The end-to-end tests are here, in Python (`tests/e2e/`): the real program with `--root R --fake-hw --tooldir T`, on a
  folder that stands in for the device. `make check` builds the program and runs them. A panic on the program's stderr
  fails them. `tests/run.sh cxx` has them as the suite `thimsy-session`.

## Modules

Each session feature of the Linux catch-up (performance profiles, the battery, docked output, the USB gadget, shader
preload and the rest) is a module. The interface is `src/core/module.rs`; `linux/docs/session.md`, "Modules", describes
it, with the shared runtime keys; DECISIONS.md CU-REG-SESSION has the reasons.

### Adding one

1. Pick a name: `perf`, `safe_mode`, `audio_card` for the file, `Perf`, `SafeMode`, `AudioCard` for the module.
2. Write `src/modules/<name>.rs` (the SPDX line first). It has the module, a struct with `impl Module` whose `name()` is
   its name, and

   ```rust
   pub fn make() -> Box<dyn Module> {
       Box::new(Perf::default())
   }
   ```

3. Name it in `modules!` in `src/modules.rs`, in the order of the alphabet: that is the order modules start in, of their
   environment contributions (a later module's value for a variable replaces an earlier one's) and of the sleep steps of
   one rank.
4. Put its decisions in `src/core/<name>.rs` when they are worth testing without the session (as `core/audio_route.rs`
   is), or keep them in the module and test the module through a `Rig` (`src/testing.rs`). What it does to the device
   that a test cannot have is a trait of its own, whose real side is in `src/io/` (as `io/usb.rs` is).
5. Tests: `src/modules/tests/<name>.rs`, named in `src/modules/tests.rs`.

Nothing else changes. If a module needs something the interface does not offer, that is a change to `core/module.rs` and
the session of its own, recorded in DECISIONS.md.

### Rules

- **I5.** Modules are MIT, as the rest of thimsy-session: no code from Nano (`nano/`, Apache-2.0), copied or linked. A
  rule Nano also follows is in `rust/crates/nano-rules`, whose test holds it against Nano's own header, or is passed as a
  store key.
- **Nothing per frame.** A module runs on the session's one thread, only when something happens: a request, a uevent of a
  subsystem it declared, a change of a key it watches, a timer it set, a sleep step, a start of Nano or of a game. Poll
  only with a timer, at a low rate (seconds), and only while the feature is on.
- **Do not block.** A sleep step, or a tool run with `run_wait`, stays under a second, and says so in a comment. Longer
  work goes into a child (`Context::spawn_then`), whose end the module hears of.
- **Hold no borrow over a call on the `Context`.** A call can lead back into the session: requests and what a module asks
  of itself are put off until its call has ended, but a `RefCell` borrowed across one is a panic waiting for the day it is
  not.
- **A panic in a module is logged, and the module goes on**, as a module that has lost one event. Nothing that comes from
  outside (a file, a key, a request, a child) may reach one: no `unwrap` and no index on it.
- **Fake hardware.** Read and write devices through `Context::sysfs()` and `Context::path()`, so the same code runs under
  `--root` and `--fake-hw` in the end-to-end tests.
- **Device facts.** A fact not yet read on a unit is a named constant or a `device.json` field, with a TODO naming its
  Phase 0 check.
