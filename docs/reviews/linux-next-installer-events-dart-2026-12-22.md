# Adversarial review: `installer/app/lib/engine/events.dart`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (680 lines). The file is
byte-identical at current linux-next `fe5b0e7a`, so every finding
stands at tip.

Deduped against the app_state review (`ResultEvent.str` cast,
unbounded run log), the common.dart review (guide-link scheme,
`PromptEvent.image` never rendered, empty `host_message`), the
fake_engine review (canned catalog/plan drift) and the flow_test
review. Cited where relevant, not re-raised.

Evidence: full read of the file, `engine-protocol.md`,
`process_engine.dart`/`app_state.dart` consumers, `events_test.dart`
(7 tests) and `protocol_samples_test.dart`; probe program run against
the base file with the local Dart SDK 3.14.3 (behaviours below marked
probe-verified). No Flutter test run, no real engine run.

## Verdict

The shape is right: a sealed event type, unknown `type`s demoted to a
debug log so a newer engine never breaks an older app, malformed
lines demoted to raw logs so a stray tool print never kills the run,
and real protocol samples contract-tested through the decoder. The
weakness is that the tolerance is uneven in exactly the wrong
places: scalar helpers coerce almost anything (`_s` stringifies maps,
`_i` truncates floats and saturates), a handful of optional fields
hard-cast and demote whole known events to raw logs, several
safety-relevant defaults fail open, and nothing bounds line length,
list size or nesting depth. The engine is bundled and trusted, so
most of this is version-skew/corruption robustness rather than an
attack surface — but version skew is the stated reason the decoder
is permissive.

## Medium-high

