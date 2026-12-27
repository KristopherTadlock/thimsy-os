# Adversarial review #425: `linux/src/libthimsy-plane/tests/osk_test.c` (409 lines)

Reviewed at queue base `373eaef6` (sha256 `4c34cc53…`, 113 checks, 7 test
functions). At linux-next tip `6ec58779c` the bridge moved out of the
property store into the OSK folder (ROOT-ORDERS-4): keys read/written in
`THIMSY_OSK_DIR`, `osk_dir` key dropped, prefill mode 0600→0660, and
`read_file` gained `O_NOFOLLOW|O_NONBLOCK`; the test moved with it and
gained a store-left-alone check. That fixes finding 4's FIFO/symlink
half at tip; everything else below stands at tip. Review only, no fixes.

Evidence: full read of the test plus its subjects `core/osk.{c,h}` and
`shell/osk.c`, `thimsy/plane.h`, the Makefile `check` target (ASan+UBSan,
`-Werror`; run by `tests/run.sh cxx`), and Nano's peer
`overlayOskPoll` in `nano/NanoMenuOverlay.cpp`. Standalone ASan+UBSan
build of the base extract: 113/113 passed. 34 single mutations of the
subjects/test rebuilt and run (green ones listed per finding; red ones
include the 3 s timeout, id bump, `done_is` whole-id, UTF-8 euro width,
key/folder modes, prefill cap, commit/cancel/give-up cleanup, lost
handling). Two probe programs drove the edges in findings 2, 4–7.

Dedupe: the `NanoOsk.cpp` review filed the Nano-side bridge trust issues
(unconfined `osk_dir`, typed-text writes) and the `menu_test.c` review
the same-suite count-floor/self-oracle classes for that file; neither
covers this test. The shell/hook reviews did not cover `shell/osk.c`'s
store behaviour. What is new here is this suite's own coverage shape.

**Verdict:** the core state machine is pinned hard — exact 2999/3000 ms
give-up at both layers, id monotonicity across same-ms and backwards
clocks, lost-overlay in ASKED vs OPEN, answer-before-taken, whole-id
matching, UTF-8 cuts at every boundary of a 1/2/3/4-byte mix, prefill
cut at exactly 8191 bytes. False confidence concentrates in everything
around that core: the wire names are read from the subject, the store's
stale/partial-failure cleanup is deletable green, and the documented
any-thread and exit behaviours are never exercised at all.

## Medium-high

1. **Wire names are self-oracles; Nano's peer has its own literals.**
   Every key and file the fake Nano touches goes through `TP_OSK_KEY_*` /
   `TP_OSK_IN_FILE` / `TP_OSK_OUT_FILE` from `core/osk.h` (`:94-108`,
   and throughout). Renaming `sys.gammaos.nano.osk_req` to
   `…osk_request` in the header, or `nano_osk_in.txt` to
   `nano_osk_input.txt`, passes 113/113 (mutation-verified), while
   `NanoMenuOverlay.cpp:3449-3547` hardcodes the real strings and would
   never see the request. The suite does pin the values that are
   literals in the test — `text`/`password`, the `ime-` prefix, env var
   names, modes, 3 s, 8 KB — which makes the unpinned names the odd
   ones out. One literal assertion per key/file name closes it.

2. **Stale-state and partial-failure cleanup is deletable green.**
   `clean_store()` (`:101-107`) removes every key and both files before
   each test, so the suite never plants the stale state `osk_open`
   exists to clear: deleting the hint-clear (`shell/osk.c:162`) or the
   out-file unlink on open (`shell/osk.c:163`) passes 113/113 (mutation-verified).
   Probe-verified at base: a planted stale `osk_done`/`osk_abort`
   survive open (id matching makes them inert, but nothing pins that);
   after cancel the typed out-file and the prefill in-file both remain
   on disk, and after a password commit the prefill remains — the next
   open unlinks only the out file, so field text (possibly a password
   field's, via `open_text`) persists in `nano_osk_in.txt` until the
   next request. Partial failure is likewise unexercised beyond a
   missing run dir: with `osk_req` (or `osk_type`) pre-created as a
   directory, open returns 0 but leaves `osk_dir`/`osk_type` set and
   the password prefill written, with no abort; deleting the
   req-failure rollback withdraw (`shell/osk.c:168`) is green. The one
   failure test (`:373-380`) also never retries after restoring the
   env, so recovery from a failed open is unpinned.

3. **"Any thread" and the exit destructor are never tested.**
   `plane.h` and `shell/osk.c` promise any-thread calls behind one
   mutex, and a destructor that withdraws the request when a game exits
   with the keyboard up. The suite is single-threaded and never exits
   with a request out: removing the mutex lock from `osk_open` or from
   `thimsy_plane_osk_poll`, emptying the destructor body, and breaking
   `tp_osk_set_clock(NULL)` restore are each 113/113 green
   (mutation-verified). A subprocess test (open, `_exit`/return, parent
   checks `osk_abort`) and one racing open/poll/close/lost smoke under
   TSan would cover the two documented behaviours that currently rest
   on reading alone.

4. **Hostile store contents: FIFO hangs poll, symlink out-file is read,
   loose folder kept.** At base `read_file` opens plain `O_RDONLY`:
   probe-verified, a FIFO planted at `osk_done` blocks
   `thimsy_plane_osk_poll` indefinitely (timeout-killed at 3 s) with
   the mutex held, and a symlinked `nano_osk_out.txt` commits the
   target's contents as the user's text. Tip's `O_NOFOLLOW|O_NONBLOCK`
   fixes both, but no test at either revision plants either, so the
   fix itself is unpinned. Still open at tip: a pre-existing
   world-writable OSK folder keeps mode 0777 (mkdir `EEXIST` accepted,
   never re-chmodded; probe-verified at base, where the in-file was at
   least 0600 — at tip the prefill is 0660 in that folder), the
   in-file's own mode is unasserted at base (0600→0666 mutation green;
   tip asserts 0660), and at base an OSK dir path ≥92 chars makes open
   fail via the store value cap despite being writable
   (probe-verified; tip drops the `osk_dir` key, so this specific cap
   goes away untested).

