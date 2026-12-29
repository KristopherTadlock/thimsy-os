// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Requests from Nano (IMPLEMENTATION F.1). Nano writes the config-store key
// sys.thimsy.session.request; the session answers in sys.thimsy.session.done. The format
// (linux/docs/session.md is the contract):
//
//   request  [<seq>:]<verb>[:<arg>]     e.g. "17:eject:9602-C755", "sleep"
//   done     <seq>:ok | <seq>:error:<why>   (the verb instead of <seq> when none was given)
//   taken    <seq>, the last request read; 0 when that one had no number
//
// The key may hold several requests, one a line, oldest first: Nano keeps those the session has not
// read yet (by sys.thimsy.session.taken) in front of its next one (newRequests). padd asks in a key of its
// own, sys.thimsy.padd.request, in the same lines, and gets no answer (thimsy/padd_protocol.h).
//
// <seq> is a decimal number Nano increments per request. A request is acted on at every write of
// the key (the session watches the file, not the value), except that a numbered request that
// repeats the last one handled is ignored while the key has held nothing else (RequestFilter).
// Verbs: sleep, poweroff, reboot, quit-game,
// eject:<volume id>, scrape, restart-nano, brightness:<0-100>, take-ownership:<volume id> (OA-29:
// the user agreed that a read-only ext4 drive's top folder becomes nano's), keep-read-only:<volume
// id> (the user declined: the drive stays read-only, and Nano is not asked again for it).
//
// sys.powerctl, which Nano writes on Android ("shutdown[,reason]", "reboot[,reason]"), is read too:
// it becomes poweroff or reboot.
//
// Session modules (core/Module.h) add verbs without editing this table: each claims a prefix in a
// VerbTable, and a request the built-in table refuses goes to the module whose prefix matches it
// (Verb::Module). Built-ins always win, so a module cannot take over "sleep" or "eject".
#pragma once

#include <sys/types.h>

#include <string>
#include <string_view>
#include <vector>

namespace thimsy {
namespace session {

enum class Verb {
    Sleep, PowerOff, Reboot, QuitGame, Eject, Scrape, RestartNano, Brightness, TakeOwnership, KeepReadOnly, Volume,
    Module,   // a verb a session module claimed (Request::name, Request::module)
};

// The verb's name; "module" for Verb::Module (Request::name has the module's verb).
const char* toString(Verb v);

struct Request {
    std::string seq;  // empty when the request had none
    Verb verb = Verb::Sleep;
    std::string arg;
    // Verb::Module only: the prefix the module claimed (e.g. "perf:"), the owner's index in the
    // VerbTable, and arg is the text after the prefix (and after its ':' when the prefix has none).
    std::string name;
    int module = -1;
    // False for a request nobody waits on: sys.powerctl, padd's, or one a module made (Context::request).
    // The session writes sys.thimsy.session.done only when it is true.
    bool wantsAnswer = true;
};

// The verbs modules claim. A prefix is printable ASCII without spaces. It matches a request body
// (the text after "<seq>:") that equals it, or that starts with it when it ends in ':', or that
// starts with it followed by ':'. So "perf:" matches "perf:max", "launch" matches "launch" and
// "launch:x", and "reboot:safe" matches "reboot:safe" but not "reboot:safely". The longest matching
// prefix wins.
class VerbTable {
 public:
    // False (with *err) for an empty or malformed prefix (a space or control byte, a leading ':', a
    // first word of digits only, which would read as a <seq>), one already claimed, or one a
    // built-in verb takes first: a built-in's bare name ("sleep"), or anything starting with the
    // name of a built-in that takes an argument ("eject:x"). "reboot:safe" and "reboot:" are
    // allowed: the built-in reboot takes no argument, so it refuses those bodies.
    bool add(std::string_view prefix, int owner, std::string* err = nullptr);
    // The owner of the longest prefix that matches body, or -1; *name gets the prefix and *arg the
    // rest. A prefix ending in ':' or '-' matches any body that starts with it; any other matches
    // the same word, or the word and ':' with the argument after it.
    int match(std::string_view body, std::string* name, std::string* arg) const;
    bool empty() const { return entries_.empty(); }
    std::vector<std::string> prefixes() const;

 private:
    struct Entry {
        std::string prefix;
        int owner;
    };
    std::vector<Entry> entries_;
};

// Parses a request value. False (with *err) for an unknown verb, a missing or unexpected argument,
// or a bad brightness. With modules given, a body the built-in table refuses is a Verb::Module
// request when a module's prefix matches it (printable ASCII only; else the built-in's error).
bool parseRequest(std::string_view value, Request* out, std::string* err = nullptr,
                  const VerbTable* modules = nullptr);

// sys.powerctl: "shutdown", "shutdown,<reason>", "reboot", "reboot,<reason>".
bool parsePowerctl(std::string_view value, Request* out);

// The sys.thimsy.session.done value for a request and its result ("ok" or "error:<why>"), cut to
// the store's 91-byte limit. An unnumbered module request answers with its prefix, without a
// trailing ':' ("perf:ok").
std::string doneValue(const Request& r, std::string_view result);

// The lines of the key's value to carry out, oldest first. `last` is the last line of the value read
// before: in a value of several lines, those up to its number were carried out then, unless the
// numbers have begun again since. A value of one line is given as it is, for RequestFilter.
std::vector<std::string> newRequests(std::string_view value, std::string_view last);

// The last line of the key's value, and what sys.thimsy.session.taken says once it is read.
std::string lastRequest(std::string_view value);
std::string takenValue(std::string_view value);

// Whether a `wake` waits in the key, not read yet: Nano woke while the session still put the device to
// sleep.
bool wakeWaits(std::string_view value, std::string_view last);

// Drops a numbered request that repeats the last one handled: the same number and the same verb
// and argument, which is one write of the key seen twice. Nano numbers a request from the key's
// value as it finds it (ControlKeys.cpp nextRequest: that number plus one, or 1 when the value has
// no number), so the remembered request counts only while the key still holds it. Anything else in
// the key in between, an unnumbered request (one written by hand) or a value
// that is no request, starts Nano's numbers again at 1, and that 1 is a new request even when the
// last one handled was a 1 too.
class RequestFilter {
 public:
    bool accept(const Request& r);
    // The key held something that is not a numbered request (a value that did not parse, or
    // nothing): no request is remembered.
    void forget();

 private:
    std::string lastSeq_;
    std::string lastBody_;   // the verb, the module's verb and the argument of that request
};

// Whether the pid in sys.thimsy.game.pid may be signalled (OA-27; nonroot_nano_plan.md 4.2): the
// key's writer is Nano, or the launcher for it, so a wrong pid must not reach a process of root's
// or of Nano's. The pid must be above 1, not the session, padd or Nano, and its real uid (pidUid)
// must be one of the users launched programs run as (gameUids: game and app, ROOT-ORDERS-1; the
// test's own user under a test root).
bool gamePidAllowed(pid_t pid, uid_t pidUid, const std::vector<uid_t>& gameUids, pid_t self, pid_t padd,
                    pid_t nano);

}  // namespace session
}  // namespace thimsy
