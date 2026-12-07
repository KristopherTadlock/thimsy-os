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

// Inert stub (layer 2, see nanostubs/stub.h) of libbinder's <binder/Binder.h>: BBinder, the local
// object NanoAppSuspendClient hands thimsy_app_control as its death token (nano-144's overlay
// suspend, W34). On Linux and the host the token is made only after a service was found, which
// never happens (IServiceManager.h), so none is ever made.
#pragma once

#include <binder/IBinder.h>

namespace android {

class BBinder : public IBinder {};

}  // namespace android
