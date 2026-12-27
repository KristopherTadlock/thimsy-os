// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Requests.h"

namespace thimsy {
namespace session {
namespace {

struct VerbName {
    const char* name;
    Verb verb;
    bool needsArg;
};

constexpr VerbName kVerbs[] = {
    {"sleep", Verb::Sleep, false},
    {"poweroff", Verb::PowerOff, false},
    {"reboot", Verb::Reboot, false},
    {"quit-game", Verb::QuitGame, false},
    {"eject", Verb::Eject, true},
    {"scrape", Verb::Scrape, false},
    {"restart-nano", Verb::RestartNano, false},
    {"brightness", Verb::Brightness, true},
    {"take-ownership", Verb::TakeOwnership, true},
    {"keep-read-only", Verb::KeepReadOnly, true},
    {"volume", Verb::Volume, true},
};

bool allDigits(std::string_view s) {
    if (s.empty() || s.size() > 18) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

bool fail(std::string* err, const std::string& why) {
    if (err) *err = why;
    return false;
}

bool printable(std::string_view s, bool spaceOk) {
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u > 0x7e || u < 0x20 || (u == 0x20 && !spaceOk)) return false;
    }
    return true;
}

const VerbName* builtin(std::string_view word) {
    for (const VerbName& n : kVerbs) {
        if (word == n.name) return &n;
    }
    return nullptr;
}

// The built-in table alone (today's verbs).
bool parseBuiltin(std::string_view s, Request* r, std::string* err) {
    std::string_view verb = s;
    std::string_view arg;
    bool hasArg = false;
    size_t colon = s.find(':');
    if (colon != std::string_view::npos) {
        verb = s.substr(0, colon);
        arg = s.substr(colon + 1);
        hasArg = true;
    }
    const VerbName* found = builtin(verb);
    if (!found) return fail(err, "unknown request '" + std::string(verb) + "'");
    if (found->needsArg && (!hasArg || arg.empty())) return fail(err, std::string(found->name) + " needs an argument");
    if (!found->needsArg && hasArg) return fail(err, std::string(found->name) + " takes no argument");
    r->verb = found->verb;
    r->arg = std::string(arg);
    if (r->verb == Verb::Brightness) {
        if (!allDigits(r->arg) || r->arg.size() > 3 || std::stoi(r->arg) > 100) {
            return fail(err, "brightness must be 0 to 100");
        }
    }
    if (r->verb == Verb::Volume) {
        if (!allDigits(r->arg) || r->arg.size() > 3 || std::stoi(r->arg) > 100) {
            return fail(err, "volume must be 0 to 100");
        }
    }
    if (r->verb == Verb::Eject || r->verb == Verb::TakeOwnership || r->verb == Verb::KeepReadOnly) {
        for (char c : r->arg) {
            bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-';
            if (!ok) return fail(err, "bad volume id");
        }
    }
    return true;
}

}  // namespace

const char* toString(Verb v) {
    if (v == Verb::Module) return "module";
    for (const VerbName& n : kVerbs) {
        if (n.verb == v) return n.name;
    }
    return "?";
}

bool VerbTable::add(std::string_view prefix, int owner, std::string* err) {
    const std::string p(prefix);
    if (p.empty()) return fail(err, "empty verb");
    if (!printable(p, false)) return fail(err, "verb '" + p + "' has a space or a control byte");
    if (p.front() == ':') return fail(err, "verb '" + p + "' starts with ':'");
    const std::string_view word = std::string_view(p).substr(0, p.find(':'));
    if (allDigits(word)) return fail(err, "verb '" + p + "' would read as a sequence number");
    if (const VerbName* b = builtin(word)) {
        if (b->needsArg) return fail(err, "verb '" + p + "' belongs to the built-in " + b->name);
        if (word.size() == p.size()) return fail(err, "verb '" + p + "' is a built-in");
    }
    for (const Entry& e : entries_) {
        if (e.prefix == p) return fail(err, "verb '" + p + "' is claimed already");
    }
    entries_.push_back(Entry{p, owner});
    return true;
}

int VerbTable::match(std::string_view body, std::string* name, std::string* arg) const {
    const Entry* best = nullptr;
    for (const Entry& e : entries_) {
        const std::string& p = e.prefix;
        if (body.size() < p.size() || body.compare(0, p.size(), p) != 0) continue;
        // A prefix ending in ':' or '-' is open ("perf:fixed-" takes "perf:fixed-on"); a bare word
        // takes itself or itself and ':' ("launch" takes "launch:now", never "launcher").
        const bool open = p.back() == ':' || p.back() == '-';
        const bool fits = body.size() == p.size() || open || body[p.size()] == ':';
        if (!fits) continue;
        if (!best || p.size() > best->prefix.size()) best = &e;
    }
    if (!best) return -1;
    std::string_view rest = body.substr(best->prefix.size());
    if (best->prefix.back() != ':' && best->prefix.back() != '-' && !rest.empty() && rest.front() == ':') rest.remove_prefix(1);
    if (name) *name = best->prefix;
    if (arg) *arg = std::string(rest);
    return best->owner;
}

std::vector<std::string> VerbTable::prefixes() const {
    std::vector<std::string> out;
    for (const Entry& e : entries_) out.push_back(e.prefix);
    return out;
}

bool parseRequest(std::string_view value, Request* out, std::string* err, const VerbTable* modules) {
    std::string_view s = trim(value);
    Request r;
    size_t colon = s.find(':');
    if (colon != std::string_view::npos && allDigits(s.substr(0, colon))) {
        r.seq = std::string(s.substr(0, colon));
        s.remove_prefix(colon + 1);
    }
    std::string why;
    if (parseBuiltin(s, &r, &why)) {
        *out = r;
        return true;
    }
    if (modules && !s.empty() && printable(s, true)) {
        const int owner = modules->match(s, &r.name, &r.arg);
        if (owner >= 0) {
            r.verb = Verb::Module;
            r.module = owner;
            *out = r;
            return true;
        }
    }
    return fail(err, why);
}

bool parsePowerctl(std::string_view value, Request* out) {
    std::string_view s = trim(value);
    std::string_view word = s.substr(0, s.find(','));
    Request r;
    if (word == "shutdown") {
        r.verb = Verb::PowerOff;
    } else if (word == "reboot") {
        r.verb = Verb::Reboot;
    } else {
        return false;
    }
    *out = r;
    return true;
}

std::string doneValue(const Request& r, std::string_view result) {
    std::string head = r.seq;
    if (head.empty() && r.verb == Verb::Module) {
        head = r.name;
        while (!head.empty() && head.back() == ':') head.pop_back();
    } else if (head.empty()) {
        head = toString(r.verb);
    }
    std::string v = head + ":" + std::string(result);
    if (v.size() > 91) v.resize(91);
    return v;
}

std::vector<std::string> newRequests(std::string_view value, std::string_view last) {
    std::vector<std::string> lines;
    for (size_t pos = 0; pos < value.size();) {
        size_t end = value.find('\n', pos);
        if (end == std::string_view::npos) end = value.size();
        if (end > pos) lines.emplace_back(value.substr(pos, end - pos));
        pos = end + 1;
    }
    if (lines.size() < 2) return lines;
    if (lines.back() == last) return {};
    const unsigned long long read = std::stoull(takenValue(last));
    if (std::stoull(takenValue(lines.back())) <= read) return lines;   // begun again at 1
    std::vector<std::string> fresh;
    for (const std::string& line : lines) {
        if (std::stoull(takenValue(line)) > read) fresh.push_back(line);
    }
    return fresh;
}

std::string lastRequest(std::string_view value) {
    const std::string_view s = trim(value);
    const size_t nl = s.rfind('\n');
    return std::string(nl == std::string_view::npos ? s : s.substr(nl + 1));
}

std::string takenValue(std::string_view value) {
    const std::string line = lastRequest(value);
    const std::string seq = line.substr(0, line.find(':'));
    return seq.size() < line.size() && allDigits(seq) ? seq : "0";
}

bool wakeWaits(std::string_view value, std::string_view last) {
    if (lastRequest(value) == last) return false;
    for (const std::string& line : newRequests(value, last)) {
        if (line == takenValue(line) + ":wake") return true;
    }
    return false;
}

bool RequestFilter::accept(const Request& r) {
    if (r.seq.empty()) {
        forget();   // the next numbered request starts again at 1
        return true;
    }
    // The body too: the same number with another verb is another request (the key held something
    // in between that this process never read).
    const std::string body = std::string(toString(r.verb)) + '\n' + r.name + '\n' + r.arg;
    if (r.seq == lastSeq_ && body == lastBody_) return false;
    lastSeq_ = r.seq;
    lastBody_ = body;
    return true;
}

void RequestFilter::forget() {
    lastSeq_.clear();
    lastBody_.clear();
}

bool gamePidAllowed(pid_t pid, uid_t pidUid, const std::vector<uid_t>& gameUids, pid_t self, pid_t padd,
                    pid_t nano) {
    if (pid <= 1 || pid == self) return false;
    if (padd > 0 && pid == padd) return false;
    if (nano > 0 && pid == nano) return false;
    for (uid_t u : gameUids) {
        if (pidUid == u) return true;
    }
    return false;
}

}  // namespace session
}  // namespace thimsy
