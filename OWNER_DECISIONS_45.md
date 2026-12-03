# Owner decisions for build 45

Where a fix, a request or a plan left a decision open, build 45 uses the option below. Each entry says what was chosen and how to change it. Please review them.

## mtpjam: MTP stopping the whole USB device after a slow storage step (TODO.md, "MTP stopping the whole USB device after a slow storage step (build 45)")

Test 44 on the RG Cube: a copy of 1500 small files to the SD card stopped after 52 files, and then USB adb stopped too. Causes and design: mtp_transfer_findings.md, "Bug 3". The patch was edited with a temporary git index, so it still applies to BASE 0bc531e2 byte for byte. Nothing here ran on a Cube.

### mtpjam-1: a thread for ep0 in both FunctionFS handles; the Cube stays on the compat handle
- Chosen: MtpFfsHandle and MtpFfsCompatHandle start a control thread (`MtpEp0`, MtpFfsEp0.h) in `start()` and stop it in `close()`. It is the only reader of the MTP (or PTP) ep0 and answers each request within milliseconds, whatever the MTP thread is doing. The compat handle never read ep0; the AIO handle read it only inside a USB transfer. `sys.usb.ffs.aio_compat` stays true (phh's rw-system.sh sets it on every device): the AIO handle's cancel path (io_cancel on dwc3) is not tried on the Cube, and the compat handle has the over-4 GiB fix.
- To change: `startControlThread` in MtpFfsHandle.cpp. To try the AIO handle, `setprop sys.usb.ffs.aio_compat false` before MTP starts (MtpServer reads it once), then rerun TODO steps 3-6.

### mtpjam-2: what the control thread answers
- Chosen, as the kernel's f_mtp does: Cancel (class OUT 0x64) and Device Reset (class OUT 0x66) take their data or status stage at once and leave a cancel for the MTP thread; its next USB read or write ends with ECANCELED (no response is sent, a partial file is deleted, as for a cancel before). Get Device Status (class IN 0x67) answers 4 bytes, `04 00` and the code, cut to the host's wLength: Device_Busy (0x2019) until the MTP thread has taken the cancel, then OK. The old answer needed wLength 8 or more (else nothing was sent) and gave wLength 8. Anything else, Get Extended Event Data (0x65) and vendor requests included, is stalled at once. A cancel the AIO handle makes itself (bulk endpoints stalled) is still reported once as Transaction_Cancelled with the two endpoints (8 bytes). Every request is logged with its answer and time ("Mtp ep0: ..."), so the next test shows which requests Windows sends.
- Note: `FUNCTIONFS_ENDPOINT_REVMAP` (only for that AIO case) is not in mediaprovider's ioctl allow list, as before; the endpoints may then read 0xFFFF.
- To change: `classify` and `handleSetup` in MtpFfsEp0.h.

### mtpjam-3: reads ahead, writes as before
- Chosen: the compat handle's bulk-out reads move to a thread of their own (`MtpUsbRd`, MtpUsbReadAhead.h), in the sizes and order the handle used (so short and zero-length packets end transfers where they did). SendObject tells the handle the rest of the data phase right after the first packet, before the create (`IMtpHandle::readAhead`), and the thread reads it ahead, up to 32 MiB held, while the create and the disk writes wait. Only SendObject does this (Windows' copies); SendPartialObject and the rest read on demand as before. A cancel drops what was read ahead of the canceled transfer up to the next command container. When SendObject ends a data phase it did not take (the create failed), the rest of the phase is read and dropped, so the host's transfer ends and it gets the error response (before, the host's transfer waited and MTP hung).
- Not changed: writes to the PC (GetObject, responses, events) stay synchronous. A host that cancels a copy to the PC and stops reading can leave the MTP thread in its write; EP0 is answered (Busy), so the controller and USB adb carry on, and a replug ends MTP's session. Making those writes cancelable (kernel AIO with io_cancel, as adbd does) is left for later.
- To change: `READ_AHEAD_MAX` in MtpFfsCompatHandle.cpp (the bound), or remove the `readAhead` call in `MtpServer::doSendObject` to read on demand only.

