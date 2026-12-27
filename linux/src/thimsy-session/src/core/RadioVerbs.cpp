// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/RadioVerbs.h"

namespace thimsy {
namespace session {
namespace radios {

bool validIface(const std::string& name) {
    if (name.empty() || name.size() > 15) return false;
    if (name[0] == '.' || name[0] == '-') return false;
    for (char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool validNetId(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    for (char c : id) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool wifiName(const std::string& name) {
    return name.size() > 4 && name.compare(0, 4, "wlan") == 0 &&
           name.find_first_not_of("0123456789", 4) == std::string::npos;
}

bool parse(const std::string& prefix, const std::string& arg, Job* job, std::string* err) {
    Job j;
    if (prefix == "wifi:") {
        if (arg == "on") {
            j.kind = Job::Kind::WifiOn;
        } else if (arg == "off") {
            j.kind = Job::Kind::WifiOff;
        } else if (arg == "follow") {
            j.kind = Job::Kind::WifiFollow;
        } else if (arg.compare(0, 6, "apply:") == 0) {
            const std::string rest = arg.substr(6);
            const size_t colon = rest.find(':');
            if (colon == std::string::npos) {
                if (err) *err = "wifi:apply takes <iface>:<id>";
                return false;
            }
            j.kind = Job::Kind::WifiApply;
            j.iface = rest.substr(0, colon);
            j.id = rest.substr(colon + 1);
            if (!validIface(j.iface)) {
                if (err) *err = "bad interface name";
                return false;
            }
            if (!validNetId(j.id)) {
                if (err) *err = "bad network id";
                return false;
            }
        } else {
            if (err) *err = "wifi takes on, off or apply";
            return false;
        }
    } else if (prefix == "bt:") {
        if (arg == "on") {
            j.kind = Job::Kind::BtOn;
        } else if (arg == "off") {
            j.kind = Job::Kind::BtOff;
        } else {
            if (err) *err = "bt takes on or off";
            return false;
        }
    } else {
        if (err) *err = "not a radio verb";
        return false;
    }
    *job = j;
    return true;
}

std::vector<std::string> argvFor(const Job& job, const std::string& root) {
    switch (job.kind) {
        case Job::Kind::WifiOn: return {"/bin/sh", root + kNetScript, "start"};
        case Job::Kind::WifiOff: return {"/bin/sh", root + kNetScript, "stop"};
        case Job::Kind::WifiFollow: return {"/bin/sh", root + kNetScript, "follow"};
        case Job::Kind::WifiApply: return {"/bin/sh", root + kWpaAction, job.iface, "APPLY", job.id};
        case Job::Kind::BtOn: return {"/bin/sh", root + kBtScript, "start"};
        case Job::Kind::BtOff: return {"/bin/sh", root + kBtScript, "stop"};
    }
    return {};
}

std::string resultFor(const Job& job, int code, bool timedOut) {
    if (timedOut) return "error:timed out";
    if (code == 0) return "ok";
    if (job.kind == Job::Kind::BtOn && code == kBtNoneStatus) return "error:none";
    if (code < 0) return "error:could not run";
    return "error:exit " + std::to_string(code);
}

std::string describe(const Job& job) {
    switch (job.kind) {
        case Job::Kind::WifiOn: return "wifi:on";
        case Job::Kind::WifiOff: return "wifi:off";
        case Job::Kind::WifiFollow: return "wifi:follow";
        case Job::Kind::WifiApply: return "wifi:apply:" + job.iface + ":" + job.id;
        case Job::Kind::BtOn: return "bt:on";
        case Job::Kind::BtOff: return "bt:off";
    }
    return "";
}

}  // namespace radios
}  // namespace session
}  // namespace thimsy