1. **The decoder is not total: two input shapes throw out of
   `decodeLine`, and line/list size is unbounded.**
   `decodeLine` (:633-643) catches only `FormatException` and
   `TypeError`. Probe-verified: `{"type":"progress","done":1e999}`
   (Dart's `jsonDecode` yields `Infinity`) throws
   `UnsupportedError: Infinity or NaN toInt` from `_i` (:677), and a
   value nested ~100k deep throws `StackOverflowError` from
   `jsonDecode` itself. In `process_engine.dart` the stream error
   ends the run as `engine_crashed` and kills the engine — so one
   malformed/newer progress or space line mid-flash aborts the run
   the raw-log demotion exists to protect; for one-shot
   catalog/plan/space it turns a good answer into `no_answer`.
   `1e30` silently saturates to int64 max instead of failing.
   Separately, `LineSplitter` buffers a whole line with no cap, lists
   (devices, plan items, clean items) have no length cap, and the
   unknown-event path `jsonEncode`s the entire payload again into a
   log message (:51) — a tool that prints without a newline, or a
   future event with a large body, is unbounded memory in the app,
   retained in the run log (already filed, app_state review).

2. **Hard casts on optional fields demote whole known events to raw
   logs.** `image` (:28), `hint` (:33), `host_message` (:240),
   PlanItem `detail`/`reason` (:289-291), Setting/GuideStep/Journey/
   Plan/SpaceInfo/DetectedDevice optional strings (:309, :332, :390,
   :475, :536, :619) are `as String?`. Probe-verified: a numeric
   `image`, map `hint`, numeric `host_message`/`reason`, numeric
   space `reason` or detected `device` each turn the entire
   prompt/error/catalog/plan/space/devices event into
   `LogEvent('raw', …)`. Consequences by type: an error loses its
   code/hint and the run reports a generic failure; a catalog or
   plan becomes `no_answer` and the wizard can't start; a prompt
   the user must act on (hold key, plug in) never shows. This is
   precisely the newer-engine field change the unknown-type
   demotion claims to survive. (The sibling `ResultEvent.str` cast
   is already filed in the app_state review.)

3. **Safety-relevant defaults fail open on anything that isn't
   exactly the expected JSON type.** Probe-verified:
   `Plan.available` is `!= false` (:473), so `"available":"false"`
   or `0` parses as available and `selectProfile`/`canProceed`
   accept it; `PlanItem.included`, `wipesData`, `connectFirst`
   likewise (`"false"` → true; connect-first wrongly true can wedge
   Review waiting for a detection that Unisoc timing won't produce,
   wipes-data wrongly true is the safe direction but still a lie).
   `installableOn` is `!= 'none'` (:256), so any typo/case/whitespace
   variant (`"NONE"`, `"automated "`, `"guided2"`) is installable
   while `worksOn` says it doesn't work here — deviceNext proceeds
   to Profile for a route the catalog meant to block.
   `worksOn` for Linux devices is `host != 'android'` (:263), true
   for empty/typo/future host strings and regardless of the
   install matrix. `Catalog.host` defaults to `'linux'` when
   missing (:168), so a catalog that omits host is judged against
   the Linux column on a Windows machine. `Guides.unlockRoute`
   accepts any string (:357); app_state's unlock gate treats
   unknown routes as proceed-able (`_ => true`), so a route typo
   shows the unlock step but lets Next through with no confirmation
   at all. A non-empty `journeys` map replaces the defaults
   wholesale (:489-494): a plan with only `returning` loses
   `first_time`, and garbage `modes` (`["wipe",3,null]`) survive
   parsing and are filtered by app_state down to a fallback
   `full` — a journey meant to be update-only can offer a full
   erase.

4. **Identity is never validated or bound.** Duplicate device/profile
   ids are retained (probe-verified; consumers take `firstOrNull`,
   so the second entry is dead but displayed), junk list entries
   (`3`, `null`, `"x"`) become blank-id devices instead of being
   dropped or rejected, and empty ids/names are accepted
   everywhere. `Plan.device`/`Plan.profile` are parsed but never
   checked against the request — app_state keys plans by the
   requested profile id, so an engine that answers a resolve for
   the wrong device/profile (version skew, catalog race) has its
   partitions, wipe flag and guides shown under the selected
   device. `Catalog.version` is carried but never compared with
   anything; `release`/`engine`/`buildable` from the protocol are
   dropped entirely, so a device the engine says is not buildable
   is indistinguishable in the model from a buildable one.
   `DetectedDevice` duplicates/blanks are likewise retained for the
   connect-step match.

## Medium

5. **Partition lists: empty overrides legacy, junk becomes names.**
   `_names` (:662-668) returns `[]` for an empty list, distinct
   from missing, so `partitions_full: []` alongside a legacy
   `partitions: ["super"]` makes `writtenByFull` empty and Review
   shows "—" for what a full install writes (probe-verified);
   `erases_full: []` similarly suppresses the erase list. Entries
   are coerced, not validated: `[null,3,true,{"x":1}]` parses to
   `["null","3","true",""]` (probe-verified) — the confirmation
   screen can list partitions that don't exist and omit ones that
   do, with duplicates retained. This is the one list whose whole
   purpose is binding the user's confirmation to what flash writes
   (protocol: "what the plan showed is what gets written").

6. **`CleanItem.jobName` takes the last `jobs` segment, defeating
   the keep-current-image guard.** `lastIndexOf('jobs')` (:571-574)
   means `/w/jobs/dev-heavy/out/jobs/other/file` reports job
   `other` (probe-verified); app_state's `freeableItems` keeps the
   current image only when `jobName == selectedJobName`, so an
   image path containing a nested `jobs` folder is offered for
   deletion while freeing space to build/flash. `backupDevice`
   falls back to the job folder name (`<device>-<profile>`, not a
   device), `backupTime`'s regex accepts impossible dates
   (`run-20261340-256060` → "2026-13-40 25:60:60 UTC",
   probe-verified) and unparseable engine times are shown raw.
   `listFrom` turns a non-list `items` into an empty list (UI:
   nothing to free) and junk entries into blank kind/path items;
   negative `bytes` and duplicate paths are retained and summed /
   sent to `clean --path` as-is.

7. **`SpaceInfo` drops the protocol's `hint` and never reconciles
   `ok` with the numbers.** The model has no `hint` field (:510-539)
   although the protocol sends translated advice with
   `reason`; app_state rebuilds its own text, so engine-side
   guidance (e.g. FAT32 specifics) is lost. `ok:true` with
   `need > free` parses as ok (probe-verified) and `startBuild`
   trusts `ok` alone; negative/huge byte counts saturate or pass
   through to the dialog arithmetic.

8. **Coercion dialect is one-way and lossy.** `_s` stringifies maps
   and lists in Dart syntax (`{x: 1}`, `[1, 2]` — probe-verified
   for stage/title), so a structured newer field displays as
   debug text rather than being dropped; `_i` accepts numeric
   strings but `"5.9"` → 0 while `10.9` → 10; `_l` silently empties
   any non-list (a `devices` object → zero devices, indistinguishable
   from "nothing plugged in"); `_m` silently empties any non-map.
   `Setting.value` map/list values render as Dart literals.
   `ProgressEvent.fraction` clamps, so done>total and negative done
   both look like ordinary progress. None of these is wrong alone;
   together the model cannot distinguish "engine said nothing"
   from "engine said something this app can't read", which is the
   distinction the permissive design needs.

## Low

- `StageEvent` title fallback applies only when title is null; an
  empty title/stage renders a blank stage line. `LogEvent` level is
  unvalidated; `PromptEvent.id` can be empty/duplicated with no
  dedupe. `ErrorEvent.code` coerces maps to Dart syntax, which then
  misses every localized title.
- `ResultEvent.data` is the live decoded map, mutable by any
  consumer; `ok` is strict-true (good) but command-specific fields
  have no typed accessors besides the filed `str` cast.
- `DeviceInfo.needsWindowsMessage` default is English in the model
  (already noted in common review); `linuxProfiles` entries coerce
  via `toString`, so a numeric profile id becomes `"3"` and can
  never match a catalog profile.

## Test false confidence

`events_test.dart` is 7 tests: chunk joining, multi-event split,
malformed→log, CRLF, unknown→debug, one catalog, one plan. The
protocol-samples contract test is genuinely strong for the fields
it asserts, but both suites present only well-typed engine output:
no non-string optional field, no stringly boolean, no duplicate id,
no empty-vs-missing partition list, no oversized/deep/huge-number
line, no partial journeys map. Every probe above passes the
existing suites unchanged. There is no count floor, so deleting a
sample assertion is silent (the sample-file list itself is pinned).

## Checked / cleared

- Unknown event types → debug log with payload; malformed/non-object
  lines → raw log; blank lines skipped; CRLF handled; split chunks
  rejoined by `LineSplitter`; plain operators instead of `async*`
  so cancellation doesn't wait on a held-open pipe.
- Strict-true parsing where it matters most: `ResultEvent.ok`,
  `SpaceInfo.ok`, `ProfileInfo.available`, `DeviceInfo.linux` /
  `linuxBl31Swap` all require JSON `true`.
- `ProgressEvent.fraction` null on unknown total, clamped to 0..1.
- Legacy `partitions` fallback when per-mode fields are absent
  (the empty-list case is finding 5).
- Journey defaults when `journeys` is absent/empty; guide structure
  mirrors the protocol; `CleanItem` info device/time preferred over
  path-derived labels when present.

## Suggested direction (not implemented)

Make the decoder total and the defaults fail closed: catch all
parse errors in `decodeLine` (or bound depth/line length before
`jsonDecode`), route optional strings through a `_sOrNull` helper,
require exact booleans/enum values for available/install/route/
modes with unknown → unavailable/none, validate non-empty unique
ids and bind plan device/profile to the request, treat empty
partition lists as missing, anchor `jobName` to the first `jobs`
segment under the workspace, and keep `SpaceInfo.hint`. Add
adversarial cases to `events_test.dart` for each shape above.
