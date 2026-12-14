// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// BlueZ over libdbus (DbusBus.h).
#include "io/DbusBus.h"

#include <dbus/dbus.h>
#include <string.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

#include "core/Protocol.h"

namespace thimsy {
namespace btagent {

namespace {

constexpr const char* kBluez = "org.bluez";
constexpr const char* kAgentIface = "org.bluez.Agent1";
constexpr const char* kDeviceIface = "org.bluez.Device1";
constexpr const char* kAdapterIface = "org.bluez.Adapter1";
constexpr const char* kPropsIface = "org.freedesktop.DBus.Properties";
constexpr const char* kObjectManagerIface = "org.freedesktop.DBus.ObjectManager";
constexpr const char* kNameOwnerMatch =
        "type='signal',sender='org.freedesktop.DBus',path='/org/freedesktop/DBus',"
        "interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.bluez'";
// A controller that goes or comes while bluetoothd stays (rfkill on a board that drops the device,
// a dongle pulled or plugged, the driver loaded again, a UART controller attached after the agent
// started): ObjectManager's InterfacesRemoved (oas) and InterfacesAdded (oa{sa{sv}}), the object and
// the interfaces that left it or came to it.
constexpr const char* kObjectsMatch =
        "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager'";
constexpr const char* kIntrospection =
        "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
        " \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
        "<node>\n"
        " <interface name=\"org.bluez.Agent1\">\n"
        "  <method name=\"Release\"/>\n"
        "  <method name=\"RequestPinCode\"><arg type=\"o\" direction=\"in\"/><arg type=\"s\" direction=\"out\"/></method>\n"
        "  <method name=\"DisplayPinCode\"><arg type=\"o\" direction=\"in\"/><arg type=\"s\" direction=\"in\"/></method>\n"
        "  <method name=\"RequestPasskey\"><arg type=\"o\" direction=\"in\"/><arg type=\"u\" direction=\"out\"/></method>\n"
        "  <method name=\"DisplayPasskey\"><arg type=\"o\" direction=\"in\"/><arg type=\"u\" direction=\"in\"/>"
        "<arg type=\"q\" direction=\"in\"/></method>\n"
        "  <method name=\"RequestConfirmation\"><arg type=\"o\" direction=\"in\"/><arg type=\"u\" direction=\"in\"/></method>\n"
        "  <method name=\"RequestAuthorization\"><arg type=\"o\" direction=\"in\"/></method>\n"
        "  <method name=\"AuthorizeService\"><arg type=\"o\" direction=\"in\"/><arg type=\"s\" direction=\"in\"/></method>\n"
        "  <method name=\"Cancel\"/>\n"
        " </interface>\n"
        " <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
        "  <method name=\"Introspect\"><arg type=\"s\" direction=\"out\"/></method>\n"
        " </interface>\n"
        "</node>\n";

constexpr const char* kPlayerIface = "org.mpris.MediaPlayer2.Player";
constexpr const char* kMediaIface = "org.bluez.Media1";
constexpr const char* kPlayerIntrospection =
        "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
        " \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
        "<node>\n"
        " <interface name=\"org.mpris.MediaPlayer2.Player\">\n"
        "  <method name=\"Play\"/>\n"
        "  <method name=\"Pause\"/>\n"
        "  <method name=\"PlayPause\"/>\n"
        "  <method name=\"Stop\"/>\n"
        "  <method name=\"Next\"/>\n"
        "  <method name=\"Previous\"/>\n"
        "  <property name=\"PlaybackStatus\" type=\"s\" access=\"read\"/>\n"
        "  <property name=\"LoopStatus\" type=\"s\" access=\"read\"/>\n"
        "  <property name=\"Shuffle\" type=\"b\" access=\"read\"/>\n"
        "  <property name=\"Rate\" type=\"d\" access=\"read\"/>\n"
        "  <property name=\"Metadata\" type=\"a{sv}\" access=\"read\"/>\n"
        "  <property name=\"Position\" type=\"x\" access=\"read\"/>\n"
        "  <property name=\"CanGoNext\" type=\"b\" access=\"read\"/>\n"
        "  <property name=\"CanGoPrevious\" type=\"b\" access=\"read\"/>\n"
        "  <property name=\"CanPlay\" type=\"b\" access=\"read\"/>\n"
        "  <property name=\"CanPause\" type=\"b\" access=\"read\"/>\n"
        "  <property name=\"CanSeek\" type=\"b\" access=\"read\"/>\n"
        "  <property name=\"CanControl\" type=\"b\" access=\"read\"/>\n"
        " </interface>\n"
        " <interface name=\"org.freedesktop.DBus.Properties\">\n"
        "  <method name=\"Get\"><arg type=\"s\" direction=\"in\"/><arg type=\"s\" direction=\"in\"/>"
        "<arg type=\"v\" direction=\"out\"/></method>\n"
        "  <method name=\"GetAll\"><arg type=\"s\" direction=\"in\"/><arg type=\"a{sv}\" direction=\"out\"/></method>\n"
        "  <signal name=\"PropertiesChanged\"><arg type=\"s\"/><arg type=\"a{sv}\"/><arg type=\"as\"/></signal>\n"
        " </interface>\n"
        " <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
        "  <method name=\"Introspect\"><arg type=\"s\" direction=\"out\"/></method>\n"
        " </interface>\n"
        "</node>\n";
// The player's properties, in the order GetAll and RegisterPlayer give them.
constexpr const char* kPlayerProps[] = {"PlaybackStatus", "LoopStatus", "Shuffle", "Rate", "Metadata", "Position",
                                        "CanGoNext", "CanGoPrevious", "CanPlay", "CanPause", "CanSeek",
                                        "CanControl"};

// A property's value: the types BlueZ's Device1 and Adapter1 properties the agent reads have.
struct Value {
    int type = DBUS_TYPE_INVALID;
    bool b = false;
    uint32_t u = 0;
    std::string s;
};
using Props = std::map<std::string, Value>;
using Objects = std::map<std::string, std::map<std::string, Props>>;

void readValue(DBusMessageIter* v, Value* out) {
    out->type = dbus_message_iter_get_arg_type(v);
    switch (out->type) {
        case DBUS_TYPE_BOOLEAN: {
            dbus_bool_t b = FALSE;
            dbus_message_iter_get_basic(v, &b);
            out->b = b != FALSE;
            break;
        }
        case DBUS_TYPE_STRING:
        case DBUS_TYPE_OBJECT_PATH: {
            const char* s = nullptr;
            dbus_message_iter_get_basic(v, &s);
            out->s = s ? s : "";
            break;
        }
        case DBUS_TYPE_UINT32: {
            dbus_uint32_t u = 0;
            dbus_message_iter_get_basic(v, &u);
            out->u = u;
            break;
        }
        case DBUS_TYPE_UINT16: {
            dbus_uint16_t u = 0;
            dbus_message_iter_get_basic(v, &u);
            out->u = u;
            break;
        }
        case DBUS_TYPE_BYTE: {
            unsigned char u = 0;
            dbus_message_iter_get_basic(v, &u);
            out->u = u;
            break;
        }
        default:
            break;   // arrays, dicts and the rest: not read
    }
}

// An a{sv} at `it`.
bool readDict(DBusMessageIter* it, Props* out) {
    if (dbus_message_iter_get_arg_type(it) != DBUS_TYPE_ARRAY) return false;
    DBusMessageIter arr;
    dbus_message_iter_recurse(it, &arr);
    while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter e;
        dbus_message_iter_recurse(&arr, &e);
        if (dbus_message_iter_get_arg_type(&e) == DBUS_TYPE_STRING) {
            const char* k = nullptr;
            dbus_message_iter_get_basic(&e, &k);
            if (k && dbus_message_iter_next(&e) && dbus_message_iter_get_arg_type(&e) == DBUS_TYPE_VARIANT) {
                DBusMessageIter v;
                dbus_message_iter_recurse(&e, &v);
                readValue(&v, &(*out)[k]);
            }
        }
        dbus_message_iter_next(&arr);
    }
    return true;
}

// GetManagedObjects' a{oa{sa{sv}}}.
bool readObjects(DBusMessage* reply, Objects* out) {
    DBusMessageIter it;
    if (!dbus_message_iter_init(reply, &it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) return false;
    DBusMessageIter objs;
    dbus_message_iter_recurse(&it, &objs);
    while (dbus_message_iter_get_arg_type(&objs) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter oe;
        dbus_message_iter_recurse(&objs, &oe);
        if (dbus_message_iter_get_arg_type(&oe) == DBUS_TYPE_OBJECT_PATH) {
            const char* path = nullptr;
            dbus_message_iter_get_basic(&oe, &path);
            if (path && dbus_message_iter_next(&oe) && dbus_message_iter_get_arg_type(&oe) == DBUS_TYPE_ARRAY) {
                DBusMessageIter ifaces;
                dbus_message_iter_recurse(&oe, &ifaces);
                while (dbus_message_iter_get_arg_type(&ifaces) == DBUS_TYPE_DICT_ENTRY) {
                    DBusMessageIter ie;
                    dbus_message_iter_recurse(&ifaces, &ie);
                    if (dbus_message_iter_get_arg_type(&ie) == DBUS_TYPE_STRING) {
                        const char* name = nullptr;
                        dbus_message_iter_get_basic(&ie, &name);
                        if (name && dbus_message_iter_next(&ie)) readDict(&ie, &(*out)[path][name]);
                    }
                    dbus_message_iter_next(&ifaces);
                }
            }
        }
        dbus_message_iter_next(&objs);
    }
    return true;
}

std::string str(const Props& p, const char* k) {
    auto it = p.find(k);
    return it == p.end() ? std::string() : it->second.s;
}

bool flag(const Props& p, const char* k) {
    auto it = p.find(k);
    return it != p.end() && it->second.type == DBUS_TYPE_BOOLEAN && it->second.b;
}

uint32_t number(const Props& p, const char* k) {
    auto it = p.find(k);
    return it == p.end() ? 0 : it->second.u;
}

// ---- the media player's values ---------------------------------------------------------------

void putString(DBusMessageIter* it, const std::string& v) {
    const char* c = v.c_str();
    dbus_message_iter_append_basic(it, DBUS_TYPE_STRING, &c);
}

// A variant holding a string, a string list or an int64, as a dict entry {s v}.
void entryOpen(DBusMessageIter* dict, const char* key, const char* sig, DBusMessageIter* entry, DBusMessageIter* var) {
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, entry);
    dbus_message_iter_append_basic(entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(entry, DBUS_TYPE_VARIANT, sig, var);
}

void entryClose(DBusMessageIter* dict, DBusMessageIter* entry, DBusMessageIter* var) {
    dbus_message_iter_close_container(entry, var);
    dbus_message_iter_close_container(dict, entry);
}

void metaString(DBusMessageIter* dict, const char* key, const std::string& v) {
    DBusMessageIter entry, var;
    entryOpen(dict, key, DBUS_TYPE_STRING_AS_STRING, &entry, &var);
    putString(&var, v);
    entryClose(dict, &entry, &var);
}

// MPRIS's Metadata: xesam:title, xesam:artist (a list), xesam:album, mpris:length (us). An empty
// value is left out.
void putMetadata(DBusMessageIter* var, const PlayerState& st) {
    DBusMessageIter dict;
    dbus_message_iter_open_container(var, DBUS_TYPE_ARRAY, "{sv}", &dict);
    if (!st.title.empty()) metaString(&dict, "xesam:title", st.title);
    if (!st.artist.empty()) {
        DBusMessageIter entry, v, list;
        entryOpen(&dict, "xesam:artist", "as", &entry, &v);
        dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING_AS_STRING, &list);
        putString(&list, st.artist);
        dbus_message_iter_close_container(&v, &list);
        entryClose(&dict, &entry, &v);
    }
    if (!st.album.empty()) metaString(&dict, "xesam:album", st.album);
    if (st.lengthUs > 0) {
        DBusMessageIter entry, v;
        entryOpen(&dict, "mpris:length", DBUS_TYPE_INT64_AS_STRING, &entry, &v);
        dbus_int64_t len = st.lengthUs;
        dbus_message_iter_append_basic(&v, DBUS_TYPE_INT64, &len);
        entryClose(&dict, &entry, &v);
    }
    dbus_message_iter_close_container(var, &dict);
}

// One property's value as a variant appended to `it`; false for a name the player does not have.
bool putProp(DBusMessageIter* it, const char* name, const PlayerState& st) {
    DBusMessageIter var;
    const std::string n = name;
    if (n == "PlaybackStatus" || n == "LoopStatus") {
        dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, DBUS_TYPE_STRING_AS_STRING, &var);
        putString(&var, n == "PlaybackStatus" ? st.status : std::string("None"));
    } else if (n == "Rate") {
        dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, DBUS_TYPE_DOUBLE_AS_STRING, &var);
        double one = 1.0;
        dbus_message_iter_append_basic(&var, DBUS_TYPE_DOUBLE, &one);
    } else if (n == "Metadata") {
        dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "a{sv}", &var);
        putMetadata(&var, st);
    } else if (n == "Position") {
        dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, DBUS_TYPE_INT64_AS_STRING, &var);
        dbus_int64_t pos = st.positionUs;
        dbus_message_iter_append_basic(&var, DBUS_TYPE_INT64, &pos);
    } else if (n == "Shuffle" || n == "CanGoNext" || n == "CanGoPrevious" || n == "CanPlay" || n == "CanPause" ||
               n == "CanSeek" || n == "CanControl") {
        // Nano's player takes play, pause, stop, next and previous; Seek has no command.
        dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, DBUS_TYPE_BOOLEAN_AS_STRING, &var);
        dbus_bool_t b = (n == "Shuffle" || n == "CanSeek") ? FALSE : TRUE;
        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
    } else {
        return false;
    }
    dbus_message_iter_close_container(it, &var);
    return true;
}

