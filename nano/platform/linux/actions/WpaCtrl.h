// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A small client for wpa_supplicant's control interface (G7-power), written for Thimsy in place of
// hostap's wpa_ctrl.c, which is not on this machine to vendor (docs/linux/IMPLEMENTATION.md B.6
// names it). The protocol is the documented one: a Unix datagram socket per interface in the
// ctrl_interface directory (/run/wpa_supplicant/wlan0, D30net's), the client binds a socket of its
// own so the daemon can answer, sends one command ("SCAN", "REMOVE_NETWORK 3", "SAVE_CONFIG") per
// datagram and reads one reply ("OK\n", "FAIL\n", or the command's text). Unsolicited event
// messages ("<3>CTRL-EVENT-...") only reach a client that sent ATTACH; any that arrive anyway are
// skipped. Not thread-safe: one Ctrl per thread.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace nanolinux {
namespace wpa {

class Ctrl {
 public:
    Ctrl() = default;
    ~Ctrl();
    Ctrl(const Ctrl&) = delete;
    Ctrl& operator=(const Ctrl&) = delete;

    // Connects to the daemon's socket `path`, binding this client's socket in `localDir`
    // (thimsy-wpa-<pid>-<n>, removed by close()). false and *err when it can't.
    bool open(const std::string& path, const std::string& localDir, std::string* err);

    // Sends `command` and waits up to `timeoutMs` for its reply, in *reply (as the daemon sent it,
    // newline included). false and *err on a send or receive failure or the timeout, which covers a
    // daemon that no longer reads. After a timeout the next request goes out on a new socket (an ATTACH
    // is then gone), so that a late reply is never taken for its answer.
    bool request(const std::string& command, std::string* reply, int timeoutMs, std::string* err);

    // One message the daemon sent unasked (an event, "<3>CTRL-EVENT-..." once ATTACH was sent on this
    // socket), waiting up to `timeoutMs`. false when none came in time (*err "timeout") or on a
    // receive failure.
    bool receive(std::string* msg, int timeoutMs, std::string* err);

    void close();
    bool isOpen() const { return fd_ >= 0; }

 private:
    int fd_ = -1;
    std::string local_;
    std::string path_, localDir_;   // open()'s, to connect again
    bool unanswered_ = false;       // a request on this socket had no reply in time
};

// The control sockets in `dir` (one per interface), by name with P2P devices' ("p2p-dev-wlan0")
// last; a Ctrl's own sockets (thimsy-wpa-*) are left out.
std::vector<std::string> sockets(const std::string& dir);

// "OK" as wpa_supplicant answers it (with or without the newline).
bool isOk(const std::string& reply);

// wpa_supplicant's printf-escaped text (\\, \", \n, \r, \t, \e, \xNN, octal), as LIST_NETWORKS,
// SCAN_RESULTS and STATUS write an SSID, decoded to its bytes.
std::string decodeText(const std::string& s);

// The bytes as lower-case hex: an SSID in SET_NETWORK's unquoted form, and the name of its
// settings file.
std::string hexOf(const std::string& s);

// A LIST_NETWORKS reply's networks (the header line skipped), each SSID decoded.
struct Saved {
    int id;
    std::string ssid;
    std::string flags;
};
std::vector<Saved> parseNetworks(const std::string& reply);

// NET-WIFI's settings for `ssid` (the Internet Connection wizard's static address, DNS, proxy and
// MTU): `dir`/<hex SSID>.conf (actions/Network.h, Options::netConfDir). Removes it; true when a
// file was removed. Android drops a network's IP settings with the network (W40-D15b).
bool removeNetworkSettings(const std::string& dir, const std::string& ssid);

// The SSID whose settings go when network `id` is removed, from LIST_NETWORKS before the removal:
// "" when `id` was not listed, or when another saved network keeps the same SSID (its settings are
// by name, so they stay for it).
std::string forgottenSsid(const std::vector<Saved>& before, int id);

// Forgets network `id`: REMOVE_NETWORK and SAVE_CONFIG through `request` (Ctrl::request's result and
// reply), then its settings in `settingsDir`, unless another saved network has its SSID. A removal not
// answered in time is still saved: wpa_supplicant takes its requests in order, and without the save the
// network would be back after a restart. It then counts as forgotten once the network is listed no more.
// Forgetting the network that is being connected first enables the others, which SELECT_NETWORK disabled.
enum class Forgot {
    No,         // refused, or no answer: nothing is known to have been removed
    NotSaved,   // removed, but the saved configuration still has it: its settings stay too
    Yes,
};
Forgot forgetNetwork(const std::function<bool(const std::string& command, std::string* reply)>& request, int id,
                     const std::string& settingsDir);

}  // namespace wpa
}  // namespace nanolinux