### mtpjam-4 (decide): the SD card keeps dirsync
- Chosen for build 45: no storage change. vold mounts public exFAT and vfat volumes with `MS_DIRSYNC` (fs/Exfat.cpp, fs/Vfat.cpp), so each create on the card does about 7-9 synchronous metadata writes and a folder about 64 rounds of cluster zeroing; under writeback one create took 5-10 s in test 44, and on the card median per-file time was 169 ms against 106 ms on internal storage. Build 45's USB-side fix stops the device from stalling whatever storage does; the transfer itself still waits on the create.
- Option: drop `MS_DIRSYNC` for public exFAT and vfat (vfat with `flush`), have Nano run a debounced `syncfs` of the card on a worker thread when MTP writes stop ("usb: mtp writes done"), and have vold sync the card before it unmounts. Creates would take milliseconds. The cost: a card pulled within about 30 s of a copy can lose recent names and folders; Android's fsck at the next mount repairs it, a PC may not. The Linux plan uses dirsync for both filesystems too (linux_handheld_plan.md), so this is an Android/Linux decision. Never an fsync per file (on exFAT it syncs the whole card: 18-60 s for 150 MB).
- To change: say which; the code is not written.

### mtpjam-5: a disabled function ends the session at once
- Chosen: FUNCTIONFS_DISABLE or UNBIND on ep0 ends the MTP session (the next or current USB read or write fails with ESHUTDOWN), as the AIO handle's event handling did; the compat handle only saw it as a failed read before. The bulk-out endpoint the compat handle opens is non-blocking, so a read on a disabled endpoint fails (EAGAIN, reported as ESHUTDOWN) instead of waiting for the next host and taking the first packet of the next session. Reads that are under way are not affected. If a read or an ep0 data stage never returns, `close()` leaves its thread behind after 2 s (logged) instead of hanging.
- To change: `handleEvent` in MtpFfsEp0.h, and the `O_NONBLOCK` block in `MtpFfsCompatHandle::start`.

### mtpjam-6: slow storage steps are logged
- Chosen: on the MTP thread, a create, fchown, fchmod, first write, MediaStore scan or folder mkdir that takes 500 ms or more is logged by MtpServer ("slow storage: create for handle N took M ms"), with the object handle and no path. The read-ahead logs the most it held for an object when that was over 1 MiB.
- To change: `logSlowStorage` in MtpServer.cpp, `READ_AHEAD_LOG` in MtpFfsCompatHandle.cpp.

### mtpjam-7: Linux parity
- No code for Linux. Thimsy Base's MTP responder (umtprd) must answer ep0 on its own thread or loop that storage never blocks, and must not read the bulk endpoint only between storage steps: the same dwc3 rule applies there. thimsy-os-linux's mtp_plan.md should say so (not edited from this branch).

### Checks done here
- clang `-fsyntax-only` with the device flags and libmtp's defines and includes: MtpFfsHandle.cpp, MtpFfsCompatHandle.cpp, MtpServer.cpp, MtpDataPacket.cpp, MtpDevHandle.cpp, MtpRequestPacket.cpp and MtpFfsHandle_test.cpp, no error or warning (with `-Werror`; an unused constant was caught and removed).
- AOSP's MtpFfsHandle_test built on the host with g++ and the tree's googletest: 54 tests pass, both handles (34 before), with ep0 as a SOCK_SEQPACKET pair and the bulk-out endpoint as one with a small send buffer (a NAKed endpoint). tests/unit/test_mtp_ep0.py runs it in slow mode.
- The two new headers' host test (24 cases, g++ and the repo's gtest shim) and the patch-text checks run in the quick suite.
- Not run: an AOSP build, `atest`, anything on a Cube (TODO.md).