// The properties named (all when `what` is null) as an a{sv} appended to `it`.
void putProps(DBusMessageIter* it, const PlayerState& st, const PlayerChange* what) {
    DBusMessageIter dict;
    dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "{sv}", &dict);
    for (const char* name : kPlayerProps) {
        if (what) {
            const std::string n = name;
            const bool want = (n == "PlaybackStatus" && what->status) || (n == "Metadata" && what->metadata) ||
                              (n == "Position" && what->position);
            if (!want) continue;
        }
        DBusMessageIter entry;
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
        putProp(&entry, name, st);
        dbus_message_iter_close_container(&dict, &entry);
    }
    dbus_message_iter_close_container(it, &dict);
}

// ---- libdbus's C callbacks --------------------------------------------------------------------

DBusHandlerResult objectMessage(DBusConnection*, DBusMessage* msg, void* data) {
    return (DBusHandlerResult) static_cast<DbusBus*>(data)->onMessage(msg);
}

DBusHandlerResult filterMessage(DBusConnection*, DBusMessage* msg, void* data) {
    return (DBusHandlerResult) static_cast<DbusBus*>(data)->onSignal(msg);
}

dbus_bool_t addWatchFn(DBusWatch* w, void* data) {
    return static_cast<DbusBus*>(data)->addWatch(w) ? TRUE : FALSE;
}

