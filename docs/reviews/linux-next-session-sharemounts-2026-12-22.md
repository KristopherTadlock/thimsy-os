# Adversarial review: `linux/src/thimsy-session/src/core/ShareMounts.cpp` (829 lines)

Reviewed at queue base `373eaef6`. At linux-next tip `b7f38abd` the file is
+4/−4 (SMB/FUSE group becomes the library gid, `--gid` added to the client
args); every finding below stands at tip. PR #164 does not touch it. Review
only, no fixes.

Dedupe: the share_mounts_test review already raised duplicate share names
breaking the planner, double-adopt unmounting a kept mount, a mounted share
edited into a config problem never reporting Failed, NUL/CR validation gaps,
unvalidated address interpolation into mount data, and signature test
completeness. Cited where they interact, not re-raised. Consumers read:
`modules/Shares.cpp`, `io/ShareIo.cpp`, Nano's `NanoShareConfig.cpp`,
thimsy-sharefs `Options.cpp`.

Evidence: full read of the file and header plus consumers; standalone
ASan+UBSan probe build of the base closure (stub `parseMountInfo`) verifying
the planner/config/network behaviours marked probe-verified. No device run;
kernel-client option semantics are from the code and docs, not a unit.

## Verdict

The pure-core split is right and the planner's core loop (settle, backoff,
config-change, sleep/network, busy-attempt reconciliation) is careful. The
weakness is the planner's model of reality at its edges: unmounts are
fire-and-forget with no outcome fed back, adopted mounts are identified by
mount-point string alone, and "network up" means "some route exists". Two
config fields are silently not what they seem (NFS port, guest password),
and the signature is kind-blind, so irrelevant edits reset backoff.

## Medium-high

1. **Unmount outcome never reaches the planner; a failed unmount is
   adopted back as the new config.** `unmountSlot` (`:607-614`) queues the
   mount point and immediately forgets the mount; `due()` (`:758-767`)
   clears the queue before the module executes it, and there is no
   `unmountDone` in the API. The module only logs a failure
   (`Shares.cpp:165-169`). Probe-verified sequence: disable a mounted
   share, the unmount step is emitted once and the planner reports
   unmounted; re-enable and `due()` emits a Mount over the still-live
   mount — and the attempt child short-circuits on `mountInfoHas`
   (`ShareIo.cpp:202-205`), reporting success without mounting. The slot
   then believes the new config (server, credentials, read-only) is up
   while the old mount serves. A rename with a failed unmount leaves the
   old mount at the old name indefinitely: nothing rescans
   `/mnt/shares` after start. (The test review noted the fake unmount
   always succeeding; the missing feedback channel is the subject-side
   half.) Lazy detach rarely fails, but EPERM/EBUSY-shaped failures and
   fake-hardware umount failures take exactly this path, silently.
2. **Adopted-mount identity is the mount-point string only.**
   `sharesInMountInfo` (`:535-544`) discards fs type and source that
   `parseMountInfo` already parsed; `adopt(slot, mp)` (`:661-678`) checks
   only that the slot wants that path, then records
   `mountedConfig = current config`. Probe-verified: any mount at
   `/mnt/shares/NAS` — a previous session's mount of a since-edited
   server/credentials, a bind mount, a tmpfs — is kept as the share, and
   because mounted edits wait for the next mount, a host/password change
   made while the session was down is never applied until a rename or
   Read Only toggle. The module excludes only FUSE mounts
   (`Shares.cpp:61-67`); a kernel mount of the wrong kind/source is
   indistinguishable. Stacked mounts at one point are deduped
   (`:541`), so one later unmount can leave an underlying mount the
   planner has forgotten (compounding finding 1).
3. **The NFS port is silently ignored.** `mountCalls` NFS branch
   (`:358-380`) emits no `port=`/`mountport=`; probe-verified
   `port=20490` produces byte-identical calls to the default. The field
   is read from the keys, shown by the editor, and included in
   `signature()`, so editing it resets backoff and error while changing
   nothing on the wire — a user whose server listens elsewhere gets
   Unreachable retries forever with no hint. SMB (`:341`) and the FUSE
   client (`:407,419`) both honour it.
