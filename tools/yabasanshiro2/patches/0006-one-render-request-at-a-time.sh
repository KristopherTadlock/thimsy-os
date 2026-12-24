#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings. yui.cpp hands requests to the render loop through one
# slot (g_msg) that every request overwrites, and the callers that wait for an
# answer (save and load state, screenshot, record, play) wait on one condition
# with no predicate. The app made those calls from its menu, with the game
# paused, one at a time. Thimsy's hotkeys (0005) make them while the game runs
# and from another thread, next to the pause, resume, window and exit requests
# Android's activity and surface calls make: a save could be overwritten by a
# pause or a window change (lost, its caller waiting for ever), an answer sent
# before its caller waited was lost, and one answer woke any waiter.
# Now the requests that want an answer have a slot of their own (s_req): a
# caller waits until it is free (the request before is done), puts its request
# there with a number, and waits until the loop has answered that many. The
# loop serves that slot first and keeps a pending pause, resume, window, tray,
# reset or exit request for its next turn. Those keep their old slot and their
# old behaviour, so the UI thread's calls never wait.
set -euo pipefail
exec python3 -I - "$1/yabause/src/android/jni/yui.cpp" <<'PY'
import re
import sys

path = sys.argv[1]
data = open(path, "rb").read().decode("utf-8")
assert "s_replyAsked" not in data, "yui.cpp: already patched"
NL = "\r\n"


def once(old, new):
    global data
    assert data.count(old) == 1, "yui.cpp: not the expected source: " + old.splitlines()[0]
    data = data.replace(old, new)


# 1. The slot and its counters, next to g_msg.
once("volatile int g_msg = MSG_NONE;" + NL, NL.join([
    "volatile int g_msg = MSG_NONE;",
    "// Thimsy: the requests that want an answer, one at a time, each caller woken by its own answer.",
    "static volatile int s_req = MSG_NONE;   // pending request that wants an answer (g_mtxGlLock)",
    "pthread_cond_t g_cndReqFree = PTHREAD_COND_INITIALIZER;   // s_req was taken and done",
    "static unsigned long s_replyAsked = 0;   // such requests posted (g_mtxGlLock)",
    "static unsigned long s_replyDone = 0;    // answers given (g_mtxFuncSync)",
    "",
]))

# 2. The callers that wait for an answer.
for name in ("record", "play", "savestate_1compress", "loadstate_1compress", "savestate", "loadstate",
             "screenshot"):
    # The definition taking JNIEnv (a second screenshot further on takes a bitmap: not a caller).
    sig = "Java_org_uoyabause_android_YabauseRunnable_" + name + "(JNIEnv *env"
    assert data.count(sig) == 1, name
    start = data.index(sig)
    end = data.index(NL + "}" + NL, start)
    body = data[start:end]
    post = re.search(r"\n([ \t]*)g_msg = (MSG_[A-Z_]+);\r", body)
    assert post, name
    indent = post.group(1)
    lock = indent + "pthread_mutex_lock(&g_mtxGlLock);"
    at = body.rfind(lock, 0, post.start())
    assert at != -1, name
    wait = indent + "pthread_cond_wait(&g_cndFuncSync, &g_mtxFuncSync);"
    assert body.count(wait) == 1, name
    request = (indent + "s_req = " + post.group(2) + ";" + NL
               + indent + "const unsigned long thimsyTicket = ++s_replyAsked;")
    if name == "screenshot":
        # Its failure value is set before the request, not after it (the answer may come first).
        request += NL + indent + "s_status = -1;"
        old = indent + "s_status = -1;" + NL + wait
        assert body.count(old) == 1, name
        body = body.replace(old, wait)
    body = (body[:at + len(lock)] + NL
            + indent + "while (s_req != MSG_NONE)" + NL
            + indent + "    pthread_cond_wait(&g_cndReqFree, &g_mtxGlLock);"
            + body[at + len(lock):])
    body = body.replace(indent + "g_msg = " + post.group(2) + ";", request, 1)
    body = body.replace(wait, indent + "while (s_replyDone < thimsyTicket)" + NL
                        + indent + "    pthread_cond_wait(&g_cndFuncSync, &g_mtxFuncSync);", 1)
    data = data[:start] + body + data[end:]

# 3. The loop serves s_req first; a request pending in g_msg waits for its next turn.
once("        pthread_mutex_lock(&g_mtxGlLock);" + NL
     + "        // process incoming messages" + NL
     + "        switch (g_msg)" + NL,
     "        pthread_mutex_lock(&g_mtxGlLock);" + NL
     + "        // Thimsy: a request that wants an answer first; the one in g_msg after it." + NL
     + "        int thimsyHeld = MSG_NONE;" + NL
     + "        bool thimsyTook = false;" + NL
     + "        if (s_req != MSG_NONE)" + NL
     + "        {" + NL
     + "            thimsyHeld = g_msg;" + NL
     + "            g_msg = s_req;" + NL
     + "            s_req = MSG_NONE;" + NL
     + "            thimsyTook = true;" + NL
     + "        }" + NL
     + "        // process incoming messages" + NL
     + "        switch (g_msg)" + NL)
once("        g_msg = MSG_NONE;" + NL + "        pthread_mutex_unlock(&g_mtxGlLock);" + NL,
     "        g_msg = thimsyHeld;" + NL
     + "        if (thimsyTook)" + NL
     + "            pthread_cond_broadcast(&g_cndReqFree);" + NL
     + "        pthread_mutex_unlock(&g_mtxGlLock);" + NL)

# 4. Each answer is counted and wakes every waiter (each checks its own number).
signal = "pthread_cond_signal(&g_cndFuncSync);"
assert data.count(signal) == 7, "yui.cpp: not the seven answers expected"
data = re.sub(r"([ \t]*)pthread_cond_signal\(&g_cndFuncSync\);",
              lambda m: m.group(1) + "s_replyDone++;" + NL + m.group(1) + "pthread_cond_broadcast(&g_cndFuncSync);",
              data)

open(path, "wb").write(data.encode("utf-8"))
PY
