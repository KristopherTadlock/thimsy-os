# AL-03: Feature switches for each platform

- **Stage:** 1, Proof
- **Depends on:** [AL-02](02-android-build.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 11 (R12), 12
- **Status:** design for review. No code yet; code follows in this pull request after the review.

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
