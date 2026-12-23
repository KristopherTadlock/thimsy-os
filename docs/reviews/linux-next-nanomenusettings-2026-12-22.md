# Adversarial review: `nano/NanoMenuSettings.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,370 lines). The file is
byte-identical at current linux-next `8fabee35`; PR #164 (`af0ddc04`)
does not touch it.

Deduped against PR #160: the ledger's 0-finding row for this file,
A11/A12 god-object/detached-thread generics, N5/N6/N7 firmware-network
findings (weaker-security re-join, bridge false-confirmation, runner
timeout), N23 PIN-in-property, D06 btagent trust, the PS3Menu wizard
facades, NanoMenu.h's plain-bool scan flags, and Session's
unauthenticated `wifi:`/`bt:` verbs are cited, not re-raised. What
follows is new or a material extension with the concrete site in this
file.

## Architecture verdict

69 `NanoMenu::` methods in one `[core]` TU (`sources.txt:43`, zero
`#ifdef`, zero `Cap::`): Wi-Fi screen/connect/outcome, Wi-Fi manage,
net-status/sysinfo/net-test, legacy Bluetooth screen, BT wizard
backend, and both renderers. The seam usage is real —
`nanoplat::get().net` ×42, `.actions` ×4, WifiConfig/Debug/DeviceInfo
free seams — but the file also owns the Android side directly:
property-store bridge IPC (`:119-143`), three hand parsers for
`/data/system/nano_{wifi,bt}_list.txt` (`:357,1448,1808`, the BT one
duplicated and already divergent), sysinfo `ro.*` props beside the
DeviceInfo seam in the same function (`:1291-1315`), and the exported
shell helpers `runCmd`/`shellQuote`/`netHelperMutex` (`:62-157`) that
firmware platform files extern-declare back into shared UI code —
inverted dependency, no header, `shellQuote` duplicated from
`NanoLaunch.cpp:30`. Two parallel implementations of each radio
screen (legacy + wizard, bridge + shell) with divergent merge,
radio-off, and confirmation behavior; identity is bare list index and
sentinel strings (`__TOGGLE__` in bssid/address). 19 detached threads,
no generation discipline outside the Wi-Fi attempt outcome. No
compiled test links this TU; coverage is Python source-text pins
(`test_wifi_password.py`, `test_sysinfo.py`). Header comment
(`:4-18`) still describes the pre-seam root/`cmd wifi` model.

## High

### 1. Bridge list format: SSID/BT-name field injection, toggle and saved-network spoofing
`refreshWifiList` parses `ssid|bssid|rssi|security|savedNetId|connected`
raw (`:355-396`) — no unescaping, validation, or range checks; the BT
parsers do the same for `name|address|bonded|connected|cod`
(`:1468-1500,1819-1833`). The writer is not in this tree, but the
reader contract cannot represent a legitimate SSID containing `|` or
newline: written raw, fields shift; escaped, this reader joins the
escaped name. A nearby AP named `x|__TOGGLE__|-1|0|-4|0` parses as
the toggle row (Select turns Wi-Fi on; `-3` off);
`Free|aa|-40|0|3|0` spoofs `savedNetId=3` — Select opens Manage for
real saved network 3, Y forgets it, Connect joins it. Newline SSIDs
inject whole rows including `#radio=`. Same parsers: unbounded
file/entry count (`:362,1453,1811`), empty SSIDs kept (see Medium 5),
`atoi` overflow UB on attacker-influenced fields (`:392-395`), unknown
`security` falls through to a password prompt and the platform's
default-open join (downgrade). BT side: no MAC format check anywhere
in this file (firmware seam checks two hex chars), and the address
flows unquoted into root popen strings in the firmware seam
(`Network.cpp:826,836,878-919`, extension of filed N6) and raw into
the bridge `seq|verb|arg` property (`:132-143` via `:1695,1716`).
BT names are attacker-controlled; a forged entry's "address" is one
Cross/Y press from root shell execution if the writer passes
metacharacters through — unverifiable here, which is itself the
problem. Validation belongs at parse time in this file regardless of
writer behavior. Linux seam (`validMac`/`validPin`, argv exec) does
this right.

