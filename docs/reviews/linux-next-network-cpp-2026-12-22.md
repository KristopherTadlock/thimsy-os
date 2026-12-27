# Adversarial review: `nano/platform/linux/actions/Network.cpp` (1,640 lines)

Reviewed at queue base `373eaef6`. Byte-identical at current linux-next
`6a4f8450`; PR #164 (`af0ddc04`, merge-base `373eaef6`) does not touch it.
Review only; no fixes.

Dedupe: unescaped WPA passphrase quoting (`quoted()` `:161`, already
filed in the laptop pass), bridge-list SSID/BT field injection
(NanoMenuSettings review), PIN-in-property, SSID-only identity, and the
unauthenticated `sys.thimsy.session.request` critical are known and not
re-raised except where this file materially extends them.

## Architecture verdict

The platform core (wpa_supplicant control socket, bluetoothctl, BlueZ
agent props) is legitimately Linux-only and well documented, and some
extraction already happened (`WpaCtrl`, `WpaJoinEvents`, shared
`NanoWifiResult.h`). But the TU is five subsystems in one god-object
(`LinuxNetwork:475-1336`: wpa Wi-Fi, bluetoothctl BT, btagent property
protocol, ever-connected store, 90 s event-watch thread, HTTP probe
client `:264-367`), its state ownership is split across two
`LinuxNetwork` instances plus `SystemActions`, and platform-independent
policy (IpConfig normalization, RSSI bars, security classification,
probe) lives here instead of shared code — where copies have already
diverged from firmware/host. The seam itself is screen-shaped: 28 pure
virtuals (`NanoPlatform.h:433-565`) with legacy/wizard variants of the
same operations, a dead-in-production `checkWifiJoin:725-729`, inverted
`joinWifi` result (`:614-616`), and six overlapping status reads each
opening a fresh wpa socket with no snapshot type.

## Medium-high

1. **Wizard Bluetooth pairing silently downgrades `--ask`/PIN to Just
   Works.** `btWizPair:863-877` falls back to
   `bluetoothctl --agent NoInputNoOutput pair` (`:1239-1242`) when the
   pairing agent is absent or doesn't ack in 3 s — removing
   numeric-comparison/PIN confirmation entirely. A nearby attacker
   spoofing the selected device's name/MAC can complete a Just Works
   bond; `finishPair()` then trusts and connects it (potentially a
   bonded HID). Only a log line records that questions/PIN were dropped;
   the user is not warned. Trigger: agent absent/wedged or
   `sys.thimsy.btagent.ready` stale.

2. **`joinWithConfig()` runs on a throwaway second `LinuxNetwork`,
   defeating the state guarantees.** `:1572-1582` constructs a fresh
   instance per wizard join while plain joins, `forgetFailedJoin()`,
   `wifiNetState()` and `pollState()` use the platform instance.
   Consequences: `joinMu_` (`:648,753`) doesn't exclude a wizard join
   from a concurrent plain join/forget (duplicate `ADD_NETWORK`
   profiles, first-match updates, stale duplicate left eligible by
   `ENABLE_NETWORK all`); the wizard join's event watch dies with the
   throwaway, so wifipw-7 cause classification is dead on exactly the
   wizard path, and the singleton can instead report a stale tally from
   an earlier plain join to the same SSID (immediate WrongPassword for a
   corrected, slow key); per-instance `connected_` caches whole-file
   rewrite the same `connected.tmp` concurrently — updates lost or an
   erased SSID resurrected, which later authorizes forgetting a
   previously-working network.

## Medium

3. **Wi-Fi profile/settings updates are non-atomic; stale security
   fields survive.** Existing profiles are mutated field-by-field with
   no rollback (only newly added ones are removed on `SET_NETWORK`
   failure, `:703-708`); `key_mgmt` is set before the key, so a refused
   key can leave an enabled profile runtime-downgraded (e.g.
   `key_mgmt=NONE` after failed WEP re-join), persisted by a later
   `SAVE_CONFIG`. Previous-mode fields are never cleared: OWE→open
   leaves `ieee80211w=2`; WPA3→WPA2 leaves `ieee80211w=1` + SAE
   password; WEP→open leaves `auth_alg` + WEP key; WPA→open retains the
   old PSK. Wizard settings likewise: `writeSettings()` overwrites
   `<hex-ssid>.conf` before joining and keeps it if `join()` fails, so
   root `wpa-action` applies the new static IP/DNS/proxy at the next
   connection despite the failed join; `apply()` failure is log-only
   while `joinWithSettings()` returns true.