void removeWatchFn(DBusWatch* w, void* data) {
    static_cast<DbusBus*>(data)->removeWatch(w);
}

void toggleWatchFn(DBusWatch*, void*) {
    // addPollFds reads dbus_watch_get_enabled before every poll().
}

dbus_bool_t addTimeoutFn(DBusTimeout* t, void* data) {
    return static_cast<DbusBus*>(data)->addTimeout(t) ? TRUE : FALSE;
}

void removeTimeoutFn(DBusTimeout* t, void* data) {
    static_cast<DbusBus*>(data)->removeTimeout(t);
}

void toggleTimeoutFn(DBusTimeout* t, void* data) {
    static_cast<DbusBus*>(data)->toggleTimeout(t);
}

struct CallData {
    DbusBus* bus;
    DbusBus::Call what;
    std::string path;
};

void pendingNotify(DBusPendingCall* pc, void* data) {
    CallData* d = static_cast<CallData*>(data);
    d->bus->onCallDone(d->what, d->path, pc);
}

void freeCallData(void* data) {
    delete static_cast<CallData*>(data);
}

const DBusObjectPathVTable kAgentVtable = {nullptr, objectMessage, nullptr, nullptr, nullptr, nullptr};

DBusHandlerResult playerMessage(DBusConnection*, DBusMessage* msg, void* data) {
    return (DBusHandlerResult) static_cast<DbusBus*>(data)->onPlayerMessage(msg);
}

const DBusObjectPathVTable kPlayerVtable = {nullptr, playerMessage, nullptr, nullptr, nullptr, nullptr};

}  // namespace

std::unique_ptr<DbusBus> DbusBus::open(std::function<Ms()> now, std::function<void(const std::string&)> log,
                                       std::string* err) {
    DBusError e;
    dbus_error_init(&e);
    DBusConnection* conn = dbus_bus_get_private(DBUS_BUS_SYSTEM, &e);
    if (!conn) {
        if (err) *err = dbus_error_is_set(&e) && e.message ? e.message : "no system bus";
        dbus_error_free(&e);
        return nullptr;
    }
    dbus_connection_set_exit_on_disconnect(conn, FALSE);
    std::unique_ptr<DbusBus> bus(new DbusBus(conn, std::move(now), std::move(log)));
    if (!dbus_connection_set_watch_functions(conn, addWatchFn, removeWatchFn, toggleWatchFn, bus.get(), nullptr) ||
        !dbus_connection_set_timeout_functions(conn, addTimeoutFn, removeTimeoutFn, toggleTimeoutFn, bus.get(),
                                               nullptr)) {
        if (err) *err = "out of memory setting up the bus connection";
        return nullptr;
    }
    return bus;
}

DbusBus::DbusBus(DBusConnection* conn, std::function<Ms()> now, std::function<void(const std::string&)> log)
    : conn_(conn), now_(std::move(now)), log_(std::move(log)) {}

DbusBus::~DbusBus() {
    for (auto& c : calls_) dbus_message_unref(c.second);
    calls_.clear();
    dbus_connection_set_watch_functions(conn_, nullptr, nullptr, nullptr, nullptr, nullptr);
    dbus_connection_set_timeout_functions(conn_, nullptr, nullptr, nullptr, nullptr, nullptr);
    dbus_connection_close(conn_);
    dbus_connection_unref(conn_);
}

void DbusBus::log(const std::string& msg) {
    if (log_) log_(msg);
}

