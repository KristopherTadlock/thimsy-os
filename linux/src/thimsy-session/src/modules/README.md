# Session modules

Each session feature of the Linux catch-up (perf profiles, the battery, docked output, the USB gadget,
shader preload and the rest) is a module here: one file pair, `<Name>.h` and `<Name>.cpp`. Adding a
module edits nothing else. The interface is `src/core/Module.h`; `linux/docs/session.md`, "Modules",
describes it, with the shared runtime keys; DECISIONS.md CU-REG-SESSION has the reasons.

## Adding one

1. Pick a name that is a C++ identifier in UpperCamelCase (`Perf`, `SafeMode`, `AudioCard`). The file
   name is the name: the build turns `src/modules/Perf.cpp` into `THIMSY_SESSION_MODULE(Perf)`.
2. Write `<Name>.h` and `<Name>.cpp` (MIT, the SPDX line first). The `.cpp` defines, in namespace
   `thimsy::session`:

   ```cpp
   std::unique_ptr<Module> makePerfModule();
   ```

   returning the module, a subclass of `Module` whose `name()` returns the same name.
3. Put its pure decisions in `src/core/<Name>.{h,cpp}` when they are worth testing without the
   session (as `core/AudioRoute.h` is), or keep them in the module and test the module through
   `ModuleHost` with a fake `Services` (as `tests/module_host_test.cpp` does).
4. Tests: `tests/<name>_test.cpp`. The Makefile and CMakeLists.txt find every `tests/*_test.cpp`, and
   every module is linked into every test program, so a test can make its module directly.

Do not edit `Session.cpp`, `ModuleList.cpp`, the Makefile or CMakeLists.txt to add a module. If a module
needs something the interface does not offer, that is a change to `core/Module.h` and `Session.cpp`
of its own, recorded in DECISIONS.md.

## Rules

- **I5.** Modules are MIT, as the rest of thimsy-session: no code from Nano (`nano/`, Apache-2.0),
  copied or linked. A rule Nano also follows is written again from its documented behaviour, or
  passed as a store key.
- **Nothing per frame.** A module runs on the session's one thread, only when something happens: a
  request, a uevent of a subsystem it declared, a change of a key it watches, a timer it set, a sleep
  step, a start of Nano or of a game. Poll only with a timer, at a low rate (seconds), and only while
  the feature is on.
- **Do not block.** A sleep step or a tool run with `runWait` stays under a second, and says so in a
  comment. Longer work goes into a child (`Context::spawn`), whose end the module hears of.
- **Fake hardware.** Read and write devices through `Context::sysfs()` and `Context::path()`, so the
  same code runs under `--root` and `--fake-hw` in the E2E.
- **Device facts.** A fact not yet read on a unit is a named constant or a `device.json` field, with a
  TODO naming its Phase 0 check.

## The generated list

`ModuleList.cpp` includes `modules.inc`, which the build writes:

- the Makefile: `$(O)/gen/modules.inc`, rewritten only when the set of names changes;
- CMakeLists.txt: `<build>/generated/modules.inc`, at configure time (`CONFIGURE_DEPENDS` re-runs it
  when a file is added or removed).

Both sort the names, so modules start in name order. That order is also the order of environment
contributions (a later module's value for a variable replaces an earlier one's) and of sleep steps
of one rank.
