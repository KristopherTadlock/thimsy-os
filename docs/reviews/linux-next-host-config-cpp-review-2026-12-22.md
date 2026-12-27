# Adversarial review: `nano/platform/host/HostConfig.cpp`

Date: 2026-12-27 · Review #495 · Review only, no fixes
Reviewed at queue base `373eaef6` (360 lines, blob `24e49532…`).
Changed at linux-next tip `0d1b6b608` (blob `cbb25a77…`,
re-verified 2026-12-27): `emulators.auto_add_image_default`
renamed to `choices_ready`, and a top-level `overlay_layer`
boolean added. Neither touches any finding below, so all stand
at tip. Queue pick: entries above it are patches, docs and data
(the later phase), so this was the next code/build entry.

Evidence: full read of the file and `HostConfig.h`; the fake
headers it fills (`FakeNetwork.h`, `FakeVolumes.h`,
`FakeEvdev.h`, `FakeSettings.h`, `FakeEmulators.h`,
`ShellGateHost.h`, `HostControl.h`); consumers
`HostPlatform.cpp` (sole production caller, `createPlatform`),
`FakeVolumes.cpp`/`FakeNetwork.cpp`/`ShellGateHost.cpp`/
`FakeEvdev.cpp` exact-match and first-match semantics,
`libthimsy` `json.h` (strict parser: duplicate keys and depth
>256 rejected), `nano/build/sources.txt` (`[host]` section —
test-only, correctly out of `[core]`), the Python mirror in
`tests/e2e/nano_scenario.py`, and the parse tests
(`host_platform_test.cpp` Defaults/Caps/Full/Errors,
`fake_boot_test.cpp`, `fake_emulators_test.cpp`,
`fake_network_test.cpp`, `fake_volumes_test.cpp`).
Probe-verified on the VM by compiling the exact-base
`HostConfig.cpp` + `json.cpp` (hash-checked extract; the two
borrowed helpers `capFromName`/`validSettingSpec` stubbed with
their own logic) and feeding it the configs quoted below.

