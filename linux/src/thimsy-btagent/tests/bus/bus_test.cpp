// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// io/DbusBus on a real bus: a dbus-daemon of the test's own, with a small bluetoothd played by a
// second connection on its own thread, as the agent waits for some answers. The core's decisions are
// tested without a bus (../agent_test.cpp, ../media_test.cpp); this is the wiring: what is sent, what
// comes back, and that a bluetoothd which hangs or dies leaves the agent working. Not the real
// BlueZ, and not the image's bus policy.
//
// Needs libdbus and dbus-daemon, so it is not one of `make check`'s programs: `make check-bus`.
#include <dbus/dbus.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/Agent.h"
#include "core/MediaBridge.h"
#include "core/Protocol.h"
#include "gtest/gtest.h"
#include "io/DbusBus.h"

using namespace thimsy::btagent;

namespace {

const std::string kHci0 = "/org/bluez/hci0";
const std::string kHci1 = "/org/bluez/hci1";
const std::string kPadMac = "11:22:33:44:55:66";
const std::string kPad = kHci1 + "/dev_11_22_33_44_55_66";

Ms nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (Ms)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

DBusConnection* connectTo(const std::string& address) {
    DBusConnection* c = dbus_connection_open_private(address.c_str(), nullptr);
    if (!c) return nullptr;
    dbus_connection_set_exit_on_disconnect(c, FALSE);
    if (dbus_bus_register(c, nullptr)) return c;
    dbus_connection_close(c);
    dbus_connection_unref(c);
    return nullptr;
}

void disconnect(DBusConnection* c) {
    dbus_connection_close(c);
    dbus_connection_unref(c);
}

// The bus: one for all the tests, as libdbus reads DBUS_SYSTEM_BUS_ADDRESS only once.
class PrivateBus {
 public:
    PrivateBus() {
        char dir[] = "/tmp/btagent-bus-XXXXXX";
        if (!mkdtemp(dir)) return;
        dir_ = dir;
        address_ = "unix:path=" + dir_ + "/socket";
        const std::string conf = dir_ + "/bus.conf";
        std::ofstream(conf) << "<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\"\n"
                               " \"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n"
                               "<busconfig>\n <listen>"
                            << address_
                            << "</listen>\n <auth>EXTERNAL</auth>\n <policy context=\"default\">\n"
                               "  <allow send_destination=\"*\" eavesdrop=\"true\"/>\n"
                               "  <allow eavesdrop=\"true\"/>\n  <allow own=\"*\"/>\n </policy>\n</busconfig>\n";
        const std::string arg = "--config-file=" + conf;
        const pid_t parent = getpid();
        pid_ = fork();
        if (pid_ == 0) {
            // It ends with the test, also when that crashes: it holds tests/run.sh's lock and output.
            prctl(PR_SET_PDEATHSIG, SIGKILL);
            if (getppid() != parent) _exit(127);
            execlp("dbus-daemon", "dbus-daemon", arg.c_str(), "--nofork", static_cast<char*>(nullptr));
            _exit(127);
        }
        setenv("DBUS_SYSTEM_BUS_ADDRESS", address_.c_str(), 1);
        for (const Ms end = nowMs() + 10000; pid_ > 0 && !up_ && nowMs() < end; usleep(10000)) {
            DBusConnection* c = connectTo(address_);
            up_ = c != nullptr;
            if (c) disconnect(c);
        }
    }
    ~PrivateBus() {
        if (pid_ > 0) {
            kill(pid_, SIGTERM);
            waitpid(pid_, nullptr, 0);
        }
        if (dir_.empty()) return;
        unlink((dir_ + "/bus.conf").c_str());
        unlink((dir_ + "/socket").c_str());
        rmdir(dir_.c_str());
    }
    bool up() const { return up_; }
    const std::string& address() const { return address_; }

