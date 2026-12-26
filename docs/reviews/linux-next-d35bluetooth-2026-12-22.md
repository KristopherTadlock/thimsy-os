# Adversarial review #431: `linux/board/common/rootfs-overlay/etc/init.d/deferred/D35bluetooth` (405 lines)

Reviewed at queue base `373eaef6` (blob `ab2853b8`, sha256
`d24c9b92…`; review branch head `e06a159df`, clean, verified against
the remote). At linux-next tip `128b5ee5c` (re-fetched for this
review) the file differs only in a comment: the base's "guess at the
recipe's paths" for `/var/lib/dbus` is resolved, because tip's
`post-build.d/15-state-links.sh` now makes that link itself
(Buildroot's dbus.mk does not for `BR2_INIT_NONE`). That removes a
base-era doubt about the machine-id path; it changes no behaviour in
this script. Around it, `S00base` changed (factory-reset order,
`/dev/fd` links, osk group — not the `bluetooth/` config-name
handling), `lib.sh` gained three lines, and `thimsy-btagent`'s
`Agent.h` reconnect cap moved. `rcD`, `RadioVerbs`, `Radios.cpp` and
`AudioRoute.cpp` are unchanged base→tip. Every finding below stands
at tip. Review only, no fixes.

Evidence: full read of the subject, `init/lib.sh`, `rcD`/`rcK`,
`S00base`'s `config_names`/`root_names`/`run_dirs`, the session
seam (`core/RadioVerbs.h`, `modules/Radios.cpp` — 30 s script
timeout, process-group kill), Nano's switch
(`nano/platform/linux/actions/SystemActions.cpp`), `BtSleep.cpp`,
`AudioRoute.cpp`'s card choice, `15-state-links.sh`,
`25-bluealsa.conf`, and `TestD35Bluetooth` in `linux/tests/test_rcs.py`.
`sh -n` clean; shellcheck is not installed on this machine, so no
shellcheck run. Stubbed-command probes in a fake root
(`THIMSY_ROOT`/`THIMSY_TOOLDIR`, fake `/proc`, stub daemons) are
cited per finding; in that harness the agent/audio stubs `exec
sleep`, so their comm never matches and bluealsa's fallback fires —
an artefact of the harness, not a finding. No device, BlueZ, D-Bus,
snd-aloop or sink run: daemon foreground behaviour (bluealsa
especially), bluetoothd's TERM teardown time, and controller/rfkill
states are assessed from the code and the callers' contracts, not
observed.

Dedupe: the `test_rcs.py` review already filed that the daemon
fakes exit immediately and "started" is asserted for dead daemons
(the test-side gap; finding 1 is the subject-side defect it masks),
the `thimsy_btaudio` review filed the stale `sys.thimsy.audio.a2dp`
key across a kill-then-restart (this script's start does not remove
it) and the unbounded append-only audio logs with no rotation here,
the `DbusBus.cpp` review filed default-agent replacement under the
shipped bus policy and sender authentication, the `Agent.cpp`
review the pairing decision layer, the `init/lib.sh` review
`init.conf` sourced without validation (so `THIMSY_BT_WAIT_S`,
codecs and volume taken on trust here are not refiled), and the
`test_rcs.py` review the `props/ro` bind failure that would let
nano forge `ro.thimsy.device.bluetooth`. Cited, not re-raised.

**Verdict:** the trust-boundary work is genuinely careful — lock in
root's `/run` rather than nano-writable `/run/thimsy`, fd 9 closed
into every daemon, the switch re-read after the lock, the pairings
folder used only while root-owned, non-link, `umask 077` +
`chmod g-s`, pidfiles believed only with a matching comm, stop in
exact reverse order, and an honest exit-3 contract for "no
Bluetooth here". The weaknesses are all on the success side: start
never verifies that what it launched is alive, stop never verifies
that what it signalled is dead, the airplane boot window cannot
tell rcD's start from the user's, and the loopback-card choice is a
second, divergent implementation of the session's. Bluetooth can
therefore report "on" at every layer — script exit 0, session
"ok", Nano's switch left at 1 — with no daemon behind it, and
nothing retries.

## Medium-high

1. **Start returns 0 and logs "D-Bus and bluetoothd started"
   without checking that either daemon is alive.** The contract
   (header, `:71-77`) is "0 when … bluetoothd runs; 1 when a daemon
   could not start", and Nano relies on it (`btScript` ok →
   `bluetoothctl power on` retries, switch key left at 1). But:
   `start_bus` (`:206-219`) waits only for the socket *file* to
   exist, and returns 0 at once if a pidfile names a live
   `dbus-daemon` comm, socket or no socket; bluetoothd is launched
   (`:386-389`), `wait_exec` waits up to 1 s for its comm and its
   result is discarded; agent and audio start; the log line and
   exit 0 are unconditional. Both daemons' stdout/stderr go to
   `/dev/null`, so the reason is not even recorded. Probe-verified
   twice: a bluetoothd stub exiting 1 at once, and a dbus-daemon
   stub that creates the socket file and exits, both produce exit
   0, "D-Bus and bluetoothd started", and a full set of pidfiles
   naming dead processes. The early-return path has the same shape:
   a live `bluetoothd` comm (`:356-360`) skips the bus, controller
   and state-folder checks entirely, so a bluetoothd whose bus has
   died (or whose controller was unplugged) is "started" forever.
   In the field this is a switch that says on, `power on` failing
   after its retries, and no retry until the user toggles — at
   every boot, if the cause is persistent (bad pairing state, bus
   policy, codec/config). The agent has the same hole in miniature
   (`start_agent` never checks the agent survived; its absence is
   logged, its immediate death is not), which silently downgrades
   pairing to "asks nothing". Verify after `wait_exec` at least
   `pid_is` for bus and bluetoothd (ideally bus name ownership,
   e.g. `org.bluez` answering), fail 1 with the daemon's output
   kept, and re-check the bus on the already-running path.