### 2. Data races on list/selection/status/thread state — crash and `std::terminate` reachable
Extension of the filed plain-bool flags to concrete UB sites.
`refreshWifiList`/`refreshBtList` swap entries under the list mutex,
then read `size()/empty()` and write the selection **outside** it
(`:410-419,457-466,1519-1525,1570-1576`) while concurrent refreshes
(scan + detached connect/wizard workers, `discoverBtDevices`
push_back, `handleBtScreenY` erase) mutate the same vector; no refresh
generation, so stale refreshes overwrite newer lists.
`handleWifi/BtScreenUp/Down` read entries with no mutex (`:697-707,
1940-1950`); `renderWifiScreen`'s footer reads `mWifiEntries[...]`
unlocked (`:2210-2212`) after correctly copying under lock above.
`startWifiScanAsync`/`startBtScanAsync`/`startBtDiscoveryAsync` are
check-then-set on plain bools, then detach/assign the `std::thread`
member and assign plain `std::string` status messages
(`:518-526,1622-1665`) — called from input, net-poll, and workers;
two callers past the check assign to a joinable thread →
`std::terminate`; worker status-string assignment races render's
`c_str()` read (`:1706-1709` vs `:2287ff`). Close detaches and clears
only one flag (`:335-341,1424-1438` — BT discovery flag never
cleared, no `bt_scan_stop`); reopening sets it true again and the old
detached thread resurrects alongside the new one, first finisher
clearing the flag under the second.

### 3. Wi-Fi attempt generation gates publication, not execution
Workers never check `gen` before `connectSavedWifi`/`joinWifi`/
`joinWifiWithConfig` (`:547-575,596-631,663-673`). Start A, immediately
start B (other network, corrected password): whichever worker is
scheduled last wins the association/profile; only B may publish, so
the UI can report B while joined to A. The 12 s retry checks `gen`
then calls `retry()` outside the platform join lock (`:955-958`), so
B can join between check and retry and A re-adds its old key over B —
exactly what the `:957` comment claims to prevent. Forget, radio-off,
and close don't invalidate the generation: an in-flight attempt or
retry resurrects a just-forgotten profile or rejoins after the user
turned Wi-Fi off.

### 4. Legacy BT screen auto-accepts passkey confirmation
`pairBtDevice` (`:1677-1682`, by-design comment): consent,
passkey-confirmation, and 0000-PIN variants auto-accept with no code
comparison, nullifying SSP numeric-comparison MITM protection on a
still-reachable screen. A nearby attacker spoofing the selected
device's name/address completes a bond the user believes is with
their gamepad/headset — bonded HID is input injection. The wizard
path (`--ask`, `:1846ff`) does this correctly; the legacy screen is
the weak duplicate.

## Medium-high

### 5. Input thread blocks on radio ops; mutex wait is unbounded
Despite the header's own rule (`:14-18`), `forgetWifiNetwork`,
`toggleWifiRadio`, `wifiRadioEnabled`, `toggleBtRadio`,
`unpairBtDevice`, `connectBtDevice` call the platform synchronously
from input handling (`:677-695,1668-1735`); on firmware those are
`runCmd` shell-outs (unpair 20 s timeout), and the connect fallback
bounces the whole radio, dropping every other BT connection.
`runCmd`'s timeout bounds the command, not acquiring
`netHelperMutex` (`:75-78`) — a worker join/configure holds it up to
30 s, legacy BT pair 80 s, discovery 30 s, wiz scan 40 s — so input
and render-path `buildNetStatusBody`/`buildSysInfoBody` stall far
past the 8 s watchdog the `:88-93` comment claims to stay under;
only `--ask` pairing uses `runCmdUnlocked`. `stopNetTest` joins on
the UI thread (`:1342-1345`); the worker's 100 ms nap chunking
doesn't bound the join because `wifiLink()` blocks on the same mutex.
`wifiAwaitOutcome`'s per-second `wifiListRadio()` (`:912`) also takes
the locked path despite the adjacent "without the shared lock"
comment for `wifiNetState`.

### 6. Bridge "up" never expires; commands single-slot fire-and-forget
`nanoNetBridgeUp` is true forever once any generation prop is >0
(bt-only counts for Wi-Fi commands), no freshness/ack (`:119-143`).
Dead bridge: `property_set` still succeeds, shell fallback skipped,
stale list file served indefinitely, `unpairBtDevice` reports
"Removed" on write success alone (`ok=true` hardcoded, `:1716-1721`),
discovery re-reads a stale file for 14 s then says "Scan complete",
toggle never falls back. Commands overwrite each other in the single
`net_cmd` prop before the bridge polls: `toggleWifiRadio(true)` sends
`wifi_enable`, then the scan thread immediately sends `wifi_scan` —
the enable can be lost while UI/cache say "Enabling…". Bridge
refresh also skips `mWifiRadioOn` sync and radio-off row suppression
that the shell path does (`:434,449`), and publishes torn files (no
generation double-read; read EINTR ends the read as if complete).
Extension of filed N6 to the concrete sites in this file. Only bridge
pairing verifies outcome, by polling bonded state (`:1692-1702`) —
and that check is "address present in bonded list," so a stale-bonded
list reports success for a failed pair/accept (`:1701,1881-1900`).

