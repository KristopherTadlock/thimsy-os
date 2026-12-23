// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// BlueZ over libdbus (DbusBus.h).
#include "io/DbusBus.h"

#include <dbus/dbus.h>
#include <stdarg.h>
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
constexpr const char* kManagerIface = "org.bluez.AgentManager1";
constexpr const char* kDeviceIface = "org.bluez.Device1";
constexpr const char* kAdapterIface = "org.bluez.Adapter1";
constexpr const char* kPropsIface = "org.freedesktop.DBus.Properties";
constexpr const char* kObjectManagerIface = "org.freedesktop.DBus.ObjectManager";
constexpr const char* kNameOwnerMatch =
        "type='signal',sender='org.freedesktop.DBus',path='/org/freedesktop/DBus',"
        "interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.bluez'";
// A controller that comes while bluetoothd stays (a dongle plugged in, the driver loaded again, a
// UART controller attached after the agent started, one that starts again after a suspend):
// ObjectManager's InterfacesAdded (oa{sa{sv}}), the object and the interfaces that came to it.
constexpr const char* kObjectsMatch =
        "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager',"
        "member='InterfacesAdded'";
constexpr const char* kAlreadyExists = "org.bluez.Error.AlreadyExists";
// The error of a call that could not be sent (no memory, or the connection is gone).
constexpr const char* kNotSent = "org.freedesktop.DBus.Error.Disconnected";
// Messages handled in one turn of the main loop, so that a flood of signals holds up neither
// SIGTERM nor the agent's deadlines: the rest comes in the next turn, which does not wait.
constexpr int kMaxDispatch = 64;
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

// GetManagedObjects' a{oa{sa{sv}}}. False for no reply, an error, or a reply of another shape.
bool readObjects(DBusMessage* reply, Objects* out) {
    DBusMessageIter it;
    if (!reply || !dbus_message_has_signature(reply, "a{oa{sa{sv}}}") || !dbus_message_iter_init(reply, &it))
        return false;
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

DeviceInfo deviceOf(const std::string& path, const Props& p) {
    DeviceInfo d;
    d.path = path;
    d.mac = str(p, "Address");
    d.known = !d.mac.empty();   // Device1 always has it
    const std::string alias = str(p, "Alias");
    d.name = alias.empty() ? str(p, "Name") : alias;
    d.paired = flag(p, "Paired");
    d.trusted = flag(p, "Trusted");
    d.connected = flag(p, "Connected");
    // BlueZ makes the Icon from the Class, or from a Bluetooth LE device's Appearance.
    const uint32_t kind = (number(p, "Class") >> 8) & 0x1F;   // the major device class
    const std::string icon = str(p, "Icon");
    d.input = kind == 0x05 || icon.compare(0, 6, "input-") == 0;
    d.audio = kind == 0x04 || icon.compare(0, 6, "audio-") == 0;
    return d;
}

// ---- calls to BlueZ -----------------------------------------------------------------------------

// A method call for BlueZ with its arguments, as dbus_message_append_args takes them (ended by
// DBUS_TYPE_INVALID). nullptr when there is no memory for it: ask and request take that as a call
// that failed.
DBusMessage* methodCall(const std::string& path, const char* iface, const char* member, int firstType, ...) {
    DBusMessage* m = dbus_message_new_method_call(kBluez, path.c_str(), iface, member);
    if (!m) return nullptr;
    va_list args;
    va_start(args, firstType);
    const bool ok = dbus_message_append_args_valist(m, firstType, args) != FALSE;
    va_end(args);
    if (ok) return m;
    dbus_message_unref(m);
    return nullptr;
}

// Properties.Set of a boolean.
DBusMessage* setCall(const std::string& path, const char* iface, const char* name, bool value) {
    DBusMessage* m = methodCall(path, kPropsIface, "Set", DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &name,
                                DBUS_TYPE_INVALID);
    if (!m) return nullptr;
    DBusMessageIter it, var;
    dbus_message_iter_init_append(m, &it);
    const dbus_bool_t b = value ? TRUE : FALSE;
    if (dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, DBUS_TYPE_BOOLEAN_AS_STRING, &var) &&
        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b) && dbus_message_iter_close_container(&it, &var))
        return m;
    dbus_message_unref(m);
    return nullptr;
}