## Medium

2. **Stop is unverified, and the pidfile is deleted before the
   daemon is dead.** `stop_pidfile` (`:170-183`) removes the
   pidfile, sends TERM, waits 2 s, sends KILL, and returns without
   waiting or checking; `stop` therefore always exits 0, and the
   session answers bt:off "ok". A daemon in uninterruptible sleep
   or slow teardown (bluetoothd writing pairing state on TERM is
   the documented reason it is stopped first) is KILLed mid-write
   at 2 s — probe-verified with a TERM-ignoring stand-in: stop
   took 2 s, exit 0, pidfile gone — and if it survives even KILL
   for a while, the next start has no pidfile to find it by:
   `start_bus` `rm -f`s the live bus's socket and starts a second
   bus, a second bluetoothd/agent/bluealsa follows, and the old
   agent stays registered on the orphaned bus. The lock does not
   help; it is released when stop returns, which is exactly the
   problem. Wait after KILL (bounded), keep the pidfile until the
   process is confirmed gone, and make stop's exit status say so
   when a daemon survives. Note the helpers are duplicated
   verbatim in `D50ssh` (and in variant form in `D30net`, `D40time`,
   `S02padd`, `BtSleep.cpp`, `SystemName.cpp`): this is a shared
   init seam that lives in `lib.sh` in everything but fact, so a
   fix here must be made six times or not at all.

3. **The airplane boot window holds the user's own switch,
   contrary to the stated contract.** `airplane_held` (`:258-265`)
   keys on `deferred-start` existing without `deferred-done` —
   i.e. the whole of rcD's run, D05 through D62, including
   D60firstboot — and the script cannot distinguish rcD's
   invocation from the session's `bt:on` during that window; both
   are the same argv. The header promises "Nano's own start (the
   user's switch) is never held: the user's choice wins", and the
   test for it (`test_nanos_switch_is_never_held_by_airplane_mode`)
   only presents the after-rcD case. Probe-verified: with
   `persist.thimsy.airplane=1`, the bluetooth memory unset, and
   the window open, start exits **0** having started nothing — so
   the session answers "ok", Nano runs `bluetoothctl power on`
   against no daemon, the switch stays on, and nothing re-runs
   start when `deferred-done` lands. The precondition is narrow
   (airplane stored but never applied: hand-edited store or a seam
   cut short), but that is precisely the state this code exists
   for, and the user toggling Bluetooth during a long first boot
   is the natural way to discover it. Pass the caller through the
   seam (an argument or environment marker from rcD vs the Radios
   verb) instead of inferring it from boot markers, and do not
   answer success for a held start.

