#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""thimsy-padd itself on a Linux kernel's own input devices (player_slots_plan.md 20.7; DECISIONS.md OA-85).

The unit tests run the daemon's Router on a fake host. This runs the program: a handheld's keys made through
uinput and controllers made through uhid (which the kernel reads as real HID pads, as BlueZ's are), then the
devices padd makes, the events a game reads from them, a controller that comes and goes in a game, a 17th one,
a restart, and what an event costs. It needs root, /dev/uinput and /dev/uhid, so `make check` does not run it:

  sudo python3 linux/src/thimsy-padd/tests/daemon_e2e.py <thimsy-padd> <thimsy-prop>

The controllers have HID's generic buttons: no motor, no LEDs and no driver of their own. Prints one line per
check; exits 1 when one fails, 77 when this machine cannot run it.
"""
import fcntl
import os
import select
import shutil
import signal
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
DEVICE = os.path.join(REPO, "linux", "board", "rk3566", "devices", "anbernic-rg-arc-d.json")
PLAYERS = [os.path.join(REPO, "mods", "gammapad", "players.txt"),
           os.path.join(REPO, "linux", "package", "thimsy-padd", "players-linux.txt")]

EV_SYN, EV_KEY, EV_ABS, EV_FF = 0, 1, 3, 0x15
SYN_DROPPED = 3
BTN_SOUTH, BTN_EAST, BTN_START, BTN_BACK = 0x130, 0x131, 0x13b, 0x116
KEY_A, KEY_B, KEY_C = 30, 48, 46
TAP_PAD_RECORD = 0xf6    # thimsy/padd_protocol.h's kTapPadRecord; player 0 is a keyboard
EVENT = struct.Struct("llHHi")
failed = []


def check(name, ok, detail=""):
    print("[%s] %s%s" % ("  OK  " if ok else "FAILED", name, "" if ok and not detail else ": %s" % (detail,)), flush=True)
    if not ok:
        failed.append(name)


def until(what, seconds=5.0):
    """what()'s first true value, or its last one once the time is over."""
    end = time.monotonic() + seconds
    while True:
        v = what()
        if v or time.monotonic() > end:
            return v
        time.sleep(0.02)


def _iow(kind, nr, size):
    return (1 << 30) | (size << 16) | (ord(kind) << 8) | nr


class Keys:
    """A node of the handheld itself, through uinput: padd takes it by name, as device.json says."""

    def __init__(self, name, phys, codes):
        self.fd = os.open("/dev/uinput", os.O_RDWR)
        fcntl.ioctl(self.fd, _iow("U", 100, 4), EV_KEY)
        for c in codes:
            fcntl.ioctl(self.fd, _iow("U", 101, 4), c)
        fcntl.ioctl(self.fd, _iow("U", 108, 8), phys.encode() + b"\0")
        setup = struct.pack("<4H80sI", 0x19, 1, 1, 1, name.encode(), 0)
        fcntl.ioctl(self.fd, _iow("U", 3, len(setup)), setup)
        fcntl.ioctl(self.fd, (ord("U") << 8) | 1)

    def key(self, code, value):
        os.write(self.fd, EVENT.pack(0, 0, EV_KEY, code, value) + EVENT.pack(0, 0, EV_SYN, 0, 0))

    def close(self):
        os.close(self.fd)


# A gamepad: 15 buttons (HID numbers them 1 up, the kernel 0x130 up), a hat, two sticks.
REPORT = bytes.fromhex(
    "05010905a101"          # Generic Desktop, Game Pad, Collection
    "05091901290f150025017501950f8102" "750195018103"    # Buttons 1 to 15, one bit of padding
    "050109391500250746003b016514750495018142" "750495018103"    # the hat, 0 to 7
    "0501093009310932093515002" "6ff004600006500" "750895048102"  # X, Y, Z, Rz, 0 to 255
    "c0")
# The same as a Joystick: the kernel numbers its buttons from 0x120 (BTN_TRIGGER), so it has no gamepad button.
JOYSTICK = REPORT[:3] + b"\x04" + REPORT[4:]
# A USB keyboard's boot report: a bit for each modifier, an unused byte, six keys held.
KEYBOARD = bytes.fromhex(
    "05010906a101"          # Generic Desktop, Keyboard, Collection
    "050719e029e71500250175019508" "8102" "950175088103"    # the modifiers, and the unused byte
    "9506750815002565050719002965" "8100"    # the keys
    "c0")


class Pad:
    """A controller through uhid, with its own address."""
    count = 0

    def __init__(self, number, bus=3, report=REPORT, name=None):
        self.number = number
        self.name = name or "Test Pad %d" % number
        self.uniq = "02:00:00:00:00:%02x" % number
        self.fd = os.open("/dev/uhid", os.O_RDWR | os.O_NONBLOCK)
        self.buttons = 0
        self.stick = 128
        os.write(self.fd, struct.pack("<I128s64s64sHHIIII4096s", 11, self.name.encode(),
                                      ("usb-test-%d/input0" % number).encode(), self.uniq.encode(), len(report), bus,
                                      0x2dc8, 0x6006, 0x0111, 0, report))

    def send(self):
        data = struct.pack("<HB4B", self.buttons, 0x0f, self.stick, 128, 128, 128)
        os.write(self.fd, struct.pack("<IH4096s", 12, len(data), data))

    def key(self, code, value):
        bit = 1 << (code - BTN_SOUTH)
        self.buttons = self.buttons | bit if value else self.buttons & ~bit
        self.send()

    def close(self):
        os.close(self.fd)


class Keyboard(Pad):
    def __init__(self, number):
        super().__init__(number, report=KEYBOARD, name="Test Keyboard")

    def hold(self, *usages):
        """The keys down now, as HID numbers them (4 is A, 5 is B, 6 is C)."""
        data = bytes(2) + bytes(usages).ljust(6, b"\0")
        os.write(self.fd, struct.pack("<IH4096s", 12, len(data), data))


def nodes():
    """{name: eventN} of every input device there is now."""
    out = {}
    for e in os.listdir("/sys/class/input"):
        if e.startswith("event"):
            try:
                with open("/sys/class/input/%s/device/name" % e, encoding="utf-8") as f:
                    out[f.read().strip()] = e
            except OSError:
                pass
    return out


def input_of(event):
    """inputNN, the kernel's own name for eventN's device."""
    return os.path.basename(os.path.realpath("/sys/class/input/%s/device" % event))


class Reader:
    """What a game reads from a node."""

    def __init__(self, event):
        self.fd = os.open("/dev/input/" + event, os.O_RDWR | os.O_NONBLOCK)

    def read(self, seconds=3.0, want=1):
        got, end = [], time.monotonic() + seconds
        while len(got) < want and time.monotonic() < end:
            if not select.select([self.fd], [], [], max(0, end - time.monotonic()))[0]:
                break
            data = os.read(self.fd, EVENT.size * 64)
            for i in range(0, len(data), EVENT.size):
                _, _, t, c, v = EVENT.unpack_from(data, i)
                if t in (EV_KEY, EV_ABS):
                    got.append((t, c, v))
        return got

    def close(self):
        os.close(self.fd)


class Padd:
    def __init__(self, binary, prop, work):
        self.binary, self.prop, self.work, self.proc = binary, prop, work, None
        self.env = dict(os.environ, THIMSY_PERSIST_FILE=work + "/persist.props", THIMSY_RUN_DIR=work + "/props")
        self.log = work + "/padd.log"

    def start(self):
        args = [self.binary, "--verbose", "--device", DEVICE, "--tap", self.work + "/tap.sock", "--stage-sock",
                self.work + "/stage.sock", "--input-dir", self.work + "/input", "--slots", self.work + "/slots",
                "--players", self.work + "/players.txt"]
        with open(self.log, "ab") as log:
            self.proc = subprocess.Popen(args, env=self.env, stdout=log, stderr=log)

    def stop(self, sig=signal.SIGTERM):
        self.proc.send_signal(sig)
        return self.proc.wait(10)

    def set(self, key, value):
        subprocess.run([self.prop, "set", key, value], env=self.env, check=True)

    def get(self, key):
        return subprocess.run([self.prop, "get", key], env=self.env, check=True, capture_output=True,
                              text=True).stdout.strip()

    def slots(self):
        """{the pad's own address: (id, player)} from the slots file, for "waiting" too (player 0)."""
        out = {}
        try:
            with open(self.work + "/slots", encoding="utf-8") as f:
                lines = f.read().splitlines()
        except OSError:
            return out
        for l in lines:
            w = l.split()
            if w and w[0] == "pad":
                out[w[7] if len(w) > 7 else ""] = (int(w[1]), int(w[2]))
        return out

    def devices(self):
        """{inputNN: kind} from the list the session gives the devices' nodes to games by."""
        try:
            with open(self.work + "/input/devices", encoding="utf-8") as f:
                return dict(line.split() for line in f.read().splitlines())
        except OSError:
            return {}

    def cpu(self):
        with open("/proc/%d/stat" % self.proc.pid, encoding="utf-8") as f:
            w = f.read().rsplit(")", 1)[1].split()
        return (int(w[11]) + int(w[12])) / os.sysconf("SC_CLK_TCK")

    def fds(self):
        return len(os.listdir("/proc/%d/fd" % self.proc.pid))


def tapped(menu):
    """The keys in the tap's next packet: [(player, code, value)]."""
    if not select.select([menu], [], [], 0.1)[0]:
        return []
    player, got = None, []
    for kind, code, value in struct.iter_unpack("<HHi", menu.recv(4096)):
        if kind == TAP_PAD_RECORD:
            player = code
        elif kind == EV_KEY:
            got.append((player, code, value))
    return got


def keyboard(padd, made):
    """A keyboard over a game, in the menu over it, and after. A key held as the menu opens must be let go
    before the grab: after it the kernel gives the release to padd alone, and the game holds the key on."""
    board = Keyboard(50)
    made.append(board)
    node = "/dev/input/%s" % until(lambda: nodes().get(board.name))
    until(lambda: os.path.exists(node))
    game = Reader(os.path.basename(node))
    made.append(game)

    def reads(code, value):
        return until(lambda: (EV_KEY, code, value) in game.read(0.1, 99), 3)

    board.hold(4)
    check("a keyboard's key is the game's", reads(KEY_A, 1))
    menu = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    made.append(menu)
    menu.connect(padd.work + "/tap.sock")
    menu.send(b"intercept on")
    check("held as the menu opens, it is let go for the game", reads(KEY_A, 0))
    until(lambda: padd.get("sys.thimsy.padd.intercept") == "1")
    board.hold(4, 5)
    check("a key typed in the menu is the menu's", until(lambda: (0, KEY_B, 1) in tapped(menu), 3))
    got = game.read(0.3, 99)
    check("and not the game's", got == [], got)
    menu.send(b"intercept off")
    until(lambda: padd.get("sys.thimsy.padd.intercept") == "0")
    got = game.read(0.4, 99)  # longer than the kernel waits before it repeats a key
    board.hold()
    got += game.read(0.3, 99)
    check("still held as the menu closes, it sends the game nothing", got == [], got)
    board.hold(6)
    check("the next key is the game's again", reads(KEY_C, 1))
    board.hold()

    # The menu stands still while keys come: its connection holds a few hundred packets, the rest is lost, and
    # it is told so as it reads again, though no key follows.
    menu.send(b"intercept on")
    until(lambda: padd.get("sys.thimsy.padd.intercept") == "1")
    for _ in range(600):
        board.hold(5)
        board.hold()
        time.sleep(0.001)
    last = []
    while select.select([menu], [], [], 0.5)[0]:
        last = [(kind, code) for kind, code, _ in struct.iter_unpack("<HHi", menu.recv(4096))]
    check("a menu that missed keys is told so", (EV_SYN, SYN_DROPPED) in last, last)
    menu.send(b"intercept off")
    until(lambda: padd.get("sys.thimsy.padd.intercept") == "0")


def run(padd, made):
    handheld = Keys("gpio-keys-control", "gpio-keys/input0",
                    [0x130, 0x131, 0x133, 0x134, 0x136, 0x137, 0x138, 0x139, 0x13a, 0x13b])
    home = Keys("adc-keys-home", "adc-keys/input0", [BTN_BACK])
    made += [handheld, home]
    first = Pad(1)
    made.append(first)
    until(lambda: {"gpio-keys-control", "adc-keys-home", "Test Pad 1"} <= set(nodes()))
    check("the kernel reads the uhid controller as a gamepad", "Test Pad 1" in nodes(), sorted(nodes()))

    padd.start()
    check("Thimsy Gamepad is made", until(lambda: "Thimsy Gamepad" in nodes(), 8), sorted(nodes()))
    check("the controller there at boot is merged into player 1",
          until(lambda: padd.slots().get(first.uniq, (0, 0))[1] == 1, 8), padd.slots())
    event = nodes()["Test Pad 1"]
    check("a controller's own node is hidden", not os.path.exists("/dev/input/" + event), event)
    # A scan can see a device in sysfs just before the kernel makes its node: padd has it open by then.
    for name in ("Test Pad 1", "gpio-keys-control"):
        late = nodes()[name]
        with open("/sys/class/input/%s/dev" % late, encoding="utf-8") as f:
            number = os.makedev(*(int(n) for n in f.read().split(":")))
        os.mknod("/dev/input/" + late, stat.S_IFCHR | 0o600, number)
        check("%s: a node that turns up late is hidden too" % name,
              until(lambda: not os.path.exists("/dev/input/" + late)), late)

    one = Reader(nodes()["Thimsy Gamepad"])
    made.append(one)
    first.key(BTN_SOUTH, 1)
    check("its press is player 1's", (EV_KEY, BTN_SOUTH, 1) in one.read(), "")
    handheld.key(BTN_EAST, 1)  # the ARC's B: the bottom button, held by both now
    time.sleep(0.1)  # two devices' events of one moment have no order: padd may read the release first
    first.key(BTN_SOUTH, 0)
    got = one.read(0.3)
    check("a button held by both is let go by the last", got == [], got)
    handheld.key(BTN_EAST, 0)
    got = one.read(0.3, 9)
    check("and then once", got == [(EV_KEY, BTN_SOUTH, 0)], got)

    # Sixteen more: players 2 to 16, and one that waits.
    pads = [first]
    for n in range(2, 18):
        pads.append(Pad(n))
        made.append(pads[-1])
        until(lambda: pads[-1].uniq in padd.slots(), 5)
    want = {p.uniq: p.number for p in pads[:16]}
    want[pads[16].uniq] = 0
    got = {u: s[1] for u, s in padd.slots().items() if u in want}
    check("sixteen players, and the 17th controller waits", got == want, got)
    names = nodes()
    check("Thimsy Player 2 to 16 stand", all("Thimsy Player %d" % n in names for n in range(2, 17)), sorted(names))
    check("and no 17th", "Thimsy Player 17" not in names)
    check("their nodes are published",
          padd.get("sys.thimsy.padd.player.16").startswith(names.get("Thimsy Player 16", "?") + " 5448:0001"),
          padd.get("sys.thimsy.padd.player.16"))
    # What makes a player's device a game's to write to (ROOT-ORDERS-5): each is on the list, as a pad.
    pad_inputs = {input_of(names["Thimsy Gamepad" if n == 1 else "Thimsy Player %d" % n]) for n in range(1, 17)}
    listed = {i: "pad" for i in pad_inputs}
    listed[input_of(names["Thimsy Keys"])] = "keys"
    check("the session's list names all sixteen as gamepads, Thimsy Keys, and nobody else's device",
          until(lambda: padd.devices() == listed), (listed, padd.devices()))
    ids = set()
    for n in range(2, 17):
        with open("/sys/class/input/%s/device/id/vendor" % names["Thimsy Player %d" % n], encoding="utf-8") as f:
            vendor = f.read().strip()
        with open("/sys/class/input/%s/device/capabilities/key" % names["Thimsy Player %d" % n], encoding="utf-8") as f:
            ids.add((vendor, f.read().strip()))
    check("they are one model with one set of keys", len(ids) == 1, ids)
    versions = []
    for n in range(1, 17):
        node = names["Thimsy Gamepad" if n == 1 else "Thimsy Player %d" % n]
        with open("/sys/class/input/%s/device/id/version" % node, encoding="utf-8") as f:
            versions.append(int(f.read(), 16))
    check("and only the version tells them apart: the player's number", versions == list(range(1, 17)), versions)
    print("         descriptors with 16 players and 17 controllers: %d" % padd.fds())

    # Player 2 in a game, and RetroArch's ninth.
    two, nine = Reader(names["Thimsy Player 2"]), Reader(names["Thimsy Player 9"])
    made += [two, nine]
    pads[1].key(BTN_SOUTH, 1)
    check("on the home player 2 sends nothing", two.read(0.3) == [])
    pads[1].key(BTN_SOUTH, 0)
    padd.set("sys.thimsy.game.package", "com.retroarch.aarch64")
    padd.set("sys.thimsy.game.pid", str(os.getpid()))
    time.sleep(0.5)
    pads[1].key(BTN_SOUTH, 1)
    check("in a game it does", two.read() == [(EV_KEY, BTN_SOUTH, 1)])
    pads[1].key(BTN_SOUTH, 0)
    check("and lets go", two.read() == [(EV_KEY, BTN_SOUTH, 0)])
    pads[8].key(BTN_SOUTH, 1)
    pads[8].key(BTN_SOUTH, 0)
    check("RetroArch takes 16 players here: the ninth plays too",
          nine.read(0.3, 2) == [(EV_KEY, BTN_SOUTH, 1), (EV_KEY, BTN_SOUTH, 0)])
    effect = bytearray(struct.pack("<HhHHHHH", 0x50, -1, 0, 0, 0, 200, 0) + b"\0\0" + struct.pack("<HH", 0x8000, 0x2000))
    effect += bytes(48 - len(effect))
    try:
        fcntl.ioctl(two.fd, _iow("E", 0x80, 48), effect, True)
        os.write(two.fd, EVENT.pack(0, 0, EV_FF, struct.unpack_from("<h", effect, 2)[0], 1))
        ok = True
    except OSError as e:
        ok = e
    check("a game can play rumble on player 2's device", ok is True, ok)

    # The time from a controller's report to the game's event, and what one costs.
    times = []
    for i in range(400):
        start = time.monotonic()
        pads[1].key(BTN_SOUTH, 1 - i % 2)
        if not two.read(3.0):
            break
        times.append(time.monotonic() - start)
    times.sort()
    check("every report arrives", len(times) == 400, len(times))
    if times:
        print("         report to event: median %.0f us, 99%% %.0f us"
              % (times[len(times) // 2] * 1e6, times[int(len(times) * .99)] * 1e6))
    before = padd.cpu()
    for i in range(20000):
        pads[1].key(BTN_SOUTH, 1 - i % 2)
        if i % 8 == 7:
            two.read(3.0, 8)
    print("         padd's CPU time per report: %.1f us" % ((padd.cpu() - before) / 20000 * 1e6))

    # A controller that drops out in the game and comes back (the 17th would take its number: it goes first).
    pads[16].close()
    made.remove(pads[16])
    until(lambda: pads[16].uniq not in padd.slots())
    node = nodes()["Thimsy Player 2"]
    two.read(0.2, 99)
    pads[1].key(BTN_START, 1)
    check("Start is held", two.read() == [(EV_KEY, BTN_START, 1)])
    pads[1].close()
    made.remove(pads[1])
    check("unplugged, its button is let go", two.read(3.0) == [(EV_KEY, BTN_START, 0)])
    until(lambda: pads[1].uniq not in padd.slots())
    check("the player's device stays", nodes().get("Thimsy Player 2") == node, nodes().get("Thimsy Player 2"))
    pads[1] = Pad(2)
    made.append(pads[1])
    check("back, it has its number", until(lambda: padd.slots().get(pads[1].uniq, (0, 0))[1] == 2), padd.slots())
    check("and the same device", nodes().get("Thimsy Player 2") == node, nodes().get("Thimsy Player 2"))
    time.sleep(0.2)
    got = two.read(0.2, 99)
    check("its sticks rest before its first report", got == [], got)
    pads[1].key(BTN_SOUTH, 1)
    got = two.read(3.0)
    check("the game reads it as before", got == [(EV_KEY, BTN_SOUTH, 1)], got)

    # padd stops and starts again: every controller keeps its number and id.
    before = {u: s for u, s in padd.slots().items()}
    check("padd ends", padd.stop() == 0)
    check("the controllers' nodes are back", until(lambda: os.path.exists("/dev/input/" + nodes()["Test Pad 3"])))
    padd.start()
    check("Thimsy Gamepad is made again", until(lambda: "Thimsy Gamepad" in nodes(), 8))
    check("and everyone has their number", until(lambda: "Thimsy Player 16" in nodes() and padd.slots() == before, 8),
          (before, padd.slots()))

    # The game over: a player with no controller has no device.
    padd.set("sys.thimsy.game.package", "")
    padd.set("sys.thimsy.game.pid", "")
    gone = input_of(nodes()["Thimsy Player 16"])
    check("after the restart the list names the new devices",
          until(lambda: padd.devices().get(gone) == "pad"), padd.devices())
    pads[15].close()
    made.remove(pads[15])
    check("on the home an empty player's device goes", until(lambda: "Thimsy Player 16" not in nodes(), 8))
    check("and its line in the session's list", until(lambda: gone not in padd.devices()), padd.devices())
    check("the others stay", "Thimsy Player 15" in nodes())

    # Devices to Capture: a joystick padd leaves to games, taken while it is named there.
    old = Pad(40, report=JOYSTICK)
    made.append(old)
    node = "/dev/input/%s" % until(lambda: nodes().get(old.name))
    time.sleep(0.5)
    check("a joystick with no gamepad button is left to games", old.uniq not in padd.slots() and os.path.exists(node), node)
    padd.set("persist.gammaos.gamepad.devices", old.name)
    check("named in Devices to Capture, it is taken",
          until(lambda: old.uniq in padd.slots() and not os.path.exists(node)), padd.slots())
    padd.set("persist.gammaos.gamepad.devices", "")
    check("named no more, it is let go and its node is back",
          until(lambda: old.uniq not in padd.slots() and os.path.exists(node)), padd.slots())
    time.sleep(1.5)  # past the wait after which padd looks at the node again
    check("and it stays a game's", old.uniq not in padd.slots() and os.path.exists(node), padd.slots())
    keyboard(padd, made)
    check("padd is still there", padd.proc.poll() is None)


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    for dev in ("/dev/uinput", "/dev/uhid"):
        if os.geteuid() != 0 or not os.access(dev, os.R_OK | os.W_OK):
            print("skipped: this needs root and %s" % dev)
            return 77
    work = tempfile.mkdtemp(prefix="padd-e2e-")
    with open(work + "/players.txt", "w", encoding="utf-8") as out:
        for p in PLAYERS:
            with open(p, encoding="utf-8") as f:
                out.write(f.read())
    padd, made = Padd(os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), work), []
    try:
        run(padd, made)
    except Exception as e:  # noqa: BLE001 - whatever it is, the log below says more
        check("the test ran to its end", False, repr(e))
    finally:
        if padd.proc and padd.proc.poll() is None:
            padd.stop()
        for m in made:
            m.close()
    if failed:
        with open(padd.log, encoding="utf-8", errors="replace") as f:
            print("--- padd's log\n" + f.read()[-20000:])
    shutil.rmtree(work, ignore_errors=True)
    print("daemon_e2e: %d failed" % len(failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
