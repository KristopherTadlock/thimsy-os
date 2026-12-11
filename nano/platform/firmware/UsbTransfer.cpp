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

// The firmware's UsbTransfer (platform/seams/UsbTransfer.h): Nano sets the gadget up itself, as
// before (NanoMenuMtp.cpp's usbModeTick), and finds Android's MTP host itself for the transfer
// watch (mtpFindHost), so responderPid is never called and answers 0.

#include "platform/seams/UsbTransfer.h"

namespace nanoseam {
namespace usbtransfer {

bool nanoSetsGadget() { return true; }

void ensureOn() {}

int responderPid() { return 0; }

}  // namespace usbtransfer
}  // namespace nanoseam