4. **The loopback card is chosen by a second implementation that
   disagrees with the session's, and an occupied card is taken on
   trust.** `bt_card` (`:269-288`) hand-parses device.json and
   accepts only a single digit 0–7, defaulting to 7 otherwise;
   `AudioRoute.cpp` parses the JSON properly and yields *no*
   Bluetooth card when `bt_card_index` is past 7, negative, or
   equal to the built-in/HDMI card. Probe-verified: with
   `bt_card_index: 8`, and again with `card_index: 7` and no
   `bt_card_index`, this script still runs
   `modprobe snd-aloop index=7 id=ThimsyBt` — the exact
   configurations where the session will never route to a
   Bluetooth card. Worse, `start_audio` (`:312-316`) skips the
   modprobe if `/proc/asound/card$BT_CARD` merely exists, without
   checking its id is `ThimsyBt` (the session does check): on a
   device where card 7 is real hardware, no loopback is loaded,
   yet bluealsa and thimsy-btaudio start anyway, the forwarder
   publishes its key for a capture device (`hw:ThimsyBt`) that does
   not exist, and the failure surfaces only as the retry logging
   the btaudio review filed. No catalog/tool validation of
   `bt_card_index` against `card_index` was found at base to make
   this unreachable. Read the card the way the session does (or
   have the session publish it), refuse a card that is already
   another device, and check the existing card's id before
   starting the audio daemons.

## Medium-low

5. **The lock fails open, and waits without bound.** `take_lock`
   (`:186-190`): if `flock` fails, it warns and proceeds unlocked
   — probe-verified — removing the only mutual exclusion between
   rcD's start, Nano's switch and rcK's stop, in exactly the
   broken-image conditions where concurrent starts duplicate
   daemons and split the bus (finding 2). Conversely a successful
   `flock` waits forever: a start queued behind a controller wait
   plus a stop's 2 s-per-daemon teardown can exceed the session's
   30 s script timeout, at which point the session SIGKILLs the
   script's process group — daemons it already started included,
   since none is `setsid` — leaving stale pidfiles for the next
   start to clean up. Fail closed (exit 1) when the lock cannot be
   taken, and bound the wait well inside the caller's timeout.

6. **Daemon identity is comm alone, so a reused pid with a
   spoofed comm is believed.** `pid_is` (`:130-136`) checks
   `kill -0` plus `/proc/PID/comm`. Comm is settable by the
   process itself (`prctl(PR_SET_NAME)`), and pidfiles persist
   across daemon death for the whole boot: a game/app process that
   lands on a dead bluetoothd's pid and names itself `bluetoothd`
   makes start exit 0 with nothing running (finding 1's early
   return), and makes stop TERM/KILL that process as root. The
   precondition (exact pid reuse before the next start/stop) keeps
   this medium-low, and the same test is copied into `BtSleep` and
   `SystemName`, but the fix is cheap and shared: record the
   process start time (or check `/proc/PID/exe`) in the pidfile
   and verify it. The naive-reuse case (wrong comm) is handled
   correctly and tested; this is the adversarial remainder.

7. **One-shot start: nothing supervises, and the codec fallback
   window is 0.3 s.** If bluetoothd, the agent, bluealsa or
   thimsy-btaudio dies after start returns, nothing restarts it
   until the user toggles Bluetooth or the device reboots; a dead
   agent in particular leaves pairing asking nothing with the
   switch still on. Bluealsa's SBC-only fallback
   (`start_bluealsa`, `:290-302`) only fires if it exits within
   `wait_exec` + 0.3 s; a slower codec/config failure leaves
   Bluetooth audio dead, exit 0, and every later start retries the
   same failing codec set first. There is no supervisor anywhere
   in the deferred scripts, so this may be an accepted shape — but
   then the header's "started again with SBC only" and the agent's
   presence should not read as guarantees. A periodic re-run of
   `start` from the session (it is already idempotent in intent)
   or a longer, verified bluealsa check would close most of it.

8. **Unchecked writes on the start path.** `chmod 0700 &&
   chmod g-s "$STATE_DIR"` (`:380`) is the last line of defence
   for the pairings folder's mode, and its failure is ignored —
   bluetoothd starts anyway, possibly with a group-nano-writable
   folder inherited from an older image (`S00base`'s
   `config_names` has the same unchecked shape for contents: the
   top folder is verified root-owned and non-link here and there,
   but pre-existing *contents* — an inner adapter directory or
   link planted while the folder was ever group-writable — are
   trusted, and root bluetoothd follows them). Likewise every
   pidfile `printf` and log `mkdir -p` is unchecked: a full
   `/run` tmpfs (the append-only logs of the btaudio finding are
   one way to fill it) yields running daemons with no pidfile,
   which stop cannot stop and the next start duplicates. Check
   the chmod and the pidfile writes; fail the start if the
   folder cannot be made 0700.

