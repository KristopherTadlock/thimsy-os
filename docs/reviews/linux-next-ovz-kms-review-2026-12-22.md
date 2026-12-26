# Adversarial review: `linux/tools/overlay-z/src/kms.c`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (473 lines). The file and `kms.h`
are byte-identical at current linux-next tip `3f3bc53d` (empty diff),
so the findings stand at tip.

Deduped against the `ovz_game.c` review (explicit menu plane not
validated, stacking best-effort, alpha/rotation/blend inherited,
`ovz_dumb_create` collapsing errors to -1, restore skipped when the
saved fb's owner is gone), the `ovz_plane.c` review (non-linear
overlay arm accepting any modifier, optional properties silently not
applying, dump/commit card and preferred-mode disagreement, the
`1u << j` CRTC shift in dump), the `ovz_core.c`/`ovz-sample`
reviews, and the `libthimsy/src/kms.cpp` review (lease plan over ids
and masks, encoder identity, plane formats). Cited, not re-raised;
what follows is this file's own false confidence.

Evidence: full read with `kms.h` and the two callers (`ovz_game.c`,
`ovz_plane.c`); the TU compiles clean under
`-std=c11 -Wall -Wextra -Werror -Wshadow` against system libdrm; a
small probe harness exercised the pure helpers and the null-`err`
path. No device/DRM master run.

## Verdict

The seam is right: one libdrm helper TU for the overlay test
programs — card scan with a built-in-panel preference, preferred
mode, a master failure that names the remedy (`ovz-run`), the saved
mode/fb for restore, properties by name, `IN_FORMATS` modifier
lookup with the linear fallback, dumb buffers with cleanup on every
failure arm, and atomic plane/modeset request builders. The
weaknesses are identity and failure honesty at the joins: the
connector/CRTC/plane/fb choices are snapshots taken by first match
and never bound to the thing they name, several successes mean "the
request was built" rather than "the state was applied", and partial
failures leave partial state behind — in the request, in the struct,
or on the display.

## Medium-high

1. **Output picking has no fallback, and the CRTC is not bound to the
   connector.** `pick_output` (`:213-283`) commits to one connector —
   the first connected built-in, else the first connected — and only
   then looks for a CRTC. A built-in panel that is connected with
   modes but has no usable encoder/CRTC fails the whole open even
   when a docked HDMI output would work; the scan in `ovz_kms_open`
   likewise stops at the first card with a connected connector, so a
   card whose output cannot be driven blocks a later card that can.
   The CRTC itself is taken from the current encoder's `crtc_id`
   without checking it appears in `res->crtcs`; if it does not
   (stale encoder state across a hot-unplug), `crtc_index` keeps its
   memset value 0 and every later `plane_on_crtc` test silently
   answers for CRTC 0 while commits target the other CRTC. The
   fallback arm takes the first encoder's first possible CRTC with
   no check whether that CRTC is already driving another connected
   connector, so on a docked dual-output setup the test modeset
   steals or clones the other output's CRTC; `ovz_atomic_modeset`
   then sets only this connector's `CRTC_ID`, leaving the other
   connector pointing at the same CRTC for the kernel to resolve.
   A named connector is matched by the generated name alone, and
   unknown connector types all generate `Unknown-<id>` (probe:
   type 0 and type 99 both `Unknown-1`), so two such connectors are
   indistinguishable to `--connector`.

2. **Master is taken whether or not it was asked for, and cap/state
   flags outlive the fd.** `ovz_kms_open` (`:326-330`) runs
   `drmIsMaster || drmSetMaster` unconditionally: with
   `need_master=0` — the read-only use the header describes — the
   tool still becomes DRM master whenever nobody holds it, blocking
   the home from restarting until the tool exits, and `k->master`
   then also arms `ovz_kms_restore` for a caller that never asked to
   modeset. The universal-planes cap failure is recorded in
   `k->universal` and otherwise ignored, so `ovz_primary_plane`
   silently returns 0 (legacy plane resources list no primary) with
   no distinction from "this CRTC has no primary". After
   `ovz_kms_close`, `k->atomic`/`k->universal`/`k->master` keep their
   values, so `ovz_kms_enable_atomic` on the closed struct returns
   success without touching a card. The saved state is one
   connector's: a CRTC cloning to two connectors restores only the
   picked one; a mode-valid CRTC with `buffer_id == 0` (blanked)
   saves nothing restorable; and restore (`:353-361`) checks only
   that *some* fb with the saved id exists — fb ids are recycled, so
   the original owner's exit plus a new allocation can put a
   different client's buffer, at a different size, under the saved
   mode. The `drmModeSetCrtc` result is discarded and `have_saved`
   is never cleared, so a second restore re-applies the stale mode
   over whatever the home set since.

