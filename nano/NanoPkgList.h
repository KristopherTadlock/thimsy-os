/*
 * Copyright (C) 2026 GammaOS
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

// The per-app package lists: a comma-separated sysprop value in baseProp, continued in baseProp_1,
// baseProp_2, ... so a long list fits the ~91-character value cap. The XMB option menu writes them
// (Dual-Stack Display, Run on Primary Screen, Keep Running in Background, the pinned apps); a
// platform reads one at a launch, as nano-144's framework reads persist.gammaos.dualstack.pkgs
// (DualStackPropertyUtils.java). Linux's launcher asks kDualstackPkgsProp for the launched package
// (DUAL-PANEL-c, DECISIONS.md CU-DUAL-PANEL-8). Every call reads the store: never per frame.
#pragma once

#include <string>
#include <vector>

// The Dual-Stack Display list: a package here spans both panels of a two-panel device.
constexpr const char kDualstackPkgsProp[] = "persist.gammaos.dualstack.pkgs";

// The list's packages in order; the first empty continuation ends it.
std::vector<std::string> nanoPkgListRead(const char* baseProp);
// Whether pkg is in the list (an empty pkg never is).
bool nanoPkgListHas(const char* baseProp, const std::string& pkg);
// Adds or removes pkg, writing the list back only when it changes.
void nanoPkgListSet(const char* baseProp, const std::string& pkg, bool enable);
