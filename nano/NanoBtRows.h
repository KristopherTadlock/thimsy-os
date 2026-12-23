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

// The Quick Menu Bluetooth chooser's device rows (pure; Android and Linux share it).
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace nanobt {

// Every paired device, the connected ones first, each group in the order given. A device that was
// disconnected keeps its row: its Connect is behind it.
template <class Dev>
std::vector<size_t> chooserOrder(const std::vector<Dev>& bonded) {
    std::vector<size_t> out;
    for (size_t i = 0; i < bonded.size(); i++) {
        if (bonded[i].connected) out.push_back(i);
    }
    for (size_t i = 0; i < bonded.size(); i++) {
        if (!bonded[i].connected) out.push_back(i);
    }
    return out;
}

// Row i's text: the name (the address without one), the end of the address when another row has the
// same name (several pads of one model), and the tag while it is connected.
template <class Dev>
std::string chooserLabel(const std::vector<Dev>& rows, size_t i, const std::string& connectedTag) {
    const Dev& d = rows[i];
    std::string s = d.name.empty() ? d.address : d.name;
    bool twin = false;
    for (size_t k = 0; k < rows.size(); k++) {
        if (k != i && !d.name.empty() && rows[k].name == d.name) twin = true;
    }
    if (twin && d.address.size() > 5) s += " " + d.address.substr(d.address.size() - 5);
    if (d.connected) s += "   " + connectedTag;
    return s;
}

}  // namespace nanobt