 private:
    std::string dir_, address_;
    pid_t pid_ = -1;
    bool up_ = false;
};

struct Object {
    std::string path;
    std::vector<std::string> interfaces;
};

// An a{sa{sv}}: the interfaces, a Device1 with its Address and the others with no property.
void putInterfaces(DBusMessageIter* it, const std::vector<std::string>& interfaces) {
    DBusMessageIter arr;
    dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "{sa{sv}}", &arr);
    for (const std::string& i : interfaces) {
        DBusMessageIter entry, props;
        const char* name = i.c_str();
        dbus_message_iter_open_container(&arr, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_ARRAY, "{sv}", &props);
        if (i == "org.bluez.Device1") {
            DBusMessageIter prop, value;
            const char* key = "Address";
            const char* mac = kPadMac.c_str();
            dbus_message_iter_open_container(&props, DBUS_TYPE_DICT_ENTRY, nullptr, &prop);
            dbus_message_iter_append_basic(&prop, DBUS_TYPE_STRING, &key);
            dbus_message_iter_open_container(&prop, DBUS_TYPE_VARIANT, "s", &value);
            dbus_message_iter_append_basic(&value, DBUS_TYPE_STRING, &mac);
            dbus_message_iter_close_container(&prop, &value);
            dbus_message_iter_close_container(&props, &prop);
        }
        dbus_message_iter_close_container(&entry, &props);
        dbus_message_iter_close_container(&arr, &entry);
    }
    dbus_message_iter_close_container(it, &arr);
}

enum class Mood { Well, Silent, NeverPairs };   // Silent: takes every call and answers none

