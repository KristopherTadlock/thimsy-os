// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/StorageRoom.h"

#include <sys/statvfs.h>

#include <algorithm>
#include <utility>

#include "modules/Battery.h"
#include "modules/FactoryReset.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {
namespace storageroom {

constexpr uint64_t kMiB = 1024 * 1024;

uint64_t lowLimit(uint64_t total) {
    return std::max<uint64_t>(16 * kMiB, std::min<uint64_t>(total / 20, 500 * kMiB));
}

State stateOf(const Room& room) {
    if (room.available <= kMiB) return State::Full;
    return room.available < lowLimit(room.total) ? State::Low : State::Ok;
}

State Teller::update(const Room& room, bool writeFailed) {
    if (!writeFailed && room.available >= lowLimit(room.total) / 2 * 3) told_ = State::Ok;
    const State s = writeFailed ? State::Full : stateOf(room);
    return s > told_ ? s : State::Ok;
}

void Teller::told(State s) { told_ = std::max(told_, s); }

std::string Teller::text() const {
    return told_ == State::Full ? "full" : told_ == State::Low ? "low" : "";
}

void Teller::restore(const std::string& text) {
    told_ = text == "full" ? State::Full : text == "low" ? State::Low : State::Ok;
}

}  // namespace storageroom

namespace {

using namespace storageroom;

constexpr int kLook = 1;

bool readRoom(const std::string& path, Room* room) {
    struct statvfs st;
    if (statvfs(path.c_str(), &st) != 0) return false;
    room->total = static_cast<uint64_t>(st.f_blocks) * st.f_frsize;
    room->available = static_cast<uint64_t>(st.f_bavail) * st.f_frsize;
    return true;
}

class StorageRoomModule : public Module {
 public:
    explicit StorageRoomModule(Probe probe) : probe_(std::move(probe)) {}

    const char* name() const override { return "StorageRoom"; }

    void declare(Declarations& d) override { d.watch(kWriteFailedKey); }

    bool start(Context& ctx) override {
        std::string text;
        if (ctx.sysfs().readAll("/proc/mounts", &text) && factoryreset::mountType(text, "/storage") == "tmpfs") {
            off_ = true;
            return true;
        }
        text.clear();
        if (readFile(ctx.path(kToldFile), &text)) teller_.restore(text);
        look(ctx);
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string&, const std::string& value) override {
        if (!off_ && value == "1") look(ctx);
    }

    void onLaunchEnded(Context& ctx) override {
        if (!off_) ctx.setTimerIn(kLook, kAfterLaunchMs);
    }

    void onTimer(Context& ctx, int) override { look(ctx); }

 private:
    void look(Context& ctx) {
        ctx.setTimerIn(kLook, kPollMs);
        // A key that says a write failed stays set over a game, and is taken back once it has counted.
        if (ctx.gamePgid() > 0) return;
        const bool failed = ctx.store().get(kWriteFailedKey) == "1";
        Room room;
        if (!probe_(ctx.path("/storage"), &room) || room.total == 0) return;
        const std::string before = teller_.text();
        const State say = teller_.update(room, failed);
        if (say != State::Ok) {
            ctx.log("internal storage: " + std::to_string(room.available / 1024) + " kB of " +
                    std::to_string(room.total / 1024) + " kB free" + (failed ? ", a setting was not saved" : ""));
            if (!writeNanoNotice(ctx, say == State::Full ? kFullNotice : kLowNotice, "", kShownMs)) return;
            teller_.told(say);
        }
        if (failed) ctx.store().set(kWriteFailedKey, "");
        if (teller_.text() == before) return;
        std::string err;
        if (!writeFileAtomic(ctx.path(kToldFile), teller_.text(), AtomicWriteOptions{0644, false}, &err)) {
            ctx.log("cannot keep what was told: " + err);
        }
    }

    Probe probe_;
    Teller teller_;
    bool off_ = false;   // /storage is a tmpfs
};

}  // namespace

std::unique_ptr<Module> makeStorageRoomModule(storageroom::Probe probe) {
    return std::unique_ptr<Module>(new StorageRoomModule(std::move(probe)));
}

std::unique_ptr<Module> makeStorageRoomModule() { return makeStorageRoomModule(readRoom); }

}  // namespace session
}  // namespace thimsy
