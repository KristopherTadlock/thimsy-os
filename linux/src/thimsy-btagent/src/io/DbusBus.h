// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// BlueZ over libdbus (the reference implementation, AFL-2.1 or GPL-2.0+, linked dynamically): the
// Agent's Bus (core/Agent.h), the org.bluez.Agent1 object at kAgentPath, its registration as the
// default agent, and the connection's watches and timeouts for the main loop's poll().
//
// The agent registers with capability "KeyboardDisplay": Nano can show a code and the user can type
// one, so BlueZ picks the pairing method the other device's capability allows (numeric comparison,
// pass key entry or display, or Just Works), as Android's stack does.
//
// BlueZ may start after the agent, or restart: the agent watches org.bluez's owner
// (NameOwnerChanged) and registers again whenever it appears. It keeps no controller of its own: a
// device is looked for on all of them (ObjectManager.GetManagedObjects), as bluetoothctl, which Nano
// scans with, does not always take the first one when a USB stick is beside the built-in one.
//
// It is also the media player BlueZ's AVRCP target talks to (core/MediaBridge.h; CU-BT-MEDIA-1): an
// org.mpris.MediaPlayer2.Player object at kPlayerPath, registered with the org.bluez.Media1 of every
// controller that has one (MediaBridge.h's offersPlayer) after the agent, again whenever bluetoothd
// comes back, and when a controller's media interface appears while it stays (ObjectManager's
// InterfacesAdded): a controller attached after the agent started, or one that went, with which
// BlueZ dropped the player. While BlueZ says no controller is there nothing is asked on a timer; a
// registration that failed (or a BlueZ that did not answer) is tried again after nextRetryMs.
//
// Single-threaded: every call happens on the main loop's thread. What the agent asks once for a
// user's step or a wake (a device's properties, the list of devices) waits for BlueZ, at most
// kCallTimeoutMs; everything else (the registrations, Pair, Connect, Trusted, Powered) is
// asynchronous, and the answers reach the Agent from afterPoll(), never from inside the Bus call that
// started them. Nothing is unregistered at the end: BlueZ drops an agent and its players when their
// connection closes (src/agent.c, profiles/audio/media.c, 5.79), so a SIGTERM waits for nobody.
#pragma once

#include <poll.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/Agent.h"
#include "core/MediaBridge.h"

struct DBusConnection;
struct DBusMessage;
struct DBusWatch;
struct DBusTimeout;

namespace thimsy {
namespace btagent {

class DbusBus : public Bus, public MediaBus {
 public:
    static constexpr const char* kAgentPath = "/org/thimsy/btagent";
    static constexpr const char* kCapability = "KeyboardDisplay";
    static constexpr const char* kPlayerPath = "/org/thimsy/btagent/player";
    static constexpr int kCallTimeoutMs = 1000;
    static constexpr int kRegisterTimeoutMs = 5000;   // a registration's answer (nothing waits for it)

    // A call's answer: the reply or BlueZ's error message (null when the call could not be sent), and
    // the error's name ("" for a success).
    using Done = std::function<void(DBusMessage* reply, const std::string& error)>;

    // Connects to the system bus (DBUS_SYSTEM_BUS_ADDRESS, else libdbus's default socket). nullptr
    // with *err when it can't.
    static std::unique_ptr<DbusBus> open(std::function<Ms()> now, std::function<void(const std::string&)> log,
                                            std::string* err);
    ~DbusBus() override;
    DbusBus(const DbusBus&) = delete;
    DbusBus& operator=(const DbusBus&) = delete;

    // The agent the method calls and the answers go to. Call before start().
    void setAgent(Agent* agent) { agent_ = agent; }
    // The media bridge the player's calls go to (none: no player is registered). Call before start().
    void setMedia(MediaBridge* media) { media_ = media; }
    // Exports the agent object, watches org.bluez's owner and registers if BlueZ is there. False
    // when the object or the match could not be set up.
    bool start();

