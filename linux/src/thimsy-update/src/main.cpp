// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-update: System Update from an update file on storage media (linux/docs/update.md).
//
//   thimsy-update check FILE     is the file for this unit, and whole? (reads all of it)
//   thimsy-update apply FILE     prepare it on the games drive: the next start installs it
//   thimsy-update commit         on a start on trial that has proved itself: keep the new system
//   thimsy-update settle         at Nano's first frame on any other start: say how an update ended, tidy up
//   thimsy-update programs FILE GROUP   get the programs of a group ("*": all) back from an update file
//   thimsy-update status         the card's halves and the record, as key=value lines
//   thimsy-update blank CARD     put a record that says "no update" twice on a card image (the image build)
//   thimsy-update rebuild FILE OLD OUT   write the system the file gives, over the system in OLD, to OUT
//                                (linux/tools/release_update.py checks a release's step file with it)
//
// Options: --without-backup (apply: keep no copy of the old system), --disk PATH (default
// /dev/<BOOT_DISK> of /run/thimsy/bootdisk), --games DIR (default: where the boot card's games drive is
// mounted), --root DIR (a prefix for /run, /sys, /proc, /storage, /usr and /dev: the tests; default
// THIMSY_ROOT, which thimsy-session sets for its children under --root), --device ID, --family NAME and
// --version V (default ro.thimsy.device.id, ro.thimsy.family and ro.thimsy.version from the config store),
// --no-store (write no keys).
//
// The keys it writes (linux/docs/session.md, "Shared runtime keys"): sys.thimsy.update.state
// ("checking", "writing", "verifying", "ready", "committing", "failed:<reason>"),
// sys.thimsy.update.progress (0 to 100, written when the percentage changes) and, after commit or
// settle, sys.thimsy.update.result ("installed:", "rolled-back:" or "not-installed:<version>"). "programs" writes
// sys.thimsy.programs.state alone ("copying:<percent>", "done", "failed:<reason>"). The session's
// Update module starts it (thimsy-session's src/modules/Update.cpp); a person can run it too.
//
// Exit status: 0 done (or nothing to do), 1 the step failed (the reason is in the state key and on
// stderr), 2 a usage error, 3 (commit, settle) done, but the update's files are still on the games drive,
// which is not mounted yet: settle deletes them once it is.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "BlockMap.h"
#include "Hash.h"
#include "Record.h"
#include "Updater.h"
#include "thimsy/config.h"

using thimsy::ConfigStore;
using namespace thimsy::update;

namespace {

constexpr const char* kStateKey = "sys.thimsy.update.state";
constexpr const char* kProgressKey = "sys.thimsy.update.progress";
constexpr const char* kResultKey = "sys.thimsy.update.result";
constexpr const char* kProgramsKey = "sys.thimsy.programs.state";
constexpr int kFilesLeft = 3;   // an exit status; the session's Update module has it too

int usage() {
    fprintf(stderr,
            "usage: thimsy-update {check FILE | apply FILE | commit | settle | status | blank CARD |\n"
            "       programs FILE GROUP | rebuild FILE OLD OUT}\n"
            "       [--without-backup] [--disk PATH] [--games DIR] [--root DIR] [--device ID] [--family NAME]\n"
            "       [--version V] [--no-store]\n");
    return 2;
}

int rebuild(const std::string& file, const std::string& oldPath, const std::string& outPath) {
    UpdateFile u;
    Disk old, out;
    std::string err;
    const int fd = open(outPath.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (!openUpdateFile(file, &u, &err) || !old.open(oldPath, false, &err) || !out.adopt(fd, outPath, true, &err)) {
        fprintf(stderr, "thimsy-update: %s\n", err.c_str());
        return 1;
    }
    if (!u.m.whole && old.size() < u.m.fromSize) {
        fprintf(stderr, "thimsy-update: %s is not the system the file starts from\n", oldPath.c_str());
        return 1;
    }
    const SystemReader from(u.map, &old, u.file.get(), u.blocksOffset, u.m.rootSize);
    std::vector<uint8_t> buf(1u << 20);
    Sha256 sha;
    for (uint64_t at = 0; at < from.size();) {
        const size_t n = (size_t)std::min<uint64_t>(buf.size(), from.size() - at);
        if (!from.read(at, buf.data(), n, &err) || !out.write(at, buf.data(), n, &err)) {
            fprintf(stderr, "thimsy-update: %s\n", err.c_str());
            return 1;
        }
        sha.update(buf.data(), n);
        at += n;
    }
    if (sha.hex() == u.m.rootSha) return 0;
    fprintf(stderr, "thimsy-update: the system made from %s and %s is not the manifest's\n", file.c_str(), oldPath.c_str());
    return 1;
}

// A store value within the 91-byte limit.
std::string fit(const std::string& v) { return v.size() <= thimsy::kMaxValueLength ? v : v.substr(0, thimsy::kMaxValueLength); }

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    if (cmd == "rebuild") return argc == 5 ? rebuild(argv[2], argv[3], argv[4]) : usage();
    std::string file, group;
    int i = 2;
    if (cmd == "check" || cmd == "apply" || cmd == "blank") {
        if (argc < 3 || argv[2][0] == '-') return usage();
        file = argv[2];
        i = 3;
    } else if (cmd == "programs") {
        if (argc < 4 || argv[2][0] == '-') return usage();
        file = argv[2];
        group = argv[3];
        i = 4;
    } else if (cmd != "commit" && cmd != "settle" && cmd != "status") {
        return usage();
    }
    Options o;
    // The session's --root (THIMSY_ROOT, which it adds for every child): the fake-hardware E2E.
    if (const char* r = getenv("THIMSY_ROOT")) o.root = r;
    bool useStore = true;
    bool deviceGiven = false, familyGiven = false, versionGiven = false;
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
        } else if (a == "--games") {
            if (!value(&o.games)) return usage();
        } else if (a == "--version") {
            if (!value(&o.version)) return usage();
            versionGiven = true;
        } else if (a == "--without-backup") {
            o.withoutBackup = true;
        } else if (a == "--no-store") {
            useStore = false;
        } else {
            return usage();
        }
    }

    if (cmd == "blank") {
        Disk card;
        std::string err;
        if (!card.open(file, true, &err) || !writeRecords(card, Record(), &err)) {
            fprintf(stderr, "thimsy-update: %s\n", err.c_str());
            return 1;
        }
        return 0;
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
        if (!versionGiven) o.version = store->get("ro.thimsy.version");
        o.language = store->get("persist.sys.locale");
    }
    o.log = [](const std::string& line) { fprintf(stderr, "thimsy-update: %s\n", line.c_str()); };
    ConfigStore* st = store.get();
    const bool programs = cmd == "programs";
    o.progress = [st, programs](const std::string& state, int pct) {
        if (!st) return;
        if (programs) {
            st->set(kProgramsKey, state + ":" + std::to_string(pct));
            return;
        }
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
    } else if (programs) {
        out = getPrograms(o, file, group);
        if (st) st->set(kProgramsKey, fit(out.ok ? "done" : "failed:" + out.reason));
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
    if (st && (out.reason == "installed" || out.reason == "rolled-back" || out.reason == "not-installed")) {
        st->set(kResultKey, fit(out.reason + ":" + out.version));
        st->set(kStateKey, "");
        st->set(kProgressKey, "");
    }
    printf("%s%s%s\n", out.reason.empty() ? "ok" : out.reason.c_str(), out.version.empty() ? "" : " ",
           out.version.c_str());
    return out.filesLeft ? kFilesLeft : 0;
}
