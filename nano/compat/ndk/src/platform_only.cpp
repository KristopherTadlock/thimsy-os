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

// Functions Nano's shared files call that Android gives to its own programs only, not to apps.
#include <stdarg.h>
#include <stdio.h>

#include <android/binder_manager.h>
#include <log/log.h>
#include <nanostubs/stub.h>

extern "C" {

// The light and health services: an app may not ask for them.
AIBinder* AServiceManager_checkService(const char* /*instance*/) {
    NANOSTUB_ONCE();
    return nullptr;
}

// log/log.h's fatal macros (compat/src/log.cpp has it on Linux). Android's log keeps the message.
void nanocompat_log_fatal(const char* cond, const char* tag, const char* fmt, ...) {
    char message[1024] = "";
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(message, sizeof(message), fmt, ap);
        va_end(ap);
    }
    __android_log_assert(cond, tag, "%s", message);
}

}  // extern "C"