DBusMessage* objectsCall() {
    return methodCall("/", kObjectManagerIface, "GetManagedObjects", DBUS_TYPE_INVALID);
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

struct Waiting {
    DbusBus::Done done;
};

void freeWaiting(void* data) {
    delete static_cast<Waiting*>(data);
}

// The answer of a call request() sent, or libdbus's own error when none came in time.
void pendingNotify(DBusPendingCall* pc, void* data) {
    DbusBus::Done done = std::move(static_cast<Waiting*>(data)->done);
    DBusMessage* r = dbus_pending_call_steal_reply(pc);
    dbus_pending_call_unref(pc);   // request()'s; `data` may be gone after it
    std::string error;
    if (!r || dbus_message_get_type(r) == DBUS_MESSAGE_TYPE_ERROR) {
        const char* n = r ? dbus_message_get_error_name(r) : nullptr;
        error = n ? n : "org.freedesktop.DBus.Error.NoReply";
    }
    done(r, error);
    if (r) dbus_message_unref(r);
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
    // player's registration is then tried on a timer while no controller is there (registerPlayer).
    dbus_bus_add_match(conn_, kObjectsMatch, &e);
    if (dbus_error_is_set(&e)) {
        log(std::string("could not watch the controllers: ") + (e.message ? e.message : "?"));
        dbus_error_free(&e);
    } else {
        watching_ = true;
    }
    // A failed check says nothing, and if BlueZ is there no NameOwnerChanged comes: the registration
    // is tried, again and again until it is through.
    const bool there = dbus_bus_name_has_owner(conn_, kBluez, &e);
    const bool unknown = dbus_error_is_set(&e) != FALSE;
    if (unknown) dbus_error_free(&e);
    if (there || unknown) {
        registerAgent();
    } else {
        log("waiting for bluetoothd");
    }
    return true;
}

bool DbusBus::connected() const {
    return dbus_connection_get_is_connected(conn_) != FALSE;
}

void DbusBus::tryAgain(Ms* at, Ms* wait) {
    *wait = nextRetryMs(*wait);
    *at = now_() + *wait;
}

// The registrations do not wait for their answers: a bluetoothd that is there and does not answer
// stops nothing else (a SIGTERM, the media buttons, the agent's deadlines). An answer that comes
// after bluetoothd has gone or been replaced (epoch_) counts for nothing.
void DbusBus::registration(DBusMessage* m, Done done) {
    const unsigned epoch = epoch_;
    request(m, kRegisterTimeoutMs, [this, epoch, done](DBusMessage* r, const std::string& error) {
        if (epoch == epoch_) done(r, error);
    });
}

void DbusBus::registerAgent() {
    retryAt_ = -1;
    const char* path = kAgentPath;
    const char* cap = kCapability;
    DBusMessage* m = methodCall("/org/bluez", kManagerIface, "RegisterAgent", DBUS_TYPE_OBJECT_PATH, &path,
                                DBUS_TYPE_STRING, &cap, DBUS_TYPE_INVALID);
    registration(m, [this](DBusMessage* r, const std::string& error) {
        if (!error.empty() && error != kAlreadyExists) {
            log("RegisterAgent failed: " + error + "; trying again");
            tryAgain(&retryAt_, &retryWait_);
            return;
        }
        // bluetoothd's own name on the bus: from here on only it is listened to (fromBluez).
        const char* sender = r ? dbus_message_get_sender(r) : nullptr;
        owner_ = sender ? sender : "";
        requestDefault();
    });
}

void DbusBus::requestDefault() {
    const char* path = kAgentPath;
    DBusMessage* m = methodCall("/org/bluez", kManagerIface, "RequestDefaultAgent", DBUS_TYPE_OBJECT_PATH, &path,
                                DBUS_TYPE_INVALID);
    registration(m, [this](DBusMessage*, const std::string& error) {
        if (!error.empty()) {
            log("RequestDefaultAgent failed: " + error + "; trying again");
            tryAgain(&retryAt_, &retryWait_);
            return;
        }
        retryWait_ = 0;
        log(std::string("registered as the default agent (") + kCapability + ")");
        if (agent_) agent_->setRegistered(true);
        registerPlayer();
    });
}

void DbusBus::registerPlayer() {
    playerRetryAt_ = -1;
    if (!media_) return;
    registration(objectsCall(), [this](DBusMessage* r, const std::string& error) {
        Objects objs;
        if (!readObjects(r, &objs)) {
            log("no list of the controllers" + (error.empty() ? error : ": " + error) + "; trying again");
            tryAgain(&playerRetryAt_, &playerRetryWait_);
            return;
        }
        bool any = false;
        for (const auto& o : objs) {
            std::vector<std::string> ifaces;
            for (const auto& i : o.second) ifaces.push_back(i.first);
            if (!offersPlayer(ifaces)) continue;
            any = true;
            registerPlayerOn(o.first);
        }
        if (any) return;
        // Its media interface appearing brings the registration (onSignal's InterfacesAdded). Nothing
        // is asked on a timer, which never stopped on a device whose controller is gone for good. The
        // timer is for a bus that refused the watch.
        log("no controller with a media interface yet");
        if (!watching_) tryAgain(&playerRetryAt_, &playerRetryWait_);
    });
}

void DbusBus::registerPlayerOn(const std::string& controller) {
    const char* path = kPlayerPath;
    DBusMessage* m = methodCall(controller, kMediaIface, "RegisterPlayer", DBUS_TYPE_OBJECT_PATH, &path,
                                DBUS_TYPE_INVALID);
    if (m) {
        DBusMessageIter it;
        dbus_message_iter_init_append(m, &it);
        // The position as it is now (stateNow), not as last sent: BlueZ counts on from what it gets.
        putProps(&it, media_->stateNow(), nullptr);
    }
    registration(m, [this, controller](DBusMessage*, const std::string& error) {
        if (error.empty() || error == kAlreadyExists) {
            playerRetryWait_ = 0;
            log("registered the media player for " + controller);
        } else if (error == "org.freedesktop.DBus.Error.UnknownObject" ||
                   error == "org.freedesktop.DBus.Error.UnknownMethod" ||
                   error == "org.freedesktop.DBus.Error.UnknownInterface") {
            // It went between being found and this call. The player is registered when it comes back.
            log("the controller " + controller + " went before the media player was registered");
            if (!watching_) tryAgain(&playerRetryAt_, &playerRetryWait_);
        } else {
            log("RegisterPlayer failed for " + controller + ": " + error + "; trying again");
            tryAgain(&playerRetryAt_, &playerRetryWait_);
        }
    });
}

void DbusBus::playerChanged(const PlayerState& state, const PlayerChange& what) {
    // A signal nobody has asked for goes no further than the bus. RegisterPlayer carries the state as
    // it was when it was sent, and what changes before its answer is here is told as well.
    if (owner_.empty() || !what.any()) return;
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

// ---- the agent object --------------------------------------------------------------------------

// The system bus lets only root call the agent (BlueZ's bluetooth.conf), but any program may send it
// a signal, so a game could tell it that bluetoothd went away or that a controller came.
bool DbusBus::fromBluez(DBusMessage* msg) const {
    return !owner_.empty() && dbus_message_has_sender(msg, owner_.c_str());
}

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
    if (!fromBluez(msg)) {
        const char* sender = dbus_message_get_sender(msg);
        log(std::string("ignored ") + member + " from " + (sender ? sender : "nobody") + ", which is not bluetoothd");
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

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
        agent_->released();
        // BlueZ sends it as it ends, and its end stops this try (NameOwnerChanged).
        tryAgain(&retryAt_, &retryWait_);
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
    if (!fromBluez(msg)) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;   // the buttons, as the agent's calls
    if (media_->method(member)) {
        if (!dbus_message_get_no_reply(msg)) sendReply(dbus_message_new_method_return(msg));
    } else {
        sendReply(dbus_message_new_error(msg, "org.freedesktop.DBus.Error.NotSupported", "not supported"));
    }
    return DBUS_HANDLER_RESULT_HANDLED;
}

int DbusBus::onSignal(DBusMessage* msg) {
    if (dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged") &&
        dbus_message_has_sender(msg, "org.freedesktop.DBus")) {
        DBusError e;
        dbus_error_init(&e);
        const char* name = nullptr;
        const char* oldOwner = nullptr;
        const char* newOwner = nullptr;
        if (dbus_message_get_args(msg, &e, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &oldOwner, DBUS_TYPE_STRING,
                                  &newOwner, DBUS_TYPE_INVALID) &&
            strcmp(name, kBluez) == 0) {
            epoch_++;
            owner_.clear();
            retryAt_ = playerRetryAt_ = -1;
            retryWait_ = playerRetryWait_ = 0;
            // Requests of the bluetoothd that went away need no answer.
            for (auto& c : calls_) dbus_message_unref(c.second);
            calls_.clear();
            if (agent_) agent_->released();
            if (newOwner && *newOwner) {
                log("bluetoothd is there");
                registerAgent();
            } else {
                log("bluetoothd went away");
            }
        }
        if (dbus_error_is_set(&e)) dbus_error_free(&e);
    } else if (dbus_message_is_signal(msg, kObjectManagerIface, "InterfacesAdded") && media_ && fromBluez(msg) &&
               dbus_message_has_signature(msg, "oa{sa{sv}}")) {
        // The object, then its interfaces, each with its properties, of which only the names are read.
        DBusMessageIter it, arr;
        const char* path = nullptr;
        std::vector<std::string> ifaces;
        dbus_message_iter_init(msg, &it);
        dbus_message_iter_get_basic(&it, &path);
        dbus_message_iter_next(&it);
        dbus_message_iter_recurse(&it, &arr);
        while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY) {
            DBusMessageIter entry;
            const char* name = nullptr;
            dbus_message_iter_recurse(&arr, &entry);
            dbus_message_iter_get_basic(&entry, &name);
            ifaces.push_back(name);
            dbus_message_iter_next(&arr);
        }
        // A controller with the media interface is there: a new one, or one that went and came back,
        // with which BlueZ dropped the player.
        if (offersPlayer(ifaces)) registerPlayerOn(path);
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

DBusMessage* DbusBus::ask(DBusMessage* m) {
    if (!m) return nullptr;
    DBusError e;
    dbus_error_init(&e);
    DBusMessage* r = dbus_connection_send_with_reply_and_block(conn_, m, kCallTimeoutMs, &e);
    dbus_message_unref(m);
    if (!r) dbus_error_free(&e);
    return r;
}

DeviceInfo DbusBus::device(const std::string& path) {
    if (path.empty() || !dbus_validate_path(path.c_str(), nullptr)) return DeviceInfo();
    const char* iface = kDeviceIface;
    DBusMessage* r = ask(methodCall(path, kPropsIface, "GetAll", DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID));
    if (!r) return DeviceInfo();
    Props p;
    DBusMessageIter it;
    if (dbus_message_iter_init(r, &it)) readDict(&it, &p);
    dbus_message_unref(r);
    return deviceOf(path, p);
}

bool DbusBus::listDevices(std::vector<DeviceInfo>* out) {
    DBusMessage* r = ask(objectsCall());
    Objects objs;
    const bool read = readObjects(r, &objs);
    if (r) dbus_message_unref(r);
    for (const auto& o : objs) {
        auto dev = o.second.find(kDeviceIface);
        if (dev != o.second.end()) out->push_back(deviceOf(o.first, dev->second));
    }
    return read;
}

void DbusBus::later(std::function<void()> fn) {
    later_.push_back(std::move(fn));
}

void DbusBus::request(DBusMessage* m, int timeoutMs, Done done) {
    DBusPendingCall* pc = nullptr;
    const bool sent = m && dbus_connection_send_with_reply(conn_, m, &pc, timeoutMs) && pc;
    if (m) dbus_message_unref(m);
    if (sent) {
        Waiting* w = new Waiting{done};
        if (dbus_pending_call_set_notify(pc, pendingNotify, w, freeWaiting)) return;   // pc: pendingNotify's
        delete w;
        dbus_pending_call_cancel(pc);
        dbus_pending_call_unref(pc);
    }
    later([done]() { done(nullptr, kNotSent); });
}

// Never inside the call that started it, nor inside libdbus: after the dispatch.
DbusBus::Done DbusBus::tellAgent(std::function<void(Agent&, const std::string&)> fn) {
    return [this, fn](DBusMessage*, const std::string& error) {
        later([this, fn, error]() {
            if (agent_) fn(*agent_, error);
        });
    };
}

void DbusBus::pair(const std::string& path, int timeoutMs) {
    request(methodCall(path, kDeviceIface, "Pair", DBUS_TYPE_INVALID), timeoutMs,
            tellAgent([path](Agent& a, const std::string& error) { a.pairDone(path, error.empty(), error); }));
}

void DbusBus::connect(const std::string& path, int timeoutMs) {
    request(methodCall(path, kDeviceIface, "Connect", DBUS_TYPE_INVALID), timeoutMs,
            tellAgent([path](Agent& a, const std::string& error) { a.connectDone(path, error.empty()); }));
}

void DbusBus::cancelPairing(const std::string& path) {
    if (path.empty() || !dbus_validate_path(path.c_str(), nullptr)) return;
    DBusMessage* m = methodCall(path, kDeviceIface, "CancelPairing", DBUS_TYPE_INVALID);
    if (!m) return;
    dbus_message_set_no_reply(m, TRUE);
    dbus_connection_send(conn_, m, nullptr);
    dbus_message_unref(m);
}

void DbusBus::setTrusted(const std::string& path) {
    if (path.empty() || !dbus_validate_path(path.c_str(), nullptr)) return;
    request(setCall(path, kDeviceIface, "Trusted", true), kRegisterTimeoutMs,
            [this, path](DBusMessage*, const std::string& error) {
                if (!error.empty()) log("could not mark " + macOfPath(path) + " as trusted: " + error);
            });
}

void DbusBus::powerOn(int timeoutMs) {
    DBusMessage* r = ask(objectsCall());
    Objects objs;
    readObjects(r, &objs);
    if (r) dbus_message_unref(r);
    std::vector<std::string> controllers;
    for (const auto& o : objs) {
        if (o.second.count(kAdapterIface)) controllers.push_back(o.first);
    }
    const Done answer = tellAgent([](Agent& a, const std::string& error) { a.poweredDone(error.empty()); });
    if (controllers.empty()) {
        answer(nullptr, "no controller");
        return;
    }
    // Every controller: which of two the sleep turned off (bluetoothctl's own choice) is not known
    // here, and one that is on stays so. One answer for all of them, a success if one took it.
    auto left = std::make_shared<size_t>(controllers.size());
    auto on = std::make_shared<bool>(false);
    for (const std::string& path : controllers) {
        request(setCall(path, kAdapterIface, "Powered", true), timeoutMs,
                [this, path, left, on, answer](DBusMessage*, const std::string& error) {
                    if (error.empty()) *on = true;
                    else log(path + " did not power on: " + error);
                    if (--*left == 0) answer(nullptr, *on ? std::string() : error);
                });
    }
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

    dispatchSome();
    // The answers, each of which may start another call: at most a few rounds.
    for (int round = 0; round < 8 && !later_.empty(); round++) {
        std::vector<std::function<void()>> now_due;
        now_due.swap(later_);
        for (auto& fn : now_due) fn();
    }
    // After the dispatch, which may have brought the news that bluetoothd went or came back.
    if (retryAt_ >= 0 && now >= retryAt_) registerAgent();
    if (playerRetryAt_ >= 0 && now >= playerRetryAt_) registerPlayer();
    // What the answers' blocking calls queued; anything left after this, pollTimeoutMs returns 0 for.
    dispatchSome();
}

void DbusBus::dispatchSome() {
    for (int i = 0; i < kMaxDispatch; i++) {
        if (dbus_connection_dispatch(conn_) != DBUS_DISPATCH_DATA_REMAINS) return;
    }
}

}  // namespace btagent
}  // namespace thimsy
