// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/DeepSleepGuard.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <sstream>

#include "io/Proc.h"
#include "modules/Battery.h"
#include "modules/FactoryReset.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {
namespace {

constexpr int kLowPercent = 10;
constexpr int64_t kLongSleepS = 24 * 3600;
constexpr size_t kNoteMax = 1024;

bool low(int percent) { return percent >= 0 && percent <= kLowPercent; }

// Whether the battery may have run out in the sleep that wrote the note.
bool mayHaveRunOut(const DeepNote& then, const DeepNote& now) {
    if (low(then.percent) || low(now.percent)) return true;
    if (then.rtc < 0 || now.rtc < 0) return false;
    // Back: the clock lost its power too.
    return now.rtc < then.rtc || now.rtc - then.rtc > kLongSleepS;
}

std::string oneLine(std::string s) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    return s;
}

// In store()'s child, so system calls only: text in tmp, on the card, then under its name.
bool putFile(const char* tmp, const char* file, const std::string& text) {
    unlink(tmp);
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    return fd >= 0 && write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size()) && fsync(fd) == 0 &&
           rename(tmp, file) == 0;
}

}  // namespace

std::string deepNoteText(const DeepNote& n) {
    switch (n.kind) {
        case DeepNote::Kind::None: return "";
        case DeepNote::Kind::Asleep:
            return "asleep " + std::to_string(n.percent) + " " + std::to_string(n.rtc) + " " +
                   (n.doubted ? "1" : "0") + " " + (n.boot.empty() ? "-" : n.boot) + " " + oneLine(n.image) + "\n";
        case DeepNote::Kind::Doubt: return "doubt " + oneLine(n.image) + "\n";
        case DeepNote::Kind::Off:
        case DeepNote::Kind::Damaged: return "off " + oneLine(n.image) + "\n";
    }
    return "";
}

DeepNote parseDeepNote(const std::string& text) {
    DeepNote n;
    if (text.empty()) return n;
    n.kind = DeepNote::Kind::Damaged;
    if (text.back() != '\n') return n;   // cut short
    std::istringstream in(text.substr(0, text.size() - 1));
    std::string kind;
    if (!std::getline(in, kind, ' ')) return n;
    if (kind == "asleep") {
        std::string percent, rtc, doubted;
        int64_t p = 0;
        if (!std::getline(in, percent, ' ') || !std::getline(in, rtc, ' ') || !std::getline(in, doubted, ' ') ||
            !std::getline(in, n.boot, ' ') || !parseInt64(percent, &p) || p < -1 || p > 100 ||
            !parseInt64(rtc, &n.rtc) || (doubted != "0" && doubted != "1"))
            return n;
        n.percent = static_cast<int>(p);
        n.doubted = doubted == "1";
        if (n.boot == "-") n.boot.clear();
        n.kind = DeepNote::Kind::Asleep;
    } else if (kind == "doubt") {
        n.kind = DeepNote::Kind::Doubt;
    } else if (kind == "off") {
        n.kind = DeepNote::Kind::Off;
    } else {
        return n;
    }
    std::getline(in, n.image);
    return n;
}

DeepNote judgeDeepNote(const DeepNote& found, const DeepNote& now, bool proven) {
    using Kind = DeepNote::Kind;
    DeepNote out;
    out.image = now.image;
    switch (found.kind) {
        case Kind::None: return out;
        case Kind::Damaged: out.kind = Kind::Off; return out;   // written for a deep sleep, so one is in doubt
        default: break;
    }
    if (found.image != now.image) return out;   // another image: its kernel gets its own try
    if (found.kind == Kind::Asleep) {
        if (!found.boot.empty() && found.boot == now.boot) {
            // The device woke, and the session ended before it took the note away.
            out.kind = found.doubted ? Kind::Doubt : Kind::None;
        } else {
            out.kind = proven && !found.doubted && mayHaveRunOut(found, now) ? Kind::Doubt : Kind::Off;
        }
        return out;
    }
    out.kind = found.kind;
    return out;
}

DeepNote DeepSleepGuard::here() const {
    DeepNote n;
    n.image = oneLine(image_);
    n.percent = readSupplies(sysfs_).percent;
    sysfs_.readLine("/proc/sys/kernel/random/boot_id", &n.boot);
    std::string s;
    if (!sysfs_.readLine("/sys/class/rtc/rtc0/since_epoch", &s) || !parseInt64(s, &n.rtc)) n.rtc = -1;
    return n;
}

