#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings. yui.cpp hands requests to the render loop through one
# slot (g_msg) that every request overwrites, and the callers that wait for an
# answer (save and load state, screenshot, record, play) wait on one condition
# with no predicate. The app only made those calls from its menu, with the game
# paused, one at a time. Thimsy's hotkeys (0005) make them while the game runs
# and from another thread, next to the pause, resume and exit requests Android's
# activity calls make, so: a request could replace one the loop had not read
# yet (a lost pause, a lost exit, a save that never happens and a caller waiting
# for ever), a reply sent before its caller waited was lost, and one reply woke
# any waiter. Now a request waits (at most 1 s, and not while the loop is not
# running) until the slot is free; each request that wants an answer is numbered
# and its caller waits until the loop has answered that many. Past the 1 s the
# old behaviour: the new request replaces the pending one, which then counts as
# answered so its caller does not wait for ever.
set -euo pipefail
exec python3 -I - "$1/yabause/src/android/jni/yui.cpp" <<'PY'
import re
import sys

path = sys.argv[1]
data = open(path, "rb").read().decode("utf-8")
assert "thimsyWaitMsgFree" not in data, "yui.cpp: already patched"
NL = "\r\n"


def once(old, new):
    global data
    assert data.count(old) == 1, "yui.cpp: not the expected source: " + old.splitlines()[0]
    data = data.replace(old, new)


# 1. The slot's helpers, after s_isRunning (they read it), before the first poster.
helper = NL.join([
    "static int s_isRunning = 0;",
    "",
    "// Thimsy: one request at a time in g_msg, and each waiting caller woken by its own answer.",
    "#include <errno.h>",
    "#include <time.h>",
    "pthread_cond_t g_cndMsgFree = PTHREAD_COND_INITIALIZER;   // g_msg went back to MSG_NONE",
    "static unsigned long s_replyAsked = 0;   // requests that want an answer, as posted (g_mtxGlLock)",
    "static unsigned long s_replyDone = 0;    // answers given (g_mtxFuncSync)",
    "",
    "static bool thimsyMsgWantsReply(int msg)",
    "{",
    "    switch (msg)",
    "    {",
    "    case MSG_SAVE_STATE:",
    "    case MSG_LOAD_STATE:",
    "    case MSG_SAVE_STATE_COMPRESSED:",
    "    case MSG_LOAD_STATE_COMPRESSED:",
    "    case MSG_SCREENSHOT:",
    "    case MSG_RECORD:",
    "    case MSG_PLAY:",
    "        return true;",
    "    default:",
    "        return false;",
    "    }",
    "}",
    "",
    "// With g_mtxGlLock held: waits until the loop has taken the pending request (at most 1 s, and not",
    "// while the loop is not running). A request still pending then is replaced, as before this edit; one",
    "// that wanted an answer counts as answered.",
    "static void thimsyWaitMsgFree()",
    "{",
    "    if (g_msg == MSG_NONE)",
    "        return;",
    "    if (s_isRunning)",
    "    {",
    "        struct timespec until;",
    "        clock_gettime(CLOCK_REALTIME, &until);",
    "        until.tv_sec += 1;",
    "        while (g_msg != MSG_NONE)",
    "        {",
    "            if (pthread_cond_timedwait(&g_cndMsgFree, &g_mtxGlLock, &until) == ETIMEDOUT)",
    "                break;",
    "        }",
    "    }",
    "    if (g_msg == MSG_NONE)",
    "        return;",
    "    YUI_LOG(\"thimsy: request %d still pending, replaced\", g_msg);",
    "    if (thimsyMsgWantsReply(g_msg))",
    "    {",
    "        pthread_mutex_lock(&g_mtxFuncSync);",
    "        s_replyDone++;",
    "        pthread_cond_broadcast(&g_cndFuncSync);",
    "        pthread_mutex_unlock(&g_mtxFuncSync);",
    "    }",
    "}",
    "",
])
once("static int s_isRunning = 0;" + NL, helper)

# 2. Every JNI poster but initViewport (which posts before the loop runs, without the lock: as it is):
# wait for a free slot right after taking the lock, before it writes the request's data.
POSTERS = {
    # name: wants an answer
    "pause": False, "resume": False, "openTray": False, "closeTray": False, "reset": False,
    "deinit": False, "record": True, "play": True, "savestate_1compress": True,
    "loadstate_1compress": True, "savestate": True, "loadstate": True, "screenshot": True,
}
for name, answer in POSTERS.items():
    # The definition taking JNIEnv (a second screenshot further on takes a bitmap: not a poster).
    sig = "Java_org_uoyabause_android_YabauseRunnable_" + name + "(JNIEnv *env"
    assert data.count(sig) == 1, name
    m = re.search(re.escape(sig), data)
    start = m.start()
    post = re.compile(r"\n([ \t]*)g_msg = (MSG_[A-Z_]+);\r").search(data, start)
    assert post, name
    lock = data.rfind("pthread_mutex_lock(&g_mtxGlLock);", start, post.start())
    assert lock != -1, name
    end_lock = lock + len("pthread_mutex_lock(&g_mtxGlLock);")
    indent = post.group(1)
    head = data[:end_lock] + NL + indent + "thimsyWaitMsgFree();"
    middle = data[end_lock:post.end() - 1]   # up to the request line, without its \r
    tail = data[post.end() - 1:]
    if answer:
        middle += NL + indent + "const unsigned long thimsyTicket = ++s_replyAsked;"
        if name == "screenshot":
            # Its failure value is set before the request, not after it (an answer may come first).
            middle += NL + indent + "s_status = -1;"
            old = NL + indent + "s_status = -1;" + NL + indent + "pthread_cond_wait(&g_cndFuncSync, &g_mtxFuncSync);"
            assert tail.count(old) >= 1, name
            tail = tail.replace(old, NL + indent + "pthread_cond_wait(&g_cndFuncSync, &g_mtxFuncSync);", 1)
        wait = indent + "pthread_cond_wait(&g_cndFuncSync, &g_mtxFuncSync);"
        at = tail.find(wait)
        nxt = re.search(r"Java_org_uoyabause_android_YabauseRunnable_", tail)
        assert at != -1 and (nxt is None or at < nxt.start()), name
        tail = (tail[:at] + indent + "while (s_replyDone < thimsyTicket)" + NL + indent
                + "    pthread_cond_wait(&g_cndFuncSync, &g_mtxFuncSync);" + tail[at + len(wait):])
    data = head + middle + tail

# 3. The loop: each answer is counted and wakes every waiter (each checks its own number), and a
# taken request frees the slot.
signal = "pthread_cond_signal(&g_cndFuncSync);"
assert data.count(signal) == 7, "yui.cpp: not the seven answers expected"
data = re.sub(r"([ \t]*)pthread_cond_signal\(&g_cndFuncSync\);",
              lambda m: m.group(1) + "s_replyDone++;" + NL + m.group(1) + "pthread_cond_broadcast(&g_cndFuncSync);",
              data)
once("        g_msg = MSG_NONE;" + NL + "        pthread_mutex_unlock(&g_mtxGlLock);" + NL,
     "        g_msg = MSG_NONE;" + NL + "        pthread_cond_broadcast(&g_cndMsgFree);" + NL
     + "        pthread_mutex_unlock(&g_mtxGlLock);" + NL)

open(path, "wb").write(data.encode("utf-8"))
PY