4. **`networkFrom` measures route presence, not reachability, and misses
   the return transition.** Any up route counts, destination and gateway
   ignored (`:557-562`); an interface whose operstate is `unknown` or
   unreadable counts as up (`:124-128`); a deprecated/tentative global
   IPv6 address counts (flags field `f[4]` unchecked, `:569`). All
   probe-verified: a link-local-only route with operstate `unknown`
   returns Up. Consequences both ways: shares attempt against a dead
   network and back off to the 2-minute rung, and because the state never
   left Up, the network's actual return produces no `setNetwork`
   transition — no immediate retry, error stays Unreachable until the
   backoff expires, against the header's "the network coming back tries
   again at once". Asymmetry: Unknown requires *both* files unreadable
   (`:548`); if `/proc/net/route` fails to read but `if_inet6` reads with
   no global address, the result is Down and shares unmount on a guess.
5. **`signature()` is kind-blind, so irrelevant edits reset backoff,
   error, and loss history.** It mixes every field for every kind
   (`:197-218`): probe-verified, toggling `useTls` on a failed SMB slot
   clears the error and moves the retry from the backoff rung to
   settle. Same for domain on WebDAV, user/password/tls on NFS (whose
   `configProblem` doesn't even validate `passwordOk`, `:320-328` —
   probe-verified a corrupt stored password mounts NFS happily), and the
   guest case below. A mounted share's irrelevant edit also resets
   `losses` (`:636`), so a crash-looping client regains the shortest
   backoff. Backoff is the only protection against hammering a server;
   it should key on the fields the kind actually uses.

## Medium

6. **Guest SMB silently drops a set password.** Blank user becomes
   `username=guest,password=` (`:347-348`) even when a password is
   stored. That matches the comment's Android parity claim, but the
   editor accepting user-blank-plus-password produces a sign-in the user
   did not configure, and editing that password resets retries
   (finding 5) while changing nothing.
7. **SMB dialect pinning is unverified and the fallback can't catch its
   failure.** `vers=3` (`:349-354`) either pins SMB 3.0 (no 3.02/3.1.1
   negotiation, so a server requiring 3.1.1 or encryption fails) or is
   not a form the kernel accepts, which would fail EINVAL — classified
   Failed (`:464-497`), and `tryNextCall` retries SMB only on Protocol
   (`:506`), so the 2.1 call never runs either. The header already flags
   errno meanings as TODO-checked-on-a-unit; the dialect string needs the
   same unit check, and EINVAL from the first call is at least as likely
   to mean "dialect/options refused" as "give up". NFS similarly offers
   only 3 then 4.1, never 4.0/4.2.
8. **Host/path shapes the editor accepts become endless retries instead
   of config problems.** Beyond the known NUL/CR gaps: probe-verified
   `nas:445`, `..`, `-evil`, `[fd00::5`, `nas..local` all pass
   `configProblem`; SMB path `share/../other` goes into the source
   verbatim. Bracketed IPv6 (`[::1]`) is accepted for every kind but
   only the FUSE URL form wants brackets — the kernel path's resolver
   rejects it, so an SMB/NFS slot typed the way the WebDAV form teaches
   retries Unreachable forever. A link-local zone (`fe80::1%eth0`) is
   rejected for FUSE (`%`, `:307`) and silently scope-stripped by the
   resolver for kernel kinds, producing an unusable `ip=fe80::1`. These
   are deterministic config errors reported as transient ones; the
   planner retries config problems never and transient errors forever,
   so misclassification is the whole behaviour.
9. **Transition resets are unconditional.** `wake()` resets failures and
   retries immediately even when the planner never slept (probe-verified;
   the module calls it only on PostWake today, so this is API fragility).
   A network that flaps down/up on successive polls resets the failure
   count each time (`:694-698`), so a marginal network gets an attempt
   per flap with no accumulated backoff; `losses` is not reset by
   wake/network, so the first client loss after a wake jumps straight to
   the old loss rung (`:792-793`) — the two counters reset on different
   events for no stated reason.
10. **`fuseClient` trusts slot and port the planner happens to guard.**
    Probe-verified: slot 0, port 70000 yields spool
    `/storage/.cache/thimsy-sharefs/0`, `--port 70000`, and a source URL
    with that port, with `configProblem(c, true)` empty. `readConfig`
    caps the port and the planner validates the slot, so today's callers
    are safe; the function that builds a privileged client's argv and
    spool path should not depend on that. (URL path unencoding is known
    from the test review.)