### 7. Wizard async ops: no exclusion, no ordering, unbounded pile-up
Every `btWiz*Async` (`:1744-1938`) sets `mBtWizBusy=true` and
detaches; any finisher clears it. A second scan's bridge loop is cut
short by the first scan's `bt_scan_stop`; wizard auto-advance on
`!mBtWizBusy` fires while another op runs. `btWizRefreshBondedAsync`
re-spawns every ~2 s from the Manage render with no in-flight guard
while one `bondedBt()` blocks ~12 s — thread pile-up on the
net-helper mutex, out-of-order completions overwriting newer state
(`mBtWizBondedGen` incremented, never checked). Refresh checks
`mBtWizToggling` only before spawning (`:1745`); one already past the
check calls `bondedBt()`, which per the file's own comment
auto-enables the adapter (`:1749-1751`) — Bluetooth turns itself back
on after the user turned it off. Two rapid toggles race `setBtRadio`
order against optimistic UI.

## Medium

### 8. PSK exposure: shell argv, popen-failure log, plaintext OSK
Firmware join/configure put the shell-quoted PSK in the `runCmd`
command line (`Network.cpp:647`, `WifiConfig.cpp:35-66`): visible in
`/proc/*/cmdline` for shell/`timeout`/`cmd wifi`/`gammaos-net` up to
30 s, and in bugreport/ps snapshots. `runCmdUnlocked` logs the full
command line on popen failure (`:103-104`) — PSK to logcat. Wi-Fi
passwords are deliberately shown in clear on the OSK
(`mOskPlaintext=true`, `:775,1115`, incl. re-prompt); copies in
detached-thread/retry captures are never wiped (`:608,626-628,668`).
Contrast the debug gate in the same file, which does all of this
right (0600 file, wiped worker copy, no plaintext).

### 9. SSID-only identity mixes networks; "connected" is SSID-match only
`mergeWifiLists` dedups by SSID: strongest-RSSI BSSID but max
security across APs (`:209-213`), lowest saved netId but max security
(`:189-193`), saved netId cross-annotated regardless of security
mismatch (`:226-233`), connected marked by SSID (`:233,242-243`).
Same-SSID open/WPA/enterprise or evil-twin mixes yield a row whose
displayed security, BSSID, saved profile, and connected state come
from different networks. `wifiAwaitOutcome` succeeds on
`connectedSsid == ssid` with no IP/DHCP validation (`:902-936`); if
already associated, join is skipped (`force=false`), so a newly
entered wrong password is never tested yet reports success.
`connectWithWizardSettings` discards `joinWifiWithConfig`'s result
(`(void)`, `:671`) and passes `connectCmdFailed=false`: refused
static-IP/proxy/MTU becomes a long timeout — or silent success if
already on the SSID, advanced settings never verified. Empty SSID
(from bridge rows, High 1) compares equal to disconnected
`connectedSsid("")` → instant "Connected" (`:912`).

### 10. Selection by index; destructive actions on stale snapshots
Refresh re-sorts but preserves only the numeric cursor
(`:410-419,1519-1525`): an auto-refresh between highlight and
keypress moves the cursor to a different network/device — Y forgets/
unpairs it immediately, no confirmation. Manage dialog snapshots
netId/SSID/security/connected at open, never revalidates at
activation (`:1036-1048,1076-1129`): netId reuse or state change
while open acts on the wrong target, message uses stale
`wasConnected`. No Disconnect action despite `WMA_DISCONNECT`
existing. BT toggle state is recovered by comparing the localized
display string (`:1994`, render `:2303`) instead of a state field —
locale change mid-screen makes "Off" never match, toggle only turns
on until next refresh. Preserved non-bonded BT discoveries never
expire (`:1481-1500,1540-1555`): days-old "Available" devices
resurrect as pairable after radio off/on.

### 11. Forget/toggle/connect report success unconditionally
Platform forget/toggle return `void`, firmware discards output; UI
claims "Removed saved network" and sets `mWifiRadioOn=on` with no
readback (`:677-695,794-795,1119-1122`); turning off triggers no
refresh (`:694`), so a failed/stale toggle leaves list and cache
wrong and re-selecting repeats the same direction.
`connectBtDevice` discards its result entirely (`(void)mac` dead
code, `:1727-1735`) and always shows "Reconnecting…".

### 12. Scan loop ignores radio-off; status clobbering
First-boot rescan comment says "only while the radio is on"; code
never checks (`:481-526`): Wi-Fi off or no APs in range rescans for
~90 s holding `mWifiScanInProgress`, so manual rescan/reopen are
no-ops. Worker/net-poll `startWifiScanAsync` overwrites
"Connecting…" with "Scanning…" (`:522`). Status durations
(35/22/20 s) expire before worst-case outcomes (30 s helper + 10 s
grace; 25/45 s budgets, `:548-550,604-606,656-666`).