    // The main loop: the fds to poll (appended to fds; the first index is returned), how long
    // poll() may wait for the connection's timeouts (-1: no limit; 0 while answers or queued
    // messages wait), and the work after poll().
    size_t addPollFds(std::vector<struct pollfd>& fds);
    int pollTimeoutMs() const;
    // Handles the fds from `first` on (as addPollFds added them), due timeouts, then dispatches
    // the messages that came in and delivers the answers that are due.
    void afterPoll(const std::vector<struct pollfd>& fds, size_t first);
    // False once the bus connection is lost (the agent then exits).
    bool connected() const;

    // Bus.
    void replyPin(uint64_t call, const std::string& pin) override;
    void replyPasskey(uint64_t call, uint32_t passkey) override;
    void replyOk(uint64_t call) override;
    void reject(uint64_t call, const std::string& why, bool canceled) override;
    DeviceInfo device(const std::string& path) override;
    bool listDevices(std::vector<DeviceInfo>* out) override;
    void pair(const std::string& path, int timeoutMs) override;
    void cancelPairing(const std::string& path) override;
    void setTrusted(const std::string& path) override;
    void connect(const std::string& path, int timeoutMs) override;
    void powerOn(int timeoutMs) override;

    // MediaBus.
    void playerChanged(const PlayerState& state, const PlayerChange& what) override;

    // libdbus's callbacks (public for the C trampolines in DbusBus.cpp).
    int onMessage(DBusMessage* msg);    // DBusHandlerResult
    int onPlayerMessage(DBusMessage* msg);   // DBusHandlerResult
    int onSignal(DBusMessage* msg);     // DBusHandlerResult
    bool addWatch(DBusWatch* w);
    void removeWatch(DBusWatch* w);
    bool addTimeout(DBusTimeout* t);
    void removeTimeout(DBusTimeout* t);
    void toggleTimeout(DBusTimeout* t);

 private:
    DbusBus(DBusConnection* conn, std::function<Ms()> now, std::function<void(const std::string&)> log);
    void log(const std::string& msg);
    void registerAgent();
    void requestDefault();
    void registerPlayer();                                       // with every controller
    void registerPlayerOn(const std::string& controller);
    void registration(DBusMessage* m, Done done);
    void tryAgain(Ms* at, Ms* wait);
    bool fromBluez(DBusMessage* msg) const;
    uint64_t hold(DBusMessage* msg);
    DBusMessage* take(uint64_t call);
    void sendReply(DBusMessage* reply);
    // Sends m (freed here; null: no memory for it) and waits for the reply. nullptr on any failure.
    DBusMessage* ask(DBusMessage* m);
    // Sends m (as ask) without waiting. `done` is called exactly once and never from inside this call.
    void request(DBusMessage* m, int timeoutMs, Done done);
    Done tellAgent(std::function<void(Agent&, const std::string& error)> fn);
    void later(std::function<void()> fn);
    void dispatchSome();

    DBusConnection* conn_;
    std::function<Ms()> now_;
    std::function<void(const std::string&)> log_;
    Agent* agent_ = nullptr;
    MediaBridge* media_ = nullptr;
    bool watching_ = false;                      // ObjectManager's signals are watched (start())
    std::string owner_;                          // bluetoothd's own name on the bus; "" until it answered
    unsigned epoch_ = 0;                         // counts the times org.bluez changed hands
    Ms retryAt_ = -1;                            // the next registration try after a failed one
    Ms retryWait_ = 0;                           // the wait before it (nextRetryMs)
    Ms playerRetryAt_ = -1;                      // the player's, likewise
    Ms playerRetryWait_ = 0;
    uint64_t nextCall_ = 1;
    std::map<uint64_t, DBusMessage*> calls_;     // agent requests waiting for an answer
    std::vector<DBusWatch*> watches_;
    std::vector<DBusWatch*> polled_;             // the watches addPollFds gave fds for, in order
    struct Timer {
        DBusTimeout* t;
        Ms due;
    };
    std::vector<Timer> timers_;
    std::vector<std::function<void()>> later_;   // answers to deliver after dispatch
};

}  // namespace btagent
}  // namespace thimsy
