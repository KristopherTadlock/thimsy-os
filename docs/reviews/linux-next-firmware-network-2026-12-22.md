# Adversarial review: `nano/platform/firmware/Network.cpp` (927 lines)

Reviewed at queue base `373eaef6`. Byte-identical at current linux-next
`b7f38abd7` and on PR #164 (`af0ddc04`, doesn't touch it), so findings stand
at tip and survive #164. Review only; no fixes. (Queue path is
`nano/platform/firmware/Network.cpp`; there is no `linux/` segment.)

Dedupe: the Linux twin's review (`platform/linux/actions/Network.cpp`) and
`network_test.cpp` review already filed the screen-shaped 28-virtual seam,
dead-in-production `checkWifiJoin`, inverted `joinWifi` result, EAP-as-PSK
classification, RSSI-bars copies, SSID-only join confirmation, and
bridge-list field injection. Cited below only where the firmware file
materially extends them. Evidence: full read, interface/callers
(`NanoPlatform.h`, `NanoMenuNet.cpp`, `NanoMenuSettings.cpp`,
firmware `SystemActions.cpp`), and a host probe (ASan+UBSan) of the
extracted parsers at base. No device run.

## Architecture verdict

The firmware implementation is legitimately platform code (`cmd wifi`,
`dumpsys`, `gammaos-net`, settings), but it is not self-contained: the TU
extern-declares `runCmd`/`runCmdUnlocked`/`shellQuote`/`nanoNetBridgeCmd`/
`netHelperMutex` from `NanoMenuSettings.cpp` (`:47-51`), so the platform
layer depends on a menu TU's globals and cannot link or be tested alone —
no host test links this file, and its parsers sit in an anonymous namespace
behind Android headers. Pure policy that should be shared is copied:
`parseWifiInfo` vs `connectedSsidFromStatus` (near-identical, `:99-136`
vs `:301-318`), `rssiToBars` (also in `NanoMenuSettings.cpp:161` and Linux
`barsOfRssi`), the `IP: /` extraction three times in this file
(`:740-743,757-760,773-780`), security classification twice
(`:149-162,217-223`), and `shellQuote` duplicating `nanolaunch::shellQuote`.
Two command runners with different timeout/mutex contracts
(`runCmdShellout` vs `runCmd`) split the file by call-site history, not by
policy, and findings 2 and 4 live in that split.

## Medium-high

1. **`SSID:` search matches inside `BSSID:` — disconnected reads as
   connected to a garbage SSID (probe-verified).** Both SSID parsers search
   for `"SSID:"` (`:105-125,302-316`); when the real SSID is
   `<unknown ssid>`/`<none>` they skip it and search again from `p+1`,
   landing on the `SSID:` inside `, BSSID:` on the same line. Probe with a
   realistic disconnected status line returns the whole rest of the line
   (`aa:bb:…, MAC: …, Supplicant state: DISCONNECTED, …`) as the SSID.
   Consequences: `pollState` reports Connected with the 2-bar fallback
   (`:567-574`, RSSI −127), `wifiConnectedSsidNow` is non-empty so
   `wifiConnectedNow()` answers true while disconnected, and
   `wifiListRadio().connectedSsid` is garbage for the join-outcome check.
   The supplicant state the comment documents (`:95-96`) is never read, so
   an SSID present during `FOUR_WAY_HANDSHAKE` also reads Connected
   (probe-verified) — identity without state, extending the Linux
   SSID-equality finding to the pre-association window.

2. **`runCmdShellout` has no time cap despite its contract, and no mutex.**
   The comment promises output capped at 16 KiB "and total time at about
   4 s" (`:55-59`); the code (`:60-76`) is bare `popen`/`fgets`/`pclose`
   with no `timeout` wrapper — unlike `runCmd`, which prefixes toybox
   `timeout`. A wedged `cmd wifi status`/`dumpsys bluetooth_manager`
   blocks the poll thread forever (HUD state frozen, `stopNetPollThread`'s
   join never returns), and breaking out at 16 KiB still waits in
   `pclose` for a child that isn't writing. It also bypasses
   `netHelperMutex`, whose stated purpose is serializing framework
   shell-outs, so every 2 s poll fork races Settings' `cmd wifi` calls.
   `autoEnableWifi` (`:519-548`) inherits the same unbounded path at
   thread start.