## Checked / cleared

- Lock placement and hygiene: `/run/thimsy-bluetooth.lock` (root's
  folder, not nano-writable `/run/thimsy`), fd 9 closed (`9>&-`)
  into dbus-uuidgen, dbus-daemon, bluetoothd, agent, bluealsa,
  btaudio and modprobe, so no daemon holds the lock past the
  script's exit. The switch is re-read after taking the lock, so a
  stop that ran while start waited is honoured (tested upstream).
- Pairings folder top level: `umask 077` creation, refusal unless
  root-owned directory and not a link, `chmod 0700` + `chmod g-s`
  against setgid inheritance from the config folder — matching
  `S00base`'s `config_names` (CU-REVIEW-48). Contents are finding
  8; the top level is sound.
- Exit-status contract for absence: switch off → 0 with nothing
  started and no lock taken; device.json/kernel/controller
  absence → 3 (Nano turns its switch back off), with the kernel
  check before the controller wait so a Bluetooth-less kernel
  does not burn the wait. Controller wait is bounded by
  `THIMSY_BT_WAIT_S` and checks before first sleeping.
- Stop order is exact reverse of start (btaudio + key, bluealsa,
  agent, bluetoothd, bus), stop without start is a no-op, and
  pidfiles naming a non-daemon process are removed without
  signalling it (tested upstream). Pid parsing rejects empty,
  non-numeric and multi-word contents; comm names are all under
  the 16-byte truncation limit.
- Optional components degrade as documented: no agent, no
  bluealsa or no btaudio on the image logs and continues;
  `bluetoothd_path` covers the libexec install location BlueZ
  actually uses and fails 1 (not 3) when the binary is missing
  from a Bluetooth image.
- `bt_card` parsing handles both pretty-printed and compact
  device.json for the values it accepts; the disagreement with
  the session is finding 4, not a parse failure. Airplane mode
  with the seam's memory set (user turned Bluetooth on during
  airplane mode) starts correctly, at boot and after.
- Test seams (`THIMSY_ROOT`, `THIMSY_TOOLDIR`) are consistent with
  `lib.sh` and are not reachable from Nano: the session spawns the
  script as root with a fixed argv, and Nano's only inputs are the
  persist keys, read through `thimsy-readfile` (no link/FIFO
  following). Daemons inherit the script's process group, which is
  what makes the session's timeout kill reach them (finding 5)
  and keeps rcK's final sweep effective.

## Refactors, in leverage order

1. Verify start, verify stop, in one shared place: move
   `pid_is`/`pid_of`/`wait_exec`/`stop_pidfile`/`take_lock` into
   `lib.sh` (six copies today), add start-time/exe identity,
   post-KILL wait, fail-closed lock, and a "daemon is up" check
   (pid + bus name) that start's exit status and log line are
   gated on. Findings 1, 2, 5, 6 and half of 8 close together.
2. Pass caller identity through the radio seam (rcD vs session
   verb) and have the session publish the Bluetooth card it
   computed, so D35 stops inferring both from boot markers and a
   hand-rolled JSON scan. Findings 3 and 4.
3. Give the deferred daemons a health path: session re-runs
   `start` on a slow timer while the switch is on (idempotence is
   already the design), or document one-shot as accepted and
   soften the header's guarantees. Finding 7.

## Gaps

Static review plus stubbed probes; no device run. Not observed:
whether bluealsa stays in the foreground under the shipped build
(the pidfile design assumes it), how long bluetoothd's TERM
teardown actually takes with real pairings (the 2 s budget),
whether bluetoothd exits when its bus dies (finding 1's
already-running variant), rfkill-blocked or down controllers
(`hci*` exists, `power on` fails — start still exits 0), and
BusyBox ash specifics beyond `sh -n` under the host shell
(fractional `sleep` is configured: `CONFIG_FEATURE_FANCY_SLEEP=y`).
Shellcheck was not available. Tip assessed by fetch + diff;
probes ran at base, and the tip delta is comment-only in this
file, so they carry over.
