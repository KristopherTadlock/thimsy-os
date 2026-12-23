# nano/platform/seams: new platform seams

Since the catch-up's registries (CU-REG-NANO; `docs/linux/IMPLEMENTATION.md`, "Catch-up
registries"), `nano/NanoPlatform.h` is not edited for a new seam. Its classes (Display, Launcher,
Audio, Volumes, Power, SystemActions, InputPolicy, Network, Boot, Capabilities, Settings,
Emulators, GamePause, ExternalPads) and the `Cap` list stay as they are; every capability the
catch-up needs is already declared there.

A new seam is a free-function header and one implementation per platform:

- `nano/platform/seams/<Name>.h`: the functions shared code calls, in `namespace nanoseam`,
  with a comment that says what each does on every platform, which thread may call it, and
  whether it blocks. No platform types in the header (no Android, no libthimsy).
- `nano/platform/firmware/<Name>.cpp`: Android's behaviour, moved there unchanged (the exact
  commands and properties the shared code used before). `nano/Android.bp` compiles
  `platform/firmware/*.cpp` by glob, so no build line is added.
- `nano/platform/linux/<Name>.cpp`: Linux's implementation (listed in `nano/build/sources.d/`
  or `sources.txt`'s `[linux]`, with its test in `platform/linux/tests/mk.d/<package>.mk`).
- `nano/platform/host/<Name>.cpp`: the host's fake, so the headless scenarios and the unit tests
  run without a device (listed in `[host]` the same way).

`Folders.h` is a header alone: its names are literals on the firmware and Linux, and read from the
app's environment on the Android app (docs/android-launcher/04-folder-roots.md).

`Window.h` has an implementation on the Android app and the host only: no other platform has a window
that is given to Nano and taken away (docs/android-launcher/05-window-surface.md).

`AppState.h` likewise: only there does Nano stay open behind a game it started
(docs/android-launcher/06-stay-open.md).

Rules:

- The shared code calls the seam; it never tests which platform it is on.
- Linux's and the host's files are fork-only; the header and the firmware file are in the Android
  patch, so the commit that adds them is an `android-surface:` commit.
- A seam that needs a capability check uses `Platform::has(Cap::...)` with an existing `Cap`;
  Linux's answer is the rule in `platform/linux/Capabilities.cpp`.
- No per-frame cost while the feature is off: read files and keys on change or at a low rate,
  never from the render loop.
- Licensing (I5): the MIT Linux programs never include these headers; they read the same keys or
  files instead.