Deduped against PR #160: the FakeNetwork review (#6) filed
duplicate SSIDs/addresses/saved-ids and scripted impossible
network states and explicitly deferred the validation to this
file ("the validation itself belongs to `HostConfig.cpp`, still
in the queue") — finding 3 collects that debt rather than
re-raising it as new. The DrmHost review already filed the
16384×16384 display allocation this file permits; the
HostControl review noted the refresh bound. The
test-nano-headless review filed the Python side not pinning
these defaults. What follows is otherwise new.

## Verdict

The strictest parser in the host harness, with a hole exactly
where its own header promises strength. Unknown members, wrong
types and out-of-range integers all fail loudly with the member
named, and the parse is atomic. But everything that is a
*string with a meaning* — volume kind/state, shell match,
connected SSID, addresses — is accepted verbatim, so the typo
the header says must fail loudly instead scripts a quietly
wrong world, and one empty string turns the shell gate into a
match-all that defeats the runner's unexpected-command failure.
Around that: no uniqueness or cross-field checks anywhere, a
merge-over-defaults contract whose reset semantics differ per
section, and a schema maintained by hand in four places that
has already drifted behind the struct it fills.

## Medium

1. **An empty shell `match` is a match-all rule.** Presence is
   required (`:279`) but emptiness is not rejected, and
   `ShellGateHost.cpp`'s prefix test is
   `strncmp(command, r.match.c_str(), r.match.size()) == 0` —
   size 0 matches every command, first-match wins. Probe:
   `{"shell":{"rules":[{"match":"","status":0}]}}` parses.
   That silently disables the harness's main safety net
   (`ShellGateHost.h`: "the runner fails a scenario on a
   command no rule names") and shadows every later rule; the
   Python mirror has the same hole (`isinstance(r.get("match"),
   str)` accepts `""`). Every other required string in the
   file is checked non-empty (device `path`, wifi `ssid`, BT
   `address`, volume `id`, emulator `system`, core/app names);
   this is the one that was missed, and it is the one where
   empty is maximally permissive rather than merely useless.
   Reject empty `match` (and arguably a rule shadowed by an
   earlier prefix rule).

2. **Enum-like strings are unvalidated, so typos script a
   wrong world instead of failing.** The header's contract is
   "an unknown member is an error, so a typo in the runner
   fails loudly", but member *values* that consumers compare
   exactly get no such check. Probe-verified, all parse:
   `{"volumes":[{"id":"A","kind":"SD","state":"mountd"}]}`
   (`FakeVolumes.cpp` tests `kind == "sd"`,
   `state == "mounted"`/`"checking"` — this drive is simply
   never in, and never the slot drive, with no error);
   `{"network":{"ip":"999.1.2","mac":"zz","gateway":"x",
   "dns":"y"}}`; settings keys with a second colon
   (`"global:a:b"` in both `unsupported` and `values` — the
   store split takes the first colon, so the key is `a:b` and
   matches nothing Nano asks for); an emulator default with
   both `core` and `intent` (intent is only meaningful with a
   package; the core/package exclusivity at `:201` is checked,
   this is not). Volume `kind`/`state` have closed vocabularies
   already written in `FakeVolumes.h` (sd/usb/virtio/other and
   the volumes.json states); validating against them, and the
   address formats, is the same one-line-per-field discipline
   the integer ranges already get.

3. **No uniqueness or cross-field checks — the deferred
   FakeNetwork debt, and it is tree-wide here.** Probe-verified,
   all parse: duplicate volume `id`s; duplicate device `path`s
   (`FakeEvdev.cpp` resolves by path, first match, so the
   second device is dead config); duplicate wifi SSIDs and
   `saved_id`s, duplicate BT addresses, `connected` naming no
   listed network, a BT device `connected` but not `bonded`
   (the FakeNetwork review's list); duplicate emulator
   `system` defaults; duplicate evdev `keys` and duplicate
   `abs` codes; an abs axis with `min > max`, `value` outside
   `[min,max]`, and negative `fuzz`/`flat`/`resolution`
   (`{"code":0,"value":99,"min":10,"max":-10,"fuzz":-5,…}`).
   Each resolves first-match or not at all downstream, so a
   scenario author who duplicates an entry while editing gets
   a silently different world than the file describes — in a
   harness whose whole value is that the scripted world is the
   world. The checks are mechanical (a seen-set per list, axis
   ordering) and belong here, at the one choke point, rather
   than in each fake.

## Low

4. **Merge-over-`*out` semantics differ per section, and
   success leaves a stale `err`.** The header says "parses
   `text` over the defaults in `*out`", but what an empty
   section resets is inconsistent. Probe: after a full parse,
   re-parsing `{"network":{},"caps":{},"shell":{},
   "settings":{}}` clears `caps` (wholesale `clear()` at
   `:317`) but keeps networks, shell rules and settings values
   (field-wise merge; arrays only clear when present).
   `devices`/`volumes`/`record_props` replace, `display`
   merges field-wise, `settings.unsupported` and `.values`
   reset independently of each other. The sole production
   caller parses once over a default, so this bites only
   tests — which do re-parse (`fake_boot_test.cpp`,
   CapsAsLinuxAnswersThem) and currently depend on whichever
   behaviour their section happens to have. Document or unify
   (replace-per-section is the least surprising). Separately,
   a successful parse does not clear `*err` (probe: a previous
   failure's message survives a later success), so
   `ASSERT_TRUE(...) << err` prints a stale error.

5. **The schema is hand-maintained in four places and has
   drifted behind the struct.** Adding one member means
   editing the known-list and the read in this file, the
   `HostConfig.h` example, the Python mirror's field sets in
   `nano_scenario.py`, and the scenarios README — the tip
   delta (`overlay_layer`, the `choices_ready` rename) touched
   all of them, and the rename makes any out-of-tree scenario
   config using the old key fail as unknown (loud, at least;
   there is no version field to migrate on). Drift already
   present: `FakeEmulatorsConfig` has `coreOptions`,
   `padActionApps`, `applications` and `platformSystems`
   fields that no config key can set — scenarios cannot script
   them at all, only C++ tests setting the struct directly
   (`fake_emulators_test.cpp:121-132`), so those seam answers
   are untestable end-to-end. Either parse them or note in
   `FakeEmulators.h` that they are deliberately unscriptable.
   A table-driven reader (name → field) would collapse the
   known-list/read duplication inside this file, which is
   where a forgotten known-list entry turns a valid key into
   an "unknown member" error.

6. **Empty and NUL-bearing path strings pass through to
   downstream failures with worse messages.** Probe:
   `{"persist_file":"","run_dir":""}` parses, then fails in
   the property-store init with that subsystem's error rather
   than a config error naming the member; `events:""` and
   `control:""` mean "off" but only `log_file:""` is
   documented as such in the header. Embedded NULs survive the
   JSON parser (`"events":"/run/e\u0000vil"` parses) and
   truncate at the first C API that takes `.c_str()`, so the
   file opened is not the file named. Reject empty
   `persist_file`/`run_dir`, document the empty-means-off set,
   and reject NUL in path/identity strings (device path, SSID,
   BT address, volume id) at the same choke point as finding 3.

7. **Test coverage pins types, not semantics.** The Errors
   list (25 cases) covers unknown members, wrong types and
   integer ranges well, and Full covers most sections — but
   there is no semantic-error case at all (findings 1–3, 6
   would each be one line there), no merge-semantics test
   beyond caps/quick-resume re-parse, and Full omits
   `volumes`/`network`/`emulators` (covered in their fakes'
   tests, so the gap is only that no single test parses a
   complete config). The semantic cases are the ones that
   would have caught finding 1.

## What holds up

- Strictness where it exists is real: unknown members rejected
  at every nesting level, every integer range-checked against
  the kernel/seam vocabulary (evdev keys ≤0x2ff, rel ≤0x0f,
  props ≤0x1f, abs code ≤0x3f, bus/vendor/product/version
  ≤0xffff, rssi −127..0, security 0..4, saved_id −1..65535,
  cod ≤0xffffff, display bounds and quarter-turn rotation),
  required fields enforced, core-xor-package enforced.
- Atomicity: parse into a copy, commit on success only
  (probe: a failed parse leaves `*out` untouched), and error
  messages name the full member path
  (`host config.devices[2].abs[0].code`).
- Delegation is right where it happens: capability names via
  `capFromName` (so `Count` is rejected), setting specs via
  `validSettingSpec`, JSON syntax via the strict libthimsy
  parser (duplicate keys rejected before this file sees them).
- Placement: `[host]` in sources.txt, one production caller,
  no platform seam polluted — the config is exactly the
  harness's, and the header example matches the parser at
  both base and tip.

## Suggested order

1. Finding 1: reject empty shell `match` in C++ and the
   Python mirror; add the Errors-list case.
2. Finding 2: validate volume kind/state against the
   `FakeVolumes.h` vocabularies; address formats; settings
   key shape; intent-with-core.
3. Finding 3: seen-set uniqueness per list plus abs-axis
   ordering, closing the FakeNetwork deferral.
4. Findings 4–7 as hardening: unify/document merge semantics,
   clear `err` on success, parse or explicitly unscript the
   four emulator fields, path-string hygiene, semantic tests.
