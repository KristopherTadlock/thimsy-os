# Adversarial review: `linux/src/libthimsy-plane/src/shell/hook.h`

Reviewed at queue base `373eaef6` (760 lines). Current linux-next
`b7f38abd` is +159/−13 in this file (the hook-owned turn, `turn_kms.c`:
`tp_turn_req`/`tp_turn_made`, a dozen more declarations, `TP_REQ_MAX`
24→64, `rotation` in `tp_plane_props`, `asked` in `tp_req_prop`); it
widens every structural finding below and fixes none of them. PR #164
(`af0ddc04`) doesn't touch the file. Review only — no fixes. Deduped
against the interpose, shade_pass, menu_kms, bfi_kms, shell_test and
Display reviews; extensions are marked. Evidence: full read plus the 15
shell TUs that include it, `real.c`/`hook.c` contracts, and a host
`sizeof` probe. No device run.

## Verdict

The comments are unusually good — most declarations state their lock,
thread and ownership — but the header is the shell's god object: one
760-line interface, ~121 declarations, and a single global `tp_g`
(`hook.h:238-387`, ~150 lines, ~125 fields) that 15 of the 16 shell TUs
include and write directly (`shade_pass.c` touches 71 distinct fields,
`bfi_kms.c` 64). There is no owner per subsystem, no generation or
device identity in the state shapes, and the lock discipline exists
only as prose and a `_locked` naming convention that is not applied
consistently. The prior plane reviews' findings — stale identity,
latches on attempt, teardown scope — are what this shape produces;
this review records the shape itself and the contract gaps the
implementation reviews could not see from inside one file.

## Medium-high

1. **No encapsulation: every subsystem can write every field, and the
   lock contract is unenforceable.** `tp_g` exposes the commit mutex,
   both EGL contexts, the chains, the menu KMS state, BFI's pending
   frame and the settings stores to all 15 includers; nothing stops
   `menu_quad.c` from freeing `tp_g.chain` or BFI from rewriting
   `mk.bufs`. The header's own rule (top comment: `hook.lock` held for
   flips/commits/re-shade, `settings_lock` only for published settings)
   is carried by comments and `_locked` suffixes, but the suffix is
   missing where it matters: `tp_menu_can_solo_primary()` (`:659`,
   reads `mk.game_atomic`/`caps_atomic`), `tp_menu_quad_leaves_to_flip()`
   (`:695`, reads `shade.path`/`chain`), `tp_turn_active()` (`:427`,
   inline read of `turn_deg`/`live_turn_delta`), `tp_colour_path()`
   (`:673`), `tp_overlay_fd()`/`tp_rescue_fd()` (`:526,581`, fd
   snapshots whose validity expires on return) state no lock or thread
   requirement, unlike their neighbours. A new caller has to read the
   implementation to know. The mutex is also recursive
   (`PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP`, `hook.c:37`) but the
   header never says so except in `tp_retarget`'s comment (`:112`):
   re-entrant paths (interposer → menu → shade) silently rely on it,
   and a future non-recursive "cleanup" deadlocks the game's flip
   thread. Extension of the interpose/menu_kms lifecycle findings to
   their root shape.

