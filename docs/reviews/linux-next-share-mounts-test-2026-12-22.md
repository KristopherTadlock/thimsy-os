# Adversarial review: `linux/src/thimsy-session/tests/share_mounts_test.cpp` (1,237 lines, 41 tests)

Reviewed at queue base `373eaef6`. The file is byte-identical at current
linux-next `975da983` and on PR #164 (`af0ddc04`), so every finding stands
at tip. Review only, no fixes.

Dedupe: the Session.cpp, launch_test and thimsy-session e2e reviews (module
host, attempt timeouts, fake-hardware shares) are cited where they overlap,
not re-raised. Subjects: `core/ShareMounts.{cpp,h}` (829+311),
`modules/Shares.{cpp,h}` (269+104), `io/ShareIo.{cpp,h}` (693+97).

## Verdict

The pure layer is pinned unusually well: exact SMB/NFS mount-call strings,
exact WebDAV argv with the password proven absent, mountinfo escapes, errno
classes, and a fake-clock planner walked through settle/backoff/network/
sleep/rename/read-only/adopt/loss. It genuinely runs in CI sanitized
(Makefile wildcard discovery `:53`, ASan+UBSan with leak detection and
halt-on-error `:43,68-69`). False confidence concentrates in three places:
cross-slot identity is never exercised, the real `ShareIo` executes zero
lines here (and its device-only branches execute nowhere), and several wire
constants are self-oracles.

## High

1. **Duplicate share names break the planner, untested.** Nothing rejects
   two enabled slots with the same `name` (`configProblem` is per-slot,
   `ShareMounts.cpp:298-329`). `due()` (`:768-782`) emits two Mount steps
   for `/mnt/shares/NAS`; both can report mounted; disabling one queues an
   unmount whose slot attribution (`:762-764`) takes the *last* name match,
   so the step claims the still-enabled slot, which then believes itself
   mounted and never remounts. At module level the adopt-owner scan also
   takes the last match (`Shares.cpp:68-73`), and for FUSE the second
   `startClient` unmounts the first client's mount (`ShareIo.cpp:502-504`).
   Every module test runs exactly one active slot; the two planner
   multi-slot tests (`:693,853`) use distinct names. If Nano's editor
   prevents duplicates, that precondition is pinned nowhere.
2. **Real `ShareIo.cpp` runs nowhere in this suite; its device-only
   branches run nowhere at all.** It is linked in (Makefile `:55,119-122`)
   but every module test injects `FakeShareIo` (`:981-990`) and
   `makeShareIo` (`Shares.cpp:44`) never executes. Fake-hardware E2E
   recovers happy paths but substitutes exactly the privileged code:
   `prepareRoot`'s tmpfs mount/`MS_SHARED`/already-mounted path
   (`ShareIo.cpp:316-332`), kernel `::mount` (`:228`), `umount2` EINVAL/
   ENOENT-as-success (`:398-403`), FUSE mount on the real `/dev/fuse` fd
   (`:624-626`), and the security-critical client setup —
   `openDirsNoFollow` spool creation (`:80-124`), `fchown`/`fchmod 0700`
   (`:566-572`), `becomeNano` setgroups/setgid/setuid/no-new-privs
   (`:287-301`, skipped when fake at `:576`). E2E asserts only that the
   spool dir exists, not owner/mode/link-refusal. A regression running
   thimsy-sharefs as root or following a spool symlink passes everything.
3. **Client lifecycle after "probed" is untested end-to-end.** E2E covers
   start→password-fd→probed→fake-mount→go, refused-before-probed, and
   still-reaching. Never exercised anywhere: crash while Mounted → `lost`
   → remount (`ShareIo.cpp:667-672`; here the callback is faked, `:1200`),
   Detached silent exit (`:673-675`), Probing exit-0 (`:661`),
   `mountClient` failure (`:629-636`), `stopClients` SIGTERM to the group
   (`:439-447`), `cancel` kill + cancelled-probing (`:369-377`; the 90 s
   attempt timeout has no E2E), `fdReady` partial-line accumulation,
   >4096 truncation, EOF, probed-after-cancel (`:411-437`).
   `placeFds`' happy path is pinned by E2E; its failures are not.
