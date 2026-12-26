# Adversarial review: `nano/NanoScreenCal.cpp` (584 lines)

Queue base `373eaef6`; at linux-next tip `14b93135` the only delta
in this file and its header is a comment rewording (DraStic removal),
so all findings stand at tip. Review only — no fixes, no merges.

Deduped against the Linux `Settings.cpp` review (`screencal.*`
deliberately excluded from the Linux settings dispatcher — finding 1
is the other side of that exclusion, not a re-file) and the
`test_nano_stubs.py` review (this file is the one `block-paths.txt`
entry; a second raw block path inside it would be free).

Evidence: static review of the file and `NanoScreenCal.h`, callers in
`NanoMenu.cpp` (boot re-apply), `NanoMenuInput.cpp` (wake re-apply),
`NanoMenuPS3Menu.cpp`/`NanoMenuPS3Data.h` (rows, actions, preview),
`nano/platform/firmware/Settings.cpp` (apply on write),
`nano/platform/linux/Settings.cpp` (exclusion),
`nano/build/sources.txt` (`[core]`), the Linux catalog device ids,
and `10-android-links.sh` (no `/dev/block` node on Linux). The local
checkout tripped an execution-risk notice, so the file was read as
plain text through the relay; nothing was built or run.

## Verdict

The Android feature itself is carefully built: values clamped to the
slider ranges, neutral stored as unset, a newest-wins worker so the
menu never waits on DRM, EBUSY retried, an identity LUT written
instead of a clear the kernel would ignore, the other LUT table
emptied so the composer cannot lock port 1 out of the shared gamma,
baseparameter checked for `BASP`/major/size before writing, both
CRCs recomputed, the partition write debounced and skipped when
unchanged, overscan preserved, preview never stores. The weaknesses
are where it sits in the architecture, what it trusts about identity
(port, slot, record), and success recorded where nothing was
verified: a failed or externally-reset LUT, a partial screen, a
failed partition write, and an untouched device whose stock vendor
properties get overwritten at boot.

## Medium-high

1. **Firmware-shaped code in `[core]`, with no Linux seam — dead or
   half-alive on Linux.** `nano/build/sources.txt` lists this file
   in `[core]` ("shared files compiled on every platform"), but
   everything in it is Android/firmware detail: `cutils` properties
   (`persist.gammaos.nano.screencal.*`, `persist.vendor.*`),
   `/dev/block/by-name/baseparameter`, the Rockchip composer's
   screen-on pass, u-boot's record format, `android::screencal`
   namespace. There is no platform seam; the only gate is
   `supported()` (`:537-545`) matching `ro.gammaos.device` against
   `anbernicrgds`/`anbernicrgdsplus`. Linux never sets those values
   (the catalog ids are `anbernic-rg-ds`/`anbernic-rg-ds-plus`), the
   Linux settings dispatcher deliberately excludes `screencal.*`
   (`nano/platform/linux/Settings.cpp:64`), and the Linux root
   deliberately has no `/dev/block` node so the baseparameter write
   finds nothing (`10-android-links.sh:26`). So on a Linux RG DS
   the feature is compiled in and unreachable — and if the gate ever
   did turn true there (imported Android properties), it would be
   half-alive in the worst way: the row visible, sliders that
   cannot persist because the dispatcher refuses the keys,
   preview/apply reading defaults, a live atomic commit to
   `/dev/dri/card0`, a failing partition write, and
   `persist.vendor.*` mirrors written for a composer that does not
   exist. The shared part is the decision (calibration values,
   clamping, LUT maths, record layout); persistence and apply are
   platform detail and belong behind the seam, with Linux either
   implementing it (CTM/BCSH where the kernel offers it, its own
   store) or stubbing it the way `fake_settings_test.cpp` already
   has to.
2. **The whole partition is rewritten to change two records.**
   `writeBaseparameter` reads the entire partition (up to 8 MiB,
   `:378-390`), patches two records in memory, and `pwrite`s the
   whole buffer back (`:469`). A short write is detected but not
   retried or rolled back — the bytes already written stay — and
   power loss during the debounced write leaves a torn image:
   records this feature never touched are rewritten with identical
   bytes and can still be the ones corrupted. The per-record CRCs
   make u-boot reject a torn record, so the failure mode is
   "calibration (and whatever else baseparameter carried) silently
   stops applying", discovered at next boot. Writing only the
   changed ranges (headers plus the two records) shrinks the
   window by orders of magnitude; nothing here needs the rest of
   the image touched.