bool DbusBus::start() {
    if (!dbus_connection_register_object_path(conn_, kAgentPath, &kAgentVtable, this)) {
        log("could not export the agent object");
        return false;
    }
    if (media_ && !dbus_connection_register_object_path(conn_, kPlayerPath, &kPlayerVtable, this)) {
        log("could not export the media player object");
        return false;
    }
    if (!dbus_connection_add_filter(conn_, filterMessage, this, nullptr)) {
        log("could not add the signal filter");
        return false;
    }
    DBusError e;
    dbus_error_init(&e);
    dbus_bus_add_match(conn_, kNameOwnerMatch, &e);
    if (dbus_error_is_set(&e)) {
        log(std::string("could not watch org.bluez: ") + (e.message ? e.message : "?"));
        dbus_error_free(&e);
        return false;
    }
    // Without this watch everything else still works, so a refusal is logged and no more: the
    // player's registration then falls back to a try every kRetryMs while no controller is there
    // (registerPlayer), and a controller that goes is noticed only when bluetoothd itself returns.
    dbus_bus_add_match(conn_, kObjectsMatch, &e);
    if (dbus_error_is_set(&e)) {
        log(std::string("could not watch the controllers: ") + (e.message ? e.message : "?"));
        dbus_error_free(&e);
    } else {
        watching_ = true;
    }
    const bool there = dbus_bus_name_has_owner(conn_, kBluez, &e);
    if (dbus_error_is_set(&e)) dbus_error_free(&e);
    if (there) {
        registerAgent();
    } else {
        log("waiting for bluetoothd");
    }
    return true;
}

void DbusBus::stop() {
    if (playerRegistered_ && !adapter_.empty()) {
        DBusMessage* pm = dbus_message_new_method_call(kBluez, adapter_.c_str(), kMediaIface, "UnregisterPlayer");
        if (pm) {
            const char* pp = kPlayerPath;
            dbus_message_append_args(pm, DBUS_TYPE_OBJECT_PATH, &pp, DBUS_TYPE_INVALID);
            dbus_message_set_no_reply(pm, TRUE);
            dbus_connection_send(conn_, pm, nullptr);
            dbus_connection_flush(conn_);
            dbus_message_unref(pm);
        }
        playerRegistered_ = false;
    }
    if (!registered_) return;
    DBusMessage* m = dbus_message_new_method_call(kBluez, "/org/bluez", "org.bluez.AgentManager1", "UnregisterAgent");
    if (!m) return;
    const char* path = kAgentPath;
    dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID);
    DBusError e;
    dbus_error_init(&e);
    DBusMessage* r = dbus_connection_send_with_reply_and_block(conn_, m, kCallTimeoutMs, &e);
    dbus_message_unref(m);
    if (r) dbus_message_unref(r);
    if (dbus_error_is_set(&e)) dbus_error_free(&e);
    registered_ = false;
}

bool DbusBus::connected() const {
    return dbus_connection_get_is_connected(conn_) != FALSE;
}

void DbusBus::registerAgent() {
    retryAt_ = -1;
    adapter_.clear();
    if (!findAdapter()) log("no controller yet");
    const char* path = kAgentPath;
    const char* cap = kCapability;
    DBusError e;
    dbus_error_init(&e);

    DBusMessage* m = dbus_message_new_method_call(kBluez, "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent");
    if (!m) return;
    dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_STRING, &cap, DBUS_TYPE_INVALID);
    DBusMessage* r = dbus_connection_send_with_reply_and_block(conn_, m, kCallTimeoutMs, &e);
    dbus_message_unref(m);
    if (r) {
        dbus_message_unref(r);
    } else if (!dbus_error_has_name(&e, "org.bluez.Error.AlreadyExists")) {
        log(std::string("RegisterAgent failed: ") + (e.message ? e.message : "?") + "; trying again");
        dbus_error_free(&e);
        retryAt_ = now_() + kRetryMs;
        return;
    }
    if (dbus_error_is_set(&e)) dbus_error_free(&e);

    m = dbus_message_new_method_call(kBluez, "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent");
    if (!m) return;
    dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID);
    r = dbus_connection_send_with_reply_and_block(conn_, m, kCallTimeoutMs, &e);
    dbus_message_unref(m);
    if (!r) {
        log(std::string("RequestDefaultAgent failed: ") + (e.message ? e.message : "?") + "; trying again");
        dbus_error_free(&e);
        retryAt_ = now_() + kRetryMs;
        return;
    }
    dbus_message_unref(r);
    registered_ = true;
    log(std::string("registered as the default agent (") + kCapability + ")" +
        (adapter_.empty() ? "" : " for " + adapter_));
    if (agent_) agent_->setRegistered(true);
    registerPlayer();
}

void DbusBus::registerPlayer() {
    playerRetryAt_ = -1;
    if (!media_ || playerRegistered_ || playerUnsupported_) return;
    bool answered = false;
    if (adapter_.empty() && !findAdapter(&answered)) {
        // BlueZ answered and has no controller: its media interface appearing brings the
        // registration (onSignal's InterfacesAdded). Nothing is asked on a timer, which never
        // stopped on a device whose controller is gone for good, each try a blocking call. The
        // timer is for a BlueZ that did not answer in time, and for a bus that refused the watch.
        if (!answered || !watching_) playerRetryAt_ = now_() + kRetryMs;
        return;
    }
    DBusMessage* m = dbus_message_new_method_call(kBluez, adapter_.c_str(), kMediaIface, "RegisterPlayer");
    if (!m) return;
    DBusMessageIter it;
    dbus_message_iter_init_append(m, &it);
    const char* path = kPlayerPath;
    dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &path);
    // The position as it is now (stateNow), not as last sent: BlueZ counts on from what it gets.
    putProps(&it, media_->stateNow(), nullptr);
    DBusError e;
    dbus_error_init(&e);
    DBusMessage* r = dbus_connection_send_with_reply_and_block(conn_, m, kCallTimeoutMs, &e);
    dbus_message_unref(m);
    if (r) {
        dbus_message_unref(r);
    } else if (dbus_error_has_name(&e, "org.freedesktop.DBus.Error.UnknownObject")) {
        // No object at the controller's path: it went between being found and this call. That says
        // nothing about the media interface, so it is not "unsupported": the player is registered
        // when a controller's media interface appears.
        log("the controller " + adapter_ + " went before the media player was registered; waiting for one");
        dbus_error_free(&e);
        adapter_.clear();
        if (!watching_) playerRetryAt_ = now_() + kRetryMs;
        return;
    } else if (dbus_error_has_name(&e, "org.freedesktop.DBus.Error.UnknownMethod") ||
               dbus_error_has_name(&e, "org.freedesktop.DBus.Error.UnknownInterface")) {
        // The controller is there without org.bluez.Media1 (no A2DP). Not asked again until the
        // interface appears on it (InterfacesAdded) or bluetoothd returns.
        log("bluetoothd has no media interface; headphone buttons are not handled");
        dbus_error_free(&e);
        playerUnsupported_ = true;
        return;
    } else if (!dbus_error_has_name(&e, "org.bluez.Error.AlreadyExists")) {
        log(std::string("RegisterPlayer failed: ") + (e.message ? e.message : "?") + "; trying again");
        dbus_error_free(&e);
        playerRetryAt_ = now_() + kRetryMs;
        return;
    }
    if (dbus_error_is_set(&e)) dbus_error_free(&e);
    playerRegistered_ = true;
    log("registered the media player for " + adapter_);
}