11. **Classification edges.** `classifyResolveError` maps every
    `getaddrinfo` failure, including local `EAI_MEMORY`/`EAI_BADFLAGS`,
    to Unreachable (`:500-503`) — a local fault retries as a network
    one. `classifyMountErrno` sends EINVAL/ESTALE/EIO/ENODEV to Failed
    with no SMB fallback (finding 7). `retryDelay` of a negative count
    returns the maximum rung (`:515-524`). `readConfig` accepts trailing
    junk (`port=445x` → 445, probe-verified), treats `enabled=true` as
    off, and `type=SMB` as Unknown→problem; Nano writes canonical forms,
    so these bite only hand-edited keys, but they bite silently.
    `slotOfKey` accepts any field name, so a typo'd key still triggers a
    re-read (harmless) — and `01.name` as slot 1 (known).
12. **Hand-copied Nano contract, no parity pin.** Keys, error names,
    kind aliases, uid/gid, `kMaxValue`, guest semantics, and settle time
    are re-declared here by design (I5, header `:9-15`), but nothing in
    this file or its tests pins them against `NanoShareConfig.cpp`; the
    tip's gid change (library gid) is exactly the kind of drift this
    invites — SMB/FUSE ownership changed in the session while the
    header still says gid 1000. `anyEnabled` also keeps network polling
    alive for a problem slot that can never mount (`:820-825`), and
    `nextDeadline` returns epoch 0 for queued unmounts (`:799`), relying
    on the module to clamp.

## Low

- `decodePassword` dereferences `plain` unchecked; `slotKey` with a null
  field is UB. Direct-API only.
- `due()` unmount attribution takes the last name match and 0 for a
  renamed slot's old point (`:762-764`); the module ignores the slot for
  unmounts today, so this is latent.
- `stray()` during a busy attempt queues an unmount of the point being
  mounted; executed after the child mounts, the planner reports mounted
  with the mount gone. Module calls `stray` only at start; API allows it
  anytime (double-adopt is the known instance).
- Plaintext password copies multiply: `Config` in the slot, attempt,
  mounted config, each `ShareStep`, and inside `signature()` strings.
  Root session memory only, but the signature need not embed the secret
  to detect its change.
- Mount flags are nosuid/nodev but not noexec (`:335-337,424-426`) —
  presumably deliberate for ports/games on shares; worth a comment
  either way, since the header documents the other two.

## Checked / cleared

Signature length-prefixing is unambiguous; password is last with commas
doubled, and `redactData` finds the real key because user/domain commas
are rejected; FUSE argv carries no password and sharefs's parser takes
the next argv as the value even if it starts with `--`; mountinfo octal
decoding including literal-backslash paths; planner busy-attempt
reconciliation (config change, disable, rename, Read Only, sleep/network
mid-attempt all land correctly); exit-code roundtrip bounds; error
ranking; settle/backoff ladder; `validName` slash/dot/length; slot bounds
in planner and `readConfig`; NFS IPv6 bracketing and tcp6; WebDAV
`--insecure` suppressed without TLS.

## Refactors, leverage order

1. Give the planner reality feedback: `unmountDone(mp, ok)` with requeue/
   rescan on failure, and adopt with identity (fs type + source from
   mountinfo, compared against the slot's expected source) instead of
   path alone.
2. Honour or reject the NFS port; scope `signature()` per kind to the
   fields that kind uses (and hash the password rather than embedding
   it).
3. Network state from default-route/gateway presence and operstate
   `up`, with Unknown when either family is unreadable; consider a
   reachability hint (attempt success) resetting backoff.
4. Validate host as the kind will consume it (bracketed IPv6 only for
   FUSE, zone ids, `host:port` shape) so deterministic errors are
   config problems, not retries; unit-verify `vers=3` and add EINVAL to
   the SMB fallback decision.
5. A parity test pinning keys/error names/uid/gid/`kMaxValue` against
   Nano's copies; guard `fuseClient` slot/port; make `wake()` a no-op
   when not asleep.

## Gaps

No device run: kernel cifs/nfs option acceptance, errno meanings, and
unmount failure modes are from code/docs, not hardware. Probe used a
stub mountinfo parser, so mountinfo findings rest on reading
`parseMountInfo` plus this file's decoding. Tip assessed by diff.
