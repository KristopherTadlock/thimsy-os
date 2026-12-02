# MTP copies to the Cube: findings and the build 44 fix

From the MTP tests on the RG Cube in test 43 (nano-144 6e8b2f3, Windows 11
Explorer copies) and a read of the MTP code. Branch `mtpdata`. Not yet built
with AOSP or tried on the Cube.

## How MTP runs on the Cube

- The MTP server (`MtpServer`) runs in `android.process.media` (u0a29, the
  `android.media` shared uid: package `com.android.mtp`), not in the
  MediaProvider module. Its groups include sdcard_rw (1015) and
  external_storage (1077), not media_rw (1023).
- The vendor sets `sys.usb.ffs.aio_compat=true`, so MTP uses
  `MtpFfsCompatHandle`: one blocking 16 KiB `read()` on the bulk-out endpoint
  at a time (the `FUNCTIONFS_ENDPOINT_ALLOC` ioctl fails with ENOTTY on the
  5.4 kernel). That is why `MtpServer` sits in `ffs_epfile_io`, even idle.
  Disk writes go to PosixAsyncIO's "AsyncIO work" thread.
- Up to build 43 every MTP path was the FUSE path (`/storage/emulated/0`,
  `/storage/<card>`): `MtpStorage.mPath = volume.getPath()`, and the native
  server builds every open, create, rename and delete from it. Android 9 and
  10 used the volume's own mount for SD cards; Android 11 moved MTP to FUSE.

## Bug 1: copies to the card stop dead at 16372 bytes

12 files of about 150 MB to the card (exFAT, through FUSE) stopped with
exactly 16372 bytes in a new file, twice: the first 16 KiB data packet minus
its 12-byte header. Then nothing: `MtpServer` in `ffs_epfile_io`, the card
idle, no log line. About 25 s later USB adb stopped answering too. The same
copy to internal storage (f2fs, through FUSE) ran at 29 MiB/s.

What happens (`MtpServer::doSendObject`): the server reads the first data
packet, then opens the new file through FUSE (`open(O_CREAT|O_TRUNC)`,
`fchown`, `fchmod`, `write` of 16372 bytes), and only then asks the USB
endpoint for more. Both stalls began while FuseDaemon's fadviser pushed 64 MB
of writeback to the card ("Threshold exceeded - fadvising 67108864" ... "Threshold
now 0", about 2 s), and `MtpServer` was seen in `request_wait_answer` (a FUSE
request). For those seconds no read was queued on the bulk-out endpoint while
Windows was in the middle of sending the file. Gaps of the same length in the
middle of a file did not hang; only the one right after the first packet of a
new file did. sdcard_speed_findings.md measured FUSE creates on this card at
up to 6.5 s under write load, against about 6 ms on the card's own mount.

Why the stall never ends is not proven. The compat handle never reads the MTP
control endpoint (only `MtpFfsHandle::waitEvents` does), so a host Cancel
(class request 0x64) or Device Reset would go unanswered, and nothing has a
timeout. A USB capture on the PC during a stall would tell.

**Fix (build 44): MTP uses the card's own mount.** `MtpStorage` takes
`StorageVolume.getInternalPath()` (`/mnt/media_rw/<card>`) for a removable,
non-emulated volume when that is a directory this process may read, write
and search (`access(2)`, SELinux included), and `persist.gammaos.mtp.direct`
is not false. Otherwise it keeps `/storage/<card>`. sdcard-speed mounts the
visible card with group sdcard_rw and mask 0007, which android.process.media
already holds, so no new group, mount mode or SELinux rule is needed. Without
sdcard-speed the card stays media_rw, the check fails and MTP stays on FUSE:
**build 44 needs both branches.** Every MTP open, create and write on the
card then skips FUSE and the fadviser. Internal storage stays on FUSE: direct
access there needs media_rw for the whole `android.media` uid, and
MediaProvider's own files under `/data/media/0` are likely 0600/0700 for the
module's uid (zygote umask 0077).

MediaStore and FUSE stay right:

- MTP already asks MediaStore to scan every path it creates, renames, moves,
  copies or deletes (`MtpDatabase`). Those calls, the delete-by-`_data`
  queries, the property query and the persistent uid hash now use the
  `/storage` path (`MtpStorageManager.toMediaStorePath`,
  `MtpObject.getMediaStorePath`), so rows and the ids Windows holds are the
  same as before.