void DbusBus::playerChanged(const PlayerState& state, const PlayerChange& what) {
    if (!playerRegistered_ || !what.any()) return;   // RegisterPlayer gives the whole state later
    DBusMessage* sig = dbus_message_new_signal(kPlayerPath, kPropsIface, "PropertiesChanged");
    if (!sig) return;
    DBusMessageIter it, none;
    dbus_message_iter_init_append(sig, &it);
    const char* iface = kPlayerIface;
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &iface);
    putProps(&it, state, &what);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING_AS_STRING, &none);
    dbus_message_iter_close_container(&it, &none);
    dbus_connection_send(conn_, sig, nullptr);
    dbus_message_unref(sig);
}

bool DbusBus::findAdapter(bool* answered) {
    if (answered) *answered = false;
    DBusMessage* m = dbus_message_new_method_call(kBluez, "/", kObjectManagerIface, "GetManagedObjects");
    if (!m) return false;
    DBusError e;
    dbus_error_init(&e);
    DBusMessage* r = dbus_connection_send_with_reply_and_block(conn_, m, kCallTimeoutMs, &e);
    dbus_message_unref(m);
    if (!r) {
        dbus_error_free(&e);
        return false;
    }
    if (answered) *answered = true;
    Objects objs;
    readObjects(r, &objs);
    dbus_message_unref(r);
    for (const auto& o : objs) {   // sorted: hci0 first
        if (o.second.count(kAdapterIface)) {
            adapter_ = o.first;
            return true;
        }
    }
    return false;
}

// ---- the agent object --------------------------------------------------------------------------

uint64_t DbusBus::hold(DBusMessage* msg) {
    dbus_message_ref(msg);
    const uint64_t id = nextCall_++;
    calls_[id] = msg;
    return id;
}

DBusMessage* DbusBus::take(uint64_t call) {
    auto it = calls_.find(call);
    if (it == calls_.end()) return nullptr;
    DBusMessage* m = it->second;
    calls_.erase(it);
    return m;
}

void DbusBus::sendReply(DBusMessage* reply) {
    if (!reply) return;
    dbus_connection_send(conn_, reply, nullptr);
    dbus_message_unref(reply);
}

