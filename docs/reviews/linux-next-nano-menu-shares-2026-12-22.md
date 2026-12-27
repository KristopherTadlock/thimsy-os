# Adversarial review: `nano/NanoMenuShares.cpp`

Queue base `373eaef6` (600 lines). The file is byte-identical at
linux-next tip `14b93135`, so all findings below stand at tip. Review
only; no fixes.

Evidence: full read of the subject, `NanoShareConfig.h/.cpp` (storage,
`shareProblem`, mount/error reads), the `NanoMenu.h` field/state block,
the dispatch and Back handling in `NanoMenuPS3Menu.cpp` (theme keys
35/36, the `Cap::NetworkShares` leaf gate), capability definitions on
both platforms, and `openOskForPassword` in `NanoOsk.cpp`. Deduped
against the ShareMounts review (duplicate share names breaking the
planner, guest SMB dropping a set password, host/path shapes the editor
accepts becoming endless retries, unmount outcome never reaching the
planner, adopted-mount identity by mount-point string), the
share_mounts_test review, the Linux Settings review (the
`persist.gammaos.share.` prefix row exposing every share key without
NanoShareConfig's validation), and the File Explorer / PS3Folder
reviews (`mountedShareNames` mountinfo parsing). Subject-level
instances are filed only where this file adds a consequence of its own.
No test in the tree exercises this screen (the shares tests cover
storage and the settings row), so nothing below is pinned.

## Verdict

The shape is right: a config-only editor over the shared storage code,
so a share added here is the same share Settings or TvSettings wrote;
the type chooser offers only what the platform mounts; enabling is
refused with a reason instead of failing in a log; NFS hides the
credential fields it would ignore; the password is never shown back,
not even its length; live mount/error state is followed once a second
without rebuilding under the user; remove is confirmed with Cancel as
the default. The weaknesses are in state honesty at the edges: an
enabled-but-invalid share is displayed as off while its toggle still
means "turn off", several writes ignore failure while their side
effects (disable, bounce, a seeded stub) happen anyway, backing out
of a new share can silently delete typed work, and how an edit to a
live share takes effect depends on which field it was, with no hint to
the user.

## Medium

### 1. An enabled share with a problem is shown "Off", and tapping the row turns it off

`buildShareEditor` forces the Enabled row to "Off" whenever
`shareProblem`/`nsTypeProblem` is non-empty, regardless of the stored
flag — but the Status row below it keys on the stored flag, so the
same screen reads Enabled: Off over Status: Connected (or
"Connecting..."). The list screen has the mirror problem: an enabled
share whose host was cleared, or whose type this platform no longer
mounts, shows "Connecting..." or a stale error label, never the
problem. Worse, `nsToggleEnabled` keys on the stored flag too: tapping
the row that says "Off" on an enabled-but-invalid share disables it —
the opposite of what the row offers, and the only path that explains
the problem (the "Cannot Connect Yet" dialog) is the one not taken.
This state is easy to reach from inside the editor: clearing the
server, share name or export path of an enabled share saves the edit
and leaves the flag on (only rename and type change take a share
down), landing exactly here. The row should show the stored state
with the problem as its description, or the invalidating edit should
disable the share the way rename does.

### 2. Write failures are ignored, but their side effects are not

Only the OSK callback checks `saveShare`'s result. The other writers
do not, and each pairs the unchecked write with an unconditional side
effect:

- `nsAddShare` seeds the slot and opens the editor without checking.
  If the seed write fails, `loadShare` finds nothing, the editor shows
  the blank form, and every row is dead — `nsEditField` returns early
  on the failed load, including Remove — with no message. (The OSK
  callback has a "not stored yet" path, but it is unreachable because
  `nsEditField` returns before opening the OSK.)
- `nsSetType` saves, then disables a live share. If the save failed,
  the stored type is unchanged and the share is down anyway.
- The TLS/self-signed/read-only toggles save, then bounce a mounted
  share off and on. If the save failed, the share restarts with the
  old flags and the row flips back on refresh, unexplained.
- The rename path disables an enabled share *before* the length check
  and the save, so a rename refused by `shareTooLong` (reachable when
  another field is already over-long from another writer) or by a
  failed save leaves the share disabled under its old name, with
  "Cannot Save" as the only signal.
- `setShareEnabled` returns nothing, so `nsToggleEnabled` logs
  "enabled" and refreshes even when the property write failed; the
  row simply flips back.

The pattern to match is already in the file: the OSK callback checks
length first, saves, and reports. The toggles and type change should
do the same, and side effects should follow a successful write, not
precede or ignore it.

### 3. Backing out of a new share deletes typed work whenever the server is blank

`nsDiscardIfUnconfigured` treats "host empty" as "untouched", under a
comment saying anything the user typed is worth keeping. The two do
not match: a new share where the user set the name, type, port,
username and password but has not entered the server yet — or entered
it and cleared it — is deleted whole on Back, silently, credentials
included. Host is the one field a share is useless without, but it is
not the only field worth keeping, and the editor is explicitly built
to hold incomplete shares (the Enabled row explains what is missing).
Either the discard test should be "nothing differs from the seed", or
the deletion should not be silent.

## Medium-low

### 4. How an edit to a live share takes effect depends on the field, silently

Four behaviours in one screen: rename and type change disable the
share; TLS/self-signed/read-only bounce it, but only if it is
*currently mounted* — an enabled share still connecting keeps the old
flags for the attempt in flight; host, path, username, password,
domain and port edits do nothing at all to a running share. On Linux
the session watches the whole `persist.gammaos.share.` prefix and the
planner reconciles config changes, so most of this heals; on Android
the daemon is started and stopped off the `.enabled` key, and
`saveShare`'s own comment says a plain edit does not restart it — so
correcting a password or server address on a connected share changes
nothing until the user toggles it off and on, while Status keeps
reading "Connected" (by name, which is also the adopted-mount
identity already filed against ShareMounts). Nothing in the editor
says a restart is needed. The bounce condition should at least be
"enabled", not "mounted", and the credential/address fields should
either bounce or say so.

### 5. The mount follower's signature misses configuration, so other writers are invisible

`nsTick` rebuilds only when the mounted-name set or a slot's error key
changes. A share added, removed, renamed, enabled or disabled by
Settings/TvSettings (or through the settings prefix row) while this
screen is open does not change the signature, so the list and editor
keep showing the old configuration until the user leaves and returns —
in a screen whose whole storage design is "the same keys, whoever
wrote them". The stale editor is mostly harmless because edits reload
the slot, but two shapes are not: an editor for a since-removed share
shows a full form whose every row silently does nothing
(`nsEditField`'s early return), and an OSK already open when the share
is removed resurrects a partial record on submit — the callback's
"no stored record" path saves a blank-name config with one field set,
which `firstFreeSlot` then treats as free while the leftover fields
sit in the slot. Including the slots' name/enabled (or a cheap config
hash) in the signature closes most of this.

### 6. Type change keeps the fields the new type hides, and the chooser cannot show the current type

`nsSetType` resets the port unconditionally — a custom port is lost
even switching away and back — but keeps everything else, including
fields the new type's editor does not show and offers no way to clear:
an SMB password and workgroup survive a switch to NFS (which then
stores a credential it never uses, indefinitely), TLS and
self-signed flags carry between WebDAV and FTP and sit dormant on
SMB/NFS. Separately, when the stored type is one this platform does
not offer (or unknown), the chooser lists only offered types with the
selection defaulted to the first, so opening it and confirming the
highlighted row — the gesture for "keep what I have" — changes the
type, resets the port and disables the share. The current type should
be represented (disabled) or the default selection should not be a
change.

### 7. The port field silently reinterprets what was typed

`atoi` plus a range check means "445abc" stores 445, "99999" and "-1"
store 0 (protocol default), and a very long digit string is `atoi`
overflow. The prompt says blank means default; nothing says garbage
does too, and the row afterwards shows "Default (445)", which reads
as a choice the user made. The other text fields have the mirror
problem: host, path, username and domain are stored verbatim with no
trim, so a trailing space from the OSK is a server that never
resolves (the name field, alone, is trimmed and sanitised). Host/path
shape validation generally is already filed against ShareMounts; the
silent reinterpretation here is this file's.

### 8. Selection is kept by index across row-shape changes

`nsRefreshStackLevels` restores `lvl.sel` by position. Toggling "Use
HTTPS" inserts the self-signed row below it, so the selection now
sits on "Allow Self-Signed Certificate" and a second press toggles
that instead of turning HTTPS back off; switching to or from NFS
adds/removes the port and credential rows the same way. Keeping the
selection by field id (`Ps3Item.a`) across a rebuild is the fix the
row ids already make possible.

## Low

- Renaming to another share's name is accepted: the name check is
  slash/trim/dot only, with no uniqueness test against the other
  slots, although the name is the mount directory and the identity
  `isShareMounted` and the list's "Connected" key on. Duplicate names
  breaking the planner is already filed (share_mounts_test /
  ShareMounts); this editor is the writer that could refuse it and
  does not. The seed name "Share N" can likewise collide with a
  renamed share.
- A blank username shows "Guest" while the password row still accepts
  a password, a combination the mounter silently drops (already filed
  against ShareMounts). The editor could refuse or explain it; it
  presents it as a normal configuration. Likewise, committing a
  blank password — one stray confirm on a deliberately unprefilled
  field — clears the stored credential with no confirmation, where
  Remove, the other destructive action, has one.
- Remove pops the editor and refreshes the list immediately, while the
  unmount is asynchronous; re-adding a share of the same name at once
  can meet the old mount still live (the unmount-feedback gap is filed
  against ShareMounts; the editor neither waits nor warns).
- `nsOfferedTypesText` joins with ", " and " or " regardless of locale,
  and most row labels/descriptions in this file are hardcoded English
  where neighbouring rows use `trDyn`; the Add row's grammar ("Connect
  to an SMB, NFS, WebDAV or FTP server") is also wrong for a
  single-protocol platform ("an NFS" is fine, "an WebDAV" would not
  be, if a Fuse-only image ever reaches this screen — today the leaf
  gate requires `Cap::NetworkShares`, which also makes a Fuse-only or
  Syncthing-only image unable to reach the WebDAV/FTP types or the
  Syncthing row this screen carries).
- `mNsEditIsNew` is only cleared on the discard path that runs; opening
  an existing share sets it correctly, but `nsRemoveShare` and the
  slot<1 early return leave combinations the next editor inherits
  only by luck of `nsOpenEditor` always setting both fields.

## Cleared

Capability gating of the chooser and the Syncthing row; the
unoffered-type explanation and refusing to enable it; NFS hiding
credentials and the port row, with the reason stated; per-protocol
path labels and the TLS-tracking default-port hint; password never
displayed or prefilled, fixed-width mask; remove confirmation
defaulting to Cancel; slot and type-index bounds checks; the OSK
callback reloading the slot before applying, checking length before
saving, and reporting refusal; name sanitisation for `/`, surrounding
spaces and `.`/`..`; the 1-second tick gating and selection clamping;
error label/hint surfacing in both list and editor; format strings
through `trDyn` being load-checked by `i18nFormatSafe`; the seeded
stub being discarded when truly untouched.

## Gaps

Static review only: no device run, and the Android daemon's reaction
to a config edit while mounted is assessed from the `.enabled`
trigger design and `saveShare`'s comment, not from daemon source (it
is not in this tree). Whether Settings/TvSettings can actually edit
shares concurrently with this screen open is by construction from the
shared keys. No probe was built; the behaviours above follow directly
from the named code paths.
