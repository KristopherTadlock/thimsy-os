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

// Inert stub (layer 2, see nanostubs/stub.h) of libbinder's <binder/Parcel.h>: the transaction
// buffer of NanoAppSuspendClient's calls to thimsy_app_control (nano-144's overlay suspend, W34). No
// call is ever sent (defaultServiceManager() knows no service, so the client stops at kNoService
// first); every write fails and every read finds nothing.
#pragma once

#include <stdint.h>

#include <binder/IBinder.h>
#include <nanostubs/stub.h>
#include <utils/Errors.h>
#include <utils/String16.h>
#include <utils/StrongPointer.h>

namespace android {

class Parcel {
 public:
    status_t writeInterfaceToken(const String16& /*interface*/) {
        NANOSTUB_ONCE();
        return INVALID_OPERATION;
    }
    status_t writeStrongBinder(const sp<IBinder>& /*binder*/) {
        NANOSTUB_ONCE();
        return INVALID_OPERATION;
    }
    status_t writeString16(const String16& /*str*/) {
        NANOSTUB_ONCE();
        return INVALID_OPERATION;
    }
    status_t writeInt64(int64_t /*value*/) {
        NANOSTUB_ONCE();
        return INVALID_OPERATION;
    }
    int32_t readExceptionCode() const {
        NANOSTUB_ONCE();
        return -1;
    }
    status_t readInt32(int32_t* /*out*/) const {
        NANOSTUB_ONCE();
        return NOT_ENOUGH_DATA;
    }
};

}  // namespace android