3. **LUT state is assumed, and failure is recorded as success.**
   In `commitLive`, if `makeLevelsBlob` fails or the port has no
   LUT property, the commit still succeeds on BCSH alone and
   `st.last`/`haveLast` are updated (`:270-300`), so
   `levelsChanged` is false from then on: the missing table is
   never retried until the user moves a level slider again. The
   same assumption runs the other way — `last[]` is treated as
   kernel state and never re-read, so if the composer, a modeset,
   or screen-off/on resets the gamma/cubic table, the wake path's
   `applyFromProps()` rewrites BCSH (always added) but not the
   unchanged LUT, despite the header's "re-applied at boot and
   after wake". `lutProp.value` is likewise a sentinel set to 1
   (`:298`), not the blob id the kernel holds. BCSH and levels
   have opposite honesty: one is rewritten every time, the other
   is written once and believed forever.

## Medium

4. **Slot and record identity in baseparameter is trusted, not
   checked.** Slot search takes the first header matching
   type+id (`:415`), or the first type-0 header with a plausible
   offset (`:418`); duplicate slots for the same DSI id are left
   stale for u-boot to choose between. The only offset check is
   `off && off + rec <= size` (`:400`, `:422`) — no lower bound
   past the 104-byte header area, no alignment, no overlap or
   alias check, so two slots pointing at one record make the
   second screen overwrite the first while both headers name the
   surviving (bottom) record, and an offset into the header area
   overwrites other slots' headers. Version handling accepts any
   minor for majors 2 and 3 but only exact 3.0 gets the v3 layout
   (`:391-392`); a 3.1 image would be written with v2 record size
   and CRC placement. And the "untouched calibration leaves a
   stock partition alone" guard (`:397-403`) decides "ours" by
   *any* DSI-typed slot whose record's `screen_info[0]` is
   DSI-typed — not by slot id or the `DISP_<slot>` flag this code
   writes — so a stock template DSI record (the header says the
   stock image has one, empty) can count as ours and a neutral
   boot apply writes full records into a partition the user never
   touched.
5. **An untouched device still gets its stock vendor properties
   overwritten.** `mirrorComposerProps` skips a field only when
   calibration is neutral *and* the current value is empty
   (`:528`); if stock firmware set `persist.vendor.brightness.main`
   (or any of the eight), the boot-time `applyFromProps()` mirrors
   neutral 50 over it, contradicting the comment's "untouched
   devices get no props". There is no record of whether Nano ever
   touched calibration, so "cur is set" cannot distinguish stock
   values from Nano's own earlier mirror — the state needed to
   leave stock alone (or to restore it on reset) does not exist.
6. **Screen identity is a port number and nothing else.**
   `discover` binds a connector to a port purely by `CRTC_ID`
   (`:166-177`): connector type/id are never checked, a second
   CRTC claiming the same `PORT_ID` overwrites the first
   (`:154-155`), and a second connector on the same CRTC
   overwrites the first. Whatever is routed to that CRTC — an
   external display in a monitor mode, say — receives the panel's
   BCSH/LUT live and gets its mode written into the panel's
   baseparameter record. Validity is `bri.id && sat.id` only
   (`:179`), so contrast, hue, gamma and cubic can each be absent
   and silently unapplied, and `discover` succeeds if *either*
   port is valid: the other screen is skipped live and in
   baseparameter (one log line) but still mirrored into composer
   properties, with the void API reporting nothing to the menu.
7. **Parsing and property writes fail silently into wrong
   values.** `load` uses `atoi` (`:78`, `:81`): a garbage property
   (`"abc"`, `""` handled, `"50junk"` accepted as 50) becomes 0
   and clamps to the *low* end — brightness 0, levels 20 — instead
   of the default; a long digit string is `atoi` overflow (UB)
   before the clamp ever runs. `store` and `mirrorComposerProps`
   ignore every `property_set` result (`:93`, `:530`), so a failed
   reset/copy is a silent no-op and the following `applyFromProps`
   faithfully reapplies the old values. `isCalibrationKey` is a
   bare prefix test (`:547-549`), wider than the 14 real keys, so
   any `persist.gammaos.nano.screencal.*` write triggers a full
   apply+mirror.