3. **Plane selection is first-possible, not bound to current state or
   capability.** `ovz_primary_plane` (`:154-164`) returns the first
   primary whose `possible_crtcs` includes this CRTC — not the plane
   currently bound to it, with no format check; on drivers exposing
   several primaries per CRTC the test can modeset a different
   primary than the home was using and record facts about the wrong
   plane. `ovz_overlay_plane` (`:192-207`) likewise takes the first
   overlay offering the format, without checking whether it is
   currently scanning out on another CRTC (the commit then moves it,
   blanking that output), its scaling limits, or its zpos/blend
   reach (the stacking half is filed in the game/plane reviews).
   The modifier query underneath caps at 64: `ovz_plane_has` reads
   at most 64 modifiers, so a plane whose linear entry is the 65th
   is reported as not taking linear buffers and skipped;
   `ovz_plane_mods` returns the total count, which can exceed `max`
   (the header's "up to MAX, returns how many" does not say which),
   and both callers have to re-clamp. An `IN_FORMATS` blob that
   exists but cannot be fetched returns 0 modifiers, while a missing
   property falls back to linear — a transient fetch failure and a
   genuinely format-less plane are the same answer, and neither is
   distinguished from "offers nothing".

4. **The atomic builders leave partial requests and validate almost
   nothing.** `ovz_atomic_plane` (`:412-442`) adds properties one by
   one and returns -1 mid-way, leaving the already-added half in
   `req`; callers that check the return discard the request, but the
   "every other plane off" sweep in `ovz_plane.c` commits it anyway
   (filed there) — a plane-disable that added `FB_ID=0` but not
   `CRTC_ID=0` then poisons the whole commit instead of being
   absent from it. `ovz_plane_props_load` reports success with only
   `FB_ID`/`CRTC_ID` present, while the builder also requires the
   six rectangle properties, so "props loaded" does not mean "plane
   committable" and the failure surfaces per-commit. The props struct
   does not record which plane it was loaded from, and the builder
   pairs it with `s->plane_id` unchecked: menu props applied to the
   primary (or vice versa) silently use the other plane's
   zpos-mutability/range/blend presence. State values are unchecked:
   zero `w`/`h`/`src_w`/`src_h` with a live fb, a zpos outside the
   loaded range, an arbitrary rotation bitmask, and any non-zero
   `blend` meaning premultiplied all build a "successful" request
   for the kernel to refuse. `ovz_atomic_modeset` has the same
   partial shape: a failure adding `ACTIVE` or the connector's
   `CRTC_ID` leaves `MODE_ID` (and the new blob) in the request.
   The silent-optional-property half (zpos/rotation/blend/alpha) is
   filed in the plane review and not re-raised.

5. **The dumb-buffer contract is 32 bpp by assumption, and identity is
   the caller's word.** `ovz_dumb_create` (`:368-392`) always creates
   a 32-bpp buffer and registers a single-plane fb, whatever
   `fourcc` says: a caller passing `DRM_FORMAT_NV12` or `RGB565`
   gets a pitch/size for the wrong layout and an fb the kernel may
   accept with the wrong interpretation. The header does not state
   the restriction; today's callers pass only ARGB/XRGB8888. Calling
   create on a struct that already holds a live buffer memsets it,
   leaking the handle, fb and mapping; `ovz_dumb_destroy` trusts the
   fd it is handed, and handle/fb numbers are per-file, so destroying
   through the wrong fd can remove another buffer that happens to
   share the numbers. The mapping's contents are whatever the kernel
   left — no zeroing — so a partially drawn menu/game buffer shows
   stale pixels in the undrawn part, indistinguishable from a
   blending bug in the very tests this tool runs. (Error collapse to
   -1 is filed in the game review.)

## Medium

- **`err` is optional in the guard, mandatory in the body.**
  `ovz_kms_open` checks `err && err_len` before clearing it, then
  `pick_output`/`open_one` `snprintf(err, …)` unconditionally and the
  scan branch reads `err[0]`; passing `NULL` segfaults (probe:
  no `/dev/dri`, `ovz_kms_open(&k,NULL,NULL,0,0,NULL,0)` → SIGSEGV)
  instead of returning -1. The card scan covers only `card0`–`card7`
  and overwrites `err` per card, so a permission failure on the real
  card is masked by a later card's "no connected connector"; a device
  path longer than 63 bytes is stored truncated in `k->path`, so
  later diagnostics name a path that was never opened.
- **Property lookup cannot tell absent from unreadable.**
  `ovz_prop` (`:71-89`) skips properties whose
  `drmModeGetProperty` fails and returns 0 exactly as for a missing
  property; duplicate names resolve first-wins; `*value` is left
  untouched on absence, so a caller reusing a variable reads the
  previous property's value as this one's. `ovz_prop_enum` shifts
  `1ull << value` for bitmask properties with no bound check
  (a value ≥ 64 is UB) and also resolves duplicate names first-wins.
- **zpos range is signed folklore in unsigned fields.** A signed-range
  zpos stores its negative minimum as a two's-complement `uint64_t`
  in `zpos_min`; the callers' `(int64_t)` casts recover it on this
  platform, but nothing in the header says the fields are signed
  values in unsigned storage, and a range property with fewer than
  two values falls back to min=max=current value, which callers then
  clamp against as if it were the range.
- **`1u << crtc_index` is UB at 32+ CRTCs** in `plane_on_crtc`
  (`:147`) and in `pick_output`'s encoder walk (`:266`) — the same
  shape filed for `ovz_plane.c`'s dump, here on the selection path
  itself. `possible_crtcs` is a 32-bit mask, so CRTCs past 31 are
  unrepresentable and should be refused, not shifted into.
- **Nothing tests this file.** `make check` builds only
  `ovz_core.c` + `core_test.c`; `kms.c` is compiled only into the
  two programs that need a dev image, so the pure helpers that could
  be host-tested (`ovz_connector_name`, `ovz_mode_period_ms`,
  `ovz_prop_enum`, the `prop_is` extended-type logic) have no
  coverage at all, and a regression in them is found on hardware.
- Mode period (`:53-58`) trusts `clock`/`htotal`/`vtotal` when
  present and falls back to `vrefresh`; an interlaced mode's period
  is the frame period, not the field period the flip cadence follows,
  and a mode with a bogus clock reports a confident wrong period
  rather than 0. `ovz_now_ms`/`ovz_now_us` ignore the
  `clock_gettime` result (unreachable for `CLOCK_MONOTONIC` in
  practice).

## Cleared

- The connector-type table is correct through `USB` (20), and the
  built-in set (DSI/eDP/LVDS/DPI) matches the header's promise.
- `prop_is` handles the extended-type encoding correctly: a
  signed-range property does not match a plain-range query and vice
  versa.
- `crtc_x`/`crtc_y` sign-extend correctly into the property value;
  `src_w`/`src_h` are cast before the 16.16 shift.
- `ovz_dumb_create` cleans up handle/mapping on every failure arm,
  and `ovz_kms_open` closes the fd on every failure after open.
- The modeset blob is returned to the caller for freeing, as the
  header states, including on the partial-add paths.
- First-preferred-mode selection and the `IN_FORMATS`-absent linear
  fallback match their comments.

## Gaps

Static review plus compile and pure-helper probes from a base
extract; no device, DRM master, hotplug, docked dual-output, or
multi-primary run, so encoder/CRTC staleness, fb-id reuse, plane
stealing, and master-taking behaviour are assessed from the libdrm
contracts and call sites, not observed. Whether any target driver
exposes multiple primaries per CRTC, >64 modifiers for one format,
or a signed-range zpos was not checked against device trees or
driver sources. Tip assessed by diff (empty), not re-run.
