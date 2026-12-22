import os, subprocess, sys, time
W = "/tmp/yaba"
log = open(W + "/run.log", "wb")
class Pad:
    def __init__(s, name, phys):
        s.p = subprocess.Popen([W + "/pad", name, phys], stdin=subprocess.PIPE); time.sleep(2.5)
    def key(s, down, code=304):
        s.p.stdin.write(b"%s %d\n" % (b"d" if down else b"u", code)); s.p.stdin.flush(); time.sleep(0.8)
    def go(s):
        s.p.stdin.write(b"q\n"); s.p.stdin.flush(); s.p.wait(); time.sleep(2)
def text(): return open(W + "/run.log", errors="replace").read()
seen = [0]
def new():
    t = text(); out = t[seen[0]:]; seen[0] = len(t)
    return [l for l in out.splitlines() if l.startswith(("DOWN", "UP", "yabasanshiro2: player"))]
bad = []
def want(what, got, exp):
    ok = got == exp; print("ok  " if ok else "FAIL", what, got, "" if ok else "want %s" % exp, flush=True)
    if not ok: bad.append(what)
extra = Pad("Extra pad", "thimsy-padd/p3/usb-3/input0")
p1 = Pad("Thimsy One", "thimsy-padd/p1")
env = dict(os.environ, HOME=W + "/home", SDL_AUDIODRIVER="dummy", LIBGL_ALWAYS_SOFTWARE="1", SDL_VIDEO_X11_FORCE_EGL="1", SDL_JOYSTICK_HIDAPI="0")
xv = subprocess.Popen(["Xvfb", ":77", "-ac", "-screen", "0", "720x720x24"]); time.sleep(2)
env["DISPLAY"] = ":77"
run = subprocess.Popen([W + "/b/src/thimsy/yabasanshiro2", W + "/blank.iso"], stdout=log, stderr=log, env=env)
time.sleep(25)
pid = subprocess.run(["pgrep", "-n", "yabasanshiro2"], capture_output=True, text=True).stdout.strip()
print(subprocess.run(["top", "-H", "-b", "-n", "1", "-p", pid], capture_output=True, text=True).stdout if pid else "no process")
print(subprocess.run(["gdb", "-p", pid, "-batch", "-ex", "thread apply all bt 12"], capture_output=True, text=True).stdout[-9000:] if pid else "", flush=True)
if run.poll() is not None or "player 1:" not in text():
    print("the emulator does not reach its loop here:", run.poll()); print(text()[-3000:]); sys.exit(1)
want("start: player 1 is padd's 1, the extra pad first in line is nobody", new(), ["yabasanshiro2: player 1: X360 Controller (padd's player 1)"] if "X360" in text() else [l for l in text().splitlines() if "player 1:" in l])
A1 = None
p1.key(1); g = new(); print("p1 A down", g); A1 = g[0].split()[1] if g else "?"
want("p1 A down reaches port 1", len(g) == 1 and g[0].startswith("DOWN"), True)
p1.key(0); want("p1 A up", new(), ["UP " + A1])
extra.key(1); extra.key(0); want("the extra pad drives nobody", new(), [])
p2 = Pad("Two", "thimsy-padd/p2/usb-2/input0")
g = new(); want("player 2 joins mid-game", [l.split(":")[1] for l in g], [" player 2"])
p2.key(1); g = new(); A2 = g[0].split()[1] if g else "?"
want("p2 A is port 2's", A2, "%x" % ((1 << 24) | int(A1, 16)) if A1 != "?" else None)
p2.go(); want("p2 gone while held: released, nobody takes the port", new(), ["UP " + A2])
p2 = Pad("Two again", "thimsy-padd/p2/usb-2/input0"); g = new(); want("p2 back", [l.split(":")[1] for l in g], [" player 2"])
p1.key(1); new(); p1.go(); g = new(); print(g)
want("p1 gone while held: released, the extra pad falls in", g[:1] + [("padd's player 3" in g[-1])], ["UP " + A1, True])
extra.key(1); want("the fallback pad plays player 1", new(), ["DOWN " + A1])
p1 = Pad("Thimsy One", "thimsy-padd/p1"); g = new(); print(g)
want("p1 back takes the port, the fallback's button let go", g[:1] + [("padd's player 1" in g[-1])], ["UP " + A1, True])
extra.key(0); want("the extra pad is nobody again", new(), [])
def press(k): subprocess.run(["xdotool", "key", "--clearmodifiers", k], env=env); time.sleep(3)
w = subprocess.run(["xdotool", "search", "--name", "YabaSanshiro"], env=env, capture_output=True, text=True).stdout.split()
subprocess.run(["xdotool", "windowfocus"] + w[:1], env=env); time.sleep(1)
press("F2"); want("F2 saves a state", "save state" in text() and ": ok" in text().split("save state")[-1], True)
press("F4"); want("F4 loads it", "load state" in text() and ": ok" in text().split("load state")[-1], True)
want("still running", run.poll(), None)
press("F8")
try: rc = run.wait(20)
except subprocess.TimeoutExpired: rc = "still there"
want("F8 leaves cleanly", rc, 0)
print(subprocess.run(["find", W + "/home", "-type", "f"], capture_output=True, text=True).stdout)
for p in (p1, p2, extra): p.go()
xv.terminate()
print(text()[-1500:])
sys.exit(1 if bad else 0)
