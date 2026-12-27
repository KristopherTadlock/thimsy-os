# Adversarial review #424: `nano/NanoMenuNet.cpp` (410 lines)

Reviewed at queue base `373eaef6` (sha256 `2842d911…`). Byte-identical
at linux-next tip `6ec58779c` (empty diff), so every finding stands at
tip. Review only, no fixes.

Evidence: full read of the file; `NanoMenu.h` net-state/thread
members, ctor/dtor/start call sites (`NanoMenu.cpp:400`, `:1052`),
the render caller (`NanoMenuRender.cpp:7959`), the refresh callees
in `NanoMenuSettings.cpp` (`startWifiScanAsync:518`,
`refreshBtList:1440`, `btWizRefreshBondedAsync:1744`), the
`nanoplat::Network` seam (`NanoPlatform.h:451-457`), and
`nano/build/sources.txt` (`[core]`, line 42). A local probe of the
extracted bridge parser (g++ -std=c++17, ASan+UBSan) verified the
examples in findings 1 and 5. No build/device run: relay amber, tiny
jobs only, and the TU needs the full NanoMenu headers. No test in
tree names this file, `netPollThreadFunc`, `nano_net_state` or
`renderNetworkIndicators`.

Dedupe: the `NanoMenuSettings.cpp` review filed the list/selection/
thread-object races in the refresh callees, explicitly including the
net-poll caller (its finding 2), and net-poll `startWifiScanAsync`
overwriting "Connecting…" (its finding 12). The `NanoMenu.h` review
filed the plain running/exit bools and the poll thread's
unsynchronised `mLastInputMs`/`mMenuState` reads. The firmware
`Network.cpp` review filed the unbounded `runCmdShellout` behind
`pollState`/`autoEnableWifi` — "HUD state frozen,
`stopNetPollThread`'s join never returns" (its finding 2) — and
`autoEnableWifi` failing open / never retrying (its finding 6).
Those are cited, not re-argued; what is new here is what this file
itself decides: bridge trust, cadence arithmetic, publication
policy, the BT-want override, and the render snapshot.

## Architecture verdict

The shape is right in outline: one joined (not detached) poll
thread, state published under `mNetStateMutex`, render takes a
snapshot and never blocks on the worker, levels pinned to the
platform seam by `static_assert`, adaptive cadence with a
wake-on-activity path. But it is `[core]` code carrying Android
facts inline — `cutils/properties.h`, `log/log.h`,
`persist.gammaos.net_bridge`, `sys.gammaos.nano.net_generation`,
`/data/system/nano_net_state.txt` (`:25-29`, `:97-100`) — reached on
Linux through the compat property store rather than behind the seam
the fallback already uses, and the bridge wire protocol is parsed
in the menu TU instead of beside its writer (which is not in this
tree at all: the only `nano_net_state` reference is this reader).
The header comment is stale: it describes 0.5 Hz `cmd wifi` /
`cmd bluetooth_manager` polling and never mentions the bridge, the
seam, or the adaptive cadence. The poll thread is also not just a
poller: it drives UI refreshes synchronously (finding 2), so its
cadence and the destructor's join inherit every callee's latency.

## Medium-high

### 1. Bridge state never expires, and a torn read is accepted as truth (probe-verified)

Once `sys.gammaos.nano.net_generation` is > 0 and the file parses,
`fromBridge` is true and the shell/seam fallback is never consulted
again (`:97-145`). There is no staleness check of any kind: no
mtime age, no generation inside the file, and the generation
property is read *before* the file, never re-checked after, so the
payload is not even bound to the generation that authorised it. If
the system_server bridge dies, wedges, or stops publishing after
its first write — the exact failure a resident bridge in another
process can have — the HUD, the settings radio row
(`mWifiRadioOn`) and the change-driven refreshes serve that frozen
snapshot forever, across Wi-Fi/BT toggles made elsewhere, until the
menu process restarts. The fallback exists precisely for "bridge
absent", but a dead-after-first-publish bridge is indistinguishable
from a live one here.

The acceptance test makes the symmetric error on the way in:
`wOn >= 0 && bOn >= 0` (`:129`) is the whole well-formedness check,
and every other field defaults to 0/empty. Probe of the extracted
parser: a torn payload containing only `wifi_on=1` / `bt_on=1`
(the writer caught mid-rewrite, or a truncated write) is accepted
and publishes Disconnected, 0 bars, empty SSID, BT On with count 0
— a connected user flickers to amber, `wifiChanged` fires, and on
the Wi-Fi screen that kicks a scan (finding 4). Nothing requires
`wifi_conn`/`wifi_bars`/`bt_count` to be present, and a single
511-byte `read` (`:102-104`) silently truncates a longer payload
into the same torn shape. Require the full field set (or a
terminator/generation line in the file), re-check the generation
after the read, and expire the bridge path on file age so a dead
bridge falls back to `pollState`.

### 2. The poll thread does synchronous UI work; stop is an unbounded join; no exception boundary