std::string DeepSleepGuard::start(const Sysfs& sysfs, const std::string& image, int waitMs) {
    sysfs_ = sysfs;
    image_ = image;
    waitMs_ = waitMs;
    open_ = armed_ = turnedOff_ = proven_ = false;
    rest_ = DeepNote();
    std::string mounts;
    readFile(sysfs_.path("/proc/mounts"), &mounts);
    kept_ = factoryreset::mountType(mounts, "/storage") != "tmpfs";
    if (!kept_) return "deep sleep: not on this start, whose /storage is not kept: s2idle";

    std::string text;
    proven_ = readRegularFile(sysfs_.path(kDeepSleepProof), &text, kNoteMax) && text == oneLine(image_) + "\n";
    text.clear();
    DeepNote found;
    if (readRegularFile(sysfs_.path(kDeepSleepNote), &text, kNoteMax)) {
        found = parseDeepNote(text);
        if (text.empty()) found.kind = DeepNote::Kind::Damaged;
    } else if (errno != ENOENT && errno != ENOTDIR) {
        found.kind = DeepNote::Kind::Damaged;
    }
    if (found.kind == DeepNote::Kind::None) return "";   // as nearly every start: nothing more is read
    rest_ = judgeDeepNote(found, here(), proven_);
    if (deepNoteText(rest_) != text || found.kind == DeepNote::Kind::Damaged) {
        const pid_t pid = store(rest_);
        int st = 0;
        // Not on the card in time, or not at all: this start still keeps to it, and the next one
        // finds the old note and comes to the same end.
        if (pid > 0 && !waitChild(pid, waitMs_, &st)) child_ = pid;
    }
    turnedOff_ = rest_.kind == DeepNote::Kind::Off && found.kind != DeepNote::Kind::Off;
    switch (rest_.kind) {
        case DeepNote::Kind::Off:
            return std::string(found.kind == DeepNote::Kind::Off
                                   ? "deep sleep: off since one did not wake on this image"
                                   : "deep sleep: the last one did not end in a wake") +
                   ": s2idle until another image is installed or " + kDeepSleepNote + " is removed";
        case DeepNote::Kind::Doubt:
            return "deep sleep: the last one did not end in a wake, but the battery may have run out: tried once more";
        default: return "";
    }
}

bool DeepSleepGuard::arm(std::string* why) {
    int st = 0;
    if (child_ > 0) {   // the last removal
        if (!waitChild(child_, waitMs_, &st)) {
            *why = "the card does not answer";
            return false;
        }
        child_ = 0;
    }
    DeepNote n = here();
    n.kind = DeepNote::Kind::Asleep;
    n.doubted = rest_.kind == DeepNote::Kind::Doubt;
    open_ = true;
    const pid_t pid = store(n);
    if (pid <= 0) {
        *why = "no process to write it";
    } else if (!waitChild(pid, waitMs_, &st)) {
        kill(pid, SIGKILL);
        child_ = pid;
        *why = "the card does not answer";
    } else if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        *why = "the card does not take it";
    } else {
        armed_ = true;
    }
    return armed_;
}

void DeepSleepGuard::woke(bool slept) {
    if (!open_) return;
    const bool back = armed_ && slept;
    if (back) rest_ = DeepNote();   // a deep sleep that came back
    open_ = armed_ = false;
    const pid_t pid = store(rest_, back && !proven_);
    if (pid <= 0) return;
    child_ = pid;
    if (back) proven_ = true;
}

pid_t DeepSleepGuard::store(const DeepNote& note, bool proof) {
    const std::string text = deepNoteText(note);
    const std::string file = sysfs_.path(kDeepSleepNote);
    const std::string dir = file.substr(0, file.rfind('/'));
    const std::string tmp = file + ".new";
    const std::string proofText = oneLine(image_) + "\n", proofFile = sysfs_.path(kDeepSleepProof);
    const pid_t pid = fork();
    if (pid != 0) return pid;
    // System calls only from here. The folder is root's own (S00base), where nano can make no name.
    closeInherited();
    const int d = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    if (d < 0 || fstat(d, &st) != 0 || st.st_uid != geteuid() || (st.st_mode & 022) != 0) _exit(1);
    if (text.empty()) {
        if (unlink(file.c_str()) != 0 && errno != ENOENT) _exit(1);
    } else if (!putFile(tmp.c_str(), file.c_str(), text)) {
        _exit(1);
    }
    if (proof && !putFile(tmp.c_str(), proofFile.c_str(), proofText)) _exit(1);
    _exit(fsync(d) == 0 ? 0 : 1);
}

}  // namespace session
}  // namespace thimsy
