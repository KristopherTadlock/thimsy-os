// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/LaunchInfo.h"

#include <utility>

#include "thimsy/json.h"

namespace thimsy {
namespace stage {
namespace {

bool fail(std::string* err, const std::string& why) {
    if (err) *err = why;
    return false;
}

// A string field: absent or null leaves *out; any other non-string type is an error.
bool readString(const json::Value& doc, const char* key, std::string* out, std::string* err) {
    const json::Value* v = doc.find(key);
    if (!v || v->isNull()) return true;
    if (!v->isString()) return fail(err, std::string("launch.json: \"") + key + "\" is not a string");
    *out = v->asString();
    return true;
}

}  // namespace

std::string baseName(const std::string& path) {
    size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool LaunchInfo::retroarch() const {
    if (close == "retroarch") return true;
    if (close == "sigterm") return false;
    if (kind == "retroarch") return true;
    return !argv.empty() && baseName(argv.front()) == "retroarch";
}

std::string LaunchInfo::script() const {
    if (!rom.empty()) return rom;
    return argv.empty() ? std::string() : argv.back();
}

bool parseLaunchInfo(const std::string& text, LaunchInfo* out, std::string* err) {
    json::Value doc;
    std::string why;
    if (!json::parse(text, &doc, &why)) return fail(err, "launch.json: " + why);
    if (!doc.isObject()) return fail(err, "launch.json: not an object");
    LaunchInfo info;
    if (!readString(doc, "definition", &info.definition, err)) return false;
    if (info.definition.empty()) return fail(err, "launch.json: no \"definition\"");
    if (!readString(doc, "kind", &info.kind, err)) return false;
    if (!readString(doc, "rom", &info.rom, err)) return false;
    if (!readString(doc, "display", &info.display, err)) return false;
    if (info.display.empty()) info.display = "kms";
    if (!readString(doc, "close", &info.close, err)) return false;
    if (!info.close.empty() && info.close != "retroarch" && info.close != "sigterm")
        return fail(err, "launch.json: \"close\" is neither \"retroarch\" nor \"sigterm\"");
    if (const json::Value* g = doc.find("close_grace_ms")) {
        if (!g->isNull()) {
            if (!g->isInt() || g->asInt() < 0 || g->asInt() > 60000)
                return fail(err, "launch.json: \"close_grace_ms\" is not a whole number of milliseconds (0-60000)");
            info.closeGraceMs = static_cast<int>(g->asInt());
        }
    }
    if (const json::Value* c = doc.find("close_clean")) {
        if (!c->isNull()) {
            if (!c->isBool()) return fail(err, "launch.json: \"close_clean\" is not true or false");
            info.closeClean = c->asBool();
        }
    }
    if (!readString(doc, "output", &info.output, err)) return false;
    if (const json::Value* a = doc.find("argv")) {
        if (!a->isNull()) {
            if (!a->isArray()) return fail(err, "launch.json: \"argv\" is not an array");
            for (const json::Value& e : a->elements()) {
                if (!e.isString()) return fail(err, "launch.json: an \"argv\" entry is not a string");
                info.argv.push_back(e.asString());
            }
        }
    }
    if (const json::Value* r = doc.find("rotation")) {
        if (!r->isNull()) {
            if (!r->isInt() || (r->asInt() != 0 && r->asInt() != 90 && r->asInt() != 180 && r->asInt() != 270))
                return fail(err, "launch.json: \"rotation\" must be 0, 90, 180 or 270");
            info.rotation = static_cast<int>(r->asInt());
        }
    }
    if (const json::Value* t = doc.find("first_frame_timeout_s")) {
        if (!t->isNull()) {
            if (!t->isInt() || t->asInt() < 1 || t->asInt() > 600)
                return fail(err, "launch.json: \"first_frame_timeout_s\" is not a whole number of seconds (1-600)");
            info.firstFrameTimeoutS = static_cast<int>(t->asInt());
        }
    }
    *out = std::move(info);
    return true;
}

}  // namespace stage
}  // namespace thimsy