5. **Re-open silently keeps the old request's type; open-after-lost
   reports success for a dead keyboard.** Re-opening while asked/up
   returns 1 with the original request — tested for same-type and for
   changed prefill text (`:221-223`, `:255-258`), but probe-verified
   that `open(TEXT)` then `open(PASSWORD)` leaves `osk_type=text`: a
   password field asking while a text keyboard is up gets an unmasked
   keyboard, and nothing pins or documents that. Likewise
   `tp_osk_overlay_lost()` followed by `open()` before the next poll
   returns 1 ("asked") for the request the next poll then cancels, so
   an SDL `StartTextInput` in that window believes a keyboard is
   coming that never will. An invalid type (7) silently opens as
   `text` (probe-verified) rather than failing.

## Medium

6. **The fake Nano is sequential, so ordering and race guards are
   unpinned.** Swapping abort-after-req-clear in `withdraw_locked`, or
   clearing `osk_req` unconditionally instead of only when it still
   names our id, both pass 113/113 (mutation-verified) — the exact
   interleavings the comments in `shell/osk.c:131-146` exist for. The
   fake also never: answers `ok` before the request was seen taken at
   the shell layer (core tests cancel-at-once only), answers with the
   out file missing (probe: COMMIT with empty text, indistinguishable
   from the user committing ""), commits into a NULL/0 or cap-1 buffer
   (probe: answer consumed, text discarded, COMMIT returned), or
   replaces `osk_req` with another id (core probe: treated as taken,
   phase OPEN, no timeout ever again). A `done` value with a trailing
   newline never matches and the OPEN phase waits forever
   (probe-verified) — Nano writes none today, but nothing pins the
   tolerance either way.

7. **Core edges the suite never drives.** `tp_osk_fit` passes invalid
   UTF-8 through: probe-verified `\x80\x80`→2, overlong `\xc0\x80`→2,
   `\xf4\x90\x80\x80` (>U+10FFFF)→4, 5-byte lead→5, so committed text
   reaching SDL is not guaranteed valid UTF-8, only not cut mid-
   sequence; NULL/cap-0/cap-1 are untested. `tp_osk_begin(o, 0)` twice
   yields duplicate id `ime-0` (the `last_id_ms > 0` guard), and a
   negative clock yields `ime--5` — unreachable from
   `CLOCK_MONOTONIC` in practice, but the id-uniqueness claim in
   `core/osk.h` is stated without the precondition. `tp_osk_done_is`
   accepts an empty verdict (`":ime-1"`), withdraw into a 5-byte buffer
   truncates to `ime-` with no signal, and `tp_osk_type_name` maps any
   nonzero (2, -1) to `password` while the shell maps any non-1 type
   to `text` — none pinned.

8. **Harness: no count floor, masking helpers, state carried between
   tests.** Deleting a whole test function plus its call is green
   (107 checks, exit 0; deleting only the call is caught by
   `-Werror=unused-function`, to the suite's credit). `no_temps()`
   (`:89-93`) returns "no temps" when `ls` itself fails, is only
   checked once after the first open, and shells out with the path
   single-quoted. `write_text` checks `fopen` but not `fputs`/`fclose`,
   so a failed fake-Nano write surfaces as a confusing subject failure;
   `nano_take` and several id reads ignore `read_text` failure.
   `clean_store` does not reset the fake clock, env, temps, or the
   shell's static phase, so test order and a mid-suite failure leaving
   a request open can mask later opens (already-asked returns 1).
   `main` ignores `mkdir`/`setenv` failure and `rm -rf`s the evidence
   via `system()` even when checks failed. Removing poll's
   `text[0]='\0'` clear is green because no test presets the buffer
   before a SHOWN/NONE/CANCEL poll (probe: shell does clear it,
   `plane.h` says text is written only on commit — doc and behaviour
   differ, unpinned).

## Low

- The test links `core/osk.o`/`shell/osk.o` directly, so the exported
  symbol names/visibility SDL `dlsym`s are not what is exercised here
  (that rests on `shell_test`/SDL patch tests).
- Env defaults (`THIMSY_RUN_DIR`/`THIMSY_OSK_DIR` unset or empty →
  `/run/thimsy/…`), relative paths, and umask effects on the mkdir'd
  folder mode are untested; the suite hardcodes `/tmp` and depends on
  `ls`/`grep`/`rm` via `system()`.

## Gaps

No device or real-Nano run; Nano's side assessed from
`overlayOskPoll` source, not observed. Relay amber (tiny jobs only), so
verification was a standalone local ASan+UBSan build of the extracted
base files rather than `make check` on the laptop; the Makefile target
was read, not run. Tip assessed by diff, not rebuilt. Concurrency,
destructor-at-exit, and FIFO behaviour were probe/mutation-verified
locally, not under TSan or in the hook's shared-library form.
