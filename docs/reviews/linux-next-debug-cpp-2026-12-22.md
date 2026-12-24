# Adversarial review: `linux/src/thimsy-session/src/modules/Debug.cpp`

Queue base `373eaef6` (695 lines). At current `linux-next`
tip `b7f38abd` the file is unchanged (no delta base→tip), so
every finding stands at tip. Review only — no fixes, no
merges.

Deduped against the comprehensive/laptop-pass reviews: the
critical same-uid `sys.thimsy.session.request` finding
already covers `debug:set-password:<nonce>` accepting a
uid-1000 password file and flipping the persist switches,
the key-only-SSH critical already covers `credentialSet`
counting any authorized_keys line while D50ssh keeps the
public default password, and the wireless-trust line
already covers the `wifi_trusted_now` boolean, BSSID
spoofing, and stale/roam races in general. Items below are
new mechanisms or the opposite (lockout) direction of a
filed one, not re-filings.

Evidence: full read of the subject and `Debug.h`, D50ssh,
`thimsy-ssh-passwd`, `ssh-gate`, Nano's Linux Debug seam,
NanoPrompt's timeout/reply shape, `libthimsy` atomic-file
helpers, and `tests/debug_test.cpp`, all at base. Built
`debug_test` from a base extract with ASan/UBSan:
**18/18 passed**. Four probe tests appended to a copy of
the suite demonstrated findings 1, 2, 5, and 6. No device,
real wpa_supplicant, dropbear, or D50ssh run.

## Architecture verdict

The pure half and the hand-offs are carefully built:
`validHash` mirrors D50ssh's shell pattern (pinned by
test), an allow reply must carry the per-question nonce
while a deny need not, the password file is taken by
descriptor (no-follow, regular, one link, owner and size
checked, unlinked before reading, text wiped, piped never
on a command line), D50ssh actions are serialised with
latest-wanted-wins, and the credential backstop resets
both switches when a key is set any way other than Nano's
toggle. Leaving the network, deny, and cancel all take
the open question down.

The weakness is state reconciliation. Everything the
module believes — root has a credential, SSH is running,
the joined network is the allowed one — is sampled at
switch changes and then trusted indefinitely. The
credential is never re-read while SSH runs, `sshRunning_`
is only the last D50ssh exit code, one missed
wpa_supplicant answer is treated as leaving the network,
and neither spawned child has a deadline, so a hung
D50ssh or `thimsy-ssh-passwd` latches the module's
one-action queue with the off switch queued behind it.

## Findings (new / materially extended only)

### Medium

1. **Removing the credential while debugging is on is
   never noticed; SSH keeps running on the public
   default password** (`evaluate` `:413-430`,
   `publishCredential` `:283-296`, `declare` `:205-207`).
   The credential is re-read only at start, on a switch
   change, on `debug:password-set`, and after a password
   is set. Nothing watches `root.hash` or
   `authorized_keys`, and the Wi-Fi poll does not
   re-check. So `thimsy-ssh-passwd --default` (or
   deleting the hash/keys) over an SSH session or a
   shell while USB/Wireless Debugging is on removes the
   hash, D50ssh's `password` action rebinds the shadow
   with the public default at once, and the module keeps
   SSH up, `wifi_trusted_now=1`, and
   `sys.thimsy.ssh.credential=1` until a switch happens
   to change — the exact state the backstop in
   `evaluate` exists to refuse, reached by the other
   door. Probe-verified: with USB Debugging on and SSH
   started, deleting `root.hash` and advancing 60 s
   produced no stop action, the credential key stayed
   `"1"`, and the switch stayed on. The mirror case is
   availability only: a key added by hand while the
   switch is already on starts nothing until a toggle.
   Fix: re-check the credential on the existing 5 s poll
   (and on a slow timer for USB-only), or watch the two
   files; on loss, run the same refusal path as
   `evaluate`.

