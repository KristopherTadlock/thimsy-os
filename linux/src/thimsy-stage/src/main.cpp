// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-stage: started by thimsy-session for every launch, as nano, in the launch's `stage` cgroup,
// with the launch channel on fd 3 (docs/linux/overlay.md 4.4). A supervisor in v1: it never opens the
// card. linux/src/thimsy-stage/README.md has the details; Stage.cpp the loop.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "Stage.h"

namespace {

void usage(FILE* f) {
    fprintf(f,
            "usage: thimsy-stage --display kms --def ID [--output CONNECTOR] [--rotation DEG]\n"
            "                    [--channel-fd N] [--cgroup DIR] [--launch FILE] [--overlay CMD|none]\n"
            "                    [--rescue CMD|none] [--sock PATH] [--sock-fd N] [--overlay-sock PATH]\n"
            "                    [--overlay-hb PATH] [--lease-fd N] [--sysfs DIR] [--log-dir DIR]\n"
            "                    [--no-uevents] [--verbose]\n"
            "  --channel-fd N  the launch channel (default 3)\n"
            "  --cgroup DIR    the game's cgroup (default: the sibling `game` of /proc/self/cgroup's `stage`)\n"
            "  --overlay CMD   the overlay's command line (default \"/usr/bin/thimsy-nano --overlay\")\n"
            "  --rescue CMD    the CPU Quick Menu's command line (default \"/usr/bin/thimsy-rescue\"; only with\n"
            "                  the overlay)\n"
            "  --sock-fd N     serve stage.sock on a listening socket the session bound\n"
            "  --lease-fd N    the second screen's display lease, for the overlay (Dual Screen)\n");
}

bool parseInt(const std::string& s, int* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    long v = strtol(s.c_str(), &end, 10);
    if (!end || *end != '\0' || v < -1000000 || v > 1000000) return false;
    *out = static_cast<int>(v);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    thimsy::stage::Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&](std::string* out) {
            if (i + 1 >= argc) {
                fprintf(stderr, "thimsy-stage: %s needs a value\n", a.c_str());
                return false;
            }
            *out = argv[++i];
            return true;
        };
        auto number = [&](int* out) {
            std::string v;
            if (!value(&v)) return false;
            if (!parseInt(v, out)) {
                fprintf(stderr, "thimsy-stage: %s needs a number\n", a.c_str());
                return false;
            }
            return true;
        };
        bool ok = true;
        if (a == "--display") {
            ok = value(&o.display);
        } else if (a == "--def") {
            ok = value(&o.def);
        } else if (a == "--output") {
            ok = value(&o.output);
        } else if (a == "--rotation") {
            ok = number(&o.rotation);
        } else if (a == "--channel-fd") {
            ok = number(&o.channelFd);
        } else if (a == "--cgroup") {
            ok = value(&o.cgroupDir);
        } else if (a == "--launch") {
            ok = value(&o.launchFile);
        } else if (a == "--overlay") {
            ok = value(&o.overlayCmd);
        } else if (a == "--rescue") {
            ok = value(&o.rescueCmd);
        } else if (a == "--sock") {
            ok = value(&o.sockPath);
        } else if (a == "--sock-fd") {
            ok = number(&o.sockFd);
        } else if (a == "--lease-fd") {
            ok = number(&o.leaseFd);
        } else if (a == "--overlay-sock") {
            ok = value(&o.overlaySock);
        } else if (a == "--overlay-hb") {
            ok = value(&o.overlayHb);
        } else if (a == "--sysfs") {
            ok = value(&o.sysfsRoot);
        } else if (a == "--log-dir") {
            ok = value(&o.logDir);
        } else if (a == "--no-uevents") {
            o.uevents = false;
        } else if (a == "--verbose" || a == "-v") {
            o.verbose = true;
        } else if (a == "--help" || a == "-h") {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "thimsy-stage: unknown argument %s\n", a.c_str());
            usage(stderr);
            return 2;
        }
        if (!ok) return 2;
    }
    return thimsy::stage::runStage(o);
}
