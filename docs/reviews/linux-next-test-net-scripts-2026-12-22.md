# Adversarial review: `linux/tests/test_net_scripts.py`

Queue base `373eaef6` (537 lines, 34 tests). The test and
all three subjects (`D30net`, `wpa-action`,
`udhcpc.script`) are byte-identical at current
`linux-next` tip `3f3bc53d`, so every finding stands at
tip. Review only; no fixes.

Evidence: full read of the suite, the three scripts,
`lib.sh`'s tool/persist seams, and the `World` harness
in `test_rcs.py`. Ran the suite from a base extract:
**34/34 passed**. A combined run of **18 disjoint
subject mutations also passed 34/34** (below), and
eight probe shapes were run against the unmodified
scripts through the same fake root. Deduped against
the `test_rcs.py` review: BusyBox-ash-never-tested,
fake mount/flock/chown semantics, daemon fakes exiting
immediately, `[ -O ]` ownership untestable in one uid,
tab-separated call-log blind spots, and boot-log
substring coupling are filed there and not re-raised
except where this suite's own shapes add to them.

Verdict: the centre is strong and exact — airplane-at-
boot property writes in order for all three radio
shapes, the wifi/ list seeding, GROUP rewrite,
hard-link and symlink non-adoption, static vs
automatic application with exact `ip` argv,
resolv.conf, proxy-written-only-on-change, APPLY
no-op/change/CONNECTED-always, and a real lingering
udhcpc waited for or killed. The weaknesses are
identity and failure: which daemon, which pidfile,
which interface, and what happens when any step
fails are mostly unpresented, and each input file is
presented in exactly one well-formed dialect.

## Medium-high

1. **Daemon identity is asserted in pieces that never
   meet.** Start and stop are tested against different
   hand-copied names: `test_wifi_on_...` counts
   wpa_supplicant calls but asserts none of its argv
   (`-B`, `-i`, `-P`), asserts wpa_cli's `-B/-i/-a/-P`
   but not its `-p` socket dir, and the plain-DHCP
   fallback asserts only udhcpc's `-s`; the stop test
   hand-writes `run/{wpa_cli,udhcpc,wpa_supplicant}.pid`
   and asserts the files are gone. Mutation-verified
   green together: wpa_supplicant `-P` and wpa_cli
   `-p` pointed elsewhere, plain DHCP started on
   `eth9` with a different pidfile and without
   `-f -S -T 1 -A 2 -O mtu`, and wpa-action's udhcpc
   likewise stripped of `-f -S -T 1 -A 2` with its
   `-p` moved — so the retry/foreground contract in
   D30net's header and the pidfile the next start/stop
   relies on can both break silently. Stop's kill
   itself is never presented against a running
   wpa_cli/wpa_supplicant (pid `999999`, already dead),
   and `stop_pidfile` has no comm check of the kind
   both `stop_udhcpc` copies have: probe-verified, a
   pidfile naming an unrelated `sleep` gets it TERM'd
   by `D30net stop` — pid reuse after a crash kills
   whatever inherited the number. D30net's own
   `stop_udhcpc` wait-then-kill is likewise never
   presented (only wpa-action's duplicate is, with
   real processes): deleting D30net's wait loop stays
   green, which is exactly the pidfile-removal race
   its header describes. wpa_supplicant failing to
   start (exit 1, nothing else started — probe-
   verified) has no test at all.

