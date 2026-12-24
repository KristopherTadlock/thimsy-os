# Adversarial review: `linux/src/libthimsy-plane/tests/core_test.c`

Reviewed at queue base `373eaef6` (676 lines). Current linux-next
`fe5b0e7a` grows the file to 817 lines (turn-plane fixture and unit
tests, `tp_turn_degrees("auto", …)`); none of the findings below is
touched by that delta. Review only — no fixes. Deduped against the
shell_test, menu_test, fake_kms, hook.h, interpose, bfi_kms,
shade_pass and menu.c reviews: shell-side identity/lifecycle,
fake-KMS fidelity and menu state-machine findings are cited there,
not re-raised. Evidence: `make check` from a base extract, ASan+UBSan,
211 checks, 0 failed (menu_test 252, osk_test 113 in the same run);
wired into CI through `tests/run.sh cxx` → `libthimsy-plane check`.
19 named mutation probes: 16 stayed green, 3 went red (re-shade
period count, BFI miss window, BFI stall gap).

**Verdict:** a good pure-core suite — injected clocks, exact cadence
sequences for BFI at three refresh rates, geometry checked against
the shared affine rather than hand-copied matrices, and a fixture
anchoring the rotation convention on two real panels. Its weakness
is breadth disguised as depth: seven modules share 211 checks, most
dialects are presented in exactly one shape, several constants and
whole arms can be deleted green, and nothing stops the suite itself
from shrinking.

## Medium

1. **No count floor, and the fixture can shrink to almost nothing.**
   `main` runs ten `test_*` functions and prints the count; nothing
   asserts it. Deleting the `test_bfi()` call drops 211 → 167 checks
   and exits 0 (probe-verified). The panel-rotation fixture is the
   same shape: `envs > 0 && panels > 0` is the only floor, so
   deleting seven of eight env lines and one of two panel anchors
   stays green (202 checks), and trailing junk on both line kinds is
   accepted because `sscanf` never checks end-of-line (probe-verified
   with `env 90 -> 270 junk`). The fixture is the one place the
   counter-clockwise/clockwise convention is anchored on hardware;
   its rows should be counted exactly, as should the suite's checks.

2. **Whole arms of the subjects are never presented.** Mutation-green:
   `tp_bfi_mode_name` returning `"ctm"` for gamma (the function is
   never called), BFI parse losing the `"yes"`/`"on"` enable
   spellings, `tp_shade_swap_action` ignoring `owned_by_sdl` (only
   the flip path's SDL arm is presented), the non-G31 re-shade cap
   becoming 50 ms (only the G31 20 Hz value is pinned; `init(0)` is
   used but its 33.3 ms interval never asserted), and
   `tp_note_settings` restarting the 10 s free clock on every
   repeated "off" (the first-off-wins rule in `shadestate.c` is
   unpinned). Each is a one-line deletion or edit that ships green.

3. **The framebuffer record's contents are barely checked.**
   `fb_of` builds one shape (640×480 XR24, one handle/pitch) and the
   checks read back only `fb_id`, `cookie`, `generation`, `in_use`.
   Zeroing `modifier`, `has_modifier`, `own_handles`, `handles[1..]`
   and `offsets[]` on every add stays green (probe-verified) — yet
   those are exactly the fields the shell needs to re-import a
   multi-plane/AFBC framebuffer and to know which handles it owns.
   `tp_legacy_format` likewise pins two of five rows: AR24, XR30
   and XR15 can all return 0 green. LRU is presented once, with no
   tie, no remove-then-refill, no re-add-when-full (which must not
   evict a bystander), and no generation/use-clock wrap.

4. **Geometry checks sample the friendly interior.** The turn/shot
   sampling loops stride by 37/41/29 pixels over one 640×480 and
   one 800×480 shape at exact 2× scale; the fit checks use one
   panel size. Mutation-green: `tp_turn_fit` truncating instead of
   rounding, and `tp_turn_shot_box` losing its bottom clip (only
   left-edge clip and wholly-off are presented; right/bottom clip,
   negative sizes and zero source/mode dimensions are not).
   `tp_turn_mode_name` is never given a small cap (a truncated swap
   still returns 1), a NULL, leading zeros or an over-range number;
   `tp_turn_uv_fit` is checked at 90° only.

5. **Constants read back instead of pinned.** `TP_STACK_RETRY_TRIES`
   is asserted `>= 2`, so 5 → 2 stays green; the stacked clock's
   rounding term can be deleted green (the one timing presented
   divides exactly); `TP_IDMAP_OWN` allocation can skip numbers
   green (only one collision is presented, never a second, never
   map-full `give`, never `moved` with two old ids naming the same
   object). The BFI miss/stall constants, by contrast, are pinned
   exactly and their mutations go red — the standard the rest
   should meet.

## Medium-low / low

6. **Parser dialects are one shape each.** Lease fd: `+9`, `09`,
   `INT_MAX`/`INT_MAX+1` boundaries unpresented (accepting `+`
   stays green). Panel rotation: 7-digit values, `+90`, surrounding
   spaces unpresented (widening the 6-digit cap stays green).
   `tp_plane_rotation_cw` never sees combined bits (90|270 priority)
   or reflection bits. Retarget answer never sees `lease\r\n`,
   repeated newlines (accepted by the strip loop) or an embedded
   NUL; `tp_retarget_lost` accepting `EIO` stays green. BFI parse
   never sees `"TRUE"`, `"0.2junk"`, `inf`, or an empty floor.
   Stack `below` never sees an exactly-cap-length name; mode name
   never sees a truncating cap; `tp_stack_mode` never sees invalid
   sync ordering, zero `htotal`, or a clock that overflows 32 bits,
   and "out untouched" on refusal is checked on one field of one
   refusal.

7. **Shade-state edges unpresented:** exact-boundary re-shade (2
   periods, cap expiry), repeated off→on→off free-clock cycles,
   `should_free` with no resources live, report line with a small
   cap / CR in the reason (dropping CR sanitisation stays green) /
   other statuses, demote with NULL or over-long reason, wanted()
   for the other builtin types and for `CUSTOM_GL`, crop-skipped on
   a non-crop type. Teardown retaining `disabled_since_ns` and
   `settings_shown` is unasserted either way.

8. **Stale header comment.** The file still describes itself as
   "the framebuffer table and the shader's decisions" with fake-KMS
   shell tests that "come with phase O2" — it now covers seven
   modules and `shell_test.c` exists. The Makefile's `check`
   comment has the same drift. A reader trusting the header
   underestimates what deleting a `test_*` call removes, which
   compounds finding 1.

## Checked and cleared

- BFI cadence at 120/100/59.96 Hz, dropped-frame event timing,
  refused-commit retry, stall repeat, menu/off/disable transitions:
  exact sequences, and the miss-window/stall mutations go red.
- Re-shade gating (paused game, settings generation, cap, off with
  hook buffer on screen) and the 10 s free rule on both paths.
- Turn geometry against `ts_logical_to_panel` for all three quarter
  turns, shot sampling at all four rotations, mode-name swapping.
- Id-map replace/full/second-retarget/collision/drop semantics as
  far as presented; lease path/flags refusal table.
- CI wiring is real: `tests/run.sh cxx` runs `make check` with
  ASan+UBSan, and the fixture path is passed explicitly.

## Gaps in this review

Base-extract build only (the VM checkout is not at base); no device
run, so panel anchors and BFI cadence are as documented, not
observed. 19 named mutations, not an exhaustive pass. Shell-side
consumers of these cores were read only through headers and the
prior reviews.
