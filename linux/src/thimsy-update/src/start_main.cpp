// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-start: /init of the start system (linux/docs/update.md, "The start system"), the small EROFS in
// the card's boot entry that U-Boot starts when the record says so. It is the only program there: static,
// process 1, no shell and no module. It finds the card this start is about, mounts the games drive to read
// it, does the update's next step (Starter.h), shows how far it is and restarts.
//
// It reads /start.conf (tools/card_image.py start: device, layout, rotation), /pictures/<w>x<h>.pack
// (nano-bootpack --start) and of the kernel command line only thimsy.start=<the record's nonce>. The
// buttons do nothing; the text says not to switch off. Its log goes to the kernel's.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "NanoBacklight.h"
#include "NanoLocaleCode.h"
#include "Power.h"
#include "Starter.h"
#include "Text.h"
#include "splash/StartScreen.h"

using namespace thimsy::update;

namespace {

constexpr int kBatteryFloor = 15;                       // percent, without a charger
constexpr int64_t kCardWaitMs = 5000, kScreenWaitMs = 5000;
constexpr int64_t kGiveUpMs = 5 * 60 * 1000;            // a text nobody answers: the battery is not emptied
constexpr int64_t kStuckMs = 3 * 60 * 1000;             // no progress for this long: the watchdog may restart
constexpr int kBacklight = 128;                         // of 255
#ifndef MS_NOSYMFOLLOW
#define MS_NOSYMFOLLOW 256
#endif

int gLog = -1;
std::atomic<int64_t> gAlive{0};   // when the work last moved on

int64_t nowMs() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void sleepMs(int64_t ms) {
    struct timespec t = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000000};
    nanosleep(&t, nullptr);
}

void say(const std::string& line) {
    const std::string s = "<5>thimsy-start: " + line + "\n";
    if (gLog >= 0 && write(gLog, s.data(), s.size()) < 0) return;
}

// The watchdog, fed as long as the work moves on, and closed as it wants before a restart.
class Watchdog {
 public:
    void start() {
        fd_ = open("/dev/watchdog", O_WRONLY | O_CLOEXEC);
        if (fd_ < 0) return;
        std::thread([this] {
            while (!stop_) {
                if (nowMs() - gAlive < kStuckMs && write(fd_, "1", 1) < 0) return;
                sleepMs(1000);
            }
        }).detach();
    }
    void end() {
        stop_ = true;
        if (fd_ >= 0 && write(fd_, "V", 1) == 1) close(fd_);
    }

 private:
    int fd_ = -1;
    std::atomic<bool> stop_{false};
};

const char* keyOf(Say what) {
    switch (what) {
        case Say::Checking: return "check";
        case Say::Installing: return "install";
        case Say::Verifying: return "verify";
        case Say::PuttingBack: return "back";
        case Say::LowBattery: return "battery";
        case Say::CardBad: return "card";
        case Say::OtherCard: return "other";
        case Say::NeedFile: return "file";
    }
    return "";
}

class Screen {
 public:
    void open(int rotation) {
        rotation_ = rotation;
        const int64_t until = nowMs() + kScreenWaitMs;
        while ((fd_ = ::open("/dev/fb0", O_RDWR | O_CLOEXEC)) < 0 && nowMs() < until) sleepMs(20);
        if (fd_ < 0) return say("no screen");
        if (ioctl(fd_, FBIOGET_VSCREENINFO, &var_) != 0 || ioctl(fd_, FBIOGET_FSCREENINFO, &fix_) != 0 ||
            var_.bits_per_pixel != 32 || var_.red.offset != 16 || var_.green.offset != 8 || var_.blue.offset != 0 ||
            var_.xres == 0 || var_.yres == 0 || fix_.line_length < var_.xres * 4) {
            say("the screen has other pixels than this program writes");
            fd_ = -1;
            return;
        }
        const bool side = rotation == 90 || rotation == 270;
        const std::string size = std::to_string(side ? var_.yres : var_.xres) + "x" + std::to_string(side ? var_.xres : var_.yres);
        if (!pack_.load("/pictures/" + size + ".pack")) {
            say("no picture for " + size);
            if (DIR* d = opendir("/pictures")) {
                while (const struct dirent* e = readdir(d))
                    if (e->d_name[0] != '.' && pack_.load(std::string("/pictures/") + e->d_name)) break;
                closedir(d);
            }
        }
        frame_.resize((size_t)var_.xres * var_.yres * 4);
    }

    void language(const std::string& locale) { lang_ = android::nanolocale::i18nCodeForLocale(locale); }

    void show(Say what, int percent, const std::string& file = std::string()) {
        const bool step = what == Say::Checking || what == Say::Installing || what == Say::Verifying || what == Say::PuttingBack;
        nanoboot::StartView v;
        v.text = keyOf(what);
        v.percent = step ? std::max(0, percent) : -1;
        v.file = file;
        const std::string now = v.text + "/" + std::to_string(v.percent) + "/" + file;
        if (now == shown_) return;
        if (v.text != text_) say(now);
        shown_ = now;
        text_ = v.text;
        if (fd_ < 0) return;
        nanoboot::Surface s;
        s.pixels = frame_.data();
        s.w = (int)var_.xres;
        s.h = (int)var_.yres;
        s.pitch = (size_t)var_.xres * 4;
        nanoboot::paintStart(pack_, s, rotation_, lang_, v);
        const off_t origin = (off_t)var_.yoffset * fix_.line_length + (off_t)var_.xoffset * 4;
        for (int y = 0; y < s.h; y++) {
            const char* row = (const char*)frame_.data() + (size_t)y * s.pitch;
            if (pwrite(fd_, row, s.pitch, origin + (off_t)y * fix_.line_length) < 0) break;
        }
        if (!lit_) {
            lit_ = true;
            ioctl(fd_, FBIOBLANK, FB_BLANK_UNBLANK);
            android::nanobl::nanoBacklightSet(kBacklight);
        }
    }

