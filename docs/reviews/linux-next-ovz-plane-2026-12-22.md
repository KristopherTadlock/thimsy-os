# Adversarial review: `linux/tools/overlay-z/src/ovz_plane.c`

Reviewed at queue base `373eaef6` (754 lines). Byte-identical at current
`linux-next` `b7f38abd` and on PR #164 (`af0ddc04`), so every finding stands
at tip and survives #164. Review only — no fixes.

Evidence: full read plus `kms.h`/`kms.c`, `egl_gbm.h`/`egl_gbm.c`,
`ovz_core.h` (and the parse/kmsg/picture bodies), the Makefile/README/
`ovz-run`, and overlay.md section 12's Z0/Z1 rows and invocations. The file
compiles clean on this host with the Makefile's flags
(`-std=c11 -Wall -Wextra -Werror -Wshadow`, libdrm/gbm/egl/glesv2 cflags)
and under `-fanalyzer`. No KMS/EGL device run. Deduped against the
`ovz_game.c` review (its High 1 on libdrm `-errno` and Medium-high 5 on
explicit menu-plane validation are extended here, marked) and the
`hook.h` review (no shared plane-picker/state core — cited, not re-raised).

Verdict: the Z1 shape is right — TEST_ONLY before the real commit, the
kernel log opened and seeked to its end before committing, both alpha
forms accumulated into one verdict, the ramp picture shared with
`ovz_core`. The weaknesses are identity and applied-state: neither plane
of the pair is validated as a pair, optional properties that fail to
apply are recorded as applied, and the machine PASS can be reached with
the kernel log unwatched, the hold interrupted, or the menu under the
game. The Z0 dump, meanwhile, cannot record everything Z0 asks for and
reports several failure modes as facts about the hardware.

## Medium-high

1. **The plane pair is never validated as a pair, and auto-selection
   does not select for the buffer asked for.** `parse_plane` (`:336-347`)
   accepts any number for either plane; nothing checks
   `game_plane != menu_plane`, type, possible CRTCs, format/modifier
   support, blend, alpha or rotation capability. With the same id for
   both, `run_commit` adds the game state and then the menu state to one
   atomic request for the same object (`:551-552`); duplicate properties
   in a request collapse to one value, so the commit shows a single
   plane and can PASS the machine part with no two-plane blend ever
   happening. (Extension of ovz_game Medium-high 5, which covered the
   explicit menu plane only; the documented ARC linear set legitimately
   puts the menu on `primary`, so type alone is not the check — equality
   and capability are.) Auto-selection has its own gap: for
   `--menu-buffer afbc` it calls `ovz_overlay_plane(..., want_linear=0,
   ...)` (`:682`), and `kms.c`'s non-linear arm accepts a plane offering
   *any* modifier for ARGB8888, linear included — so the first overlay
   plane is picked even if it has no AFBC modifier, `make_menu` then
   fails with "offers no AFBC modifier", and a later plane that does
   offer AFBC is never tried. Neither auto nor explicit selection checks
   that the menu can stack above the game (see 2) or blend at all.

