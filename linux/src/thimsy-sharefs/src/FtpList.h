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

// FTP folder listings: MLSD (RFC 3659: "type=file;size=12;modify=20260101120000; name"), which every
// current server speaks, and LIST for the ones that do not, in the two layouts servers write: Unix
// ("-rw-r--r-- 1 user group 12 Jan  1 12:00 name") and DOS/IIS ("01-01-26  12:00PM  12 name",
// "<DIR>" for a folder). "." and ".." and the "total N" line are left out. Pure.
#pragma once

#include <time.h>

#include <string>
#include <vector>

#include "ShareTypes.h"

namespace thimsysharefs {

// One MLSD line; false for the folder itself and its parent (cdir, pdir), a device, an unknown type,
// or a line that is not one. A link has link set and nothing else but its name and its own date: MLSD
// and LIST do not say what it points to (FtpBackend asks).
bool parseMlsdLine(const std::string& line, Entry* out);
// A whole listing (CR LF or LF lines). In a Unix LIST one blank parts the date from the name, which may
// start with more; blanks before every name of the listing are the server's padding and are dropped.
// *padding: the fewest blanks before a name in this server's listings so far (npos: none seen), lowered
// here, so that one ordinary name shows for every folder that the server pads nothing.
std::vector<Entry> parseListing(const std::string& text, bool mlsd, time_t now, size_t* padding = nullptr);

// Whether one of the server's reply lines has this code ("350 File exists, ready for destination").
bool hasReply(const std::string& replies, int code);

}  // namespace thimsysharefs