4. **Adopt/stray identity: double-adopt unmounts a kept mount.**
   `adopt()` (`ShareMounts.cpp:661-678`): a second `adopt(1, mp)` after a
   successful first sees `s.mounted` and falls through to `stray(mp)`, so
   `due()` unmounts the kept mount while `mounted(1)` stays true and no
   remount is scheduled. `stray(mp)` then `adopt(1, mp)` likewise leaves
   the queued unmount. `:853-871` covers keep/disabled/stray/invalid once
   each; adopt while busy/problem/asleep/offline, wrong mount point, and
   adopt clearing error/failures/`nextTry` are all untested.

## Medium-high

5. **Mounted share edited into a config problem never reports Failed.**
   `update()` sets `s.problem` (`ShareMounts.cpp:637`) but the mounted
   branch returns early (`:638-645`) before the branch setting
   `Error::Failed` (`:647-652`). After sleep/wake or network down/up the
   slot is unmounted, unwanted, error still `None` — against the header's
   rule. `AMountedShareEditedIntoAProblemIsNotTriedAfterAWake` (`:837-851`)
   asserts no step and `kNever` but never `p.error(1)`, so it passes
   green. Same hole for SMB→WebDAV-without-client while mounted.
6. **`Config::signature()` has no direct test; deleting most fields
   passes.** It mixes name/kind/host/port/path/user/password/passwordOk/
   domain/readOnly/useTls/allowSelfSigned, length-prefixed
   (`ShareMounts.cpp:197-218`). Tests prove only password and host changes
   (plus name/readOnly via the remount path). Deleting `domain`, `useTls`,
   `allowSelfSigned`, `port`, `path`, `user`, `passwordOk` or `kind`
   passes all 41 — e.g. toggling TLS/insecure on a failed WebDAV slot
   keeps the backoff and old error. Deleting the length prefix also
   passes (no field-boundary collision case).
7. **Kernel-child and network variants beyond SMB success/refused.**
   E2E: SMB mount + EACCES only. Never: NFS child attempt, SMB
   protocol-error fallback to the 2.1 call (the loop at
   `ShareIo.cpp:224-241`; `tryNextCall` is pure-tested only), DNS
   resolution/gai failure (`:128-168`; E2E host is a literal IP),
   already-mounted short-circuit (`:202-205`), target mkdir failure,
   adopt/stray against a real mountinfo. Network-down is never driven
   through real IO: `ShareIo::network()` wiring (`:449-461`) has no E2E
   (no `/proc/net/route` fixture, so every share E2E runs
   `Unknown`→counts-as-up), and the fake never feeds `NetState::Unknown`
   to the module either (`Shares.cpp:208` log branch dead).

## Medium

8. **Fake always succeeds where real IO can fail.** `unmount` always true
   (`:951-954`) — the planner has already forgotten the mount, so a
   failed unmount leaves a live mount it thinks is down; no test pins
   this either way. `startMount` always returns a pid (`:943-946`), so
   the pid<0 branch (`Shares.cpp:185-189`) is dead. `fdReady` is only
   asserted empty after `host->fdReady(-1)` (`:1194-1195`);
   `SharesModule::onFdReady` never runs here. Multi-slot module behaviour
   generally (concurrent attempts, per-slot timers, `prepareRoot`
   once-per-pump, multi-cancel) is unexercised.
9. **Stale-callback guard only half-tested.** Late `done` after timeout
   is tested with `running_` empty (`:1104-1106`); the guard's real case —
   stale callback while a *new* attempt for the same slot runs (id
   mismatch, `Shares.cpp:223`) — is not. Double-`done`, sleep/stop with
   an attempt in flight, and stop's unmount (only `clientsStopped==1`
   checked, `:1211-1212`) are missing. `persistChanged` is only tested
   as one batch: Nano's key-by-key writes, key deletion, whole-slot
   removal while mounted, invalid keys (`share.5.name`, `share.1.bogus`),
   disabling the last share cancelling the net timer, and re-enable
   restarting polling are untested.
