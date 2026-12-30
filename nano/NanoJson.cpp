// NanoJson.h's functions, which are Rust: rust/crates/nano-core/src/json.rs.
#include "NanoJson.h"

#include "NanoFfiCall.h"

namespace android {
namespace njson {

// A value crosses as its type's number and what is in it.
static void wire(nanoffi::Out& out, Value& v) {
    out((uint8_t)v.type);
    switch (v.type) {
        case Type::Null:   break;
        case Type::Bool:   out(v.b); break;
        case Type::Number: out(v.num); break;
        case Type::String: out(v.str); break;
        case Type::Array:  out(v.arr); break;
        case Type::Object: out(v.obj); break;
    }
}
static void wire(nanoffi::In& in, Value& v) {
    v.type = (Type)in.take<uint8_t>();
    switch (v.type) {
        case Type::Null:   break;
        case Type::Bool:   in(v.b); break;
        case Type::Number: in(v.num); break;
        case Type::String: in(v.str); break;
        case Type::Array:  in(v.arr); break;
        case Type::Object: in(v.obj); break;
    }
}

bool parse(const std::string& text, Value* out, size_t maxValues) {
    if (!out) return false;
    auto [value, whole] = nanoffi::call<std::pair<Value, bool>>(nano_ffi_json_parse, text, maxValues);
    *out = std::move(value);
    return whole;
}

std::string serialize(const Value& v, bool pretty) {
    return nanoffi::call<std::string>(nano_ffi_json_serialize, v, pretty);
}

std::string utf8Text(const std::string& s) { return nanoffi::call<std::string>(nano_ffi_json_utf8_text, s); }

} // namespace njson
} // namespace android