2. **Optional properties silently don't apply, and the record says they
   did.** `ovz_atomic_plane` (`kms.c`) skips zpos when the property is
   absent or immutable, skips rotation when the requested value is 0,
   and skips blend when the property exists but has no enum named
   "Pre-multiplied"/"Coverage"; alpha is never set by anyone. This file
   neither checks nor reads back the effective state:
   - An explicit `--zpos` on an immutable/absent zpos is printed as the
     menu's zpos (`:557-558`) and the run can PASS with the menu wherever
     the driver put it. The auto path clamps `game_zpos + 1` into the
     menu's range (`:541-547`) without checking the result is still
     above the game, and the game is only lowered to its range minimum
     when `ms.zpos > gp.zpos_min` (`:548-550`) — ranges that top out at
     or below the game's leave the menu under or level with it, and
     equal zpos stacking is driver-defined. No effective-zpos comparison
     exists anywhere.
   - `--rotate 0` and the game plane generally inherit whatever rotation
     a previous owner left (`ms.rotation = rot`, 0 when unrotated, means "leave", `:538`;
     `gs` never sets rotation), while the printout claims "rotation 0"
     (`:497-501`). A rotated game under an unrotated menu misaligns the
     ramp the operator is asked to compare.
   - A blend property without the expected enum names leaves the
     inherited blend in place with no warning (the warning at `:502`
     fires only when the property is absent), and the record line
     (`:587-588`) still prints the requested `"Pre-multiplied"` /
     `"Coverage"` as the recorded form — exactly the per-family fact Z1
     exists to record. An inherited plane alpha of 0 likewise makes the
     menu invisible while every commit succeeds; dump reports only that
     the alpha property exists (`:153`, `:190`), not its value or range,
     so Z0 cannot warn about it either.
   - The "every other plane off" sweep ignores both
     `ovz_plane_props_load` and `ovz_atomic_plane` failures (`:510-522`),
     so a cursor or third overlay that fails to load stays on screen
     contaminating the picture, unreported. The game plane's own
     `ovz_plane_props_load` result is also discarded (`:471`); only the
     menu's is checked.

3. **The machine PASS is not bound to the watch, the hold, or both
   forms.** If `/dev/kmsg` cannot be opened, the run prints "check dmesg
   by hand" but `bad` stays 0 and the verdict is PASS (`:580-586`,
   `:734-736`) — while the PASS line itself claims the kernel log is
   part of the machine part. A signal during the hold ends `watch_kmsg`
   immediately and is not treated as an interrupted check (`:364`,
   `:730`): Ctrl-C a fraction into a 10 s hold, or `--hold 0`, still
   PASSes; with `--alpha both`, a signal in the first form also skips
   the second form entirely (`:730`) and still PASSes. `--hold inf` is
   accepted (`ovz_parse_double` rejects NaN, not infinity), so the hold
   is unbounded until signalled — and then PASSes per the above.
   Inside the watch, `lseek(kfd, 0, SEEK_END)`'s result is ignored
   (`:567`): if the seek fails, the whole ring history is read and old
   display errors count as "while held". Poll/read errors other than
   EAGAIN are indistinguishable from quiet: `poll` returning an error
   just loops (`:372`), a persistent read error breaks to the outer
   poll and can spin for the whole hold with `bad` still 0, and a
   record longer than the 2048-byte buffer is truncated before the
   pattern match (`:363`, `:378-386`). The AFBC paint path also never
   checks `glGetError` (`:421`, `:709` — `ovz_gl_paint` is void), unlike
   the render-node path which does (`egl_gbm.c`); a GL failure paints a
   blank or partial menu/game that commits successfully.