- Renames and moves within the card: through FUSE, `renameForFuse` moved
  each file's row to its new path, keeping its id (favorites, playlist
  entries, URIs apps hold) before MTP's scans of both paths. On the card's
  own mount MediaProvider isn't told, and those scans would delete every row
  under the old path and add new ones (new ids, metadata read again). MTP
  now calls MediaProvider's `thimsy_mtp_renamed` (MTP callers only) after
  the rename, which moves the rows as `renameUncheckedForFuse` does; the
  scans then find the files unchanged. Moves between storages stay a copy
  and a delete, with new rows, as before.
- FUSE caches entries with the longest timeout. After MTP deletes, renames or
  replaces a file on the card's own mount, an app could see the old entry.
  MediaProvider now drops FUSE's entry for each path MTP asks it to scan
  (`getResultForScanFile`, MTP callers only). New files need nothing. A
  failed or cancelled send (the partial file is unlinked) and a failed
  folder delete (part of it may be gone) now ask for a scan too, so their
  entries and rows go as well.
- MTP's inotify watches on the card's own mount also see files that apps and
  the emulators (sdcard-speed's direct links) write, which on FUSE they missed.
- Ejecting the card is as before: vold kills processes with files open on the
  mount before it unmounts.

## Bug 2: a file over 4 GiB arrives 4027 bytes too long

A 4,831,850,553-byte file copied to internal storage arrived as 4,831,854,580
bytes: the source intact plus 4027 bytes. For a file of 4 GiB or more the
host sends the length 0xFFFFFFFF and the device reads until a short packet.
`MtpFfsCompatHandle::receiveFile` then queued the disk write with the chunk
length it asked for (3 MiB), not the bytes it got. The last chunk is short,
so its buffer's stale tail, two chunks old, was written too: 16372 + 1536 x
3145728 = 4,831,854,580, exactly what arrived. The appended bytes should be
the source's bytes at 4,825,559,097 to 4,825,563,123. `MtpFfsHandle` (the AIO
handle) already writes the bytes received.

The same path had a second fault: a stream that ends on a 16 KiB read
boundary ends with a zero-length packet. The read then returns 0 (or a
multiple of 512), the old code wrote another 3 MiB of stale data and then
waited for a second zero-length packet that never comes, hanging MTP.

**Fix:** write the bytes received, write nothing for an empty read, and skip
the trailing zero-length read when a short or empty packet already ended the
transfer (as `MtpFfsHandle` does). New `MtpFfsHandle_test` cases feed the
compat handle through a SOCK_SEQPACKET socket (one record per USB read, an
empty record as the zero-length packet): a short tail after two full chunks,
an end on a read boundary, an end on a chunk boundary, and a known length
that ends on a packet boundary.

## Not in build 44

- The compat handle's missing control-endpoint handling and read timeout, a
  deeper OUT queue, or `sys.usb.ffs.aio_compat=false`. Only if test 44 still
  stalls, or a USB capture shows Windows sending Cancel or Get Device Status
  that goes unanswered.
- Internal storage on its own mount (media_rw plus ACLs or umask, or MTP in
  the media module).
- MediaStore scans off the MTP thread: each finished file still waits for a
  synchronous scan.

## With the other build 44 fixes

- Nano's MTP watchdog: this branch was written while Nano read the
  MediaProvider module's threads and fds. Build 44's mtpproc makes Nano watch
  the process with the MTP endpoints open (`android.process.media`), and its
  file checks take `/mnt/media_rw/...` fd links as they are, so files MTP
  writes on the card's own mount count (OWNER_DECISIONS_44.md, mtpdata-2).
- mtpfreeze keeps that process bound while a computer has MTP set up; this
  branch runs in the same process and needs nothing from it.
- Order: build 44 merges this branch before sdcard-speed. Until sdcard-speed
  is in, the card is mounted group media_rw, the access check fails and MTP
  stays on `/storage/<card>` as in build 43 (mtpdata-1). sdcard-speed is now
  merged too, so build 44's MTP goes direct (sdcardspeed-5).