4. **"Ever connected" seeding is a one-way latch that misclassifies
   fresh/failed joins.** `:894-951`: on a fresh install with no
   `connected` record, `forgetConnected()` for a newly added profile
   no-ops (`loadConnected(nullptr)` refuses to seed), then
   `wifiNetState()` seeds *all* saved networks — including the
   just-added wrong-password one — as ever-connected, so the bad-key
   profile is kept instead of forgotten. Opposite latch: `listNetworks()`
   returns `{}` for both "none saved" and request failure, so a
   transient `LIST_NETWORKS` timeout during seeding writes an empty
   record and permanently marks previously connected networks
   never-connected.

5. **Join/connect waits ignore RPC time; wedged daemons stall for
   minutes.** `waitFor:1014-1020` and `connectSavedWifi:590-612`
   advance `waited` only by the 500 ms sleep; each `STATUS` against a
   non-replying wpa_supplicant costs ~3 s (`wpaReplyMs`), so a join
   holds `joinMu_` ~154 s (not ~22 s) and saved-connect ~175 s (not
   25 s). `wifiLists:544-561` does up to two sequential 3 s
   `GET_NETWORK` per saved network with no total budget; `paired()`
   does a sequential 3 s `bluetoothctl info` per device and
   `pollState()` calls it every poll.

6. **Forget transaction duplicated in `SystemActions`, outside
   `joinMu_`.** `forgetFailedJoin:751-771` and
   `SystemActions.cpp:264-298` both implement LIST → REMOVE →
   SAVE_CONFIG → remove settings (helpers extracted, transaction
   wasn't). The user-facing forget has no coordination against an
   in-progress join: a forget during a join can be undone by the join's
   `SAVE_CONFIG` (`:720`) or strand it on a removed id.

7. **No Bluetooth operation serialization; pair sequence is
   read-modify-write.** `bt():1138-1152` locks only the back-off
   timestamp; `pollState`→`paired()` runs concurrently with
   inquiry/pair/remove (firmware serializes behind `netHelperMutex`;
   Linux dropped it). `agentPair:1258-1267` derives the pair-command
   seq from `sys.thimsy.bt.pair_cmd` with no lock: concurrent legacy
   `pairBt` + wizard `btWizPair` can collide on seq and match each
   other's result tag; the timeout path writes unsequenced
   `pair_reply=cancel`, which can cancel a different pairing.
   `btConfirmInbound:1626-1637` doesn't bind the reply to `variant`.

8. **IpConfig policy triplicated, host already divergent.** Which
   fields take effect is re-derived in Linux `settingsText:1515-1570`,
   firmware `WifiConfig.cpp`, and host `WifiConfig.cpp` — host already
   differs (dns recorded with no dns1 requirement, raw unvalidated
   values). The sscanf-semantics IPv4 parser (`:1348-1401`) mimics the
   wizard's `isIpv4`: input-validation policy in a platform TU.
   Normalize once in shared code; platforms only render.

## Medium-low / low

9. `SELECT_NETWORK`/`ENABLE_NETWORK all`/`SAVE_CONFIG` failures ignored
   (`:590-612,710-722`): join waits on SSID equality, not selected id,
   so a stale same-SSID association can "confirm" an untested new key;
   `ENABLE_NETWORK all` resurrects profiles disabled before selection
   and `SAVE_CONFIG` persists it; `SAVE_CONFIG` failure still returns
   true (profile vanishes/resurrects on reboot).

10. Security classification fails open: `securityOfFlags:1467-1476`
    maps `[WPA2-EAP-…]` to WPA2-personal (enterprise password entered
    as PSK; evil-twin handshake capture); saved `key_mgmt=WPA-EAP`
    likewise, and re-join overwrites it as `WPA-PSK`. Transient
    `GET_NETWORK key_mgmt` failure classifies a saved network open
    (`:555-559`); joining from that row can overwrite WPA with
    `key_mgmt=NONE`. Precedence also diverges from firmware
    (OWE before vs after WPA/WEP), and RSSI→bars exists verbatim four
    times (`:1487-1493`, firmware, fake, NanoMenuSettings).

11. Probe validation keyed by IP only (`:813-820,1024-1043`): stale
    `ok` returned during re-probe; roaming to a captive network with
    the same RFC1918 address reports validated. DNS resolution precedes
    the deadline and isn't stoppable (destructor join waits on the
    resolver); first blackholed address can consume the whole deadline.

