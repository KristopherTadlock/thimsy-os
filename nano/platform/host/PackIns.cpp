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

// The host's PackIns (platform/seams/PackIns.h): none, unless a scenario names one with
// sys.thimsy.host.pack_in, its file under ROMs/ ("snes/Pack In.sfc"; test/host/scenarios/packins_kept.jsonl).
// The copying takes two seconds and is then done at once: Linux's own is tested in
// platform/linux/tests/packins_test.cpp. This is for what NanoMenu does with it (packInsTick).

#include "platform/seams/PackIns.h"

#include <cutils/properties.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>

#include "platform/host/HostControl.h"

namespace nanoseam {
namespace packins {

namespace {

std::atomic<bool> sListed{false};

std::string game() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("sys.thimsy.host.pack_in", v, "");
    return v;
}

void put(const std::string& path) {
    for (size_t at = path.find('/', 1); at != std::string::npos; at = path.find('/', at + 1))
        mkdir(path.substr(0, at).c_str(), 0775);
    if (FILE* f = fopen(path.c_str(), "w")) {
        fputs("pack-in\n", f);
        fclose(f);
    }
}

}  // namespace

bool any() { return !game().empty(); }

Work bring(const std::string& storeDir, const std::function<bool()>& stop) {
    Work work;
    if (sListed) return work;
    nanohost::event("pack_ins", "\"op\":\"bring\"");
    for (int i = 0; i < 20; i++) {
        if (stop && stop()) {
            nanohost::event("pack_ins", "\"op\":\"stopped\"");
            return work;
        }
        usleep(100000);
    }
    const std::string file = game(), stem = file.substr(0, file.find_last_of('.'));
    const size_t slash = stem.find('/');
    Row row;
    row.rom = storeDir.substr(0, storeDir.find_last_of('/')) + "/ROMs/" + file;
    row.title = "The Pack-in Title";
    row.synopsis = "The pack-in text";
    row.box = storeDir + "/downloaded_media/" + stem.substr(0, slash) + "/covers" + stem.substr(slash) + ".png";
    put(row.rom);
    put(row.box);
    work.rescan = true;
    work.rows.push_back(row);
    nanohost::event("pack_ins", "\"op\":\"brought\"");
    return work;
}

void rowsListed(const std::string& /*storeDir*/) {
    sListed = true;
    nanohost::event("pack_ins", "\"op\":\"listed\"");
}

}  // namespace packins
}  // namespace nanoseam
