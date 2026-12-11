/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// UsbTransfer: who sets up USB file transfer to a computer (MTP; mtp_plan.md 4.1, stage M3;
// docs/linux/DECISIONS.md CU-W40-D8-2). File Transfer is always on, as nano-144 has it (usbModeProp
// answers "mtp"; the Charge Only row is gone): a computer plugged in sees the storage, and the
// Settings row "File Transfer (MTP)" only makes sure it is up.
//
//   firmware  Nano sets the gadget up itself, unchanged: usbModeTick's apply (gammaos-net and
//             Android's MtpService), its watchdog and the MTP host's pinning. ensureOn is not called.
//   linux     thimsy-session owns the gadget and the responder (umtprd; mtp_plan.md 4.2), so Nano
//             applies nothing and never runs Android's commands or its /proc search there.
//             ensureOn sends the session's idempotent usb:transfer:on, which never cuts a computer's
//             connection.
//   host      as Linux; ensureOn is recorded (platform/host/FakeSys.h: "usb transfer on").
//
// The transfer watch (NanoMenuMtp.cpp's mtpActivityTick, OA-81; mtp_plan.md 4.6): Nano's idle
// sleep waits while files move, by the same rule on both builds (usbguard::Activity).
//
//   firmware  responderPid is never called: Nano finds Android's MTP host itself (mtpFindHost).
//   linux     the session's umtprd: sys.thimsy.usb.responder while sys.thimsy.usb.state reads
//             connected, else 0. Its io_thread is measured (usbguard::isResponderThread).
//   host      0: no responder.
//
// All: any thread; none blocks.
#pragma once

namespace nanoseam {
namespace usbtransfer {

// Whether Nano itself sets the USB gadget up (NanoMenuMtp.cpp's usbModeTick and setUsbMode).
bool nanoSetsGadget();

// The user chose File Transfer (MTP): where the platform owns the gadget, ask it to have file
// transfer up. A connection already up is kept.
void ensureOn();

// Where the platform runs the MTP responder itself (nanoSetsGadget false): its pid while a computer
// is connected and the responder runs, else 0.
int responderPid();

}  // namespace usbtransfer
}  // namespace nanoseam