class FakeBluez {
 public:
    FakeBluez(const std::string& address, Mood mood, std::vector<Object> objects)
        : mood_(mood), objects_(std::move(objects)), conn_(connectTo(address)) {
        if (!conn_) return;
        static const DBusObjectPathVTable vtable = {nullptr, handle, nullptr, nullptr, nullptr, nullptr};
        dbus_connection_register_fallback(conn_, "/", &vtable, this);
        // The last test's bluetoothd may still have the name for a moment.
        for (const Ms end = nowMs() + 5000; !up_ && nowMs() < end;) {
            up_ = dbus_bus_request_name(conn_, "org.bluez", DBUS_NAME_FLAG_DO_NOT_QUEUE, nullptr) ==
                  DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER;
            if (!up_) usleep(10000);
        }
        worker_ = std::thread([this] {
            while (!stop_) {
                sendSignals();
                dbus_connection_read_write_dispatch(conn_, 20);
            }
        });
    }
    ~FakeBluez() {
        stop_ = true;
        if (worker_.joinable()) worker_.join();
        if (pair_) dbus_message_unref(pair_);
        for (DBusMessage* s : signals_) dbus_message_unref(s);
        if (conn_) disconnect(conn_);
    }
    bool up() const { return up_; }
    // "<member> <path>" of a call that came.
    bool saw(const std::string& call) {
        std::lock_guard<std::mutex> l(mu_);
        return std::find(calls_.begin(), calls_.end(), call) != calls_.end();
    }
    // The agent's own name on the bus.
    std::string agent() {
        std::lock_guard<std::mutex> l(mu_);
        return agent_;
    }
    void appears(const Object& o) {
        DBusMessage* s = dbus_message_new_signal("/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded");
        DBusMessageIter it;
        dbus_message_iter_init_append(s, &it);
        const char* path = o.path.c_str();
        dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &path);
        putInterfaces(&it, o.interfaces);
        std::lock_guard<std::mutex> l(mu_);
        signals_.push_back(s);
    }

 private:
    // The worker's, as everything on conn_ is once it runs: a flush in the test's thread that finds the
    // worker has written the message already waits for the next one to come, with no limit.
    void sendSignals() {
        std::vector<DBusMessage*> out;
        {
            std::lock_guard<std::mutex> l(mu_);
            out.swap(signals_);
        }
        for (DBusMessage* s : out) send(s);
    }
    static DBusHandlerResult handle(DBusConnection*, DBusMessage* m, void* self) {
        return static_cast<FakeBluez*>(self)->on(m);
    }
    static void answered(DBusPendingCall* pc, void* self) { static_cast<FakeBluez*>(self)->endPair(pc); }

    void send(DBusMessage* m) {
        dbus_connection_send(conn_, m, nullptr);
        dbus_connection_flush(conn_);
        dbus_message_unref(m);
    }

    DBusHandlerResult on(DBusMessage* m) {
        if (dbus_message_get_type(m) != DBUS_MESSAGE_TYPE_METHOD_CALL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        const std::string member = dbus_message_get_member(m);
        const std::string path = dbus_message_get_path(m);
        {
            std::lock_guard<std::mutex> l(mu_);
            calls_.push_back(member + " " + path);
            if (member == "RegisterAgent") agent_ = dbus_message_get_sender(m);
        }
        if (mood_ == Mood::Silent) return DBUS_HANDLER_RESULT_HANDLED;
        if (member == "Pair") {
            if (mood_ != Mood::NeverPairs) askAgent(m, path);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        DBusMessage* r = dbus_message_new_method_return(m);
        if (member == "GetManagedObjects") {
            DBusMessageIter it, objs;
            dbus_message_iter_init_append(r, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{oa{sa{sv}}}", &objs);
            for (const Object& o : objects_) {
                DBusMessageIter entry;
                const char* p = o.path.c_str();
                dbus_message_iter_open_container(&objs, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
                dbus_message_iter_append_basic(&entry, DBUS_TYPE_OBJECT_PATH, &p);
                putInterfaces(&entry, o.interfaces);
                dbus_message_iter_close_container(&objs, &entry);
            }
            dbus_message_iter_close_container(&it, &objs);
        }
        send(r);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    // As BlueZ: the pairing's question goes to the agent, and its answer ends the Pair call.
    void askAgent(DBusMessage* m, const std::string& device) {
        pair_ = dbus_message_ref(m);
        DBusMessage* q = dbus_message_new_method_call(agent().c_str(), DbusBus::kAgentPath, "org.bluez.Agent1",
                                                      "RequestConfirmation");
        const char* path = device.c_str();
        const dbus_uint32_t code = 123456;
        dbus_message_append_args(q, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_UINT32, &code, DBUS_TYPE_INVALID);
        DBusPendingCall* pc = nullptr;
        dbus_connection_send_with_reply(conn_, q, &pc, 10000);
        dbus_message_unref(q);
        if (!pc) return;
        dbus_pending_call_set_notify(pc, answered, this, nullptr);
        dbus_pending_call_unref(pc);   // the connection keeps its own until the answer
    }
    void endPair(DBusPendingCall* pc) {
        DBusMessage* r = dbus_pending_call_steal_reply(pc);
        const bool yes = r && dbus_message_get_type(r) == DBUS_MESSAGE_TYPE_METHOD_RETURN;
        if (r) dbus_message_unref(r);
        send(yes ? dbus_message_new_method_return(pair_)
                 : dbus_message_new_error(pair_, "org.bluez.Error.AuthenticationRejected", "refused"));
        dbus_message_unref(pair_);
        pair_ = nullptr;
    }

    const Mood mood_;
    const std::vector<Object> objects_;
    DBusConnection* conn_;
    bool up_ = false;
    DBusMessage* pair_ = nullptr;   // the worker's
    std::mutex mu_;
    std::vector<std::string> calls_;   // guarded by mu_
    std::string agent_;                // guarded by mu_
    std::vector<DBusMessage*> signals_;   // to send; guarded by mu_
    std::atomic<bool> stop_{false};
    std::thread worker_;
};

class MapKeys : public Keys {
 public:
    std::string get(const std::string& key) override { return values[key]; }
    void set(const std::string& key, const std::string& value) override { values[key] = value; }
    std::map<std::string, std::string> values;
};

// thimsy-btagent without its store and signals: main.cpp's loop, a turn at a time.
struct Handheld {
    MapKeys keys;
    std::vector<std::string> logs;
    std::unique_ptr<DbusBus> bus;
    std::unique_ptr<Agent> agent;
    std::unique_ptr<MediaBridge> media;

    bool start() {
        auto log = [this](const std::string& m) { logs.push_back(m); };
        std::string err;
        bus = DbusBus::open(nowMs, log, &err);
        if (!bus) return false;
        agent.reset(new Agent(*bus, keys, nowMs, log));
        media.reset(new MediaBridge(keys, *bus, [](const std::string&) { return std::string(); }, nowMs, log));
        bus->setAgent(agent.get());
        bus->setMedia(media.get());
        agent->start();
        return bus->start();
    }
    ~Handheld() {
        if (!bus) return;
        bus->setAgent(nullptr);
        bus->setMedia(nullptr);
    }
    // How long the turn's work took, without its wait.
    Ms turn() {
        std::vector<struct pollfd> fds;
        const size_t first = bus->addPollFds(fds);
        int wait = bus->pollTimeoutMs();
        if (wait < 0 || wait > 20) wait = 20;
        poll(fds.data(), fds.size(), wait);
        const Ms before = nowMs();
        bus->afterPoll(fds, first);
        agent->tick();
        return nowMs() - before;
    }
    template <class F>
    bool until(F done) {
        for (const Ms end = nowMs() + 15000; nowMs() < end;) {
            if (done()) return true;
            turn();
        }
        return done();
    }
    bool ready() { return keys.get(keys::kReady) == "1"; }
    bool logged(const std::string& text) const {
        for (const std::string& l : logs) {
            if (l.find(text) != std::string::npos) return true;
        }
        return false;
    }
    void nano(const char* key, const std::string& value) {
        keys.values[key] = value;
        agent->keysChanged();
    }
};

const std::vector<Object> kTwoControllers = {{kHci0, {"org.bluez.Adapter1", "org.bluez.Media1"}},
                                             {kHci1, {"org.bluez.Adapter1", "org.bluez.Media1"}},
                                             {kPad, {"org.bluez.Device1"}}};

class BusTest : public ::testing::Test {
 protected:
    static void SetUpTestSuite() { bus_ = new PrivateBus; }
    static void TearDownTestSuite() {
        delete bus_;
        bus_ = nullptr;
    }
    void SetUp() override { ASSERT_TRUE(bus_->up()) << "dbus-daemon did not start"; }
    static const std::string& address() { return bus_->address(); }

    static PrivateBus* bus_;
};
PrivateBus* BusTest::bus_ = nullptr;

}  // namespace

// The pad is known to the second controller only, as when bluetoothctl scans with a USB stick.
TEST_F(BusTest, RegistersAndPairsOnTheControllerThatFoundThePad) {
    FakeBluez bluez(address(), Mood::Well, kTwoControllers);
    ASSERT_TRUE(bluez.up());
    Handheld h;
    ASSERT_TRUE(h.start());
    EXPECT_TRUE(h.until([&] {
        return h.ready() && bluez.saw("RegisterPlayer " + kHci0) && bluez.saw("RegisterPlayer " + kHci1);
    }));
    h.nano(keys::kPairCmd, "1\t" + kPadMac + "\task");
    EXPECT_EQ(h.keys.get(keys::kPairResult), "1 pairing");
    EXPECT_TRUE(h.until([&] { return !h.keys.get(keys::kPairRequest).empty(); }));
    EXPECT_EQ(h.keys.get(keys::kPairRequest), "1\t2\t123456");
    h.nano(keys::kPairReply, "1 confirm");
    EXPECT_TRUE(h.until([&] { return !h.agent->pairing(); }));
    EXPECT_EQ(h.keys.get(keys::kPairResult), "1 ok");
    EXPECT_TRUE(bluez.saw("Pair " + kPad));
}

TEST_F(BusTest, AControllerThatComesLaterGetsThePlayer) {
    FakeBluez bluez(address(), Mood::Well, {});
    ASSERT_TRUE(bluez.up());
    Handheld h;
    ASSERT_TRUE(h.start());
    EXPECT_TRUE(h.until([&] { return h.logged("no controller with a media interface yet"); }));
    bluez.appears(kTwoControllers[1]);
    EXPECT_TRUE(h.until([&] { return bluez.saw("RegisterPlayer " + kHci1); }));
}

TEST_F(BusTest, ABluetoothdThatHangsHoldsNothingUp) {
    Handheld h;
    {
        FakeBluez hung(address(), Mood::Silent, kTwoControllers);
        ASSERT_TRUE(hung.up());
        ASSERT_TRUE(h.start());
        EXPECT_TRUE(h.until([&] { return hung.saw("RegisterAgent /org/bluez"); }));
        Ms longest = 0;
        for (const Ms end = nowMs() + 1500; nowMs() < end;) longest = std::max(longest, h.turn());
        EXPECT_LT(longest, (Ms)DbusBus::kCallTimeoutMs);
        EXPECT_FALSE(h.ready());
    }
    FakeBluez next(address(), Mood::Well, kTwoControllers);
    ASSERT_TRUE(next.up());
    EXPECT_TRUE(h.until([&] { return h.ready(); }));
}

TEST_F(BusTest, ABluetoothdThatDiesEndsThePairing) {
    Handheld h;
    {
        FakeBluez dying(address(), Mood::NeverPairs, kTwoControllers);
        ASSERT_TRUE(dying.up());
        ASSERT_TRUE(h.start());
        EXPECT_TRUE(h.until([&] { return h.ready(); }));
        h.nano(keys::kPairCmd, "1\t" + kPadMac + "\task");
        EXPECT_TRUE(h.until([&] { return dying.saw("Pair " + kPad); }));
        EXPECT_TRUE(h.agent->pairing());
    }
    EXPECT_TRUE(h.until([&] { return !h.agent->pairing() && !h.ready(); }));
    EXPECT_EQ(h.keys.get(keys::kPairResult).compare(0, 8, "1 error:"), 0);
}

// Any program may send the agent a signal, and a looser bus policy would let one call it.
TEST_F(BusTest, OnlyBluetoothdIsHeard) {
    FakeBluez bluez(address(), Mood::Well, kTwoControllers);
    ASSERT_TRUE(bluez.up());
    Handheld h;
    ASSERT_TRUE(h.start());
    EXPECT_TRUE(h.until([&] { return h.ready(); }));
    h.nano(keys::kInboundOpen, "1");
    DBusConnection* other = connectTo(address());
    ASSERT_TRUE(other != nullptr);

    DBusMessage* s = dbus_message_new_signal("/org/freedesktop/DBus", "org.freedesktop.DBus", "NameOwnerChanged");
    dbus_message_set_destination(s, bluez.agent().c_str());
    const char* name = "org.bluez";
    const char* was = ":1.0";
    const char* is = "";
    dbus_message_append_args(s, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &was, DBUS_TYPE_STRING, &is,
                             DBUS_TYPE_INVALID);
    dbus_connection_send(other, s, nullptr);
    dbus_message_unref(s);
    // After the signal, so that the signal has been handled when this one is.
    DBusMessage* q = dbus_message_new_method_call(bluez.agent().c_str(), DbusBus::kAgentPath, "org.bluez.Agent1",
                                                  "RequestAuthorization");
    const char* path = kPad.c_str();
    dbus_message_append_args(q, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID);
    dbus_connection_send(other, q, nullptr);
    dbus_message_unref(q);
    dbus_connection_flush(other);

    EXPECT_TRUE(h.until([&] { return h.logged("ignored RequestAuthorization"); }));
    EXPECT_FALSE(h.agent->asking());
    EXPECT_FALSE(h.logged("bluetoothd went away"));
    EXPECT_TRUE(h.ready());
    disconnect(other);
}