3. **Bluetooth addresses and PIN reach a root shell unquoted and
   unvalidated.** `pairBt`/`unpairBt`/`btWizPair`/`btConfirmInbound`/
   `btWizConnect`/`btWizDisconnect`/`btWizUnpair` concatenate the address
   (and `btWizPair` the PIN) straight into the command string
   (`:826,837,879-880,898,905,911,917`); nano runs as root. Nothing
   validates the MAC: this file's own parsers accept any first field whose
   first two chars are hex (`:337-343,385-396`) — probe: address
   `AA$(reboot)xxxxxx` parses as a scan entry. In production the address
   normally comes from `gammaos-net`/framework formatting, but the wizard
   scan list is also fed from the bridge's pipe-separated
   `nano_bt_list.txt` (`name|address|…`, parsed in
   `NanoMenuSettings.cpp`), where a remote device name containing `|`
   shifts an attacker-chosen segment into the address field; selecting
   that device and pairing/connecting then executes it. Linux validates
   with `actions::validMac` at every equivalent entry point; the firmware
   seam has no equivalent. (PIN is currently only `"--ask"` from the one
   caller; the interface accepts arbitrary text.)

4. **Long operations hold `netHelperMutex`; render/input reads queue
   behind them.** `runCmd` holds the mutex for the whole command, and this
   file runs `pairBt` 80 s (`:827`), `btWizScan` 40 s (`:872`),
   `discoverBt` 30 s (`:818`), `joinWifi`/`connectSavedWifi` 30 s
   (`:635,672`), `bondedBt`/`btListState` 12 s (`:807,854`) under it —
   while `wifiRadioEnabled`/`wifiAddresses`/`wifiMacAndIp` run on the
   render thread and `unpairBt` on input handling (interface contract,
   `NanoPlatform.h`), each first waiting out the mutex. A legacy pair
   therefore stalls the render thread toward nano's 8 s watchdog, the
   exact failure `runCmdUnlocked`'s comment says the timeout design
   prevents; `btWizPair` already uses the unlocked path (`:887`), proving
   the pattern was known and not applied to the legacy twin.

5. **`btListState` reads the radio state this file itself calls stale —
   and can resurrect a radio the user turned off.** `pollState`/`btRadioOn`
   read live state from `dumpsys` because `settings get global
   bluetooth_on` "is NOT reliable" (`:581-586,846-850`), but `btListState`
   gates on exactly that setting (`:800-808`). The legacy toggle goes
   through `cmd bluetooth_manager disable` (firmware `SystemActions.cpp`),
   which does not persist `bluetooth_on`; it stays `1`, so the next list
   refresh calls `gammaos-net bt list-bonded`, which auto-enables the
   adapter (per `:852`) — Bluetooth comes back on after the user turned
   it off. Conversely a stale `0` hides the bonded list while the radio
   is on. Two sources of truth for one fact, in one file.

6. **`autoEnableWifi` fails open on airplane mode and never retries.**
   Airplane is `airplane.compare(0,1,"1")==0` on `settings get` output
   (`:519-520`): a failed/empty query reads as airplane-off. Empty
   `cmd wifi status` is then treated as Wi-Fi off (`:522-524`), so with
   saved networks present it issues `set-wifi-enabled enabled` (`:547-548`)
   even in airplane mode, defeating the review-52 guard the comment
   cites. The opposite boot race is also unhandled: it runs once at poll
   start, so if WifiService isn't up yet (`list-networks` empty) or the
   enable call fails, nothing retries and Wi-Fi stays off despite saved
   networks.

## Medium

7. **`forgetFailedJoin` reports success unconditionally.** The forget
   command's output is cast to void and the function returns `true`
   whenever `stillCurrent()` held (`:699-707`), against the interface's
   "True when it was forgotten". A timeout (3 s cap) or
   `forget-network` failure leaves the bad-key profile saved while the
   caller logs/publishes "profile removed" and stops — the review50
   no-bad-key-left-saved rule silently unmet. Same result-ignoring shape:
   `setBtRadio` fallback (`:865-866`), and bridge fire-and-forget in
   `startWifiScan`/`setBtRadio` (`:627,865`): bridge up but handler dead
   means no scan/radio change and no fallback.