On a change the poll thread itself calls `startWifiScanAsync()`,
`refreshBtList()` and `btWizRefreshBondedAsync()` (`:205-213`),
gated on plain-bool reads of `mMenuState`, `mPs3DlgActive` and
`mPs3DlgBtRows` that the UI thread writes (header review, cited
above) — check-then-act, so the refresh can land for a screen just
left and be missed for the one just opened. `refreshBtList()` is
the expensive one: its comment here claims it is "cheap enough to
call directly" (`:201-202`), but off the bridge path it runs
`btListState()` inline on the poll thread (12 s class on firmware,
per that review), during which no poll happens, the HUD freezes,
and `stopNetPollThread()`'s join (`:44-51`, called from
`~NanoMenu`) waits it out — on top of the already-filed unbounded
`pollState` shell-out. A BT connect/disconnect while the BT screen
is open is exactly when this fires, so the stall is user-visible
in the screen the user is watching. The scan/list races these
calls enter are filed in the settings review; the decision to
make them synchronously from this thread is this file's.

Lifecycle edges in the same vein: `mNetPollThreadRunning` is set
true before `std::thread` construction (`:37-40`), so a creation
failure leaves the flag latched (recoverable only via stop) and
propagates out of menu init; and the thread body has no exception
boundary, so an allocation failure in the bridge parse,
`pollState`, `refreshBtList` or the publish block terminates the
process from the worker. Post refresh requests to the UI thread
(or a dirty flag it drains), bound the join the way neighbouring
workers are bounded (300 ms pattern in `~NanoMenu`), and wrap the
tick in a catch that keeps the loop alive.

### 3. Cadence is re-armed from the pre-poll timestamp: a slow poll means back-to-back shell-outs

`nowMs` is captured before the tick's work and
`nextPollMs = nowMs + curIntervalMs` at the end (`:58-59`,
`:229`). The interval is therefore measured from poll *start*,
not completion: whenever a tick takes longer than the interval —
two `popen` children on a loaded, compressed-image system, the
regime the adaptive-cadence comment itself describes (`:214-223`)
— the next tick is already due and the thread forks the next pair
immediately, with no minimum gap. The backoff that exists to cut
fork churn disengages exactly when the system is slowest, and the
idle computation (`:225`) likewise uses the stale pre-poll
timestamp. The same shape hits the bridge-failure path: a bridge
that is enabled and generation-positive but whose file is missing,
unreadable or malformed falls through to the shell path every tick
(`:97-145`) with no logging, no failure count and no extra
backoff — the permanent 2 s fork churn the bridge was built to
remove, silently. Conversely, in healthy bridge mode (a 512-byte
file read, no forks) the idle backoff still delays an external
change by up to 8 s for no saving. Re-arm from completion time
with a floor gap, count consecutive bridge failures into the
interval (and log once), and only back off when the tick actually
forked.

## Medium

### 4. No hold-last-good or debounce: one failed poll overwrites connected state and amplifies into scans

Every tick publishes whatever it got, unconditionally (`:182-195`).
A transient failure — `cmd wifi` empty/timed out, bridge file
momentarily torn (finding 1) — publishes Unknown/Disconnected with
an empty SSID over a healthy Connected state; the next good tick
flips it back. Each flip is a `wifiChanged`/`btChanged` edge, and
on the Wi-Fi/BT screens each edge kicks a scan or a synchronous
list refresh (finding 2), so a flapping poll amplifies into scan
churn and status-message clobbering (settings finding 12) instead
of being absorbed. Two publication asymmetries ride along:
`mNetPollInitialised` is set on the first tick even if it landed
Unknown (`:194`), so the HUD draws grey Unknown icons immediately,
against the start-site comment that it "simply does not draw until
a real reply lands" (`NanoMenu.cpp:1048-1051`); and `mWifiRadioOn`
is only updated when the level is not Unknown (`:188`), so once
polls start failing the settings row keeps reporting the last
known radio state indefinitely while the HUD shows Unknown — two
surfaces disagreeing with no staleness signal on either.
Bars-only changes are also invisible to `wifiChanged` (`:184`:
SSID + level only), so signal changes neither refresh the Wi-Fi
screen nor snap the cadence back — the HUD bars can sit stale for
the full 8 s idle interval. Hold the last good state through N
failed ticks (or require two agreeing ticks for a downgrade),
initialise on first non-Unknown, and include bars in change
detection.

### 5. Bridge parser accepts garbage as "off" and publishes unclamped counts (probe-verified)