2. **Whole D30net start side effects are unasserted.**
   `publish_wifi_cap` (the `sys.thimsy.net.wifi`
   property Wireless Debugging's row reads) and the
   loopback `ip link set lo up` are never checked —
   deleting both stays green (probe confirms both
   happen). The interface is always `wlan0`, present
   from setUp: no-wlan (log, exit 0), a second wlan,
   glob order (`wlan10` before `wlan2`), and a late
   interface inside the 5 s wait are all unpresented,
   and mutating the absent case to exit 1 stays green.
   Hostname is presented only as `(none)` and already-
   set; the `''` and `localhost` arms, a missing
   `/etc/hostname`, and hostname failure are not.
   Airplane mode's property writes are exact, but
   their failure is not presented — the fake
   `thimsy-prop set` cannot fail, so the log-and-
   continue arms and a half-applied airplane (switch
   off, memory unwritten, next boot re-applying over
   the user's later choice) are unreachable in the
   fixture. Values are only ever `0`/`1`, the
   airplane.wifi memory is only ever wholly present
   or absent (a partial memory — wifi set, bluetooth
   not — follows the switches untested), and starting
   twice is never presented.

3. **Settings-file validation is one dialect, and the
   checker it pins is looser than its header.**
   `conf()` always writes all eight keys, LF-terminated,
   in wizard order; the one hand-edited case presents
   a `;` in the address, MTU 70000, and a space in the
   proxy. Probe-verified against the unmodified
   script: `address=999.1.2.3.4`, `gateway=1.2.3`, and
   `dns1=999.999.999.999` all pass `is_ipv4` (digits
   and dots, no octet or count check) and are applied
   as a static network — `ip addr add 999.1.2.3.4/24`,
   a route via `1.2.3`, and `nameserver
   999.999.999.999` in resolv.conf — where
   CU-NET-WIFI-2 says a router/DNS that is not IPv4 is
   left out. Deleting gateway/DNS validation and
   widening the prefix range to 0–99 both stay green;
   no invalid prefix, gateway, or DNS is ever
   presented, and the MTU bounds are pinned only from
   above at 70000. Dialect edges are likewise absent
   and probe-verified live: a CRLF file is read as
   wholly automatic (`static\r` never matches), a
   final line without a trailing newline is dropped
   (`mtu=1400` last loses the MTU), an uppercase-hex
   id is automatic, and duplicate keys, subset keys,
   `key = value` spacing, and `ip=STATIC` are
   unpresented. The wizard writes the well-formed
   shape, so these are hand-edit/recovery shapes —
   exactly the ones the header claims to defend.

4. **Failure is recorded as applied, and the lock
   that serialises it is fake.** wpa-action moves
   `active.new` over `active` before applying
   anything, so probe-verified: with `ip` failing,
   the first APPLY records the static settings, and
   the second APPLY — the wizard's retry — answers
   "already applied" and does nothing; the address
   is never set until a reconnect. No test makes any
   apply step fail: `ip` addr/route/MTU, the proxy
   `thimsy-prop set`, resolv.conf's write, and
   udhcpc failing to start (backgrounded, unchecked,
   logged as applied) are all success-only. The
   one-run-at-a-time lock is the harness's log-and-
   exit-0 fake `flock` (filed in the test_rcs review
   generally); here specifically, deleting the
   `"$FLOCK" 9` line stays green, flock failure
   (`|| :`, fail-open) is unpresented, and no
   concurrent CONNECTED/APPLY pair is ever run. The
   static lock test pins only that the one
   `-s "$DHCP_SCRIPT"` line contains `9>&-` — a
   comment on that line would satisfy it.

5. **The lease environment is trusted whole.**
   udhcpc.script presents bound/renew/deconfig with
   one well-formed lease. Probe-verified: a `domain`
   containing a newline writes an attacker-chosen
   `nameserver` line into resolv.conf ahead of the
   lease's DNS, `mtu=99999` is passed to `ip link
   set` unchecked, and a bad first `router` is the
   only route tried (the bound test asserts exactly
   one route call, codifying no fallback to the
   second router). The lease comes from the network,
   so these are server-supplied shapes; BusyBox's own
   sanitising of option values is neither presented
   nor documented here. `leasefail`/`nak` (log-only)
   are deletable green, as is any unknown event;
   renew's address-replace, manual dns2-only, manual
   MTU with no lease MTU, deconfig leaving
   resolv.conf/route/MTU stale, and a missing
   `interface` are unpresented. The fixture's
   `mask=24` is hand-modelled; nothing ties it to
   what BusyBox udhcpc actually exports.

## Medium

6. **Composition is hand-fed at every seam.** Each
   stage is tested with the previous stage's output
   fabricated: D30net's fake wpa_cli never runs
   wpa-action, wpa-action's fake udhcpc never runs
   udhcpc.script (except the pidfile-shape fake in
   the old-udhcpc tests), and the lease is a dict.
   The connected flow — association, action, DHCP,
   script, resolv.conf — is never run end to end, so
   a renamed env var (`WPA_ID_STR`), a wrong script
   path in one stage, or an `active` key the script
   doesn't read stays green as long as each fixture
   keeps its own spelling. `active`'s format is
   asserted by substring (`ip=`, `dns1=`) in
   wpa-action tests and hand-written in the
   udhcpc.script test; the two spellings are never
   tied together.

7. **Negative and timing assertions are soft.**
   "No udhcpc" is `sleep(0.3)` then assert-empty in
   two tests; `wait_for` polls up to 10 s and the
   caller asserts the count it got, so a duplicate
   start arriving after the assert is invisible, and
   on a loaded host 0.3 s may not cover a background
   start that should not happen. The old-udhcpc
   tests are the honourable exception (real process,
   exit status, pidfile identity). Class-level
   `@needs_sh` skips 32 of 34 tests when no shell is
   found, with no count floor anywhere — a CI image
   losing its shell reports this suite green on the
   two static tests alone. Those static tests are
   themselves presence-only: appending
   `BR2_PACKAGE_WPA_SUPPLICANT_CLI=n` after the `=y`
   line stays green (probe-verified by mutation),
   and nothing checks the fragment is the one the
   defconfig merge picks up (that wiring is
   defconfig.py's surface, unreferenced here).

8. **Smaller unpresented shapes.** DISCONNECTED
   clearing `active`/proxy (mutation green — only
   `ip`/udhcpc absence is asserted), an unknown
   wpa-action event (subject exits 0 silently;
   mutation to exit 2 green), the proxy being
   *cleared* when moving to a proxy-less network
   (subject does it, probe-verified; deleting the
   clear stays green because the automatic test
   starts from an already-empty proxy), APPLY for a
   different interface than `active` names, a
   `wifi/` or `net/` name that is a regular file
   rather than a link, a seeded conf with
   `GROUP=<other>`, duplicate ctrl_interface lines,
   or a stale `wpa_supplicant.conf.tmp`, the default-
   MTU file already present with a stale value or
   garbage, and `save_default_mtu` when sysfs has no
   MTU. `test_usage` presents only an empty iface;
   an iface with spaces or a leading dash passes the
   subject's check unpresented.

## Cleared

Airplane-at-boot in all three radio shapes with exact
ordered property writes and the after-boot/already-
applied follow-the-switch cases; wifi list seeding
(mode 0600, folder 0700), GROUP=0 rewrite preserving
the rest byte-for-byte, old-name hard-link and symlink
non-adoption, link-for-folder refusal for both D30net
and wpa-action including stop not writing through it;
static application (MTU, flush, add, route, both DNS,
proxy set, no udhcpc) and automatic (old pidfile
handled, own MTU restored, proxy not rewritten when
unchanged, manual DNS reaching `active`); APPLY
no-op/change and CONNECTED-always-applies; a bad id
and a static-without-address falling back to
automatic; the real old-udhcpc wait and kill with
pidfile identity preserved; bound/manual-DNS/deconfig
centres; hostname only while the kernel has none.

## Gaps

Base-extract run under dash, not BusyBox ash, not
through `linux/tests/run.sh`/CI, and no device,
wpa_supplicant, wpa_cli, or BusyBox udhcpc run — the
lease-env and pid-reuse probes are against the
scripts' own handling, with BusyBox's option
sanitising and comm naming taken as documented, not
observed. Mutation evidence is one combined run of
18 disjoint mutations, not each isolated. Whether
Nano's wizard can write any of the conf dialect
shapes in finding 3 was assessed from CU-NET-WIFI-2,
not from the wizard code.