8. **Success is a substring.** `connectSavedWifi`, `pairBt`, `unpairBt`,
   `btWizPair/Connect/Disconnect/Unpair` all test
   `result.find("OK") != npos` (`:636,828,839,889,906,912,918`) on merged
   stdout+stderr. Any failure output containing "OK" — an echoed device
   name, "NOT OK", a warning line — reads as success (paired/connected/
   removed shown when it didn't happen). The helper's exact output
   grammar isn't in this tree to pin against; nothing anchors the match
   to a line or token.

9. **Parser field injection/truncation (probe-verified).** Scan SSID is
   cut at the first `[` (`:277-280`): open network `Free [WPA2] wifi`
   parses as SSID `Free`, security WPA2 — password prompt for an open
   network, join to a truncated SSID. BT TSV name is taken to the first
   tab (`:344-351,390-398`): a name containing tabs shifts
   class-of-device/connected/bonded columns — probe: name `Evil` +
   tab-fields reads connected=1 in the bonded list and bonded=1 in scan
   results; a name with a newline can forge a following entry if the
   helper prints names raw (helper source not in tree, sanitisation
   unverifiable). Saved-network security is the last whitespace token
   (`:201-223`): an SSID's final word is eaten if the column is absent,
   `WPA2_WPA3_PSK` transition downgrades to WPA2, `WPA2_EAP` to
   WPA2-personal (probe; EAP class filed on Linux, same code shape here).

10. **`netGwDnsFromDumpsys` block can cross networks; last default route
    wins.** The wlan0 block ends at `}  nc{` or the next
    `NetworkAgentInfo{` (`:461-466`); if neither marker matches this
    build's dump format, parsing runs to EOF and another network's
    DNS/gateway is attributed to Wi-Fi. Within the block, every
    `0.0.0.0/0 ->` route overwrites `v4gw` (`:493-505`) regardless of
    metric, and the first `InterfaceName: wlan0` wins even if it's a
    stale/disconnected agent. `dumpsys connectivity` also runs under the
    default 3 s cap, so a slow dump truncates mid-block and parses as
    complete.

11. **Bluetooth state scraping fails closed/wrong.** Empty
    `dumpsys bluetooth_manager` (service down, shellout failure) sets
    `btLevel = Off` (`:586-590`) where the Wi-Fi half leaves Unknown on
    empty (`:558-559`); `enabled: true` anywhere in the dump reads as
    adapter-on (`:587,848`); connected count is raw occurrences of
    `Connected = true` in the whole dump (`:596-600`) — profile/history
    duplicates overcount, and `btConnected` is incremented, never reset,
    relying on the caller zeroing it each tick.

12. **`joinWifi` downgrades unknown security to open; wrong-password
    window crosses networks.** `security` outside 0–4 falls through to
    `secTok="open"` and still appends the password as an extra argument
    (`:650-662`) instead of refusing. `wifiDumpWrongPassword` searches a
    700-char window after the quoted SSID (`:424-443`): probe-verified, a
    neighbouring network's `WRONG_PASSWORD` inside the window attributes
    to this SSID (and an SSID containing `"` never matches). That path is
    dead in production (`checkWifiJoin` kept for tests), so this is
    latent, but `joinWifi`'s already-connected skip is live: SSID
    equality only (`:669-670`), so selecting the WPA2 entry while
    associated to an open same-SSID twin silently does nothing and the
    outcome check sees "connected".

## Checked / cleared

SSID/password are `shellQuote`d in `joinWifi` (`:658-662`, correct POSIX
single-quote escaping in the callee); `savedNetId` is an `int` through
`snprintf`, no injection; `wifiRefusesKey` counts characters not bytes
(`:717-723`); `forgetFailedJoin`'s check-and-forget is under the helper
mutex as review50 requires; `btWizPair` uses the unlocked runner with
pairing-scale timeouts and clears `sys.gammaos.bt_autopair` after
(`:887-888`); scan parser preserves spaces in SSIDs and filters
hidden/`<unknown ssid>` rows (`:253-295`); output is capped (16 KiB
shellout, 256 KiB `runCmd`); passwords aren't logged (`joinWifi` logs the
command's output, first 100 chars, not the key); airplane mode is at
least consulted before auto-enable; poll leaves Wi-Fi Unknown rather than
Off when status is empty.

## Refactors, leverage order

1. One SSID/status parser in shared code (word-boundary `SSID:`,
   supplicant state required for Connected), host-tested; delete the
   duplicate. Fixes #1 and the handshake half of #12.
2. One command runner with explicit timeout + mutex policy per call
   class: render/input reads try-lock with a deadline, long radio ops
   unlocked like `btWizPair`; `runCmdShellout` deleted. Fixes #2, #4.
3. `validMac` (shared with Linux) + quoted/argv arguments at every
   `gammaos-net` call; parsers reject non-MAC addresses. Fixes #3.
4. Single radio-state source (`dumpsys` live state) for `btListState`;
   never call an auto-enabling helper to render a list. Fixes #5.
5. Exact result grammar for helper replies (anchored OK line), checked
   forget/radio results, bridge commands confirmed or fallen back.
   Fixes #7, #8.
6. Extract the pure parsers (scan/saved/BT/dumpsys) behind a header with
   host tests and hostile fixtures (brackets/tabs/newlines in names,
   unknown SSID, transition/EAP security); move `rssiToBars`, IP
   extraction, security classification to the shared copies. Fixes #9
   and the testability verdict.

## Gaps

Static review + parser probe only; no device run, no `cmd wifi`/
`dumpsys` output from the actual build, `gammaos-net` helper source not
in this tree (its name sanitisation and OK grammar unverified), bridge
list writer read only via its parser in `NanoMenuSettings.cpp`. Dedupe by
prior report text.