## Medium-low / low

- `runCmd` weaker than claimed (`:83-117`): `timeout` SIGTERMs only
  the direct child, no kill-after; TERM-ignoring child or grandchild
  holding the pipe blocks `fread`/`pclose` indefinitely under the
  mutex. >256 KB output silently truncated (list tail lost). `2>`
  substring check fooled by `2>` inside a quoted SSID/password;
  `timeout` prefixes only the first command of a compound string.
  Exit status discarded — failure vs empty success indistinguishable.
- Net test rows derived, not measured (`:1379-1400`): `dnsOk = inet`,
  Name Resolution never tested; VALIDATED alone counts as "Obtain IP
  Address: Succeeded" with no address. Captive-portal/DNS-blocked
  cases misreport both ways.
- Render: `visibleRows` floored at 4 even when the panel can't fit 4
  (`:2100,2278`) — rows over footer/off-screen; long SSIDs/BT names
  drawn untruncated over right-side status (remote-controlled text,
  control chars raw); scroll-top never clamped to list size except
  via selection; merges O(n²), full vector copied per frame.
- `buildSysInfoBody` uses translated strings as `snprintf` formats
  (`:1306,1328-1330`): stray `%s`/`%n` in a translation is a
  crash/format bug.
- Outcome facades: wizard outcome dropped if user left Save page
  (`:865`); re-prompt armed only if still on `MENU_WIFI` at apply
  (`:879`); `wifiAttemptPublish` stores Fresh after unlocking
  (`:842`) allowing duplicate apply across attempts; SSID logged raw
  (`:950`, log injection via newline SSID); prompt `snprintf`
  truncates long/UTF-8 SSIDs at 192 B; empty OSK password means
  Cancelled, so empty-key WEP can't be joined (`:763-768`).

## Refactors, leverage order

1. One bridge-list codec in the platform seam: escaped/length-checked
   fields, MAC/SSID/security/netId validation, size/entry caps,
   generation double-read; delete the three parsers here. Sentinel
   rows become a typed row kind, not magic bssid/address strings.
2. Worker discipline: atomic scan flags + generation/cancellation
   token per screen, join-or-generation on close/reopen, status
   publication through one mutex/atomic snapshot; selection by
   identity (SSID+security / MAC), revalidated at activation.
3. Attempt execution gated on generation under the join lock (check
   and join atomic); forget/toggle-off/close invalidate generation.
4. Bridge liveness by freshness (generation change/heartbeat) with
   ack or outcome polling for every verb; command queue instead of
   single-slot prop. Fall back when stale.
5. Move `runCmd`/`shellQuote`/`netHelperMutex` behind the firmware
   seam with a header; PSK off argv (stdin/file), never logged;
   bounded mutex acquisition or async-only radio ops from input.
6. Retire the legacy BT screen (auto-accept pairing) or route it
   through the wizard's `--ask` confirmation; one BT backend with
   op exclusion/generation (`mBtWizBusy` as a counted, ordered
   state, refresh single-flight).
7. Compiled tests for parsers/merge/attempt state machine; the
   extracted rule headers (`NanoWifiResult`, `NanoDebugGate`) show
   the pattern works — extend it to list merge and bridge codec.

## Checked and cleared

`shellQuote` escaping itself correct (firmware callers quote
SSID/PSK/IP/DNS/proxy/MTU; netIds `%d`); no SSID/PSK via bridge
property on Wi-Fi paths; bridge seq CAS monotonic; attempt publish
generation check under mutex; `forgetFailedJoin` rechecks currency
under join lock; `wasSaved`/`keepProfile` protects
previously-connected profiles; bad-key precheck; Select/Y copy entry
under lock; shell-path merge drops empty SSIDs; sort comparator
valid; no-`#radio=` bridge file falls back; debug credential gate
(0600, wiped, no plaintext, busy/empty handled); PIN/passkey caller
validation and seq-bound replies (`:1865-1869`); net-test body
mutex-guarded, atomic active flag, joined before restart;
`buildNetStatusBody` SSID under `mNetStateMutex`; `statvfs` double
math; wiz vectors mutex-guarded at swap/merge, wiz flags atomic
(ordering, not tearing, is the issue).

## Gaps

No device/host run, no code executed; bridge writer and
`gammaos-net` helper are outside this tree, so writer-side escaping/
sanitization and helper pairing behavior are taken from comments and
call sites; dedupe by report text.
