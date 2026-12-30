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

// The firmware PackIns (platform/seams/PackIns.h): setup.sh and the image have done it all.

#include "platform/seams/PackIns.h"

namespace nanoseam {
namespace packins {

bool any() { return false; }
Work bring(const std::string& /*storeDir*/, const std::function<bool()>& /*stop*/) { return Work(); }
void rowsListed(const std::string& /*storeDir*/) {}

}  // namespace packins
}  // namespace nanoseam
