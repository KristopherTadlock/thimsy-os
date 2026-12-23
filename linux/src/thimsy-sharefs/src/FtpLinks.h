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

// Where an FTP share's linked folders really are, so that no listing leads round in a circle. A
// server's MLSD and LIST name a link but not what it points to; entering it and asking PWD does.
//
// A linked folder that is, or holds, a folder on the way to it is left out: following it would come
// back to where one already is, and a library scan would never end. Every circle has such a link, so
// none is left, however it is made (a link to its own folder, or two that point at each other's).
// Pure.
#pragma once

#include <map>
#include <string>

namespace thimsysharefs {

// The folder in a PWD answer (257 "/a ""b""" is /a "b"), the last one when there are more; "" when
// there is none or it is no absolute path.
std::string pwdFolder(const std::string& replies);

class FtpLinks {
 public:
    // Where the share's own folder is on the server; until it is set no link can be judged.
    bool ready() const { return !base_.empty(); }
    void setBase(const std::string& place) { base_ = place; }

    // A link in the mounted folder dir leads to the server's folder place. True: it can be shown (and
    // is remembered, for the folders below it). False: it would lead round in a circle, or nothing
    // says that it would not.
    bool follow(const std::string& dir, const std::string& name, const std::string& place);
    // Before dir is listed again.
    void forgetIn(const std::string& dir);
    // Where the mounted path is on the server.
    std::string placeOf(const std::string& path) const;

 private:
    bool throughALink(const std::string& path) const;

    std::string base_;
    std::map<std::string, std::string> places_;   // a linked folder's mounted path: its place
};

}  // namespace thimsysharefs
