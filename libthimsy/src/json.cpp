// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Value, which is C++'s own, and the reader and writer over rust/crates/thimsy-base/src/json.rs.
#include "thimsy/json.h"

#include <utility>

#include "ffi.h"

namespace thimsy {
namespace json {

namespace {

const Value& nullValue() {
    static const Value v;
    return v;
}

const std::string& emptyString() {
    static const std::string s;
    return s;
}

}  // namespace

// ---- Value -------------------------------------------------------------------------------------

int64_t Value::asInt(int64_t def) const { return isInt() ? int_ : def; }

const std::string& Value::asString() const { return isString() ? str_ : emptyString(); }

size_t Value::size() const {
    if (type_ == Type::Array) return arr_.size();
    if (type_ == Type::Object) return obj_.size();
    return 0;
}

const std::vector<Value>& Value::elements() const {
    static const std::vector<Value> empty;
    return type_ == Type::Array ? arr_ : empty;
}

const Value& Value::operator[](size_t i) const {
    return type_ == Type::Array && i < arr_.size() ? arr_[i] : nullValue();
}

void Value::push(Value v) {
    if (type_ == Type::Null) type_ = Type::Array;
    if (type_ == Type::Array) arr_.push_back(std::move(v));
}

const std::vector<Member>& Value::members() const {
    static const std::vector<Member> empty;
    return type_ == Type::Object ? obj_ : empty;
}

const Value* Value::find(std::string_view key) const {
    if (type_ != Type::Object) return nullptr;
    for (const Member& m : obj_) {
        if (m.key == key) return &m.value;
    }
    return nullptr;
}

const Value& Value::operator[](std::string_view key) const {
    const Value* v = find(key);
    return v ? *v : nullValue();
}

Value& Value::set(std::string_view key, Value v) {
    if (type_ == Type::Null) type_ = Type::Object;
    for (Member& m : obj_) {
        if (m.key == key) {
            m.value = std::move(v);
            return m.value;
        }
    }
    obj_.push_back(Member{std::string(key), std::move(v)});
    return obj_.back().value;
}

bool Value::operator==(const Value& o) const {
    if (type_ != o.type_) return false;
    switch (type_) {
        case Type::Null: return true;
        case Type::Bool: return bool_ == o.bool_;
        case Type::Number:
            if (isInt_ && o.isInt_) return int_ == o.int_;
            return num_ == o.num_;
        case Type::String: return str_ == o.str_;
        case Type::Array: return arr_ == o.arr_;
        case Type::Object:
            if (obj_.size() != o.obj_.size()) return false;
            for (size_t i = 0; i < obj_.size(); ++i) {
                if (obj_[i].key != o.obj_[i].key || obj_[i].value != o.obj_[i].value) return false;
            }
            return true;
    }
    return false;
}

// ---- Reader ------------------------------------------------------------------------------------

// Puts a document together from its pieces.
class Parser {
 public:
    static void take(void* context, const ThimsyJsonPiece* piece) { static_cast<Parser*>(context)->add(*piece); }

    Value document;

 private:
    void add(const ThimsyJsonPiece& p) {
        switch (p.kind) {
            case kThimsyNull: put(Value()); break;
            case kThimsyBool: put(Value(p.integer != 0)); break;
            case kThimsyInt: put(Value(p.integer)); break;
            case kThimsyFloat: put(Value(p.number)); break;
            case kThimsyString: put(Value(ffi::view(p.text))); break;
            case kThimsyKey: key_ = ffi::view(p.text); break;
            case kThimsyBeginArray: open_.push_back(put(Value::array())); break;
            case kThimsyBeginObject: open_.push_back(put(Value::object())); break;
            case kThimsyEndArray:
            case kThimsyEndObject: open_.pop_back(); break;
        }
    }

    // Where the value is now. That stays so while it is open: only the innermost open one grows.
    Value* put(Value v) {
        if (open_.empty()) {
            document = std::move(v);
            return &document;
        }
        Value* in = open_.back();
        if (in->isArray()) {
            in->arr_.push_back(std::move(v));
            return &in->arr_.back();
        }
        in->obj_.push_back(Member{std::move(key_), std::move(v)});
        return &in->obj_.back().value;
    }

    std::vector<Value*> open_;
    std::string key_;
};

bool parse(std::string_view text, Value* out, std::string* err, const ParseOptions& opts) {
    Parser p;
    if (!thimsy_json_parse(ffi::text(text), opts.anyBytes, Parser::take, &p, ffi::assign, err)) return false;
    *out = std::move(p.document);
    return true;
}

// ---- Writer ------------------------------------------------------------------------------------

namespace {

void put(ThimsyJsonWriter* w, ThimsyJsonKind kind, std::string_view text = {}, int64_t integer = 0, double number = 0) {
    const ThimsyJsonPiece piece{kind, ffi::text(text), integer, number};
    thimsy_json_writer_put(w, &piece);
}

void putValue(ThimsyJsonWriter* w, const Value& v) {
    switch (v.type()) {
        case Value::Type::Null: put(w, kThimsyNull); return;
        case Value::Type::Bool: put(w, kThimsyBool, {}, v.asBool()); return;
        case Value::Type::Number:
            if (v.isInt()) put(w, kThimsyInt, {}, v.asInt());
            else put(w, kThimsyFloat, {}, 0, v.asDouble());
            return;
        case Value::Type::String: put(w, kThimsyString, v.asString()); return;
        case Value::Type::Array:
            put(w, kThimsyBeginArray);
            for (const Value& e : v.elements()) putValue(w, e);
            put(w, kThimsyEndArray);
            return;
        case Value::Type::Object:
            put(w, kThimsyBeginObject);
            for (const Member& m : v.members()) {
                put(w, kThimsyKey, m.key);
                putValue(w, m.value);
            }
            put(w, kThimsyEndObject);
            return;
    }
}

}  // namespace

std::string write(const Value& v, const WriteOptions& opts) {
    ThimsyJsonWriter* w = thimsy_json_writer_new(opts.indent, opts.asciiOnly);
    putValue(w, v);
    std::string out;
    thimsy_json_writer_finish(w, ffi::assign, &out);
    return out;
}

}  // namespace json
}  // namespace thimsy
