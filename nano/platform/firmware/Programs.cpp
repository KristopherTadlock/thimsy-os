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

// Android's Programs (platform/seams/Programs.h): no programs on the games drive.

#include "platform/seams/Programs.h"

namespace nanoseam {
namespace programs {

bool listed() { return false; }
unsigned changes() { return 0; }
unsigned installs() { return 0; }
View view() { return {}; }
std::string refusal(const std::string&, const std::string&) { return {}; }
std::string troubleText(const std::string&) { return {}; }
std::string driveProblem(const std::string&) { return {}; }
std::string remove(const std::string&) { return {}; }
std::string get(const std::string&) { return {}; }
bool takeResult(std::string*, std::string*) { return false; }
std::string emptyNotice() { return {}; }
void emptyNoticeShown() {}

}  // namespace programs
}  // namespace nanoseam
