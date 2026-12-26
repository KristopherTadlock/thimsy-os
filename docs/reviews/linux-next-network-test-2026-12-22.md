# Adversarial review: `nano/platform/linux/tests/network_test.cpp`

Reviewed at queue base `373eaef6` (1,482 lines, 47 tests). Byte-identical at current
linux-next `975da983` and on PR #164 (`af0ddc04`, doesn't touch it); subject
`actions/Network.cpp` also identical at all three. Review only — no fixes.

Deduped against the `Network.cpp` review (PR #160), whose "Test false confidence"
paragraph already filed: fake supplicant accepts everything (`"OK\n"` default, no
grammar/state validation, prefix `count()` conflates `SCAN`/`SCAN_RESULTS`),
`joinWifi`'s inverted return never asserted, credential test pinning the unescaped
quote wire bytes, `FakeNetwork` diverging in ≥6 behaviours with no conformance test,
bridge/agent and connect/forget/scan error paths largely untested, no test-count
floor. Production findings 1–14 there (Just Works downgrade, throwaway
`joinWithConfig`, non-atomic profiles, ever-connected latch, RPC-blind waits, …)
are cited below only where this file's shape hides them. Wiring facts shared with
the `display_test` review (platform.mk summary-line counting, registry guard,
stale-binary deps) are cited as class, not re-raised.

## Verdict

Strong, unusually exact suite: real Unix-datagram fake wpa_supplicant
(`network_test.cpp:71-150`), canned `bluetoothctl` through the injectable runner,
fake root/`/proc`/`/etc`, fake clock/sleep/resolver/ask, pairing agent played from
the sleep hook, loopback HTTP probe server. No `GTEST_SKIP`/`DISABLED_`, fake
bind/listen failures `ASSERT`ed, exact `SET_NETWORK` vectors per security type,
exact fake-sleep totals, settings sanitisation incl. newline injection, agent
seq/PIN rules, exact 320 s/60 s unanswered-pairing waits, probe request/cache.
CI-wired (`tests/run.sh cxx`, ASan+UBSan, `-Werror`, 300 s cap; CMake/ctest does
not include it). False confidence concentrates in three places: the one test
order that masks a live ever-connected bug, a fixture that cannot express a slow
or silent daemon, and fail-open fake defaults everywhere else.

## High

1. **Ever-connected seeding bug masked by test order** (material extension of
   Network.cpp #4). `forgetConnected()` (`Network.cpp:947-951`) calls
   `loadConnected(nullptr)`, which returns without setting `loaded` when no
   record file exists (`:909`). On a fresh device, a join that adds a new network
   (`:671-673`) therefore clears/writes nothing; the next `wifiNetState()` seeds
   the record from *all* currently saved networks (`:910-912`) — including the
   just-added, never-connected one `SAVE_CONFIG` already persisted. It reads
   `everConnected=true`, so a wrong-password forget is suppressed, defeating the
   review50 rule. The only test, `EverConnectedRecord` (`network_test.cpp:536-570`),
   calls `wifiNetState("Home")` first (line 552), seeding before the join —
   exactly the order that hides this. No join-first-on-fresh-root case. Most
   valuable missing test in the file; likely a live bug.
2. **Wait bounds untestable as fixtured** (extension of Network.cpp #5).
   `waitFor` (`Network.cpp:1014-1020`) and `connectSavedWifi` (`:602-607`) count
   only injected sleep, not `w.status()` time (each up to `wpaReplyMs`, default
   3000). Slow/muted STATUS makes the documented ~25 s bound ~72 s (join) /
   ~175 s (saved connect) near an 8 s watchdog. Fixture sleep is a counter and
   the fake answers instantly (`network_test.cpp:163-164`), so
   `slept==22000` (`:483`) proves only sleep accounting. No delayed/muted-STATUS
   case (muted daemon is covered only at `Ctrl` level in `actions_test.cpp`).
   Relatedly, `FakeWpaD` cannot express silence at all: empty answer becomes
   `"OK\n"` (`:133-135`), so present-but-unanswered STATUS `FAIL`/timeout/
   malformed — where production deliberately leaves level Unknown
   (`Network.cpp:500-520`) — plus the RSSI fallback (`:516`) and
   COMPLETED-empty-ssid have no test; mutating poll to report Off on no-answer
   escapes.
3. **Replies >4096 bytes truncate silently; no large-reply test.**
   `Ctrl::request`/`receive` use fixed `char buf[4096]` (`WpaCtrl.cpp:113,147`);
   a longer SCAN_RESULTS/LIST_NETWORKS datagram (routine in dense RF) truncates
   mid-line and parses as complete (`Network.cpp:544-581,462-466`). Every fake
   reply is a few lines. Tail entries vanishing from saved/scanned lists — and
   from temp-disabled/ever-connected seeding — is untested.
4. **No concurrency testing, no TSan, despite any-thread contract.**
   `Network.h:77-79` promises any-thread use; four mutexes plus the join lock
   whose purpose is join-vs-`forgetFailedJoin` atomicity
   (`Network.cpp:646-648,750-754,1303-1335`). Nothing calls concurrently
   (join∥forget, poll∥join, `wifiLink`∥destroy); sanitizers are ASan+UBSan only.
   The fixture itself has a race TSan would flag:
   `ForgetFailedJoinRemovesItsSettings` mutates plain `std::string list`
   (`network_test.cpp:1466,1479`) while the `FakeWpaD` thread reads it in the
   answer lambda (`:1467-1469`); other tests correctly use atomics/mutexes.

## Medium-high

5. **Bluetooth "enabled" gate never isolated.** In the daemons-up matrix
   (`:713-749`) the off/unset cases also remove the bus socket, so deleting the
   `persist.thimsy.bluetooth.enabled == "1"` check (`Network.cpp:380-383`)
   passes every case. Missing: enabled=`0`/unset *with* bus socket present —
   the stale-socket-after-switch-off state the gate exists for. Device-capability
   and bus gates are isolated correctly.
6. **Count/skip hole confirmed in the runner.** `platform.mk:147-159` requires a
   summary line and sums totals, but pins no per-binary count (47 here) and
   doesn't parse skipped (gtest stand-in counts them in total, `failed=0`, exit
   0). Deleting a case or adding `GTEST_SKIP` passes silently. Registration
   itself is guarded (`test_registries.py`), case count is not. (Class filed in
   display_test review; network-specific count stated here.)

## Medium

7. **Outcome branches escape** (extends filed error-path note):
   `connectSavedWifi` has no timeout case and no COMPLETED-wrong-`id` case
   (dropping the id check `Network.cpp:605` passes; `EXPECT_LE(slept,25000)`
   is the weakest timing assertion); force-join retry suppression
   (`Network.cpp:714`) never asserted; retry-then-succeeds untested;
   SET refusal on a *saved* network must not remove it (`:706`) — only the
   added case tested; ADD_NETWORK FAIL/garbage, SELECT/SAVE_CONFIG/ENABLE
   failure, empty-SSID `joinWifi` untested (`RefusedSettingsChangeNothing`
   asserts side-effect-freedom *before* its empty-SSID call, `:1174-1183`).
   `SAVE_CONFIG` failure still reports started / applies settings
   (`Network.cpp:633-636,719-722`) untested; partial SET on existing profile
   leaves live fields mutated, no rollback test. `forgetFailedJoin` REMOVE/
   SAVE_CONFIG failure branches (`:757-764`) untested here (SystemActions twin
   is tested, so the copies can diverge). Raw-key forms untested: 64-hex PSK,
   10/26-hex WEP, SAE password outside 8–63, security outside 0–4, newline in
   password through `quoted()`.
8. **Fake defaults fail open; argv recording lossy.** Unscripted wpa commands
   get `OK`, unscripted `bluetoothctl` success-empty (`:179-182`), `askReply`
   defaults Ok for any verb — extra/misspelled commands pass where only
   counts/subsets are asserted. Runner key drops `argv[0]` and space-joins the
   rest (`:174-178`), so `"scan on"` as one argument produces the identical key
   real `bluetoothctl` would reject. `timeouts[key]` overwritten per key:
   `btWizUnpair` 3 s vs `unpairBt` 4 s on `"remove <mac>"` never distinguished;
   connect/disconnect 20 s never asserted. `mkdirs` ignores errors, `slurp`
   conflates missing with empty (mostly backstopped).
9. **Join-event cause coverage partial, one racy negative.** Tested:
   NOT-FOUND ×3, NO_IP, assoc-reject+CONN_FAILED (`:496-532`). Untested:
   AUTH-REJECT immediate WrongPassword, WRONG_KEY/AUTH_FAILED temp-disabled,
   CONNECTED clearing tally, repeat-count reset, assoc-reject ×3 alone,
   unknown-reason inheritance, ATTACH-failure fallback, DETACH on stop, escaped
   quote in event SSID (`Network.cpp:986-989` truncates). `WpaJoinEvents.h`
   claims the test runs it as-is; no direct tally unit test. The "two scans:
   not yet" check (`:513-516`) is a fixed 100 ms sleep — under load a
   threshold-of-2 mutation false-passes. Similar fixed-sleep negatives at
   `:1416-1419`, `:1437-1440`.
10. **Probe cache/fallback mutations escape.** IP-change invalidation
    (`Network.cpp:1027,1042`) untested — cached "validated" surviving an
    address change passes (extension of Network.cpp #11). First address
    answering portal must not fall through to second (`:360-363`); only
    connect-refused fallthrough tested. Probe dedup while running unasserted;
    cache expiry at +6 s, not the 5 s boundary; silent-server case has only an
    upper time bound and doesn't assert request arrival, so instant-false
    passes. Default `getaddrinfo` resolver never runs (fixture always injects);
    IPv6 success untested; destruction during resolution untested.
11. **Ever-connected/settings robustness thin.** No empty-file (must not seed),
    corrupt/non-hex/CRLF/duplicate lines, unwritable dir/rename failure
    (in-memory vs disk divergence), `.tmp` leftovers, mark-via-poll/connectSaved.
    Settings: full text never compared exactly (substring `find`s admit
    extra/duplicate keys), write failure, apply ask Error/Unanswered, file
    mode 0644 never asserted.
12. **BT pairing failure semantics.** Pair failing but info bonded → success
    (pair result ignored, `Network.cpp:1251-1253`), trust/connect failure
    still true (`:1239-1242`), agent `setProp` failure fallback, stale-seq
    result, corrupt/huge `pair_cmd` seq, PIN boundaries 1/16/tab, invalid MAC
    for wiz connect/disconnect/unpair — untested. `btSetDiscoverable` bypasses
    backoff and only first-step failure tested; 3600 s boundary untested.
    Two interface methods have zero calls anywhere: `wifiConnectedSsidNow`,
    `wifiRefusesKey` (`Network.cpp:773-781`) — the latter is the menu's
    password pre-flight gate.

## Medium-low / low

Boundaries mid-band only (`barsOfRssi` −55/−66/−77/−88 edges, MTU 576/9000,
proxy port 1/65535, PIN 1/16, discoverable 1/3600, prefix `"0"/"32"`);
security precedence EAP/SAE+OWE/lowercase flags untested (Network.cpp #10
surface); BT parsing (`Bonded:` vs `Paired:`, Alias fallback, duplicate lines,
32-device cap, scan-failure-still-lists, plain-timeout no-backoff distinction);
addresses (second default route metric ignored, `nameserver\t` missed, IPv6
DNS); `probeAnswerOk` edges (204-with-body, `Content-Length: 00`, LF-only,
`2040`); seam glue compile-only — `WifiConfig.cpp`/`BtPairing.cpp` linked via
mk.d fragments but no test calls those seams, so production device-path/asker
wiring is unexercised by this binary; `FakeNetwork` not linked here (own 4
tests), divergences still unenumerated/unreconciled.

## Checked / cleared

Exact SET_NETWORK sequences per security, saved-profile reuse, already-connected
no-op, refused-key removal; wrong-password no-retry vs silent retry; settings
text matrix incl. injection degradations; BT daemon-gating (except #5), backoff
+ switch reset, whole-switch ordering incl. `error:none` and power-on retries,
agent ask/pin/auto/fallback/cancel, discoverable, inbound; probe request,
204/empty-200/portal/unresolved/silent/next-address, cache, destroy-stops;
poll/lists/addresses happy paths incl. escaped/hidden SSIDs, WEP detection,
route/DNS/sysfs-MAC; `decodeWpaText`/`hexOf` literal pins incl. NUL. Adjacent
`actions_test.cpp` covers WpaCtrl timeout/socket/parse and SystemActions forget
— not gaps. Self-oracle risk low: settings filename hex, probe host/path,
storage path, persist key are hard-coded literals.

## Refactors, leverage order

1. Fresh-root join-first ever-connected case (and fix seeding order it exposes).
2. Stateful fake supplicant: silence/delay/garbage modes, grammar/state checks,
   >4 KiB replies; exact-vector assertions as default.
3. Per-binary expected count + skipped parsing in platform.mk runner.
4. Assert `joinWifi` return; call `wifiConnectedSsidNow`/`wifiRefusesKey`.
5. TSan variant; fix fixture `list` race; one join∥forget threaded case.
6. Lossless argv recording (vector keys, per-call timeout list).
7. Direct `WpaJoinEvents` tally unit tests; synchronise event negatives.

Gaps: static review only, no code executed this pass, no device/real
wpa_supplicant/BlueZ run; mutation escapes by reading; dedupe by prior report
text.
