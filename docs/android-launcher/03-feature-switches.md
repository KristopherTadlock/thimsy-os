# AL-03: Feature switches for each platform

- **Stage:** 1, Proof
- **Depends on:** [AL-02](02-android-build.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 11 (R12), 12
- **Status:** built. Checked on GitHub (see [Checks](#checks)); not yet run on a device.

## Goal
One table says which platforms have each feature. A platform without a feature has no code, no stub and no menu row for it.

## Today
- `nanoplat::Cap` has 69 values. Every platform must answer each one, so a feature a platform can never have is a run-time "false".
- The 39 seam headers in `nano/platform/seams` need an implementation on every platform. Several are stubs that only return false or an empty list.
- Shared code asks `has(Cap::...)` in about 60 places.
- `Settings::supports()` hides single setting rows.

## Design
### The table
`nano/features.json`, with a schema:

| Field | Meaning |
|---|---|
| `id` | short name, such as `swap` |
| `title` | plain name for reports |
| `platforms` | `on`, or `{"off": "<reason>"}`, for firmware, linux and android |
| `caps`, `seams`, `settings` | what belongs to the feature |
| `sources`, `assets` | files compiled or packed only when it is on |
| `parity` | its rows in `docs/linux/PARITY.md` |

The host platform follows the platform a test asks for, so one test run can check the launcher's menus and another Linux's.

### What is generated
`tools/nano-tree/features.py` writes:
1. `nano/NanoFeatures.gen.h`: `namespace feature { inline constexpr bool kSwap = true; ... }` for the platform being built
2. the source lists for CMake
3. the list of setting keys
4. a table for the documents

The generated files for the firmware are committed, because its build does not run this tool. A test checks that they are current.

### In shared code
```cpp
if constexpr (feature::kSwap) {
    rows.push_back(swapRow());
}
```
- In an ordinary function the unused branch is still checked by the compiler, but nothing in it has to exist when linking. The seam's header is still included; its implementation is not needed.
- Where a feature has its own files, those are left out of the build.
- Run-time answers stay in `Cap`, only for features that are on.

### Moving over
1. The table with every current `Cap`, seam and platform answer. No behaviour change.
2. Features the launcher can never have, so that it starts without their stubs.
3. Existing features, a few per pull request afterwards. Both forms work side by side.

## Files
- `nano/features.json`, `nano/features.schema.json`, `nano/NanoFeatures.gen.h`
- `tools/nano-tree/features.py`, `tools/nano-tree/tests/test_features.py`
- `nano/cmake/sources.cmake`

## Tests
- Every `Cap` and seam belongs to exactly one feature.
- Every feature has an entry for each platform; every off has a reason.
- A feature that is off has no source in that platform's build.
- For firmware and Linux, the menu rows in the host scenarios are the same before and after.

## Done when
- The table covers everything, the three builds pass, and at least one feature (Swap) is off for the launcher with no stub.

## Risks
- The firmware is built by AOSP's own build files, so its source list needs a check that it agrees with the table. Until `linux-next` is the main branch, new features also arrive from `nano-144` and get their entry at the sync merge.

## As built
- The table has 78 features. The firmware has all of them and Linux 60. The launcher starts with one; 40 more are marked with the pull request that adds them. [features.md](features.md) lists them all.
- 14 shared source files that belong to features the launcher lacks are left out of its build. Shared code no longer calls them, nor 11 of the platform parts (seams). Turning such a feature on brings its code back into the build, and the link fails until the launcher has its part.
- Swap is off for the launcher: no row, no setting and no stub.
- Generated stubs: 91 before, 41 after. Hand-written seams in `nano/platform/android/Seams.cpp`: 39 before, 28 after.
- `nano-headless` can be built with any platform's features: `HOST_FEATURES=android` for make, `THIMSY_NANO_FEATURES=android` for `tests/run.sh scenarios`. The "Android core" workflow boots it with the launcher's features and moves through the home.

### Different from the design
- **One header for all platforms.** `NanoFeatures.gen.h` holds the three answers, and the build names its platform with a define. The design had a header written for each build. One committed file needs no generator in any build, and the firmware's build needs no change at all.
- **Rows of tables use `#if`.** A row in a C++ table cannot be inside `if constexpr`, so each feature also has a `NANO_HAS_...` name.
- **Setting rows** of a feature that is off are hidden by one shared check. Swap's row is left out of the program; the other rows are still in it, hidden, until their feature moves over.
- **The source list** is `nano/cmake/features.gen.cmake`, for the launcher only. Linux keeps its own lists, and a test checks that they agree with the table.

### What is left
- **41 generated stubs**: all from the files that draw straight to the display. [AL-05](https://github.com/KristopherTadlock/thimsy-os/pull/178) gives the launcher a window and removes them.
- **28 seams** still have an empty or simple answer in the launcher. Those of features to come are replaced by their pull requests. A few belong to features the launcher will never have, such as the dashboard on the bottom screen; they are called from many places and move over in step 3.

## Checks
On GitHub, for this pull request:
- the launcher's library builds and links with the 41 stubs above and nothing left undefined
- Nano with the launcher's features builds on the host with no generated stub at all, boots and moves through the home
- Linux's program builds with Linux's features, and all of Nano's C++ tests pass
- every host scenario that is played today passes as before, with the firmware's features

`test_features.py` checks the table, each mistake it can hold, and that the builds agree with it. `NanoFeatures_test.cpp` checks each platform's answers. For Linux, a test checks that a capability is off in the table exactly where Linux already said "never", so its rows cannot change.

The firmware was not built: that needs AOSP. Every switch is on there, so its code paths are the same as before.