Values go through bare `atoi` with no validation (`:120-125`).
Probe results: `wifi_on=yes` / `bt_on=on` parse as 0 and are
accepted (`>= 0`), publishing both radios **Off** — a writer
format change reads as the user turning everything off, and
`mWifiRadioOn` follows it into the settings row. `wifi_bars=99`
and `bt_count=999999999` are published unclamped (`:132-137`):
the icon clamps bars at draw (`:244-245`), but other snapshot
readers (e.g. the PS3 dialog's `mPs3DlgWifiBars`) receive 99, and
the BT superscript renders the count into an 8-byte buffer
(`:396-404`) — up to seven digits of layout width pushed into the
top bar, advancing the returned x past the row. `bt_count=-5`
publishes a negative connected count. A CRLF writer leaves `\r`
glued to the SSID (`wifi_ssid=Home\r`), which then never equals
the scan list's SSID, so the "(Connected)" marker and SSID change
detection misfire permanently; duplicate keys silently last-win.
The open itself follows symlinks with no `O_NOFOLLOW`,
`O_NONBLOCK` or regular-file check (`:100`): a planted FIFO at
the fixed path blocks the poll thread in `open` forever, and with
it the destructor's join (finding 2) — reachability depends on
who can write `/data/system`, which this tree does not establish,
but the reader is the wrong place to assume it. Validate fields
as exact `0`/`1` and bounded ranges, strip CR, clamp bars/count
at publish, and open with `O_NOFOLLOW | O_NONBLOCK` plus an
`fstat` regular-file check.

### 6. The BT-want override is a non-atomic pair with a silent flip-back

The optimistic BT state (`:151-165`) reads two atomics —
`mBtWantUntilMs` then `mBtWant` — while the writer
(`NanoMenuPS3Menu.cpp:14045-14046`) stores them in the opposite
order, want first, until second. A poll landing between the
writer's two stores, or between this reader's two loads, pairs the
new deadline with the previous want and forces the wrong radio
state for a tick (and publishes it, with `btChanged` edges and
refresh kicks). The override also only applies when the polled
level is not Unknown (`:152`), so during exactly the
radio-transition window it exists for, an Unknown poll shows grey
instead of the chosen state. And when the radio never follows —
toggle failed, helper dead — the HUD shows the wanted state for
8 s, then flips back with a `btChanged` refresh and no error
anywhere; the BT list meanwhile shows the real state throughout,
so the two surfaces contradict each other for the whole window.
Pack want+deadline into one atomic (or a mutex), apply it over
Unknown too, and surface a failed toggle when the deadline expires
unmatched instead of silently reverting.

## Medium-low / low

- `renderNetworkIndicators` copies `mWifiSsid` under the mutex on
  every frame (`:318-327`) and never uses it — the SSID is not
  drawn. Per-frame string copy plus mutex hold for nothing; the
  returned x is likewise discarded by the sole caller, and the
  not-ready early return (`:329`) omits the pad the ready path
  adds, so the row shifts when the first poll lands.
- `autoEnableWifi()` runs at every poll-thread start (`:55`), not
  once per boot: a menu restart after the user deliberately turned
  Wi-Fi off re-enables it if saved networks exist (extending
  firmware finding 6, which filed fail-open/no-retry). On Linux it
  is a no-op, so the behaviour differs by platform behind a `[core]`
  call.
- The wait loop wakes at 10 Hz (`usleep(100ms)`, `:72`) for the
  whole backed-off interval just to re-check activity/menu state,
  on a battery handheld; a condition variable or sleeping to
  `nextPollMs` with an input-side wake would do. `drawBtIcon`'s
  glyph is 14·sf wide (`:281`) but the layout reserves 16·sf
  (`:378`), so the count superscript floats 2·sf off the glyph.

## Cleared

- Publication and the render snapshot are correctly mutex-guarded;
  the worker never holds `mNetStateMutex` across a shell-out or
  refresh call.
- The thread is joined in `~NanoMenu` before other teardown, not
  detached; restart after stop is structurally sound (joined
  thread object is reassignable).
- `static_assert` pins menu levels to the seam's enum values, so
  the cast-based `pollState` hand-off cannot silently drift.
- Bridge read is bounded (511 bytes) and `O_CLOEXEC`; SSID values
  containing `=` survive (split on first `=`); bars are clamped
  at draw; the superscript only renders for count > 1.
- Adaptive cadence intent and the wake-on-activity/menu-open path
  (`:66-75`) are the right policy; the defects are in the
  arithmetic and failure accounting, not the idea.

## Refactors, in leverage order

1. Bridge as a real protocol: full-field validation, generation or
   terminator inside the payload, mtime expiry with fallback to
   `pollState`, clamped ranges — parsed beside the writer or
   behind the `nanoplat::Network` seam, not in a `[core]` menu TU.
2. Poll thread publishes state and dirty flags only; UI refreshes
   drain on the UI thread. Bounded join, exception boundary,
   atomic running/exit flags.
3. Cadence from completion time with a minimum gap; bridge/shell
   failure counting with backoff and one log line; no backoff when
   the tick did not fork.
4. Publication policy in one place: hold-last-good through failed
   ticks, initialise on first real reply, bars in change
   detection, radio-on staleness made explicit.
5. BT-want as a single atomic want+deadline with an expiry error;
   drop the unused SSID snapshot copy.

## Gaps

Static review plus an extracted-parser probe only: no build,
device or network run (relay amber, tiny jobs), so bridge-writer
behaviour (atomicity of its rewrite, file permissions, publish
cadence, whether generation is bumped per write), torn-read
frequency, slow-poll cadence collapse and join stalls are assessed
from the reader and call sites, not observed. The bridge writer is
not in this tree, so writer-side guarantees could not be checked.
Tip assessed by diff (empty).