2. **One missed or slow wpa_supplicant answer turns
   Wireless Debugging off permanently** (`wifiTick`
   `:502-516`, `onFdReady` `:258-278`, `onWifi`
   `:567-576`). Leaving the network turning the feature
   off is the documented Android behaviour, but three
   transient failures are indistinguishable from
   leaving: a STATUS reply that takes longer than one
   5 s poll period (`wpaPending_` still set at the next
   tick), `sendStatus` failing (control socket directory
   momentarily absent or a stale socket file during a
   wpa_supplicant restart), and a `COMPLETED` reply with
   an empty `bssid=` during a roam. Each calls
   `onWifi({})`, and if a network was asked about or
   allowed that is `wifiOff` plus
   `persist.thimsy.ssh.enabled=0` — the user must turn
   Wireless Debugging back on and re-answer the prompt
   after what may have been a supplicant restart or one
   slow scan. Probe-verified for the empty-answer case:
   trusted network allowed, one empty poll, switch and
   `wifi_trusted_now` both `"0"`. (Extends the filed
   stale/roam line with the failure-equals-leaving
   mechanism.) Fix: count consecutive empty/failed polls
   and only treat a run of them (or an explicit
   DISCONNECTED state) as leaving; keep
   `wifi_trusted_now` at `"0"` while unconfirmed so the
   gate stays closed during the grace.

