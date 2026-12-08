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

// The host's radios (FakeSys.h): recorded, nothing turned (and no 500 ms wait).

#include "FakeSys.h"
#include "platform/seams/Radios.h"

namespace nanoseam {
namespace radios {

void resetRadios() {
    nanohost::recordSys("radios reset");
}

void setAirplaneMode(bool on) {
    nanohost::recordSys(on ? "airplane on" : "airplane off");
}

}  // namespace radios
}  // namespace nanoseam