 private:
    int fd_ = -1, rotation_ = 0;
    struct fb_var_screeninfo var_ = {};
    struct fb_fix_screeninfo fix_ = {};
    nanoboot::BootPack pack_;
    std::vector<uint8_t> frame_;
    std::string lang_ = "en", shown_, text_;
    bool lit_ = false;
};

// The whole disks the kernel has, but none that cannot be a card.
std::vector<std::string> disks() {
    std::vector<std::string> out;
    if (DIR* d = opendir("/sys/block")) {
        while (const struct dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n[0] == '.' || n.compare(0, 4, "loop") == 0 || n.compare(0, 3, "ram") == 0 || n.compare(0, 4, "zram") == 0 ||
                n.compare(0, 3, "mtd") == 0 || n.find("boot") != std::string::npos || n.find("rpmb") != std::string::npos) {
                continue;
            }
            out.push_back("/dev/" + n);
        }
        closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// The node of a disk's partition ("" for none).
std::string partOf(const std::string& disk, int number) {
    const std::string dir = "/sys/block/" + disk.substr(disk.rfind('/') + 1);
    std::string out;
    if (DIR* d = opendir(dir.c_str())) {
        while (const struct dirent* e = readdir(d)) {
            if (e->d_name[0] != '.' && firstLine(readSmall(dir + "/" + e->d_name + "/partition")) == std::to_string(number))
                out = std::string("/dev/") + e->d_name;
        }
        closedir(d);
    }
    return out;
}

// Read only: nothing here writes a filesystem, and one that is not clean is left as it is.
bool mountGames(const std::string& node) {
    const unsigned long flags = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_NOATIME;
    for (const char* type : {"exfat", "vfat", "ext4"}) {
        const char* data = strcmp(type, "ext4") == 0 ? "noload" : nullptr;
        if (mount(node.c_str(), "/games", type, flags | MS_NOSYMFOLLOW, data) == 0) return true;
        if (errno == EINVAL && mount(node.c_str(), "/games", type, flags, data) == 0) return true;
    }
    say(node + " cannot be mounted: " + strerror(errno));
    return false;
}

Watchdog gWatchdog;

[[noreturn]] void leave(int how) {
    umount2("/games", MNT_DETACH);
    sync();
    gWatchdog.end();
    reboot(how);
    for (;;) pause();
}

// A text that waits for the player: the device goes off by itself after a while.
[[noreturn]] void waitThenOff() {
    for (const int64_t until = nowMs() + kGiveUpMs; nowMs() < until; sleepMs(1000)) gAlive = nowMs();
    say("switching off");
    leave(RB_POWER_OFF);
}

}  // namespace

int main() {
    // The kernel mounts /dev itself (DEVTMPFS_MOUNT); a second time is refused, which is no fault.
    mount("dev", "/dev", "devtmpfs", MS_NOSUID, nullptr);
    mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr);
    mount("sys", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr);
    gLog = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    gAlive = nowMs();
    gWatchdog.start();

    const std::string conf = readSmall("/start.conf");
    StartOptions o;
    o.device = valueOf(conf, "device");
    o.layout = valueOf(conf, "layout");
    const uint32_t nonce = (uint32_t)strtoul(wordOf(readSmall("/proc/cmdline"), "thimsy.start").c_str(), nullptr, 16);
    say(o.device + ", card layout " + o.layout);
    Screen screen;
    screen.open(atoi(valueOf(conf, "rotation").c_str()));

    // The one card whose record this start is about. A second one with the same record is a copy of it:
    // which of the two U-Boot started from cannot be told, so neither is written.
    std::string language;
    std::vector<std::string> cards;
    const int64_t began = nowMs();
    while ((cards = cardsOf(disks(), nonce, &language)).size() != 1) {
        gAlive = nowMs();
        if (nowMs() - began > kGiveUpMs) leave(RB_POWER_OFF);
        if (nowMs() - began > kCardWaitMs) {
            screen.language(language);
            screen.show(Say::OtherCard, -1);
            sleepMs(1000);
        } else {
            sleepMs(50);
        }
    }
    o.disk = cards[0];
    screen.language(language);
    screen.show(Say::Checking, 0);
    std::string games;
    for (const int64_t until = nowMs() + 1000; (games = partOf(o.disk, 6)).empty() && nowMs() < until;) sleepMs(50);
    if (!games.empty() && mountGames(games)) o.games = "/games";
    say("the card is " + o.disk + ", the games drive " + (o.games.empty() ? "none" : games));

    o.log = say;
    o.say = [&](Say what, int percent) {
        gAlive = nowMs();
        if (what != Say::NeedFile) screen.show(what, percent);
    };
    o.waitForPower = [&] {
        while (readPower("").tooLow(kBatteryFloor)) {
            gAlive = nowMs();
            screen.show(Say::LowBattery, -1);
            sleepMs(1000);
        }
    };
    const StartEnd end = startSystem(o);
    if (end.what == StartEnd::Restart) {
        say("done, restarting");
        leave(RB_AUTOBOOT);
    }
    screen.show(end.what == StartEnd::CardBad ? Say::CardBad : Say::NeedFile, -1, end.file);
    waitThenOff();
}