int DbusBus::onMessage(DBusMessage* msg) {
    if (dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_METHOD_CALL) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        DBusMessage* r = dbus_message_new_method_return(msg);
        const char* xml = kIntrospection;
        if (r) dbus_message_append_args(r, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
        sendReply(r);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    const char* iface = dbus_message_get_interface(msg);
    const char* member = dbus_message_get_member(msg);
    if (!iface || !member || strcmp(iface, kAgentIface) != 0 || !agent_) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;

    DBusError e;
    dbus_error_init(&e);
    const char* path = nullptr;
    const char* text = nullptr;
    dbus_uint32_t number = 0;
    dbus_uint16_t entered = 0;
    auto bad = [&]() {
        if (dbus_error_is_set(&e)) dbus_error_free(&e);
        sendReply(dbus_message_new_error(msg, "org.bluez.Error.InvalidArguments", "bad arguments"));
        return DBUS_HANDLER_RESULT_HANDLED;
    };
    auto ok = [&]() {
        if (!dbus_message_get_no_reply(msg)) sendReply(dbus_message_new_method_return(msg));
        return DBUS_HANDLER_RESULT_HANDLED;
    };

    if (strcmp(member, "Release") == 0) {
        registered_ = false;
        agent_->released();
        return ok();
    }
    if (strcmp(member, "Cancel") == 0) {
        agent_->cancel();
        // The request BlueZ withdrew needs no reply.
        for (auto& c : calls_) dbus_message_unref(c.second);
        calls_.clear();
        return ok();
    }
    if (strcmp(member, "RequestPinCode") == 0) {
        if (!dbus_message_get_args(msg, &e, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID)) return bad();
        agent_->requestPinCode(hold(msg), path);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (strcmp(member, "RequestPasskey") == 0) {
        if (!dbus_message_get_args(msg, &e, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID)) return bad();
        agent_->requestPasskey(hold(msg), path);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (strcmp(member, "RequestConfirmation") == 0) {
        if (!dbus_message_get_args(msg, &e, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_UINT32, &number,
                                   DBUS_TYPE_INVALID))
            return bad();
        agent_->requestConfirmation(hold(msg), path, number);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (strcmp(member, "RequestAuthorization") == 0) {
        if (!dbus_message_get_args(msg, &e, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID)) return bad();
        agent_->requestAuthorization(hold(msg), path);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (strcmp(member, "AuthorizeService") == 0) {
        if (!dbus_message_get_args(msg, &e, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID))
            return bad();
        agent_->authorizeService(hold(msg), path, text);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (strcmp(member, "DisplayPasskey") == 0) {
        if (!dbus_message_get_args(msg, &e, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_UINT32, &number,
                                   DBUS_TYPE_UINT16, &entered, DBUS_TYPE_INVALID))
            return bad();
        agent_->displayPasskey(path, number);
        return ok();
    }
    if (strcmp(member, "DisplayPinCode") == 0) {
        if (!dbus_message_get_args(msg, &e, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID))
            return bad();
        if (agent_->displayPinCode(path, text)) return ok();
        sendReply(dbus_message_new_error(msg, "org.bluez.Error.Rejected", "not receiving registration requests"));
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;   // libdbus answers UnknownMethod
}

// ---- the media player object -------------------------------------------------------------------
int DbusBus::onPlayerMessage(DBusMessage* msg) {
    if (dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_METHOD_CALL || !media_)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    const char* iface = dbus_message_get_interface(msg);
    const char* member = dbus_message_get_member(msg);
    if (!member) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    const bool introspect = dbus_message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect");
    if (introspect) {
        DBusMessage* r = dbus_message_new_method_return(msg);
        const char* xml = kPlayerIntrospection;
        if (r) dbus_message_append_args(r, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
        sendReply(r);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (iface && strcmp(iface, kPropsIface) == 0) {
        DBusError e;
        dbus_error_init(&e);
        const char* which = nullptr;
        const char* name = nullptr;
        if (strcmp(member, "GetAll") == 0 &&
            dbus_message_get_args(msg, &e, DBUS_TYPE_STRING, &which, DBUS_TYPE_INVALID)) {
            DBusMessage* r = dbus_message_new_method_return(msg);
            if (r) {
                DBusMessageIter it;
                dbus_message_iter_init_append(r, &it);
                if (strcmp(which, kPlayerIface) == 0) {
                    putProps(&it, media_->stateNow(), nullptr);
                } else {
                    DBusMessageIter empty;
                    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &empty);
                    dbus_message_iter_close_container(&it, &empty);
                }
            }
            sendReply(r);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_error_is_set(&e)) dbus_error_free(&e);
        if (strcmp(member, "Get") == 0 &&
            dbus_message_get_args(msg, &e, DBUS_TYPE_STRING, &which, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID)) {
            DBusMessage* r = dbus_message_new_method_return(msg);
            DBusMessageIter it;
            if (r) dbus_message_iter_init_append(r, &it);
            if (r && strcmp(which, kPlayerIface) == 0 && putProp(&it, name, media_->stateNow())) {
                sendReply(r);
            } else {
                if (r) dbus_message_unref(r);
                sendReply(dbus_message_new_error(msg, "org.freedesktop.DBus.Error.UnknownProperty", "no such property"));
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_error_is_set(&e)) dbus_error_free(&e);
        if (strcmp(member, "Set") == 0) {
            sendReply(dbus_message_new_error(msg, "org.freedesktop.DBus.Error.PropertyReadOnly", "read-only"));
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        sendReply(dbus_message_new_error(msg, "org.freedesktop.DBus.Error.InvalidArgs", "bad arguments"));
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (iface && strcmp(iface, kPlayerIface) != 0) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (media_->method(member)) {
        if (!dbus_message_get_no_reply(msg)) sendReply(dbus_message_new_method_return(msg));
    } else {
        sendReply(dbus_message_new_error(msg, "org.freedesktop.DBus.Error.NotSupported", "not supported"));
    }
    return DBUS_HANDLER_RESULT_HANDLED;
}

int DbusBus::onSignal(DBusMessage* msg) {
    if (dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged")) {
        DBusError e;
        dbus_error_init(&e);
        const char* name = nullptr;
        const char* oldOwner = nullptr;
        const char* newOwner = nullptr;
        if (dbus_message_get_args(msg, &e, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &oldOwner, DBUS_TYPE_STRING,
                                  &newOwner, DBUS_TYPE_INVALID) &&
            strcmp(name, kBluez) == 0) {
            registered_ = false;
            playerRegistered_ = false;
            playerUnsupported_ = false;   // a new bluetoothd may have it
            playerRetryAt_ = -1;
            adapter_.clear();
            // Requests of the bluetoothd that went away need no answer.
            for (auto& c : calls_) dbus_message_unref(c.second);
            calls_.clear();
            if (agent_) agent_->released();
            if (newOwner && *newOwner) {
                log("bluetoothd is there");
                registerAgent();
            } else {
                log("bluetoothd went away");
                retryAt_ = -1;
            }
        }
        if (dbus_error_is_set(&e)) dbus_error_free(&e);
    } else if (dbus_message_is_signal(msg, kObjectManagerIface, "InterfacesRemoved") ||
               dbus_message_is_signal(msg, kObjectManagerIface, "InterfacesAdded")) {
        const bool removed = dbus_message_is_signal(msg, kObjectManagerIface, "InterfacesRemoved");
        // The object, then the interfaces: their names (as), or each with its properties (a{sa{sv}}),
        // of which only the names are read.
        std::string path;
        std::vector<std::string> ifaces;
        DBusMessageIter it;
        if (dbus_message_iter_init(msg, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_OBJECT_PATH) {
            const char* p = nullptr;
            dbus_message_iter_get_basic(&it, &p);
            if (p) path = p;
            if (dbus_message_iter_next(&it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
                DBusMessageIter arr;
                dbus_message_iter_recurse(&it, &arr);
                for (;;) {
                    const int t = dbus_message_iter_get_arg_type(&arr);
                    if (t != DBUS_TYPE_STRING && t != DBUS_TYPE_DICT_ENTRY) break;
                    DBusMessageIter entry;
                    DBusMessageIter* at = &arr;   // the name itself, or the entry it is the key of
                    if (t == DBUS_TYPE_DICT_ENTRY) {
                        dbus_message_iter_recurse(&arr, &entry);
                        at = &entry;
                    }
                    if (dbus_message_iter_get_arg_type(at) == DBUS_TYPE_STRING) {
                        const char* name = nullptr;
                        dbus_message_iter_get_basic(at, &name);
                        if (name) ifaces.push_back(name);
                    }
                    dbus_message_iter_next(&arr);
                }
            }
        }
        if (removed && removalDropsPlayer(adapter_, path, ifaces)) {
            // BlueZ drops the player registered on a controller that goes, and sends no
            // NameOwnerChanged. One try now (from afterPoll), for another controller that is still
            // there; with none, it is registered when a controller's media interface appears (below).
            log("the controller " + adapter_ + " went away");
            adapter_.clear();   // found again when it is next needed (findAdapter)
            playerRegistered_ = false;
            playerRetryAt_ = now_();
        } else if (!removed && media_ && !playerRegistered_ && additionOffersPlayer(adapter_, path, ifaces)) {
            // A controller with the media interface is there (a new one, the one that went, or the
            // interface on a controller that had none): the registration, from afterPoll (due now),
            // not from inside this dispatch.
            playerUnsupported_ = false;
            playerRetryAt_ = now_();
        }
    } else if (dbus_message_is_signal(msg, "org.freedesktop.DBus.Local", "Disconnected")) {
        log("the system bus closed the connection");
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

// ---- Bus ---------------------------------------------------------------------------------------

void DbusBus::replyPin(uint64_t call, const std::string& pin) {
    DBusMessage* m = take(call);
    if (!m) return;
    DBusMessage* r = dbus_message_new_method_return(m);
    const char* p = pin.c_str();
    if (r) dbus_message_append_args(r, DBUS_TYPE_STRING, &p, DBUS_TYPE_INVALID);
    sendReply(r);
    dbus_message_unref(m);
}

void DbusBus::replyPasskey(uint64_t call, uint32_t passkey) {
    DBusMessage* m = take(call);
    if (!m) return;
    DBusMessage* r = dbus_message_new_method_return(m);
    dbus_uint32_t v = passkey;
    if (r) dbus_message_append_args(r, DBUS_TYPE_UINT32, &v, DBUS_TYPE_INVALID);
    sendReply(r);
    dbus_message_unref(m);
}

void DbusBus::replyOk(uint64_t call) {
    DBusMessage* m = take(call);
    if (!m) return;
    sendReply(dbus_message_new_method_return(m));
    dbus_message_unref(m);
}

void DbusBus::reject(uint64_t call, const std::string& why, bool canceled) {
    DBusMessage* m = take(call);
    if (!m) return;
    sendReply(dbus_message_new_error(m, canceled ? "org.bluez.Error.Canceled" : "org.bluez.Error.Rejected",
                                     why.c_str()));
    dbus_message_unref(m);
}

DeviceInfo DbusBus::device(const std::string& path) {
    DeviceInfo d;
    if (path.empty() || !dbus_validate_path(path.c_str(), nullptr)) return d;
    DBusMessage* m = dbus_message_new_method_call(kBluez, path.c_str(), kPropsIface, "GetAll");
    if (!m) return d;
    const char* iface = kDeviceIface;
    dbus_message_append_args(m, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID);
    DBusError e;
    dbus_error_init(&e);
    DBusMessage* r = dbus_connection_send_with_reply_and_block(conn_, m, kCallTimeoutMs, &e);
    dbus_message_unref(m);
    if (!r) {
        dbus_error_free(&e);
        return d;
    }
    Props p;
    DBusMessageIter it;
    const bool read = dbus_message_iter_init(r, &it) && readDict(&it, &p);
    dbus_message_unref(r);
    if (!read) return d;
    d.known = true;
    d.mac = str(p, "Address");
    const std::string alias = str(p, "Alias");
    d.name = alias.empty() ? str(p, "Name") : alias;
    d.paired = flag(p, "Paired");
    d.trusted = flag(p, "Trusted");
    d.connected = flag(p, "Connected");
    const uint32_t cls = number(p, "Class");
    const std::string icon = str(p, "Icon");
    d.input = ((cls >> 8) & 0x1F) == 0x05 || icon.compare(0, 6, "input-") == 0;
    return d;
}

std::string DbusBus::devicePath(const std::string& mac) {
    if (!validMac(mac)) return "";
    if (adapter_.empty() && !findAdapter()) return "";
    // (The loop that was here upper-cased "/dev_" with the address: no path of BlueZ's.)
    const std::string path = devicePathOf(adapter_, mac);
    return !path.empty() && device(path).known ? path : std::string();
}

std::vector<std::string> DbusBus::pairedDevices() {
    std::vector<std::string> out;
    if (adapter_.empty() && !findAdapter()) return out;
    DBusMessage* m = dbus_message_new_method_call(kBluez, "/", kObjectManagerIface, "GetManagedObjects");
    if (!m) return out;
    DBusError e;
    dbus_error_init(&e);
    DBusMessage* r = dbus_connection_send_with_reply_and_block(conn_, m, kCallTimeoutMs, &e);
    dbus_message_unref(m);
    if (!r) {
        dbus_error_free(&e);
        return out;
    }
    Objects objs;
    readObjects(r, &objs);
    dbus_message_unref(r);
    const std::string prefix = adapter_ + "/";
    for (const auto& o : objs) {
        auto dev = o.second.find(kDeviceIface);
        if (dev == o.second.end() || o.first.compare(0, prefix.size(), prefix) != 0) continue;
        if (flag(dev->second, "Paired")) out.push_back(o.first);
    }
    return out;
}

void DbusBus::later(std::function<void()> fn) {
    later_.push_back(std::move(fn));
}

void DbusBus::asyncCall(DBusMessage* m, int timeoutMs, Call what, const std::string& path) {
    auto failed = [this, what, path]() {
        Agent* a = agent_;
        if (!a) return;
        if (what == Call::Pair) a->pairDone(path, false, "org.freedesktop.DBus.Error.Disconnected");
        else if (what == Call::Connect) a->connectDone(path, false);
        else a->poweredDone(false);
    };
    DBusPendingCall* pc = nullptr;
    const bool sent = dbus_connection_send_with_reply(conn_, m, &pc, timeoutMs) && pc;
    dbus_message_unref(m);
    if (!sent) {
        later(failed);
        return;
    }
    CallData* data = new CallData{this, what, path};
    if (!dbus_pending_call_set_notify(pc, pendingNotify, data, freeCallData)) {
        delete data;
        dbus_pending_call_cancel(pc);
        dbus_pending_call_unref(pc);
        later(failed);
    }
    // pc is released in onCallDone.
}

void DbusBus::onCallDone(Call what, const std::string& path, DBusPendingCall* pc) {
    DBusMessage* r = dbus_pending_call_steal_reply(pc);
    bool ok = r && dbus_message_get_type(r) != DBUS_MESSAGE_TYPE_ERROR;
    std::string error;
    if (!ok) {
        const char* n = r ? dbus_message_get_error_name(r) : nullptr;
        error = n ? n : "org.freedesktop.DBus.Error.NoReply";
    }
    if (r) dbus_message_unref(r);
    dbus_pending_call_unref(pc);
    // Never inside the call that started it, nor inside libdbus: after the dispatch.
    later([this, what, path, ok, error]() {
        if (!agent_) return;
        if (what == Call::Pair) agent_->pairDone(path, ok, error);
        else if (what == Call::Connect) agent_->connectDone(path, ok);
        else agent_->poweredDone(ok);
    });
}

void DbusBus::pair(const std::string& path, int timeoutMs) {
    DBusMessage* m = dbus_message_new_method_call(kBluez, path.c_str(), kDeviceIface, "Pair");
    if (!m) return;
    asyncCall(m, timeoutMs, Call::Pair, path);
}

void DbusBus::connect(const std::string& path, int timeoutMs) {
    DBusMessage* m = dbus_message_new_method_call(kBluez, path.c_str(), kDeviceIface, "Connect");
    if (!m) return;
    asyncCall(m, timeoutMs, Call::Connect, path);
}

void DbusBus::cancelPairing(const std::string& path) {
    if (path.empty() || !dbus_validate_path(path.c_str(), nullptr)) return;
    DBusMessage* m = dbus_message_new_method_call(kBluez, path.c_str(), kDeviceIface, "CancelPairing");
    if (!m) return;
    dbus_message_set_no_reply(m, TRUE);
    dbus_connection_send(conn_, m, nullptr);
    dbus_message_unref(m);
}

void DbusBus::setProperty(const std::string& path, const char* iface, const char* name, bool value,
                          int replyTimeoutMs, Call what) {
    DBusMessage* m = dbus_message_new_method_call(kBluez, path.c_str(), kPropsIface, "Set");
    if (!m) return;
    DBusMessageIter it, var;
    dbus_message_iter_init_append(m, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &iface);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &name);
    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, DBUS_TYPE_BOOLEAN_AS_STRING, &var);
    dbus_bool_t b = value ? TRUE : FALSE;
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(&it, &var);
    if (replyTimeoutMs <= 0) {
        dbus_message_set_no_reply(m, TRUE);
        dbus_connection_send(conn_, m, nullptr);
        dbus_message_unref(m);
        return;
    }
    asyncCall(m, replyTimeoutMs, what, path);
}

void DbusBus::setTrusted(const std::string& path) {
    if (path.empty() || !dbus_validate_path(path.c_str(), nullptr)) return;
    setProperty(path, kDeviceIface, "Trusted", true, 0, Call::Pair);
}

void DbusBus::powerOn(int timeoutMs) {
    if (adapter_.empty() && !findAdapter()) {
        later([this]() {
            if (agent_) agent_->poweredDone(false);
        });
        return;
    }
    setProperty(adapter_, kAdapterIface, "Powered", true, timeoutMs, Call::Power);
}

// ---- the main loop's side ----------------------------------------------------------------------

bool DbusBus::addWatch(DBusWatch* w) {
    watches_.push_back(w);
    return true;
}

void DbusBus::removeWatch(DBusWatch* w) {
    watches_.erase(std::remove(watches_.begin(), watches_.end(), w), watches_.end());
    std::replace(polled_.begin(), polled_.end(), w, static_cast<DBusWatch*>(nullptr));
}

bool DbusBus::addTimeout(DBusTimeout* t) {
    timers_.push_back(Timer{t, now_() + dbus_timeout_get_interval(t)});
    return true;
}

void DbusBus::removeTimeout(DBusTimeout* t) {
    timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [t](const Timer& x) { return x.t == t; }),
                  timers_.end());
}

void DbusBus::toggleTimeout(DBusTimeout* t) {
    for (Timer& x : timers_) {
        if (x.t == t) x.due = now_() + dbus_timeout_get_interval(t);
    }
}

size_t DbusBus::addPollFds(std::vector<struct pollfd>& fds) {
    const size_t first = fds.size();
    polled_ = watches_;
    for (DBusWatch* w : polled_) {
        struct pollfd p;
        p.fd = -1;
        p.events = 0;
        p.revents = 0;
        if (dbus_watch_get_enabled(w)) {
            const unsigned flags = dbus_watch_get_flags(w);
            p.fd = dbus_watch_get_unix_fd(w);
            if (flags & DBUS_WATCH_READABLE) p.events |= POLLIN;
            if (flags & DBUS_WATCH_WRITABLE) p.events |= POLLOUT;
        }
        fds.push_back(p);
    }
    return first;
}

int DbusBus::pollTimeoutMs() const {
    // Answers still to deliver, or messages libdbus read during a blocking call (GetManagedObjects,
    // GetAll) and queued: the socket is drained, so poll() would not wake for them.
    if (!later_.empty() || dbus_connection_get_dispatch_status(conn_) == DBUS_DISPATCH_DATA_REMAINS)
        return 0;
    const Ms now = now_();
    Ms wait = -1;
    for (const Timer& x : timers_) {
        if (!dbus_timeout_get_enabled(x.t)) continue;
        const Ms d = x.due > now ? x.due - now : 0;
        if (wait < 0 || d < wait) wait = d;
    }
    for (Ms at : {retryAt_, playerRetryAt_}) {
        if (at < 0) continue;
        const Ms d = at > now ? at - now : 0;
        if (wait < 0 || d < wait) wait = d;
    }
    return (int)wait;
}

void DbusBus::afterPoll(const std::vector<struct pollfd>& fds, size_t first) {
    for (size_t i = 0; i < polled_.size() && first + i < fds.size(); i++) {
        DBusWatch* w = polled_[i];
        const short re = fds[first + i].revents;
        if (!w || !re) continue;   // removed meanwhile, or nothing happened
        unsigned flags = 0;
        if (re & POLLIN) flags |= DBUS_WATCH_READABLE;
        if (re & POLLOUT) flags |= DBUS_WATCH_WRITABLE;
        if (re & POLLERR) flags |= DBUS_WATCH_ERROR;
        if (re & POLLHUP) flags |= DBUS_WATCH_HANGUP;
        dbus_watch_handle(w, flags);
    }
    polled_.clear();

    const Ms now = now_();
    std::vector<DBusTimeout*> due;
    for (const Timer& x : timers_) {
        if (dbus_timeout_get_enabled(x.t) && x.due <= now) due.push_back(x.t);
    }
    for (DBusTimeout* t : due) {
        auto it = std::find_if(timers_.begin(), timers_.end(), [t](const Timer& x) { return x.t == t; });
        if (it == timers_.end()) continue;   // removed by an earlier one
        it->due = now + dbus_timeout_get_interval(t);
        dbus_timeout_handle(t);
    }

    if (retryAt_ >= 0 && now >= retryAt_) registerAgent();
    if (playerRetryAt_ >= 0 && now >= playerRetryAt_) registerPlayer();

    while (dbus_connection_dispatch(conn_) == DBUS_DISPATCH_DATA_REMAINS) {
    }
    // The answers, each of which may start another call: at most a few rounds.
    for (int round = 0; round < 8 && !later_.empty(); round++) {
        std::vector<std::function<void()>> now_due;
        now_due.swap(later_);
        for (auto& fn : now_due) fn();
    }
    // What the answers' blocking calls queued; anything left after this, pollTimeoutMs returns 0 for.
    while (dbus_connection_dispatch(conn_) == DBUS_DISPATCH_DATA_REMAINS) {
    }
}

}  // namespace btagent
}  // namespace thimsy
