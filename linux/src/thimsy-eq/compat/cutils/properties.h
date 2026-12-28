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

/*
 * thimsy-eq's <cutils/properties.h>: the two libcutils calls nano/GammaEqDsp.h makes. They read
 * the snapshot the plugin is loading (src/EqProps.h, PropScope), never a file and never the
 * store, so GammaEqDsp.h's loaders cost no I/O on the audio thread. Outside a PropScope every key
 * reads as unset, so a loader gives its defaults.
 *
 * Android's rules are kept (libcutils' properties.cpp, the same as nano/compat's):
 *   - property_get copies at most PROPERTY_VALUE_MAX - 1 bytes; an unset or empty key gives the
 *     default (cut to the same length), or "" and 0 without one.
 *   - property_get_bool: "1", "y", "yes", "on", "true" are true; "0", "n", "no", "off", "false"
 *     are false (exact case); anything else gives the default.
 */
#ifndef THIMSYEQ_CUTILS_PROPERTIES_H
#define THIMSYEQ_CUTILS_PROPERTIES_H

#include <stdint.h>

#define PROPERTY_KEY_MAX 32
#define PROPERTY_VALUE_MAX 92

int property_get(const char* key, char* value, const char* default_value);
int8_t property_get_bool(const char* key, int8_t default_value);

#endif /* THIMSYEQ_CUTILS_PROPERTIES_H */