4. **The Z0 dump reports failure modes as hardware facts, and cannot
   record all of Z0.** Both client caps are set unchecked (`:240-241`):
   if universal planes is refused, primary/cursor planes are simply
   absent from the dump; if atomic is refused, IN_FORMATS is absent and
   every format is reported linear. The same "linear" claim is printed
   when IN_FORMATS exists but the blob fetch fails (`:114-116`,
   `:130-132`, `:172`): absent property, failed fetch and malformed
   blob (`ovz_in_formats_mods` returning -1 gives an empty modifier
   list) are three different facts collapsed into the record. Modifier
   lists truncate silently at 64 (`:124-138`), as does `afbc_mods`'
   scan of the first 64 modifiers (`:350-357`) — an AFBC modifier past
   the 64th is reported as none. Current values are missing where Z0
   wants state: rotation and blend dump only the offered enum names
   (`:140-153`; blend's current value appears only in text mode), alpha
   only its presence. The docked Z0 row additionally asks for each
   CRTC's `CTM`, `GAMMA_LUT`/`GAMMA_LUT_SIZE` and the TV's mode list
   with rates; dump emits no CRTC properties at all and only each
   connector's preferred mode plus a count (`:270-310`) — and it picks
   the *last* preferred-flagged mode (`:283-286`) where `kms.c`'s
   picker takes the first, so dump and commit can disagree about the
   preferred mode. Auto device selection also differs between the two
   subcommands: dump takes the first card with KMS resources
   (`:218-233`), commit the first with a connected connector
   (`ovz_kms_open`), so on a multi-GPU box Z0 can dump a different card
   than Z1 commits on; and a card with zero CRTCs/connectors/planes
   dumps empty and exits 0 (`:242-247`, `:318`). Dump also opens the
   device `O_RDWR` despite the "read only: no master needed" comment
   (`:218-222`, comment at `:239`), so it fails where a read-only open would do.

5. **Dump's JSON is invalid or incomplete exactly when the hardware
   misbehaves.** Commas are keyed on loop index, not on emitted count:
   a failed `drmModeGetCrtc`/`drmModeGetConnector` `continue`s
   (`:257`, `:271`) and the next emitted object still gets its leading
   comma; a failed `drmModeGetPlane` returns silently from
   `dump_plane` (`:109`) with the same effect via the `first` flag.
   Skipped objects are not reported and the exit code stays 0, so a
   partial dump is indistinguishable from a complete one. Formats are
   emitted as a JSON object keyed by fourcc name (`:124-138`):
   duplicate or non-printable fourccs collapse to duplicate keys
   (`ovz_fourcc_name` maps non-printables to `?`), and a JSON reader
   keeps only the last. Enum name lists truncate silently at 512 bytes
   (`:80-87`), possibly mid-name. `possible_crtcs` handling shifts
   `1u << j` for `j` up to `count_crtcs - 1` (`:120-122`), which is UB
   if a driver ever reports 32 or more CRTCs. `json_str` escapes quotes,
   backslashes and control characters but passes non-ASCII bytes raw,
   so a non-UTF-8 device path produces invalid JSON.

6. **libdrm errors are decoded from `errno`, but libdrm returns
   `-errno`** (extension of ovz_game High 1 to this file).
   `drmModeAtomicCommit`'s TEST_ONLY and real-commit failures print
   `strerror(errno)` (`:560-561`, `:568-570`) instead of
   `strerror(-rc)`; `errno` there is whatever an earlier call left.
   The same pattern follows `ovz_dumb_create` (`:428-430`, `:716-718`), which
   collapses its failures to -1, and `drmPrimeHandleToFD` (`:436-438`).
   The verdicts are unaffected (the return codes are checked), but the
   one diagnostic the operator records for a refused commit can name
   the wrong error.

7. **Nothing is restored, and partial failure leaves the test state
   up.** `cmd_commit` never calls `ovz_kms_restore`: after a successful
   run the CRTC stays on the test mode with the test planes until
   `ovz-run` restarts the home — acceptable under `ovz-run`, unstated
   for a direct run, and the menu/game framebuffers are freed at the
   end of each form (`:592`, `:737-739`) while they are the committed
   picture, so a second form that then fails (buffer, TEST_ONLY) leaves
   the display in neither the original nor the first form's state, with
   no take-down commit. Early returns after `ovz_kms_open` (bad plane,
   no overlay, AFBC/buffer failures, `:673-725`) skip `ovz_kms_close`
   and the EGL/game cleanup; process exit reclaims the fd and master,
   but the pattern means any future in-process reuse inherits it. Dump
   likewise leaks fd/resources on its error path (`:243-247`). This is
   the ovz_game Medium 9 shape, one step further: there restore exists
   and is skipped on some paths; here it is never called at all.

## Medium

8. **The render-node variant does not record which render node drew.**
   `--render-node` accepts any path, the default is `renderD128`
   regardless of which GPU owns the KMS device, and neither the menu
   line nor the record line names the node (`:497-501`, `:587-588`) —
   so Z1's "Nano's EGL on the render node" item can be satisfied by a
   different GPU than the panel's, with nothing in the record to show
   it. The record line generally omits device, connector, mode, buffer
   kind and rotation; they are printed earlier in the run but not bound
   into the line the operator copies into table 4.3.

9. **Option validation is per-field.** Duplicated options silently
   last-win in both subcommands; `--zpos` cannot express a negative
   zpos (parsed as u32, `:621-624`) though zpos ranges can be signed;
   `--game-plane auto` is accepted by `parse_plane` and then rejected
   as "no game plane" (`:673-675`), while usage never offered it;
   invalid `--zpos`/`--rotate`/`--hold` exit 2 with no usage text
   (`:623`, `:652`, `:655`). `parse_plane`'s
   `k` parameter is unused (`:345`) — the validation hook the signature
   promises was never filled in.

10. **This TU is effectively untested, like its sibling.** `make check`
    builds only `ovz_core`'s tests; nothing exercises dump's JSON, the
    plane-pair/zpos logic, or the kmsg watch, and the programs build
    only in a dev image or by hand. The plane-picking and
    property-application logic is a third implementation beside
    `ovz_game.c`'s and the hook's (hook.h review), so Z0/Z1 validate
    this copy's behaviour, and divergence from the hook's picker is
    what they cannot see.

## Checked and cleared

- TEST_ONLY precedes the real commit on the same request, and a
  TEST_ONLY refusal is a FAIL, not a warning (`:560-565`).
- `/dev/kmsg` is opened and seeked before the real commit, so
  commit-time underflow records are queued for the watch (`:566-568`)
  — the seek's unchecked result is finding 3, the ordering is right.
- `--alpha both` runs premultiplied then straight and accumulates
  failure across forms; a first-form FAIL does not skip the second
  (`:730-733`), signal interruption aside (finding 3).
- `menu_buf` cleanup covers its partial-construction paths: AFBC
  present failure, PRIME export failure, surfaceless-open failure and
  paint failure all reach `menu_buf_free` with a consistent state, and
  the render-node path closes EGL before destroying the dumb buffer it
  imported (`:398-457`).
- The menu rectangle count is bounded by construction (4 + 16 ramp
  steps against the 32 cap, `:406-413`), and the game AFBC rectangle
  array is sized for game + Z1 band (`:693-700`).
- The AFBC modifier recorded is the one `ovz_egl_present` reports for
  the actual buffer, not one from the offered list (`:422`, `:496`).
- Dump frees what it allocates on the success path, and `json_str`
  escapes the characters JSON requires for the strings it is given
  (non-ASCII aside, finding 5).
- Rotation, when requested and offered, is validated against the
  plane's enum before any buffer is made (`:480-490`).

## Refactors, in leverage order

1. Validate the pair before allocating: distinct planes, both on the
   CRTC, format/modifier support for the chosen buffers, and an
   effective stacking check (menu zpos strictly above game after
   clamping, or FAIL saying why). Make auto-AFBC select on an AFBC
   modifier specifically.
2. Make property application explicit: after building the request,
   either require blend/alpha/rotation/zpos to be settable as
   requested or print and record the inherited values actually in
   effect; read back the committed plane state and record that.
3. Bind PASS to the check that ran: unreadable kmsg, interrupted or
   zero hold, and a skipped second form are FAIL/incomplete, not
   PASS; check the kmsg seek and surface watch read errors.
4. Dump: check both caps, distinguish absent/failed/malformed
   IN_FORMATS, report truncation and skipped objects with a nonzero
   exit, emit current rotation/blend/alpha values, CRTC colour
   properties and full mode lists for the docked row, and select the
   device the same way commit does. Emit JSON with an emitted-count
   comma discipline (or a tiny emitter) and formats as a list.
5. Decode libdrm failures from the return value (`strerror(-rc)`)
   here and in the helpers this file calls.
6. Restore on every exit path after a commit (take the test planes
   down, `ovz_kms_restore`), and close/free on the early returns.
7. Share the plane picker/property logic with `ovz_game.c` — and
   ideally the hook — so Z0/Z1 measure the production rules; add host
   tests for the JSON emitter, zpos arithmetic and kmsg watch with a
   fake fd.

## Gaps

No KMS/EGL device run: plane equality collapsing in one atomic request,
fb-removal behaviour between forms, `/dev/kmsg` seek/truncation
semantics and GBM modifier choice are from libdrm/kernel contracts and
code reading, not hardware. Tip and PR #164 assessed by blob identity.
