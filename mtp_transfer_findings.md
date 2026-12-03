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

## Bug 3 (test 44): a slow create stops the whole USB device

Build 44 (direct card access) still stopped on the SD card: 1500 small files
(2-400 kB in 15 nested folders) stopped after 52. The 4 s samples showed
`MtpServer` in D state in `__sync_dirty_buffer` for 5-10 s (Writeback about
8.6 MB), then waiting in `ffs_epfile_io` with nothing arriving; the card idle,
the UDC still configured, no log line. USB adb stopped answering 20-50 s
later. At the unplug: "End Transfer command timeout" on ep1in, ep1out, ep2in,
ep2out and ep3in (adb's endpoints too), then "failed to stop controller".
Test 43's two card stalls (through FUSE) ended the same way. Internal storage
(f2fs through FUSE) ran 1500 files, 12 x 150 MB and 4.5 GB without a stall.

What the code says (the AOSP tree, and Linux 5.4 f_fs, composite and dwc3;
the Cube runs vendor 5.4.233):

- SendObject reads the first data packet (16 KiB: the header and 16372
  bytes), then creates the file. On the card that is exFAT with dirsync: about
  7-9 synchronous metadata writes, which waited behind the card's writeback.
  The compat handle reads the endpoint only when the MTP thread asks, so the
  host's data phase was NAKed for those seconds. Afterwards the 16372 bytes
  were written and three more 16 KiB reads arrived, then nothing.
- The compat handle never reads the MTP ep0 (only MtpFfsHandle's waitEvents
  did, inside a transfer). f_fs passes a class request for the MTP interface
  (Cancel, Device Reset, Get Device Status) to ep0 as an event and leaves the
  control transfer open until userspace answers; nothing times it out.
- dwc3 arms EP0 for the next SETUP only after a status stage or a stall.
  Upstream says a SETUP that arrives but cannot be taken stops the controller
  from processing End Transfer on any endpoint (gadget.c in 6.1 and 6.6; 5.4
  has neither fix). That is the unplug signature exactly; the clean unplugs in
  earlier logs have none of it. "request ... was not queued to ep0out" is
  f_fs unbind noise.
- So: the host gave up on the stalled transfer and went to EP0, the request
  was never answered, a later SETUP had nowhere to go, and the controller
  stopped. How adb's bulk-out died is inference (one receive FIFO shared by
  all OUT endpoints and SETUPs); no reset or disable reached the gadget before
  the unplug. Which request Windows sent was not recorded (a USB capture, or
  build 45's ep0 log).

**Fix (build 45):**

- **ep0 has a thread of its own** (`MtpEp0`, MtpFfsEp0.h) in both FunctionFS
  handles, from `start()` to `close()`, the only reader of ep0. Cancel and
  Device Reset take their data or status stage at once and leave a cancel for
  the MTP thread, whose next USB read or write ends with ECANCELED (the
  partial file is deleted and no response sent, as before). Get Device Status
  answers 4 bytes: Busy until the MTP thread has taken the cancel, then OK
  (the old answer needed wLength 8 and sent wLength 8). Anything else is
  stalled. DISABLE and UNBIND end the session. Each request is logged with
  its answer and the time it took.
- **The compat handle reads ahead** (`MtpUsbRd`, MtpUsbReadAhead.h): one
  thread makes the bulk-out reads, in the sizes and order the handle made
  them, so short and zero-length packets end transfers where they did.
  SendObject tells the handle the rest of the data phase right after the first
  packet; the thread reads it, up to 32 MiB, while the create and the disk
  writes wait, so storage does not hold the host up. After a cancel, what was
  read of the canceled transfer is dropped up to the next command container.
  A host that aborts a transfer part-way leaves whole packets of it in the
  read in flight, and its next command (one short packet) ends that same
  read: a read that ends in a whole command on a packet boundary keeps the
  command. A data phase SendObject did not take (a failed create) is read and
  dropped, so the host gets its error response instead of a stuck transfer.
  The endpoint is opened non-blocking, so a read on a disabled endpoint fails
  instead of waiting for the next host; an EAGAIN while the endpoint is up
  (another read holds its lock) is waited out. close() interrupts a read in
  flight with SIGURG, so f_fs dequeues it and none is left for the next
  session.
- Storage steps of 500 ms or more on the MTP thread are logged ("slow
  storage: ...").
- Writes to the PC stay synchronous: a host that cancels a copy to the PC and
  stops reading can leave MTP in its write, but ep0 is answered and USB adb
  carries on. The card's dirsync is unchanged (OWNER_DECISIONS_45.md,
  mtpjam-4). `sys.usb.ffs.aio_compat` stays true (mtpjam-1).

Tests: AOSP's MtpFfsHandle_test gets ep0 cases (status, cancel, reset,
stalls, disable; ep0 as a SOCK_SEQPACKET pair) for both handles, and
storage-stall cases for the compat handle: a host with a small send buffer
that gives up after 1 s does so without the read-ahead and finishes its whole
data phase during a 2 s create with it; a cancel during the create; an
untaken data phase; an unplug during a read. The large-file cases also run
with the read-ahead. They pass on the host (54 tests). The two headers have a
host test of their own (tests/unit/test_mtp_ep0.py).

## Not in build 44

- The compat handle's missing control-endpoint handling and read timeout, a
  deeper OUT queue, or `sys.usb.ffs.aio_compat=false`. Only if test 44 still
  stalls, or a USB capture shows Windows sending Cancel or Get Device Status
  that goes unanswered. (Test 44 stalled: build 45 adds the control thread
  and the read-ahead, "Bug 3" above.)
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