8. **Kernel-supplied sizes are unbounded.** `readProps` builds
   `std::string(gp.name)` (`:129`) from the fixed 32-byte DRM name
   field with no NUL guarantee — a 32-character property name
   reads past the struct. `makeLevelsBlob` trusts
   `GAMMA_LUT_SIZE` (`:209`): size 1 divides by `n - 1` (NaN into
   `lround`, UB), a huge size is an unbounded `lut.resize` whose
   `bad_alloc` terminates the worker, and `blob.length` truncates
   to `uint32_t`. The supported-device gate makes these
   kernel-trusted values today; they are still one driver change
   from a crash in a detached thread.
9. **Worker failure drops the final value, and thread-start
   failure is permanent.** `submitLive` clears `gWPending` before
   committing; if the commit and its one rediscovery retry both
   fail (EBUSY past the 100 ms retry window, `:286-290`, is
   enough), nothing is requeued — the slider's final value is
   stored and mirrored to baseparameter but never applied live
   until the next change, boot, or wake. Both thread starters set
   their started flag before constructing `std::thread`
   (`:313-314`, `:490-491`); if construction throws, the flag
   stays true, the exception propagates into the menu/settings
   caller, and live apply (or the partition mirror) is silently
   dead for the process. `drmIo` also retries `EAGAIN` with no
   bound (`:110-114`).
10. **Baseparameter failure is invisible and unretried.** The
    debounce thread ignores `writeBaseparameter`'s result and
    mirrors composer properties regardless (`:504-505`); a failed
    or partial write (one screen skipped for invalid port/no
    mode, `:410-414`, still returns `ok` if the write itself
    worked) is not retried until the next `applyFromProps`, and
    nothing surfaces to the user whose "kept across reboots"
    promise (the row's own description) just broke.

## Medium-low

11. `supported()` caches into a plain static `int` (`:538-544`)
    read/written from menu, input, and settings threads with no
    synchronisation, and latches whatever the first call saw —
    a call before `ro.gammaos.device` is populated disables the
    feature until restart.
12. No test links this file: the only test reference is
    `fake_settings_test.cpp` stubbing `isCalibrationKey`/
    `applyFromProps` because the real TU needs DRM headers. The
    pure parts — clamping/parsing, LUT generation (cubic order,
    gamma endpoints), baseparameter record layout and CRCs, slot
    allocation, the neutral/stock guards — are exactly the parts
    findings 4, 5, 7 and 8 live in, and none is presented anywhere.

## Suggested order

1. Decide the seam (finding 1): shared calibration decision,
   platform persistence/apply; Linux implements or stubs
   explicitly instead of compiling firmware code behind a
   property-value gate.
2. Partition-write safety (findings 2, 4, 10): write changed
   ranges only, validate slot offsets/aliasing/duplicates and
   version exactly, identify "ours" by what this code writes,
   retry/report failure.
3. State honesty (findings 3, 5, 6, 9): re-read or invalidate LUT
   state on wake/modeset, record failure as failure, requeue the
   final value, track whether Nano ever touched calibration
   before mirroring over stock properties, check connector
   identity and per-field validity.
4. Parsing/bounds/tests (findings 7, 8, 11, 12): strict integer
   parse with default-on-garbage, checked `property_set`, bounded
   LUT size and name handling, and host tests for the pure parts.

## Gaps

Static review only: the local checkout tripped an execution-risk
notice, so the file, header, and callers were read as plain text
through the relay and nothing was built or run. No RG DS/Plus
device, DRM, composer, u-boot, or baseparameter partition was
exercised; record-format and composer semantics are taken from the
file's own comments, the stock template's actual contents were not
inspected (finding 4's stock-record case is by construction from
the guard's shape), and the absence of `ro.gammaos.device` on Linux
is from catalog/grep evidence, not a Linux boot on the hardware.
