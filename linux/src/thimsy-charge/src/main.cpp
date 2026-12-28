// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-charge: the charge screen of a device a charger switched on (README.md; DECISIONS.md
// CU-CHARGE-SCREEN). thimsy-session's Charge module starts it instead of Nano and reads its exit
// code (core/Args.h): 0 when Power was held (the normal boot goes on), 3 when the charger stayed out
// (power off), 1 when it could not show the screen (the session boots on).
//
// One thread and one poll(): the power key's devices, the uevent socket, and a timeout to the
// core's next deadline. Nothing runs between those: with the panel off the program sleeps until a
// key, a uevent or the 30 s read (or, with --suspend, the device suspends until the RTC alarm).
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <climits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/Args.h"
#include "core/Charge.h"
#include "core/Picture.h"
#include "core/Supply.h"
#include "io/Display.h"
#include "io/Keys.h"
#include "io/Power.h"
#include "io/Uevents.h"

using namespace thimsy::charge;

namespace {

volatile sig_atomic_t gStop = 0;

void onSignal(int) { gStop = 1; }

// CLOCK_BOOTTIME in ms: a suspend counts, so a deadline set before it is not pushed back.
Ms bootNow() {
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return static_cast<Ms>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// One line in the log the session gives it (/run/thimsy/log/charge.log).
void say(const std::string& msg) { fprintf(stderr, "thimsy-charge: %s\n", msg.c_str()); }

std::string describe(const Reading& r) {
    std::string d = r.known() ? std::to_string(r.percent) + "%" : std::string("battery unknown");
    if (!r.status.empty()) d += ", " + r.status;
    d += r.online ? ", on outside power" : ", no outside power";
    return d;
}

class App {
 public:
    App(const Args& args, std::string root) : args_(args), root_(std::move(root)), core_(args.config) {}

    int run() {
        std::string err;
        display_ = Display::open(root_, args_.card, &err);
        if (!display_) {
            say("no panel: " + err);
            return kExitError;
        }
        say("panel " + display_->name() + ", " + std::to_string(display_->width()) + "x" +
            std::to_string(display_->height()) + ", rotation " + std::to_string(args_.rotation));
        if (!keys_.open(root_, args_.powerKey, &err)) {
            // With no power key nobody could start the device from here: boot on instead.
            say("no power key: " + err);
            return kExitError;
        }
        if (!uevents_.open(&err)) say(err + "; the supplies are read every 30 s only");

        const Reading first = readSupply(root_);
        say("start: " + describe(first));
        apply(core_.start(bootNow(), first));
        // Held since before the key was opened: its 2 s run from here.
        if (keys_.downAtOpen()) apply(core_.powerKey(bootNow(), true));
        while (core_.exited() == Exit::None && !gStop && !failed_) {
            if (core_.shouldSuspend()) suspend();
            waitAndHandle();
        }
        return finish();
    }

 private:
    void suspend() {
        std::string err;
        const Ms wait = core_.nextDeadline() - bootNow();
        if (!suspendFor(root_, static_cast<long>((wait + 999) / 1000), &err)) {
            say("no suspend: " + err + "; staying up from now on");
            core_.disableSuspend();
            return;
        }
        // Back from the suspend: what changed meanwhile (a key's press waits in its queue).
        apply(core_.supply(bootNow(), readSupply(root_)));
    }

    void waitAndHandle() {
        std::vector<struct pollfd> fds;
        for (int fd : keys_.fds()) fds.push_back(pollfd{fd, POLLIN, 0});
        if (uevents_.fd() >= 0) fds.push_back(pollfd{uevents_.fd(), POLLIN, 0});
        const Ms deadline = core_.nextDeadline();
        int timeout = -1;
        if (deadline != kNever) {
            const Ms left = deadline - bootNow();
            timeout = left <= 0 ? 0 : static_cast<int>(left > INT_MAX ? INT_MAX : left);
        }
        const int n = poll(fds.data(), fds.size(), timeout);
        if (n < 0 && errno != EINTR) {
            say(std::string("poll: ") + strerror(errno));
            failed_ = true;
            return;
        }
        const Ms now = bootNow();
        for (const struct pollfd& p : fds) {
            if (!(p.revents & (POLLIN | POLLERR | POLLHUP | POLLNVAL))) continue;
            if (p.fd == uevents_.fd()) {
                if (uevents_.drainPowerSupply()) apply(core_.supply(now, readSupply(root_)));
                continue;
            }
            // A key device in error or gone stays readable for poll() forever: read what it still
            // has, then drop it, or the loop would spin.
            const bool ok = !(p.revents & POLLNVAL) &&
                            keys_.read(p.fd, [&](bool down) { apply(core_.powerKey(now, down)); });
            if (!ok || (p.revents & (POLLERR | POLLHUP))) {
                say("power key device " + std::to_string(p.fd) + " failed: dropped");
                keys_.drop(p.fd);
            }
        }
        if (keys_.fds().empty() && !failed_ && core_.exited() == Exit::None) {
            // As with no power key at the start: nobody could start the device from here.
            say("no power key left");
            failed_ = true;
            return;
        }
        apply(core_.tick(bootNow()));
    }

    void apply(const Output& o) {
        if (o.exit != Exit::None || failed_) return;
        if (o.screenChanged) {
            std::string err;
            if (o.screenOn) {
                draw();
                if (!display_->on(&err)) {
                    say(err);
                    failed_ = true;
                    return;
                }
                setBacklightPower(root_, true);
            } else {
                setBacklightPower(root_, false);
                if (!display_->off(&err)) say(err);
            }
        } else if (o.redraw && core_.screenOn()) {
            draw();
        }
        if (o.readSupplies) apply(core_.supply(bootNow(), readSupply(root_)));
    }

    void draw() {
        Canvas c(display_->pixels(), display_->width(), display_->height(), display_->stridePixels(), args_.rotation);
        drawChargeScreen(c, core_.reading());
    }

    int finish() {
        std::string err;
        switch (core_.exited()) {
            case Exit::Boot:
                // The panel and its backlight on for Nano, which draws over this frame.
                draw();
                if (!display_->on(&err)) say(err);
                setBacklightPower(root_, true);
                say("Power held: the normal boot goes on (" + describe(core_.reading()) + ")");
                return kExitBoot;
            case Exit::PowerOff:
                say("the charger stayed out: powering off (" + describe(core_.reading()) + ")");
                return kExitPowerOff;
            case Exit::None:
                break;
        }
        // Stopped (SIGTERM from the session) or failed: the backlight back on for whatever comes next.
        setBacklightPower(root_, true);
        say(gStop ? "stopped" : "failed: the session boots on");
        return kExitError;
    }

    Args args_;
    std::string root_;
    ChargeCore core_;
    std::unique_ptr<Display> display_;
    PowerKeys keys_;
    UeventSocket uevents_;
    bool failed_ = false;
};

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv, argv + argc);
    Args a;
    std::string err;
    if (!parseArgs(args, &a, &err)) {
        say(err);
        return kExitUsage;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, nullptr);   // no SA_RESTART: poll() returns EINTR
    sigaction(SIGINT, &sa, nullptr);
    signal(SIGPIPE, SIG_IGN);
    const char* root = getenv("THIMSY_ROOT");
    App app(a, root ? root : "");
    return app.run();
}
