// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-update: System Update from an update file on storage media (linux/docs/update.md).
//
//   thimsy-update check FILE     is the file for this unit, and whole? (reads every image)
//   thimsy-update apply FILE     write it into the spare halves and start a trial boot
//   thimsy-update commit         on a trial boot that has proved itself: make it the card's system
//   thimsy-update settle         at Nano's first frame on any other boot: clear a failed trial
//   thimsy-update status         the card's halves and the record, as key=value lines
//
// Options: --disk PATH (default /dev/<BOOT_DISK> of /run/thimsy/bootdisk), --root DIR (a prefix for
// /run, /sys, /proc and /dev: the tests; default THIMSY_ROOT, which thimsy-session sets for its
// children under --root), --device ID and --family NAME (default ro.thimsy.device.id
// and ro.thimsy.family from the config store), --no-store (write no keys).
//
// The keys it writes (linux/docs/session.md, "Shared runtime keys"): sys.thimsy.update.state
// ("checking", "writing", "verifying", "ready", "committing", "failed:<reason>"),
// sys.thimsy.update.progress (0 to 100, written when the percentage changes) and, after commit or
// settle, sys.thimsy.update.result ("installed:<version>" or "rolled-back:<version>"). The session's
// Update module starts it (thimsy-session's src/modules/Update.cpp); a person can run it too.
//
// Exit status: 0 done (or nothing to do), 1 the step failed (the reason is in the state key and on
// stderr), 2 a usage error.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#include "Updater.h"
#include "thimsy/config.h"

using thimsy::ConfigStore;
using namespace thimsy::update;

namespace {

constexpr const char* kStateKey = "sys.thimsy.update.state";
constexpr const char* kProgressKey = "sys.thimsy.update.progress";
constexpr const char* kResultKey = "sys.thimsy.update.result";

int usage() {
    fprintf(stderr,
            "usage: thimsy-update {check FILE | apply FILE | commit | settle | status}\n"
            "       [--disk PATH] [--root DIR] [--device ID] [--family NAME] [--no-store]\n");
    return 2;
}

// A store value within the 91-byte limit.
std::string fit(const std::string& v) { return v.size() <= thimsy::kMaxValueLength ? v : v.substr(0, thimsy::kMaxValueLength); }

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    std::string file;
    int i = 2;
    if (cmd == "check" || cmd == "apply") {
        if (argc < 3 || argv[2][0] == '-') return usage();
        file = argv[2];
        i = 3;
    } else if (cmd != "commit" && cmd != "settle" && cmd != "status") {
        return usage();
    }
    Options o;
    // The session's --root (THIMSY_ROOT, which it adds for every child): the fake-hardware E2E.
    if (const char* r = getenv("THIMSY_ROOT")) o.root = r;
    bool useStore = true;
    bool deviceGiven = false, familyGiven = false;
    for (; i < argc; i++) {
        const std::string a = argv[i];
        auto value = [&](std::string* out) {
            if (i + 1 >= argc) return false;
            *out = argv[++i];
            return true;
        };
        if (a == "--disk") {
            if (!value(&o.disk)) return usage();
        } else if (a == "--root") {
            if (!value(&o.root)) return usage();
        } else if (a == "--device") {
            if (!value(&o.device)) return usage();
            deviceGiven = true;
        } else if (a == "--family") {
            if (!value(&o.family)) return usage();
            familyGiven = true;
        } else if (a == "--no-store") {
            useStore = false;
        } else {
            return usage();
        }
    }

    std::unique_ptr<ConfigStore> store;
    if (useStore) {
        std::string err;
        store = ConfigStore::open(ConfigStore::defaultRoots(), &err);
        if (!store) fprintf(stderr, "thimsy-update: no config store (%s); no progress keys\n", err.c_str());
    }
    if (store) {
        if (!deviceGiven) o.device = store->get("ro.thimsy.device.id");
        if (!familyGiven) o.family = store->get("ro.thimsy.family");
    }
    o.log = [](const std::string& line) { fprintf(stderr, "thimsy-update: %s\n", line.c_str()); };
    ConfigStore* st = store.get();
    o.progress = [st](const std::string& state, int pct) {
        if (!st) return;
        st->set(kStateKey, state);
        st->set(kProgressKey, std::to_string(pct));
    };

    if (cmd == "status") {
        fputs(status(o).c_str(), stdout);
        return 0;
    }
    Outcome out;
    if (cmd == "check") {
        out = check(o, file, true);
    } else if (cmd == "apply") {
        out = thimsy::update::apply(o, file);
    } else if (cmd == "commit") {
        out = commit(o);
    } else {
        out = settle(o);
    }
    if (!out.ok) {
        fprintf(stderr, "thimsy-update: %s failed (%s): %s\n", cmd.c_str(), out.reason.c_str(), out.detail.c_str());
        if (st && (cmd == "apply" || cmd == "commit")) st->set(kStateKey, fit("failed:" + out.reason));
        return 1;
    }
    if (st && (out.reason == "installed" || out.reason == "rolled-back")) {
        st->set(kResultKey, fit(out.reason + ":" + out.version));
        st->set(kStateKey, "");
        st->set(kProgressKey, "");
    }
    printf("%s%s%s\n", out.reason.empty() ? "ok" : out.reason.c_str(), out.version.empty() ? "" : " ",
           out.version.c_str());
    return 0;
}