12. `btFailed:215-219` substring-matches attacker-controlled device
    names: a bonded device named `Failed`/`Invalid`/`not available`
    reports unpair failure though removal succeeded, and retry fails
    because it's gone.

13. Settings/connected writes follow fixed-name symlinks, mode 0644 in
    0755 dirs (`:915-929,1046-1067`, no `O_EXCL`/`O_NOFOLLOW`,
    `makeDirs` follows symlinked components): planted `connected.tmp`
    symlink is followed on first `pollState` mark. Extension of the
    filed same-uid atomic-write class, not standalone escalation.

14. Free-function seam entries (`btSetDiscoverable:1607-1624`,
    `btConfirmInbound:1626-1637`) take default `Options`, bypassing the
    instance's back-off/paths — latent while only `ask` is non-default,
    but two sources of truth. Generic helpers (`lines/trim/readFile/
    makeDirs/writeAll/monotonicMs`) re-rolled across `platform/linux/`;
    `decodeWpaText/hexOf` pure forwards re-exported for tests.

## Test false confidence

`network_test.cpp` (47 tests) is real, CI-wired (`tests/run.sh cxx`),
no silent skips, ASan/UBSan — but: the fake wpa_supplicant accepts
everything (`"OK\n"` default, no grammar/state validation, prefix
`count()` conflates `SCAN`/`SCAN_RESULTS`), so malformed/out-of-order
joins pass unless exact vectors were pinned (only two tests do);
`joinWifi`'s inverted return is never asserted at any call site, so
flipping it stays green; the credential test pins the known unescaped
quote wire bytes (`SET_NETWORK 3 psk "pass "word""`), certifying a
command real wpa_supplicant would reject; `FakeNetwork` diverges from
Linux in at least six behaviours with no conformance test; bridge/agent
error paths (ask Error/Unanswered, setProp failure, stale seq) and
connect/forget/scan error branches are largely untested; no test-count
floor, so deleting cases stays green.

## Checked / cleared

SSID/`id_str` hex-encoded before `SET_NETWORK`; no shell execution
(argv `bluetoothctl`, strict MAC/PIN validation, session validates the
`wifi:apply` verb); passwords/PINs not logged (first-word-only wpa
errors, redacted no-reply); `settingsText` canonicalizes IPv4/prefix/
MTU/port, no newline injection; scan SSID escaping decoded after tab
split, hidden SSIDs filtered; inputs capped by callees (wpa replies,
runner output, 1 MiB `readFile`, 8 KiB probe head, 32 BT results);
watch/probe workers stopped and joined in destructors, no UAF found;
`WpaCtrl`/`WpaJoinEvents`/`NanoWifiResult.h` extraction and shared
`join()` shape are right; `daemonsUp` + 30 s back-off avoids poll spam;
first-socket selection documented (p2p sorted last).

## Refactors, leverage order

1. Single state owner: WifiConfig/BtPairing seams route through the
   platform `Network` instance (kills #2, #14; restores review50 lock
   and wifipw-7 watch on the wizard path).
2. One wpa join/forget transaction shared with `SystemActions` under
   one lock, with rollback/clearing of stale security fields (#3, #6,
   #9); BT operation mutex + atomic pair seq (#7); never silently
   downgrade pairing assurance — fail the wizard pair instead (#1).
3. Split TU into Wifi/Bt/Probe/ConnectedStore; move probe, IpConfig
   normalization, bars/security classifiers to shared pure headers;
   host fake consumes the same normalization (#8, #10).
4. Slim the interface: `WifiStatus` snapshot, drop `checkWifiJoin`,
   default `wifiRefusesKey`, unify legacy/wizard BT verbs,
   non-inverted join result; stateful fake supplicant + count floor in
   tests.

## Gaps

Static review only; no device/host run, no code executed, no crafted
wpa/Bluetooth PoC. Dedupe by prior report text. Agent-side behaviour
(thimsy-btagent seq/cancel handling) and wpa-action consumption of the
settings file read only as callees, not audited.