10. **Config validation/injection gaps.** NUL is rejected only in name
    and fuse password; host/path/user/domain/SMB password may contain
    `\0`, truncating at `.c_str()` boundaries — the validated config is
    not the executed one. CR-only is untested everywhere (SMB user/domain
    checks are `",\n"`, so `"a\rb"` reaches cifs data; fuse tests use
    `\r\n`/`\n`, so dropping `\r` from the checks passes). Host charset
    deletions (`\\`, `,`, tab) pass; `nas:445`, unbalanced `[fd00::5`
    are accepted into `//host/share` and the fuse URL. Fuse path is
    interpolated into the source URL unencoded (`?#% @\` untested).
    `configProblem` validates neither port nor slot (direct `Config`
    port 70000 → `port=70000` in mount data); `readConfig` port edges
    (65535, negative, `"445x"`, overflow) untested. Deleting
    `mountCalls`' problem guard (`ShareMounts.cpp:333`) passes — empty
    is only shown for FTP/WebDAV fallthrough and empty address, never a
    problem SMB/NFS config. The address is interpolated unvalidated
    into `ip=`/`addr=`.
11. **Second-call and FTP assertions are weak.** SMB call[1]: only `what`
    and a 9-char data prefix (`:310-311`) — wrong fsType/source/flags/
    domain/password in the 2.1 fallback passes. NFS flags/what and
    read-only unasserted. Guest test is substring-based; RO checked only
    for the RDONLY bit (losing NOSUID/NODEV when RO passes). FTP
    `fuseClient`: three args by index, no size, no password-absence
    check (`:386-395`) — appending `--password` to FTP args passes,
    exactly the leak the WebDAV exact-args test exists to prevent.
    WebDAV-no-TLS and FTP-TLS combos untested.
12. **Planner state-combo holes.** Non-remount edit during a *successful*
    attempt, edit-then-revert, edit-into-problem while busy, spurious/
    double `mountDone` (deleting the `!s.busy` guard passes), attempt in
    flight when network drops then succeeds, `setNetwork` idempotence,
    spurious `wake()` resetting backoff, failure-count reset after
    network return/wake (tests end at the retry, never fail again),
    `losses` across sleep/network, `lost` while unwanted/busy/duplicate,
    `nextDeadline` earliest-of-many (all multi-slot deadlines equal),
    mount-step order, invalid-slot accessors, mounted host/path/kind
    edits (adding host to `remountNeeded` passes).
13. **Self-oracles and unpinned wire constants.** `kSettleMs` is imported
    as both advance and expectation throughout; 500→60000 passes.
    Same for `kMaxValue` (91→10 passes; exactly-91 untested) and
    `kNever`. Error keys: roundtrip plus literals for signin/notfound
    only — swapping `denied`/`certificate`/`tls`/`protocol` strings
    passes; these are the Nano interop contract. Exit codes are a pure
    roundtrip — shifting the base 20→21 in both directions passes;
    Certificate/Tls omitted from the loop. Deleting `kindFromKey("http")`
    or `("ftp")` passes (the FTP module test yields `failed` for Unknown
    too); swapping `kindName` SMB/NFS passes.
14. **Parser/classifier table holes.** `classifyMountErrno`: ENETUNREACH,
    ENETDOWN, ENOTDIR, EKEYREJECTED, EPROTO, ECONNABORTED, errno 0
    deletions pass — EPROTO misclassification kills the SMB 3→2.1
    fallback via `tryNextCall`, whose NFS+SignIn case is itself
    unpinned. `moreTelling`: 4 of 36 pairs. `networkFrom`:
    `lowerlayerdown`/`notpresent` deletions pass, multiple routes,
    malformed lines, empty-vs-nullptr files, global v6 on `lo`
    untested. mountinfo: dedup deletion in both share listers passes
    (no stacked mounts in fixtures), fuse mount outside `/mnt/shares`,
    `/mnt/shares2/` sibling, `\012`/`\000` escapes untested.
15. **tempDir failure writes to host-absolute paths.** `tempDir()`
    returns `""` on mkdtemp failure (`:120-126`); `FakeServices` then
    builds `persistFile="/storage/.config/..."`, `runDir="/run/thimsy/props"`
    (`:883-884`) — as root `ConfigStore::open` can pollute/read host
    state, as non-root it returns nullptr and `store()` dereferences it
    (`:892`). No assert. (Same pattern in sibling suites.)
16. **CMake test build is unrun and appears broken.**
    `THIMSY_BUILD_TESTS` defaults OFF, the image recipe sets it OFF, CI
    never configures session CMake. The test target compiles all
    `_core_sources` including modules (`CMakeLists.txt:127`) but its
    include dirs (`:128`) omit `${THIMSY_NANO_DIR}`, which
    `modules/WriteBuffer.cpp` needs (`NanoWriteBufferCap.h`); the core
    library gets it PUBLIC (`:107`) but tests don't link the library.
    Makefile/CMake module-list drift is caught only by the image build.
17. **No count/skip floor; `GTEST_FILTER` can empty the suite.** The
    Makefile unit target requires a summary line but totals are whatever
    ran: deleting this file (wildcard) just shrinks the total. The gtest
    stand-in honors inherited `GTEST_FILTER`, uncleared by the Makefile —
    a filtered-to-zero run prints "0 tests, 0 failed" and passes.
    Skips count in the total, not as failed, so a future `GTEST_SKIP`
    here would be invisible. (Currently none.)

## Low

- `readConfig`: `insecure=1` never read through keys; boolean values
  other than `"1"`; invalid slot. `decodePassword`: invalid second pair
  clearing prior output. `slotOfKey`: `"01.name"` accepted as slot 1.
  `validName` newline/NUL rejection untested — deleting it passes.
- `configProblem` reasons asserted only `!= ""` (except thimsy-sharefs);
  wrong-reason regressions and precedence unpinned.
- Module timer/deadline exactness: only idle `kNever` asserted; boundary
  ticks, unknown timer id, wrong sleep phase/id untested. `publish`
  dedup unobservable with the real store.

## Checked / cleared

Exact SMB first-call data (comma-doubled password, domain, uid/gid/modes,
flags), guest/port/backslash normalization, NFS v3/v4 data and IPv6
tcp6; WebDAV argv exact with password absent, spool/source/flags,
`--insecure` suppressed without TLS, `fuseMountData` exact; `clientProbed`
whole-line semantics; mountinfo space/tab/backslash escapes with invalid
escapes left literal, nested mounts excluded; planner core loop (settle,
5/10/30 s ladder in situ, config-change reset, unchanged rewrite keeps
backoff, problem not retried, rename/read-only remount incl. coalesced
enabled toggle, mounted password edit waits, network down/up, sleep/wake,
failure-during-sleep uncounted, adopt-keep vs stray, two losses backing
off 5 s→10 s); `retryDelay` ladder with cap; module error-key publication,
attempt timeout, no-root, stale-error clearing, prior-session FUSE remount.
CI wiring sound on the Make path; E2E genuinely covers fake-hw child mount,
log redaction, fd-passed password, probed/go handshake, spool creation.

## Refactors, leverage order

1. Cross-slot identity: duplicate-name policy (reject in planner or pin
   Nano's precondition) + adopt/stray idempotence, with two-slot module
   tests.
2. A real-`ShareIo` test seam for the device-only branches (spool
   owner/mode/link-refusal, becomeNano, prepareRoot) and an E2E client
   crash-after-mounted; drive network Down/Up through real files.
3. Signature completeness table (one field varied at a time) and
   mounted→problem error assertion.
4. Literal wire pins: error keys, exit-code base, `kSettleMs`, kind names;
   exact second-call and FTP argv assertions.
5. Failure-capable fake (unmount/startMount failure, fdReady delivery),
   stale-callback-while-running case, key-by-key persistChanged.
6. Count/skip floor + clear `GTEST_FILTER`; fix or delete the CMake test
   path; assert `tempDir()` non-empty.

## Gaps

Static review of test + subjects + E2E/wiring tracing; no local build/run
of this binary (VM memory contention), mutation escapes by inspection, no
device run. Dedupe by prior report text.