2. **Fields documented as atomic are plain `int`, with mixed
   atomic/plain access.** `live_rotation` (`:286`, "Atomic: SDL reads
   it at its swap") and `bfi_event_count` (`:378`, "also read without
   the lock (atomic)") are ordinary ints; the fast readers use
   `__atomic_load_n` and one writer `__atomic_store_n`
   (`bfi_kms.c:72,191`), but `bfi_kms.c` also reads and increments the
   count plainly under the lock (`:195-204` and ~10 more sites) — a
   formal data race against the atomic load in `drmHandleEvent`, and
   the type gives no warning to the next editor. Same class, not even
   documented: `forked` (`:240`) is written by the atfork handler and
   read lock-free in ~20 interposer fast paths; `attached` (`:383`) is
   written under the lock on the game's thread and read plainly on the
   hook thread (`hook.c:277,310,320`); `shade.resources_live` is read
   plainly on the hook thread (`hook.c:273`) while the frame path
   writes it; `panel_rotation` is written by a rotation message under
   the lock (`menu_kms.c:1079`) and read by the landscape view on
   arbitrary game threads. On the target's int-sized loads this is
   benign in practice; it is exactly the kind of thing TSan or a
   weaker-memory port flags, and the header — the one place the
   contract lives — claims atomicity it does not declare. Use
   `_Atomic int` (or `volatile sig_atomic_t` for `forked`) so the type
   carries the contract.

3. **The state shapes enforce one display, one CRTC, one context —
   with no identity to notice a second.** `tp_hook` has a single
   `dpy`, `drm_fd`, `crtc_id`, `ctx`, `menu`, `mk` and BFI machine,
   beside `gbms[TP_GBM_MAX]` (`:254`) which admits four GBM devices
   whose frames would all share the one context/chain/ring. The
   sub-shapes carry no device key either: `tp_scanout` (`:127-134`),
   `tp_menu_buf` (`:138-149`, a `gen` but no fd), `tp_bfi_frame`
   (`:210-222`, an fd but a bare `fb_id`), `tp_req_prop` (`:190-194`,
   a bare request pointer — the ABA the interpose review's H2
   recorded), `fb_images`/`fb_textures` indexed by cookie alone
   (`:256-257`). So "which device does this id belong to, and is it
   still that device" is unanswerable from the state, which is why
   teardown/reattach and second-CRTC findings keep recurring
   (interpose H3, menu_kms 5, Display's first-wins colour). The fix is
   structural: a per-device struct (fd + generation) that scanouts,
   menu buffers, BFI frames and imports hang off, even if only one is
   ever populated. Tip's turn state makes it worse: `tp_turn_made`
   adds a second saved-state snapshot (`s_*` fields) of the same
   globals, hand-copied field by field.

4. **`tp_real_fns` does not state which pointers may be NULL.**
   `hook.h:41-76` is 28 function pointers with no required/optional
   distinction; the knowledge lives in `real.c` (CloseFB optional
   since libdrm 2.4.117; the `thimsy_plane_ready` list; the open
   family falling back to syscalls in `lease.c`). Every call site
   must guess: most check, some check only because a prior review
   made them, and `thimsy_plane_ready` itself omits
   `drmHandleEvent` and `drmSetClientCap`, so a linked program can be
   told "ready" and then have its event reads and cap sets fail
   `ENOSYS` (only reachable with a partial libdrm, but the header is
   where a reader would look for the guarantee). The wrappers that do
   exist (`tp_real_get_crtc`, `tp_real_set_client_cap`,
   `tp_real_create_blob`, `:87-97`) show the intended pattern; the
   other 25 pointers bypass it. Split the table into required
   (resolve fails → not ready) and optional, or wrap the optional
   ones the same way.

5. **`tp_hook` is 285,184 bytes of BSS in every game process, and the
   settings publish copies most of it under both locks.** Host probe:
   `sizeof(tp_hook)` 285,184; two `ts_store`s at 102,408 each
   (`store_staged`/`store`, `:307,311`) plus `param_file[64<<10]`
   (`:303`) are 270 KB of the 285. `load_settings` memcmps and copies
   the staged store + params under `settings_lock` (`hook.c:112-122`),
   and `tp_shade_refresh_locked` copies them again under
   `settings_lock` while holding the commit mutex
   (`shade_pass.c:320-332`) — a settings change stalls the game's
   flip behind ~170 KB of memcpy and whatever the watch thread is
   doing, and the watch thread's compare holds `settings_lock`
   against the frame path. The stores are also why `load_settings`
   needs its own static 168 KB scratch. A generation-stamped,
   double-buffered pointer swap (publish by pointer under
   `settings_lock`, frame path adopts the pointer) removes both
   copies and most of the BSS; the param file can ride with the
   store allocation. (BSS itself is cheap until touched; the copies
   touch it.)

## Medium

6. **The top comment's EGL rule is not the implemented rule.** "The
   hook's EGL context is current only while the lock is held" — but
   `compile_ctx` is made current on the watch thread with the lock
   released for the whole compile (`shade_pass.c:406-414`), guarded by
   `ctx_gen` instead. That design is defensible (shade_pass review
   finding 7 covers its leaks), but the header states the stronger,
   false version, and `ctx_gen`'s contract (`:317-318`) doesn't say
   who may destroy the contexts while a compile is current on another
   thread. State both contexts' rules separately.

7. **Ownership transfer is per-function folklore.** The header mostly
   documents it — `tp_menu_on_message_locked` takes over fds (`:623`),
   `tp_overlay_send_fds`' caller keeps them (`:514`),
   `tp_seq_recv`'s caller closes (`:572`), `tp_grid_input_begin`
   returns with a lock held that only `tp_grid_input_end` releases
   (`:488-496`) — but the shapes don't: `tp_bfi_frame.req` ownership
   (who frees on drop/teardown/refusal) is nowhere in the header,
   `tp_req_prop.req` is borrowed with no lifetime note, and
   `tp_menu_rescue_wants_hang_up_locked` (`:629`) is a getter that
   consumes the flag. `tp_seq_send` silently truncates lines at
   `TP_PROTO_LINE_MAX-1` (`seqpacket.c:51`) and logs the dropped line
   verbatim; neither is in the contract at `:560`. `tp_shade_sample_locked`'s
   `out` is `n*n*4` with no bound on `n` stated (`:470`), and
   `tp_shade_shot_locked`'s stride/height product is the caller's
   problem (`:482`).

8. **Fixed-size identity strings truncate silently.** `chain_dir`,
   `pending_dir`, `wanted_dir`, `s2_dir` are `char[512]`
   (`:315,319,320,335`) compared with `strcmp` to decide "the bundle
   now wanted": a bundle path over 511 bytes (a long
   `THIMSY_SHADERS_DIR` or cache root) truncates identically in all
   four, so two distinct bundles sharing a 511-byte prefix alias, and
   the compiled chain is adopted for the wrong preset. `driver[32]`
   (`:161`) similarly truncates the driver name the menu logic
   matches on. Session-controlled inputs, so low severity; the
   header could state the bound as a contract instead of leaving it
   implicit.

9. **Include weight and seam direction.** The header pulls EGL, GBM,
   libdrm and seven core headers plus the shade headers into 15 TUs
   (`:15-34`), including `seqpacket.c` and `real.c`, which need none
   of the state. Any core-header change rebuilds the shell; more
   importantly the shell's internal header is also where core types
   (`tp_menu`, `tp_shade_state`, `ts_store`) become shell-visible
   mutable state, so the core/shell seam the architecture claims is
   one-directional in name only — shell code writes core structs
   field by field (e.g. `tp_g.shade.status`, `tp_g.menu.path`).
   Splitting per-subsystem headers (`shade_shell.h`, `menu_shell.h`,
   `bfi_shell.h`, `link.h`) with opaque state would make findings
   1–3 fixable incrementally; tip's +159 lines of turn declarations
   in the same file is the trend to stop.

10. **Start/thread lifecycle latches in the shape.** `thread_started`
    (`:343`) is written once inside `pthread_once` (`hook.c:436`): if
    `pthread_create` fails, the once is consumed, settings are read
    exactly once for the launch, and nothing in the header offers a
    retry or a "degraded" query the interposers could check — BFI
    reads the flag (`bfi_kms.c:168`), the menu watchdog simply never
    runs. `wake_fd` (`:344`) has no stated owner/close rule (never
    closed; -1 on eventfd failure leaves the thread polling on
    timeouts). `tp_hook_start`'s contract (`:392`) doesn't say it is
    once-only or that it reads the store synchronously on the game's
    first interposed call.

## Checked and cleared

- `tp_log` carries the printf format attribute (`:400`); log lines are
  debug-gated.
- `tp_real_resolve` is `pthread_once` and safe from any interposer as
  claimed; the three `tp_real_*` wrappers null-check correctly.
- Settings lock ordering is consistent (commit → settings) at both
  nesting sites; no inversion found.
- The gate listener contract (`tp_menu_gate_notify`, `:611-617`) is
  stated precisely and matches the implementation.
- `tp_grid_input_begin` never waits (trylock) as claimed; the
  begin/end pair is used in exactly one place, correctly.
- Menu buffer `gen` and `ctx_gen`/`grid_gen`/`settings_gen` show the
  generation pattern exists where someone remembered it — finding 3
  is that it is not in the shapes by default.

## Refactors, in leverage order

1. Split `tp_g` into per-subsystem state structs with owner headers;
   make the commit mutex and contexts private to a `hook_state.h`
   only the frame/menu/BFI paths include.
2. `_Atomic` for `live_rotation`, `bfi_event_count`, `forked`,
   `attached`; delete the plain accesses or route them through the
   atomic.
3. Per-device state (fd + generation) owning scanouts, menu buffers,
   imports and the BFI frame; ids never stored without their device.
4. Required/optional split in `tp_real_fns`; wrap optional pointers;
   add `drmHandleEvent`/`drmSetClientCap` to the ready list or
   document their exclusion in the header.
5. Publish settings by pointer swap; drop the second `ts_store` and
   the in-struct param file.
6. State the recursive-mutex and compile-context rules in the top
   comment; add `_locked` (or the actual requirement) to the five
   declarations in finding 1.

## Gaps

No device run; sizes from a host x86-64 probe (aarch64 layout will
differ slightly, the store/param dominance will not). Tip assessed by
diff, not built. Whether any game actually presents a second
EGLDisplay/GBM device is from the interpose/Display reviews, not
observed here.