3. **`sshRunning_` is the last D50ssh exit code, never
   reconciled with a listener** (`runSshAction`
   `:466-482`, `sshDone` `:484-498`). D50ssh `start`
   exits 0 without starting anything when dropbear is
   missing from the image and when its own re-check of
   the persist switches says off; the module records
   `sshRunning_=true` for both. After a real start,
   tcpsvd dying (OOM, crash, killed) is invisible:
   `wantSsh_ == sshRunning_`, so every later `evaluate`
   — including turning the second switch on — is a
   no-op, and Debugging stays shown on with no SSH
   until the user toggles both switches off and on.
   The session-restart case is handled (`sshKnown_`
   starts false, the first evaluate always acts); the
   within-session case is not. Relatedly, the
   start-failed latch (`startFailed_`, deliberately
   pinned by test for switch changes) is not cleared by
   the two events that change the odds: setting a
   password (`passwordDone` calls `evaluate`, which
   still refuses to retry) and allowing the network
   (`promptReply` never calls `evaluate` at all). Fix:
   have D50ssh report started/already-running/not-wanted
   distinctly (or check the pidfile's process), re-run
   `start` when a switch turns on even if believed
   running (it is idempotent), and clear
   `startFailed_` on password-set and prompt-allow.

4. **A hung child latches the module: the off switch and
   password retries queue behind it forever**
   (`setPassword` `:348-395`, `runSshAction` `:466-482`;
   `SpawnSpec` has no timeout). `actionBusy_` and
   `pwBusy_` clear only in the exit callbacks. D50ssh
   takes `ssh.lock` with a blocking `flock` and no
   deadline, and its start can wait on host-key
   generation, mounts, and `S00base home`;
   `thimsy-ssh-passwd` waits on the same lock plus
   `cryptpw` and two `sync`s. If either hangs — a stuck
   mount, a lock holder that never exits, storage that
   stops answering — turning Debugging off only updates
   `wantSsh_`; the stop action is never spawned, SSH
   stays up, and every later `debug:set-password` is
   refused with "a password is being set" long after
   Nano's own 30 s wait has given up and told the user
   it failed. There is no watchdog timer in the module
   and no kill path. Fix: a deadline per spawn (the
   session's `runWait` already models kill-after-timeout
   for synchronous children); on expiry kill the group,
   clear the latch, answer the request with an error,
   and re-run the wanted action.

### Medium-low / low

5. **The link guard covers `authorized_keys` only; the
   hash, trusted list, and prompt file are read and
   written through parent links** (`publishCredential`
   `:283-296`, `onWifi` `:582`, `trust` `:643-651`,
   `ask` `:608-628`). `publishCredential` lstats
   `home`, `home/root`, and `home/root/.ssh` and refuses
   keys through a link (tested), but `root.hash` and
   `wifi_trusted` are read with `readNoFollow`, which
   refuses only a link at the final component, and
   `trust`/`ask` use `makeDirs` + `writeFileAtomic`,
   which follow symlinked directories and rename over
   the named file in the target. Probe-verified: with
   `/storage/.config/thimsy/ssh` a symlink to a folder
   holding a planted `root.hash` and `wifi_trusted`,
   `debug:password-set` answered `ok` and the joined
   BSSID was trusted with no prompt. D50ssh and
   `thimsy-ssh-passwd` both refuse a linked `ssh/`
   (`thimsy_own_dir`), so a fresh start still fails
   closed; the exposure is an already-running SSH whose
   `ssh/` is swapped, and root clobbering a
   `wifi_trusted`/`current.json` in a link target.
   Reachability depends on the config folder's
   ownership/sticky bits on device, which this review
   did not verify, and the same-uid boundary is already
   filed as critical — but the inconsistency with the
   module's own keys guard is the finding. The lstat
   check itself is also check-then-read: swapping
   `.ssh` between the lstat loop and the read defeats
   it where the parent is writable. Fix: one
   descriptor-based open of the `ssh/` and prompt
   directories (owner + no-follow, as `takePasswordFile`
   already does for Nano's folder) for every read and
   write under them.

6. **`trust()` clobbers an unreadable trusted list, and
   a failed trust write is silent** (`trust` `:643-651`,
   `readNoFollow` `:196-200`). The list is read with a
   1 MiB cap and any failure — oversized, unreadable,
   final-component link — returns `""`, indistinguishable
   from an empty list; `trustedAdd` then produces a
   one-entry list and `writeFileAtomic` replaces the
   whole file. Probe-verified: a >1 MiB `wifi_trusted`
   plus Always-allow left the file containing only the
   new BSSID. The list also grows without bound (one
   line per Always, forever), so the cap is reachable
   by accumulation alone given enough networks, if
   slowly. Separately, if the write itself fails, the
   failure is only logged: the session still allows the
   network and the user believes Always was kept, but
   the next visit asks again. Fix: distinguish
   missing from unreadable (fail the trust, keep the
   file), cap/prune the list, and surface a failed
   Always to Nano or at least not claim it in the log
   line.

7. **The credential predicate is not D50ssh/dropbear's
   acceptance predicate — the lockout direction**
   (`credentialSet` `:89-103`, `validHash` `:74-87`).
   The security direction (any keys line counts, default
   password stays) is the filed critical and is not
   re-filed. The other direction is new: Debug trims
   the hash line, D50ssh reads it untrimmed, so a hash
   file with leading/trailing whitespace or CRLF counts
   as a credential here and is locked (`*`) there;
   `validHash("$6$x$")` is true (pinned by test as
   D50ssh's pattern) although no password can ever match
   it; and a garbage authorized_keys line counts although
   dropbear will reject it. In each case the switches
   turn on, Nano shows a credential as set, SSH starts,
   and nobody can log in — with no signal anywhere about
   which half disagreed. The caps cut the same way: an
   authorized_keys over 1 MiB or a hash file over 4 KiB
   reads as no credential at all. Fix: share one
   predicate with the scripts (or have D50ssh publish
   what it actually applied), and treat a
   present-but-unusable hash as its own published state
   rather than folding it into set/unset.

8. **Small divergences and retry noise.**
   `build.props` parsing trims the line before comparing
   (`:213-220`); the shell's `thimsy_build_prop` does
   not, so `ro.thimsy.build.type=dev ` (trailing space)
   or a leading-space key reads as dev here and release
   in D50ssh/`ssh-gate` — fail-safe (the module asks
   D50ssh to start, D50ssh declines, the gate denies)
   but the module then records SSH running per finding
   3 and publishes `wifi_trusted_now=1` on a release
   gate that ignores it. And when `ask` cannot get a
   nonce or cannot write `current.json` (`:608-628`),
   `askedBssid_` stays empty, so every 5 s poll retries
   the ask and logs again, and leaving the network in
   that state does not turn Wireless Debugging off
   (`onWifi` only does so when asked/allowed is
   non-empty) — a persistent prompt-write failure is a
   log/write loop every poll with the switch stuck on.

## Cleared

- Password hand-off: nonce shape, descriptor-based take
  (no-follow dir and file, regular, single link, owner
  Nano-or-self, size cap, unlink before read, growth
  past the cap refused), NUL/empty first line refused,
  text wiped, pipe-before-spawn within `PIPE_BUF`,
  argv fixed with no shell, busy refusal instead of
  queueing a second password.
- Prompt protocol: request JSON escapes SSID/BSSID
  (quotes and control characters pinned by test), allow
  requires the fresh nonce and exact id.seq, deny
  without nonce is fail-safe, malformed replies are not
  answers, cancel on off/leave/change, deny turns
  Wireless Debugging off, allow-once is per-BSSID,
  Always writes the trusted file 0600 in a 0700 folder
  atomically and durably.
- Switch handling: one D50ssh action at a time with
  latest-wanted-wins, first evaluate always acts (a
  restarted session stops an SSH a previous session
  left), credential refusal resets both switches and
  stops SSH, dev-image default only for an unset switch
  (explicit `1` on dev still asks; explicit `0` is
  off), USB-only never polls Wi-Fi, module stop leaves
  SSH running by design but clears the question and
  `wifi_trusted_now`.
- wpa client: abstract autobind (nothing created in a
  writable folder), connected datagram socket (only the
  supplicant can answer), non-blocking, late answers to
  a given-up query ignored, `wlan0` preferred among
  control sockets, STATUS parsing anchored per line and
  gated on `wpa_state=COMPLETED`.
- Trusted list pure rules: case-insensitive, comma or
  newline separated, add is idempotent and lower-cases,
  more entries than a store key could hold are kept.
- The suite passes sanitized (ASan/UBSan, leak
  detection) 18/18 from a base extract and is wired
  into CI through the session Makefile wildcard.

## Refactors, in leverage order

1. Reconcile believed state on a timer: credential
   re-check while either switch is on (finding 1),
   SSH liveness via D50ssh status/pidfile (finding 3),
   and a grace count before a silent supplicant counts
   as leaving (finding 2). One periodic reconcile in
   `evaluate` covers all three.
2. Deadlines for spawned children with kill-and-retry,
   so the off switch and password setting can never
   latch behind a hung D50ssh/`thimsy-ssh-passwd`
   (finding 4).
3. Descriptor-based directory handling for `ssh/` and
   the prompt folder, shared by the hash, trusted list,
   and prompt writes, matching `takePasswordFile` and
   D50ssh's `thimsy_own_dir` (finding 5).
4. One credential predicate shared with D50ssh/dropbear
   acceptance, with present-but-unusable as a distinct
   published state (finding 7); trusted-list read
   failures distinguished from empty, with a cap
   (finding 6).

## Gaps

- No device run: real wpa_supplicant STATUS dialect and
  timing (reply size vs the 4095-byte buffer, event
  lines, roam transients), dropbear's authorized_keys
  acceptance, tcpsvd death modes, and the config
  folder's ownership/sticky bits that finding 5's
  reachability depends on are as the code and scripts
  describe, not observed.
- The module tests replace the wpa query with a hook;
  `sendStatus`/`onFdReady` socket behaviour itself is
  untested here and was reviewed by reading only.
- D50ssh, `thimsy-ssh-passwd`, and `ssh-gate` were read
  as counterparts, not executed; shell-side findings
  belong to their own queue entries.
- Nano's toggle/keyboard flow was read only through its
  Linux seam; the prompt's on-screen behaviour is
  NanoPrompt's own review.
