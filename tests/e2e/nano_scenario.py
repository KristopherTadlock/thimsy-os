"""Host scenarios for nano-headless (docs/linux/IMPLEMENTATION.md D.3): the format's parser and the
runner that plays one in a jail (nano_jail.py). The format is documented in
nano/test/host/scenarios/README.md; this module is its reference.

A scenario is JSON lines: one step per line, `#` and `//` lines and blank lines ignored. The first
step is "boot". The runner writes the jail, the boot properties and nano-headless's host config,
starts it, plays the steps against the event log and the jail's files, and at the end asks Nano to
quit and checks that no shell command went unanswered (the host's shell gate is record-only).
Every nano-headless process must end with status 0 (a signal, such as ASan's abort, or any other
status fails the scenario), and only where the scenario has it end (HeadlessRun.check_alive), and its
output must carry no sanitizer report (SANITIZER_MARKERS).

Standard library only; Python 3.8 or later.
"""
from __future__ import annotations

import hashlib
import importlib.util
import json
import os
import re
import signal
import struct
import subprocess
import time
import zipfile
from typing import Any, Callable, Dict, List, Optional, Tuple, Union

from tests.e2e.nano_jail import (HEADLESS_DIR, LOG_FILE, PERSIST_FILE, RUN_DIR, SETUP_FAILED, SYSTEM_ETC, Fifos, Jail,
                                 JailLayout, read_persist)

# Linux input codes (linux/input-event-codes.h) under the names scenarios use. The pad buttons are
# the ones Nano's tables read (NanoMenuInput.cpp: a = BTN_SOUTH, b = BTN_EAST, x = BTN_WEST,
# y = BTN_NORTH); the D-pad is reported as the arrow keys, which Nano navigates by.
EV_SYN, EV_KEY, EV_ABS = 0, 1, 3
KEYS = {
    "DPAD_UP": 103, "DPAD_DOWN": 108, "DPAD_LEFT": 105, "DPAD_RIGHT": 106,
    "A": 0x130, "B": 0x131, "Y": 0x133, "X": 0x134,
    "L": 0x136, "R": 0x137, "L2": 0x138, "R2": 0x139,
    "SELECT": 0x13A, "START": 0x13B, "MODE": 0x13C, "L3": 0x13D, "R3": 0x13E,
    "ENTER": 28, "ESC": 1, "BACK": 158, "HOME": 172, "POWER": 116, "VOLUME_UP": 115, "VOLUME_DOWN": 114,
    "BTN_TOUCH": 0x14A,
}
# The touchscreen's multi-touch axes (protocol B) as an "events" step and a device's "abs" name them.
ABS = {"X": 0x00, "Y": 0x01, "RX": 0x03, "RY": 0x04, "HAT0X": 0x10, "HAT0Y": 0x11,
       "MT_SLOT": 0x2F, "MT_TOUCH_MAJOR": 0x30, "MT_POSITION_X": 0x35, "MT_POSITION_Y": 0x36,
       "MT_TRACKING_ID": 0x39, "MT_PRESSURE": 0x3A}
# An "events" step's types and SYN codes by name.
EV_TYPES = {"SYN": EV_SYN, "KEY": EV_KEY, "ABS": EV_ABS}
SYN_CODES = {"REPORT": 0, "DROPPED": 3}
BUS_VIRTUAL = 6
DEFAULT_PAD = {
    "node": "event0", "name": "Thimsy Gamepad", "bus": BUS_VIRTUAL, "vendor": 21576, "product": 1, "version": 1,
    "keys": ["DPAD_UP", "DPAD_DOWN", "DPAD_LEFT", "DPAD_RIGHT", "A", "B", "X", "Y", "L", "R", "L2", "R2",
             "SELECT", "START", "MODE", "L3", "R3"],
    "abs": [{"code": "HAT0X", "min": -1, "max": 1}, {"code": "HAT0Y", "min": -1, "max": 1},
            {"code": "X", "min": -32768, "max": 32767, "flat": 128}, {"code": "Y", "min": -32768, "max": 32767, "flat": 128},
            {"code": "RX", "min": -32768, "max": 32767, "flat": 128}, {"code": "RY", "min": -32768, "max": 32767, "flat": 128}],
}
# Properties every scenario boots with, under its own (D.3): no mlockall (ASan's shadow memory in a
# shared VM), and nothing marks the boot as finished, so readyToRun takes the DRM splash path (the
# host marks it at the first frame, as Linux's control keys do).
# setup_done: Nano boots to the home, not into the first-boot setup wizard (first_boot_setup.jsonl
# gives "0").
BOOT_PROPS = {"persist.gammaos.nano.mlockall": "0", "persist.gammaos.nano.setup_done": "1"}
# boot.overlay: the overlay always runs over a game, here RetroArch, as thimsy-stage starts it. With
# no game in focus a raise is the launcher's: full wallpaper and nothing to pause.
OVERLAY_PROPS = {"sys.boot_completed": "1", "sys.gammaos.nano.app_launched": "1",
                 "sys.gammaos.nano.launch_app": "com.retroarch.aarch64",
                 "sys.gammaos.gamepad.fg_pkg": "com.retroarch.aarch64"}
# What the session clears when a game has ended, before it starts Nano again.
CHILD_END_PROPS = {"sys.gammaos.nano.app_launched": "0", "sys.gammaos.nano.launch_app": ""}
# The settings the shared code still reads and writes by command (orientationTick, the text size's
# read), answered after a scenario's own rules: rotation off, text at 1.0.
SETTINGS_RULES = [
    {"match": "settings put system accelerometer_rotation "},
    {"match": "settings get system accelerometer_rotation ", "stdout": "0\n"},
    {"match": "settings put system user_rotation "},
    {"match": "settings get system user_rotation ", "stdout": "0\n"},
    {"match": "settings get system font_scale ", "stdout": "1.0\n"},
]
LAUNCH_PREFIX = "sys.gammaos.nano."
# The steps a Nano that has ended cannot take: the FIFOs are held open here, so writing to them works on.
STEPS_NANO_TAKES = ("press", "events", "feed", "frames", "barrier", "capture")
DEFAULT_WITHIN_MS = 10000
# Lines of a sanitizer report in nano-headless's output (ASan, LSan, UBSan, TSan).
SANITIZER_MARKERS = ("ERROR: AddressSanitizer", "ERROR: LeakSanitizer", "WARNING: ThreadSanitizer",
                     "runtime error:", "SUMMARY: AddressSanitizer", "SUMMARY: UndefinedBehaviorSanitizer")

# Lines left out of a failure's log tail: the inert stubs' notices and the icon and font loads.
LOG_NOISE = ("glstub: ", " nanostub: ", "loaded embedded PNG icon", "failed to load font: ")

STEPS = ("boot", "expect", "expect_prop", "expect_persist", "expect_file", "expect_launch", "expect_no_shell",
         "expect_no_event", "expect_shader", "expect_order", "expect_no_launch",
         "press", "events", "feed", "frames", "barrier", "capture", "wait_ms", "set_prop", "write_file", "child_exit", "quit")
MODIFIERS = ("within_ms", "hold_ms", "device", "note")
# The steps each modifier means something for ("note" goes with any).
MODIFIER_STEPS = {
    "within_ms": ("expect", "expect_prop", "expect_persist", "expect_file", "expect_launch", "expect_shader",
                  "expect_order", "frames", "child_exit", "quit"),
    "hold_ms": ("press",),
    "device": ("press", "events"),
}
BOOT_FIELDS = ("props", "devices", "display", "shell", "barrier", "files", "record_props", "volumes",
               "emulators", "caps", "http", "overlay", "quick_resume", "settings",
               "touch_viz_nano_draws", "shader_bundles", "overlay_layer", "exit_status")
# The jail's read-only folders: the image's files are mounted over anything written there before.
IMAGE_ROOTS = ("/system/", "/usr/", "/etc/", "/opt/nano/", "/proc/", "/dev/")
# The runner's own files in the jail: the event log and host config, and the property store (props, set_prop).
RUNNER_FILES = (HEADLESS_DIR + "/", RUN_DIR + "/", PERSIST_FILE)
# A property's name, which is a file's name in the store too.
PROP_KEY = re.compile(r"[A-Za-z0-9_@:-][A-Za-z0-9_.@:-]*\Z")
# boot.quick_resume: whose answers the fake boot gives for Quick Resume at boot (FakeBoot.h, parity-07):
# "firmware" (the default: a preview, always allowed, always ready) or "linux" (no preview, allowed
# only with persist.thimsy.qr.closed=saved, ready at once), so a scenario runs the Linux branch of
# the shared boot resume.
QUICK_RESUME_BOOTS = ("firmware", "linux")
# boot.settings: the host's settings tables (FakeSettings.h), {"values": {"<store>:<key>": text},
# "unsupported": ["<store>" or "<store>:<key>"]}; the stores global, secure and system take values.
SETTINGS_STORES = ("prop", "global", "secure", "system")
# boot.touch_viz_nano_draws: the host's answer to platform/seams/TouchViz.h's nanoDraws() (true, as
# Linux's, unless false: as the firmware's, where Android's framework draws the touches; parity-13).
# boot.exit_status: the status nano-headless must end with (0, unless the scenario is a start that fails).
# boot.overlay_layer: false makes the fake overlay layer fail to be made (CU-FIRST-IMAGE-6).
# boot.overlay: nano-headless runs as `--overlay`, the instance Linux's stage starts over a game
# (main_headless.cpp, W40-D3c, CU-W40-D3-6): the fake display leaves the panel to the game and the menu
# goes through the overlay layer (FakeOverlayLayer.h). Its input comes through the "feed" step, as
# padd's tap (FakeMenuFeed.h).
FEED_FIELDS = ("summon", "press", "event")
MENU_SUMMON_EVENT = 0xF5   # nanoseam::kMenuSummonEvent (platform/seams/MenuFeed.h)
# boot.http: the files the local HTTP fixture serves (nano/test/host/fixtures/http/http_fixture.py),
# by "<host>/<path>" as the host's fake Http asks for them (platform/host/Http.cpp): plain files, and
# zips given as {entry path: text}. The runner serves them for the whole scenario and passes the
# server's origin to nano-headless as THIMSY_HTTP_FIXTURE (CU-HTTP-SEAM-9, CU-ESDE-THEMES).
HTTP_FIELDS = ("files", "zips")
HTTP_FIXTURE_ENV = "THIMSY_HTTP_FIXTURE"
HTTP_FIXTURE_PY = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
                               "nano", "test", "host", "fixtures", "http", "http_fixture.py")
# boot.shader_bundles: compiled bundles in the shader cache before Nano starts, for presets among
# boot.files, as thimsy-shaderc leaves them (slang-global-shaders.md 4.9; the readers are
# nano/shade/ShadeCompile.h's lookup and manifestTarget): the host has no compiler, so a custom
# preset runs there only from the cache.
BUNDLE_FIELDS = ("preset", "key", "target", "target_from", "params")
SHADER_CACHE = "/storage/.cache/thimsy/shaders"   # ShadeCompile.h linuxsession::kCacheDir
SHADER_TARGETS = ("surface", "composition")
SHADER_TARGET_ORIGINS = ("default", "pragma", "preset")
# NanoPlatform.h's Caps as a scenario sets them (HostConfig.h "caps", by their enumerator names): the
# firmware's unless given (FakeCapabilities.h). The shader Caps (W26-shaders) are the ones a scenario
# sets today.
CAP_FIELDS = ("GlobalShaders", "ShaderStatusEveryCustomType", "CustomShaders", "QuickResume")
# Linux's shader answers today (platform/linux/Capabilities.cpp, with the shader hook and bundles
# shipped); the other Caps keep the host's defaults.
LINUX_CAPS = {"GlobalShaders": True, "ShaderStatusEveryCustomType": True, "CustomShaders": False}
EXPECT_FIELDS = ("present_count_at_least", "prop", "event", "after", "none", "exited")
# expect.after: the "event" must come later than the last event matching "after" (both of the current
# process), e.g. a show after a hide. expect.none: no event of the current process matches it (a
# step that holds at once: wait first).
# expect_shader: what libthimsy-shade's runner reads from the jail's store, through its
# thimsy-shade-settings tool (THIMSY_SHADE_SETTINGS; make -C linux/src/libthimsy-shade tools).
SHADER_FIELDS = ("enabled", "type", "params", "orientation")
SHADE_SETTINGS_ENV = "THIMSY_SHADE_SETTINGS"


def parse_shade_settings(text: str) -> Dict[str, str]:
    """thimsy-shade-settings' key=value lines."""
    out: Dict[str, str] = {}
    for line in text.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def shader_matches(got: Dict[str, str], want: Dict[str, Any]) -> bool:
    """Whether thimsy-shade-settings' output holds an expect_shader step's values."""
    if "enabled" in want and got.get("enabled") != ("1" if want["enabled"] else "0"):
        return False
    if "type" in want and got.get("type") != want["type"]:
        return False
    if "orientation" in want and got.get("orientation") != want["orientation"]:
        return False
    for suffix, value in want.get("params", {}).items():
        text = got.get("param." + suffix)
        if text is None:
            return False
        try:
            if not abs(float(text) - float(value)) <= 1e-4 * (1.0 + abs(float(value))):
                return False
        except ValueError:
            return False
    return True


class ScenarioError(ValueError):
    """A malformed scenario file."""


class ScenarioFailure(AssertionError):
    """A scenario that ran and did not hold."""


def key_code(name: Any) -> int:
    if isinstance(name, int) and not isinstance(name, bool) and 0 <= name <= 0x2FF:
        return name
    if isinstance(name, str) and name.upper() in KEYS:
        return KEYS[name.upper()]
    raise ScenarioError("unknown key %r (one of %s, or a code)" % (name, ", ".join(sorted(KEYS))))


def abs_code(name: Any) -> int:
    if isinstance(name, int) and not isinstance(name, bool) and 0 <= name <= 0x3F:
        return name
    if isinstance(name, str) and name.upper() in ABS:
        return ABS[name.upper()]
    raise ScenarioError("unknown axis %r" % (name,))


def event_code(kind: int, name: Any) -> int:
    """An "events" item's code: a key for KEY, an axis for ABS, REPORT or DROPPED for SYN, or a number."""
    if kind == EV_KEY:
        return key_code(name)
    if kind == EV_ABS:
        return abs_code(name)
    if isinstance(name, int) and not isinstance(name, bool) and 0 <= name <= 0xF:
        return name
    if isinstance(name, str) and name.upper() in SYN_CODES:
        return SYN_CODES[name.upper()]
    raise ScenarioError("unknown SYN code %r" % (name,))


def event_items(items: Any) -> List[Tuple[int, int, int]]:
    """An "events" step's [type, code, value] items as numbers: type SYN, KEY or ABS (or a number),
    code by name as key_code, abs_code and SYN_CODES take them, value an integer."""
    if not isinstance(items, list) or not items:
        raise ScenarioError("events lists [type, code, value] items")
    out = []
    for it in items:
        if not isinstance(it, list) or len(it) != 3:
            raise ScenarioError("an events item is [type, code, value]")
        t, c, v = it
        if isinstance(t, str) and t.upper() in EV_TYPES:
            t = EV_TYPES[t.upper()]
        if t not in (EV_SYN, EV_KEY, EV_ABS) or isinstance(t, bool):
            raise ScenarioError("an events item's type is SYN, KEY or ABS")
        if not isinstance(v, int) or isinstance(v, bool) or not -2 ** 31 <= v < 2 ** 31:
            raise ScenarioError("an events item's value is an integer")
        out.append((t, event_code(t, c), v))
    return out


def _is_int(x: Any) -> bool:
    """A JSON integer: Python's bool is an int too, and true ms is a typing mistake."""
    return isinstance(x, int) and not isinstance(x, bool)


def _is_text(x: Any) -> bool:
    return isinstance(x, str)


def _is_name(x: Any) -> bool:
    return isinstance(x, str) and x != ""


def _is_bool(x: Any) -> bool:
    return isinstance(x, bool)


def _whole(low: int, high: int) -> Callable[[Any], bool]:
    return lambda x: _is_int(x) and low <= x <= high


_INT32 = _whole(-2 ** 31, 2 ** 31 - 1)
# The members of boot's objects and what each may be, as HostConfig.cpp takes them. A device's keys and
# an axis's code are looked up by name besides.
DEVICE_MEMBERS = {"node": lambda x: isinstance(x, str) and re.match(r"event[0-9]+\Z", x) is not None, "name": _is_text,
                  "bus": _whole(0, 0xFFFF), "vendor": _whole(0, 0xFFFF), "product": _whole(0, 0xFFFF),
                  "version": _whole(0, 0xFFFF), "keys": lambda x: isinstance(x, list),
                  "abs": lambda x: isinstance(x, list),
                  "props": lambda x: isinstance(x, list) and all(_whole(0, 31)(p) for p in x)}
AXIS_MEMBERS = {"code": lambda x: True, "value": _INT32, "min": _INT32, "max": _INT32, "fuzz": _INT32, "flat": _INT32,
                "resolution": _INT32}
RULE_MEMBERS = {"match": _is_name, "exact": _is_bool, "status": _whole(0, 255), "stdout": _is_text}
DISPLAY_MEMBERS = {"width": _whole(1, 16384), "height": _whole(1, 16384), "refresh_hz": _whole(1, 1000),
                   "count": _whole(1, 4), "rotation": lambda x: _is_int(x) and x in (0, 90, 180, 270), "pace": _is_bool,
                   "late_ring": _is_bool}
VOLUME_MEMBERS = {"id": _is_name, "path": _is_text, "kind": _is_text, "state": _is_text, "boot_disk": _is_bool,
                  "read_only": _is_bool}
DEFAULT_MEMBERS = {"system": _is_name, "core": _is_text, "package": _is_text, "intent": _is_text}


def _check_list(items: Any, members: Dict[str, Callable[[Any], bool]], needed: str, where: str, what: str) -> None:
    """A list of objects with these members, NEEDED in each. A member that is not one of them is a
    typing mistake: the host config would leave it out and a different test would run."""
    if not isinstance(items, list):
        raise ScenarioError("%s: %s is a list" % (where, what))
    for item in items:
        _check_object(item, members, where, "one of " + what)
        if needed not in item:
            raise ScenarioError("%s: each of %s has a \"%s\"" % (where, what, needed))


def _check_object(o: Any, members: Dict[str, Callable[[Any], bool]], where: str, what: str) -> None:
    if not isinstance(o, dict) or set(o) - set(members):
        raise ScenarioError("%s: %s takes %s" % (where, what, ", ".join(members)))
    for k, x in o.items():
        if not members[k](x):
            raise ScenarioError("%s: %s: %s cannot be %s" % (where, what, k, json.dumps(x)))


def _check_props(props: Any, where: str, what: str) -> None:
    if not isinstance(props, dict) or not all(PROP_KEY.match(k) and isinstance(x, str) for k, x in props.items()):
        raise ScenarioError("%s: %s maps property names to string values" % (where, what))


def _check_prop_cond(c: Any, where: str) -> None:
    if not isinstance(c, dict) or not isinstance(c.get("key"), str) or not PROP_KEY.match(c["key"]):
        raise ScenarioError("%s: needs {\"key\": ..., and one of equals, contains, endswith, nonempty}" % where)
    ops = [k for k in ("equals", "contains", "endswith", "nonempty") if k in c]
    extra = set(c) - {"key", "equals", "contains", "endswith", "nonempty"}
    if len(ops) != 1 or extra:
        raise ScenarioError("%s: exactly one of equals, contains, endswith, nonempty" % where)
    # A number equals no property's text, and every text contains "": neither checks anything.
    if not {"equals": _is_text, "contains": _is_name, "endswith": _is_name, "nonempty": _is_bool}[ops[0]](c[ops[0]]):
        raise ScenarioError("%s: %s cannot be %s" % (where, ops[0], json.dumps(c[ops[0]])))


def match_value(value: str, cond: Dict[str, Any]) -> bool:
    if "equals" in cond:
        return value == cond["equals"]
    if "contains" in cond:
        return cond["contains"] in value
    if "endswith" in cond:
        return value.endswith(cond["endswith"])
    return bool(value) == bool(cond.get("nonempty"))


def event_matches(e: Dict[str, Any], want: Dict[str, Any]) -> bool:
    """An event matches when each of the wanted fields equals the event's (true is not 1 here, as it is
    in Python)."""
    return all(e.get(k) == x and isinstance(e.get(k), bool) == isinstance(x, bool) for k, x in want.items())


def _no_member_twice(pairs: List[Tuple[str, Any]]) -> Dict[str, Any]:
    """json.loads would keep the last of two members with one name: the other check would never run."""
    out = dict(pairs)
    if len(out) != len(pairs):
        names = [k for k, _ in pairs]
        raise ScenarioError("named twice in one object: %s" % ", ".join(sorted({k for k in names if names.count(k) > 1})))
    return out


def parse(text: str, name: str = "scenario") -> List[Dict[str, Any]]:
    """The steps of a scenario, validated. Raises ScenarioError with the line number."""
    steps: List[Dict[str, Any]] = []
    for n, raw in enumerate(text.split("\n"), 1):
        line = raw.strip()
        if not line or line.startswith("#") or line.startswith("//"):
            continue
        where = "%s:%d" % (name, n)
        try:
            step = json.loads(line, object_pairs_hook=_no_member_twice)
        except ScenarioError as e:
            raise ScenarioError("%s: %s" % (where, e))
        except ValueError as e:
            raise ScenarioError("%s: not JSON: %s" % (where, e))
        if not isinstance(step, dict):
            raise ScenarioError("%s: a step is a JSON object" % where)
        kinds = [k for k in step if k in STEPS]
        unknown = [k for k in step if k not in STEPS and k not in MODIFIERS]
        if len(kinds) != 1 or unknown:
            raise ScenarioError("%s: one step per line (got %s; unknown %s)" % (where, kinds, unknown))
        kind = kinds[0]
        try:
            _validate(kind, step, where, first=not steps, boot=steps[0]["boot"] if steps else {})
        except ScenarioError as e:
            if not str(e).startswith(where + ":"):
                raise ScenarioError("%s: %s" % (where, e))
            raise
        step["_kind"] = kind
        step["_where"] = where
        steps.append(step)
    if not steps:
        raise ScenarioError("%s: empty" % name)
    return steps


def _check_event_match(v: Any, where: str, what: str) -> None:
    """An event match (expect's "event", expect_no_event): field values an event can carry.
    Anything else (a number for "ev", a nested object) matches no event ever, which for
    expect_no_event would pass while checking nothing."""
    if not isinstance(v, dict) or not isinstance(v.get("ev"), str) or not v["ev"] or \
            not all(isinstance(x, (str, int, float, bool)) or x is None for x in v.values()):
        raise ScenarioError("%s: %s needs \"ev\" and scalar field values" % (where, what))


def _validate(kind: str, step: Dict[str, Any], where: str, first: bool, boot: Dict[str, Any]) -> None:
    v = step[kind]
    if first != (kind == "boot"):
        raise ScenarioError("%s: the first step, and only it, is \"boot\"" % where)
    for m, kinds in MODIFIER_STEPS.items():
        if m in step and kind not in kinds:
            raise ScenarioError("%s: %s goes with %s, not %s" % (where, m, ", ".join(kinds), kind))
    if "within_ms" in step and (not _is_int(step["within_ms"]) or step["within_ms"] <= 0):
        raise ScenarioError("%s: within_ms is a positive integer" % where)
    if kind == "boot":
        if not isinstance(v, dict) or set(v) - set(BOOT_FIELDS):
            raise ScenarioError("%s: boot takes %s" % (where, ", ".join(BOOT_FIELDS)))
        _check_props(v.get("props", {}), where, "boot.props")
        devices = v.get("devices", [DEFAULT_PAD])
        _check_list(devices, DEVICE_MEMBERS, "node", where, "boot.devices")
        if len({d["node"] for d in devices}) != len(devices):
            raise ScenarioError("%s: boot.devices names a node twice" % where)
        for d in devices:
            for k in d.get("keys", []):
                key_code(k)
            _check_list(d.get("abs", []), AXIS_MEMBERS, "code", where, "a device's abs")
            for a in d.get("abs", []):
                abs_code(a["code"])
        if not isinstance(v.get("barrier", False), bool):
            raise ScenarioError("%s: boot.barrier is true or false" % where)
        _check_object(v.get("display", {}), DISPLAY_MEMBERS, where, "boot.display")
        record = v.get("record_props", [])
        if not isinstance(record, list) or not all(isinstance(x, str) for x in record):
            raise ScenarioError("%s: boot.record_props lists key prefixes" % where)
        shell = v.get("shell", {})
        if not isinstance(shell, dict) or set(shell) - {"rules", "unexpected", "default_status"} or \
                shell.get("unexpected", "fail") not in ("fail", "allow"):
            raise ScenarioError("%s: boot.shell takes rules, default_status and unexpected (fail|allow)" % where)
        if not _whole(0, 255)(shell.get("default_status", 127)):
            raise ScenarioError("%s: boot.shell.default_status is 0 to 255" % where)
        _check_list(shell.get("rules", []), RULE_MEMBERS, "match", where, "boot.shell.rules")
        files = v.get("files", {})
        if not isinstance(files, dict) or not all(_jail_path(k) and isinstance(x, str) for k, x in files.items()):
            raise ScenarioError("%s: boot.files maps absolute jail paths (no \"..\") to their text" % where)
        own = [k for k in files if k.startswith(RUNNER_FILES)]
        if own:
            raise ScenarioError("%s: these files are the runner's own (properties go in props): %s" % (
                where, ", ".join(own)))
        hidden = [k for k in files if k.startswith(IMAGE_ROOTS) and not k.startswith(SYSTEM_ETC)]
        if hidden:
            raise ScenarioError("%s: boot.files cannot add these, which the image is mounted "
                                "over (only /system/etc may be added to): %s" % (where, ", ".join(hidden)))
        vols = v.get("volumes", [])
        _check_list(vols, VOLUME_MEMBERS, "id", where, "boot.volumes")   # FakeVolumes.h
        if len({x["id"] for x in vols}) != len(vols):
            raise ScenarioError("%s: boot.volumes names a drive twice" % where)
        emus = v.get("emulators", {})
        if not isinstance(emus, dict) or \
                set(emus) - {"cores", "apps", "defaults", "catalog_app_ready", "choices_ready"} or \
                not all(isinstance(emus.get(k, []), list) and all(_is_name(x) for x in emus.get(k, []))
                        for k in ("cores", "apps")) or \
                not all(isinstance(emus.get(k, False), bool)
                        for k in ("catalog_app_ready", "choices_ready")):
            raise ScenarioError("%s: boot.emulators takes the lists cores, apps and defaults and the "
                                "booleans catalog_app_ready and choices_ready (FakeEmulators.h)"
                                % where)
        _check_list(emus.get("defaults", []), DEFAULT_MEMBERS, "system", where, "boot.emulators.defaults")
        caps = v.get("caps", {})
        if caps == "linux":
            caps = LINUX_CAPS
        if not isinstance(caps, dict) or set(caps) - set(CAP_FIELDS) or \
                not all(isinstance(x, bool) for x in caps.values()):
            raise ScenarioError("%s: boot.caps is \"linux\" or maps %s to true or false" % (where, ", ".join(CAP_FIELDS)))
        _check_http(v.get("http", {}), where)
        if not isinstance(v.get("overlay", False), bool):
            raise ScenarioError("%s: boot.overlay is true or false" % where)
        if v.get("quick_resume", "firmware") not in QUICK_RESUME_BOOTS:
            raise ScenarioError("%s: boot.quick_resume is %s" % (where, " or ".join(QUICK_RESUME_BOOTS)))
        if not isinstance(v.get("touch_viz_nano_draws", True), bool):
            raise ScenarioError("%s: boot.touch_viz_nano_draws is true or false" % where)
        if not isinstance(v.get("overlay_layer", True), bool):
            raise ScenarioError("%s: boot.overlay_layer is true or false" % where)
        status = v.get("exit_status", 0)
        if not isinstance(status, int) or isinstance(status, bool) or not 0 <= status <= 255:
            raise ScenarioError("%s: boot.exit_status is 0 to 255" % where)
        _check_settings(v.get("settings", {}), where)
        _check_shader_bundles(v.get("shader_bundles", []), files, where)
    elif kind == "expect":
        if not isinstance(v, dict) or not v or set(v) - set(EXPECT_FIELDS):
            raise ScenarioError("%s: expect takes %s" % (where, ", ".join(EXPECT_FIELDS)))
        if "prop" in v:
            _check_prop_cond(v["prop"], where)
        for k in ("event", "after", "none"):
            if k in v:
                _check_event_match(v[k], where, "expect.%s" % k)
        if "after" in v and "event" not in v:
            raise ScenarioError("%s: expect.after goes with expect.event" % where)
        if not _whole(1, 2 ** 31)(v.get("present_count_at_least", 1)):
            raise ScenarioError("%s: present_count_at_least is a positive integer" % where)
        if not isinstance(v.get("exited", False), bool):
            raise ScenarioError("%s: exited is true or false" % where)
    elif kind in ("expect_prop", "expect_persist"):
        _check_prop_cond(v, where)
        if kind == "expect_persist" and not v["key"].startswith("persist."):
            raise ScenarioError("%s: expect_persist is for persist.* keys" % where)
    elif kind == "expect_shader":
        if not isinstance(v, dict) or not v or set(v) - set(SHADER_FIELDS) or \
                not isinstance(v.get("enabled", True), bool) or not _is_name(v.get("type", "off")) or \
                v.get("orientation", "auto") not in ("auto", "vertical", "horizontal") or \
                ("params" in v and (not isinstance(v["params"], dict) or not v["params"] or
                                    not all(isinstance(x, (int, float)) and not isinstance(x, bool)
                                            for x in v["params"].values()))):
            raise ScenarioError("%s: expect_shader takes %s (params: {key suffix: number})" % (where, ", ".join(SHADER_FIELDS)))
    elif kind == "expect_file":
        ops = {"contains": _is_name, "lacks": _is_name, "equals": _is_text, "exists": _is_bool}
        if not isinstance(v, dict) or not _jail_path(v.get("path")) or len(v) != 2 or \
                not all(k in ops and ops[k](x) for k, x in v.items() if k != "path"):
            raise ScenarioError("%s: expect_file takes an absolute jail path (no \"..\") and one of contains "
                                "(text), lacks (text), equals (text) and exists (true or false)" % where)
    elif kind == "expect_launch":
        if not isinstance(v, dict) or not v or set(v) - {"kind", "core", "rom_endswith", "package"} or \
                v.get("kind", "Core") not in ("Core", "Package") or not all(_is_name(x) for x in v.values()):
            raise ScenarioError("%s: expect_launch takes kind (Core|Package) and the texts core, rom_endswith and "
                                "package" % where)
    elif kind == "expect_no_shell":
        if not isinstance(v, list) or not v or not all(_is_name(x) for x in v):
            raise ScenarioError("%s: expect_no_shell lists command prefixes" % where)
    elif kind == "expect_order":
        if not isinstance(v, list) or len(v) < 2:
            raise ScenarioError("%s: expect_order lists two or more events, each with \"ev\"" % where)
        for x in v:
            _check_event_match(x, where, "expect_order")
    elif kind == "expect_no_event":
        _check_event_match(v, where, "expect_no_event")
    elif kind == "expect_no_launch":
        if v is not True:
            raise ScenarioError("%s: expect_no_launch is true" % where)
    elif kind == "press":
        key_code(v)
        if "hold_ms" in step and (not _is_int(step["hold_ms"]) or step["hold_ms"] < 0):
            raise ScenarioError("%s: hold_ms is a non-negative integer" % where)
        _check_device(step, boot, where)
    elif kind == "events":
        event_items(v)
        _check_device(step, boot, where)
    elif kind == "feed":
        if not isinstance(v, list) or not v:
            raise ScenarioError("%s: feed lists events" % where)
        for item in v:
            _check_feed_item(item, where)
    elif kind in ("frames", "wait_ms"):
        if not isinstance(v, int) or isinstance(v, bool) or v < 0:
            raise ScenarioError("%s: %s is a non-negative integer" % (where, kind))
    elif kind == "barrier":
        if not isinstance(v, bool):
            raise ScenarioError("%s: barrier is true or false" % where)
    elif kind == "capture":
        if not isinstance(v, str) or not re.match(r"[A-Za-z0-9_-]+\.ppm\Z", v):
            raise ScenarioError("%s: capture names a .ppm file (no folders)" % where)
    elif kind == "set_prop":
        _check_props(v, where, "set_prop")
    elif kind == "write_file":
        if not isinstance(v, dict) or set(v) != {"path", "text"} or not isinstance(v["text"], str) or \
                not _jail_path(v["path"]) or v["path"].startswith(IMAGE_ROOTS + RUNNER_FILES):
            raise ScenarioError("%s: write_file takes an absolute jail path (no \"..\"), not the image's nor the "
                                "runner's, and its text" % where)
    elif kind == "child_exit":
        if not isinstance(v, dict) or set(v) - {"status", "after_ms"}:
            raise ScenarioError("%s: child_exit takes status and after_ms" % where)
        if not _whole(0, 0)(v.get("status", 0)):   # Nano is not told the game's status: any other would test nothing
            raise ScenarioError("%s: child_exit's status can only be 0" % where)
        if not _is_int(v.get("after_ms", 0)) or v.get("after_ms", 0) < 0:
            raise ScenarioError("%s: child_exit's after_ms is a non-negative integer" % where)
    elif kind == "quit":
        if v not in (True, {}):
            raise ScenarioError("%s: quit is true" % where)


def _check_device(step: Dict[str, Any], boot: Dict[str, Any], where: str) -> None:
    """The node a press or events step writes to is one of boot's."""
    nodes = [d["node"] for d in boot.get("devices", [DEFAULT_PAD])]
    if not nodes or step.get("device", nodes[0]) not in nodes:
        raise ScenarioError("%s: no such device among boot.devices (%s)" % (where, ", ".join(nodes) or "none"))


def _check_feed_item(item: Any, where: str) -> None:
    """One item of a "feed" step: {"summon": 1..3}, {"press": key, "hold_ms": N} or
    {"event": [type, code, value]}."""
    if not isinstance(item, dict) or len(set(item) & set(FEED_FIELDS)) != 1 or \
            set(item) - set(FEED_FIELDS) - {"hold_ms"}:
        raise ScenarioError("%s: each feed item has one of %s" % (where, ", ".join(FEED_FIELDS)))
    if "hold_ms" in item and ("press" not in item or not isinstance(item["hold_ms"], int)
                              or isinstance(item["hold_ms"], bool) or item["hold_ms"] < 0):
        raise ScenarioError("%s: hold_ms goes with a feed press, a non-negative integer" % where)
    if "summon" in item and item["summon"] not in (1, 2, 3):
        raise ScenarioError("%s: a feed summon is 1 (Quick Menu), 2 (Applications) or 3 (button map)" % where)
    if "press" in item:
        key_code(item["press"])
    if "event" in item:
        e = item["event"]
        if not isinstance(e, list) or len(e) != 3 or \
                not all(isinstance(x, int) and not isinstance(x, bool) for x in e) or \
                not (0 <= e[0] <= 0xFFFF and 0 <= e[1] <= 0xFFFF and -2 ** 31 <= e[2] < 2 ** 31):
            raise ScenarioError("%s: a feed event is [type, code, value]" % where)


def feed_lines(item: Dict[str, Any]) -> List[Any]:
    """The control lines one feed item writes, with the pause between a press's down and up as a
    number of milliseconds (CU-W40-D3-6: each key edge is followed by its SYN_REPORT, as padd's tap)."""
    if "summon" in item:
        return ["feed %d %d 1" % (MENU_SUMMON_EVENT, item["summon"])]
    if "event" in item:
        return ["feed %d %d %d" % tuple(item["event"])]
    code = key_code(item["press"])
    return ["feed %d %d 1" % (EV_KEY, code), "feed %d 0 0" % EV_SYN, item.get("hold_ms", 80),
            "feed %d %d 0" % (EV_KEY, code), "feed %d 0 0" % EV_SYN]


def _check_settings(settings: Any, where: str) -> None:
    """boot.settings, as HostConfig.cpp parses it (FakeSettings.h)."""
    if not isinstance(settings, dict) or set(settings) - {"values", "unsupported"}:
        raise ScenarioError("%s: boot.settings takes values and unsupported" % where)
    values = settings.get("values", {})
    if not isinstance(values, dict) or not all(
            isinstance(k, str) and k.split(":", 1)[0] in SETTINGS_STORES[1:] and ":" in k and k.split(":", 1)[1]
            and isinstance(x, str) for k, x in values.items()):
        raise ScenarioError("%s: boot.settings.values maps \"<global|secure|system>:<key>\" to text" % where)
    unsupported = settings.get("unsupported", [])
    if not isinstance(unsupported, list) or not all(
            isinstance(x, str) and x.split(":", 1)[0] in SETTINGS_STORES and (":" not in x or x.split(":", 1)[1])
            for x in unsupported):
        raise ScenarioError("%s: boot.settings.unsupported lists \"<store>\" or \"<store>:<key>\"" % where)


def _relative_path(p: Any) -> bool:
    """A path relative to a folder that stays in it: no leading "/", no "..", no empty part."""
    if not isinstance(p, str) or not p or p.startswith("/") or "\\" in p:
        return False
    return all(part not in ("", ".", "..") for part in p.split("/"))


def _jail_path(p: Any) -> bool:
    """An absolute path in the jail, written out plainly: a ".." would leave the jail's folder on this
    machine, and it or a "//" would pass the refusals that go by a path's start."""
    return isinstance(p, str) and p.startswith("/") and _relative_path(p[1:])


def _check_http(http: Any, where: str) -> None:
    if not isinstance(http, dict) or set(http) - set(HTTP_FIELDS):
        raise ScenarioError("%s: boot.http takes %s" % (where, ", ".join(HTTP_FIELDS)))
    files = http.get("files", {})
    if not isinstance(files, dict) or not all(_relative_path(k) and isinstance(x, str) for k, x in files.items()):
        raise ScenarioError("%s: boot.http.files maps \"<host>/<path>\" to text" % where)
    zips = http.get("zips", {})
    if not isinstance(zips, dict) or not all(
            _relative_path(k) and isinstance(x, dict) and x and
            all(_relative_path(e) and isinstance(t, str) for e, t in x.items()) for k, x in zips.items()):
        raise ScenarioError("%s: boot.http.zips maps \"<host>/<path>\" to {entry path: text}" % where)
    if set(files) & set(zips):
        raise ScenarioError("%s: boot.http names a path in both files and zips" % where)


def _check_shader_bundles(bundles: Any, files: Dict[str, str], where: str) -> None:
    if not isinstance(bundles, list) or not all(isinstance(b, dict) and not set(b) - set(BUNDLE_FIELDS)
                                                for b in bundles):
        raise ScenarioError("%s: boot.shader_bundles lists bundles of %s" % (where, ", ".join(BUNDLE_FIELDS)))
    for b in bundles:
        if b.get("preset") not in files:
            raise ScenarioError("%s: a shader bundle's preset is one of boot.files" % where)
        if not isinstance(b.get("key"), str) or not re.match(r"[0-9a-f]{32}\Z", b["key"]):
            raise ScenarioError("%s: a shader bundle's key is 32 hex digits" % where)
        if b.get("target", "surface") not in SHADER_TARGETS or \
                b.get("target_from", "default") not in SHADER_TARGET_ORIGINS:
            raise ScenarioError("%s: a shader bundle's target is %s, from %s" % (
                where, " or ".join(SHADER_TARGETS), ", ".join(SHADER_TARGET_ORIGINS)))
        params = b.get("params", [])
        if not isinstance(params, list) or not all(isinstance(p, str) and p.count("|") == 5 for p in params):
            raise ScenarioError("%s: a shader bundle's params are \"id|description|initial|min|max|step\"" % where)


def write_shader_bundles(bundles: List[Dict[str, Any]], layout: JailLayout) -> None:
    """Lays boot.shader_bundles out in the jail's cache, over the presets boot.files wrote: the index
    by the preset's canonical path in the jail, the manifest's target, the parameter list, the file
    list, and a deps line that proves the preset unchanged. A file written within two seconds of its deps is not
    proven (FAT's time resolution, 4.9), so the preset is dated a minute back first."""
    def put(path: str, text: str) -> None:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(text)

    cache = layout.resolve(SHADER_CACHE)
    for b in bundles:
        preset = layout.resolve(b["preset"])
        canonical = "/" + os.path.relpath(preset, layout.root).replace(os.sep, "/")
        back = time.time() - 60
        os.utime(preset, (back, back))
        st = os.stat(preset)
        folder = os.path.join(cache, b["key"])
        manifest = "thimsy-bundle 2\ntarget %s\ntarget-from %s\n" % (
            b.get("target", "surface"), b.get("target_from", "default"))
        meta = "".join(p + "\n" for p in b.get("params", []))
        put(os.path.join(folder, "manifest"), manifest)
        put(os.path.join(folder, "param_meta"), meta)
        # The file list a bundle is reused by (ShadeBundle.h sb_files_ok), the manifest last.
        put(os.path.join(folder, "files"), "%d param_meta\n%d manifest\n" % (
            len(meta.encode("utf-8")), len(manifest.encode("utf-8"))))
        put(os.path.join(folder, "deps"), "%d %d %d %s\n" % (st.st_size, st.st_mtime_ns, st.st_ctime_ns, canonical))
        name = hashlib.sha256(canonical.encode("utf-8")).hexdigest()[:32]   # ShadeBundle.h sb_path_name
        put(os.path.join(cache, "index", name), b["key"] + "\n")


def write_http_root(http: Dict[str, Any], root: str) -> None:
    """Lays boot.http out under root as the fixture serves it. A zip gets an entry for each folder
    before its files, as GitHub's and GitLab's branch zips have, and is stored, not compressed, so
    its size is about its texts' (the theme installer refuses a zip of 1000 bytes or less)."""
    for rel, text in http.get("files", {}).items():
        p = os.path.join(root, *rel.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8", newline="") as f:
            f.write(text)
    for rel, entries in http.get("zips", {}).items():
        p = os.path.join(root, *rel.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with zipfile.ZipFile(p, "w", zipfile.ZIP_STORED) as z:
            folders = []
            for name in sorted(entries):
                parts = name.split("/")[:-1]
                for i in range(1, len(parts) + 1):
                    d = "/".join(parts[:i]) + "/"
                    if d not in folders:
                        folders.append(d)
                        z.writestr(d, b"")
                z.writestr(name, entries[name].encode("utf-8"))


def load_http_fixture():
    """http_fixture.py as a module (it is not a package): the server runs in the runner's process."""
    spec = importlib.util.spec_from_file_location("thimsy_http_fixture", HTTP_FIXTURE_PY)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def load(path: str) -> List[Dict[str, Any]]:
    with open(path, "r", encoding="utf-8") as f:
        return parse(f.read(), os.path.basename(path))


def host_config(boot: Dict[str, Any]) -> Dict[str, Any]:
    """nano-headless's host config (nano/platform/host/HostConfig.h) for a boot step."""
    devices = []
    for d in boot.get("devices", [DEFAULT_PAD]):
        dev = {"path": "/dev/input/" + d["node"], "name": d.get("name", ""), "bus": d.get("bus", BUS_VIRTUAL),
               "vendor": d.get("vendor", 0), "product": d.get("product", 0), "version": d.get("version", 1),
               "keys": [key_code(k) for k in d.get("keys", [])], "abs": []}
        if d.get("props"):
            dev["props"] = list(d["props"])   # INPUT_PROP_*: 1 is DIRECT, a touchscreen
        for a in d.get("abs", []):
            axis = {"code": abs_code(a["code"])}
            for k in ("value", "min", "max", "fuzz", "flat", "resolution"):
                if k in a:
                    axis[k] = a[k]
            dev["abs"].append(axis)
        devices.append(dev)
    shell = boot.get("shell", {})
    cfg = {
        "events": HEADLESS_DIR + "/events.jsonl",
        "control": HEADLESS_DIR + "/ctl",
        "persist_file": PERSIST_FILE,
        "run_dir": RUN_DIR,
        "log_file": LOG_FILE,
        "display": boot.get("display", {"width": 1280, "height": 720, "refresh_hz": 60}),
        "barrier": bool(boot.get("barrier", False)),
        "devices": devices,
        "shell": {"rules": [{"match": r["match"], "exact": bool(r.get("exact", False)), "status": r.get("status", 0),
                             "stdout": r.get("stdout", "")} for r in list(shell.get("rules", [])) + SETTINGS_RULES],
                  "default_status": shell.get("default_status", 127)},
        "record_props": boot.get("record_props", [""]),
        "volumes": boot.get("volumes", []),
    }
    if "emulators" in boot:   # absent: no core and no app runs (FakeEmulators.h)
        cfg["emulators"] = boot["emulators"]
    caps = boot.get("caps", {})
    if caps == "linux":
        caps = LINUX_CAPS
    if caps:
        cfg["caps"] = dict(caps)
    if boot.get("quick_resume", "firmware") != "firmware":
        cfg["quick_resume_boot"] = boot["quick_resume"]
    if boot.get("settings"):
        cfg["settings"] = boot["settings"]
    if "touch_viz_nano_draws" in boot:
        cfg["touch_viz_nano_draws"] = bool(boot["touch_viz_nano_draws"])
    if "overlay_layer" in boot:
        cfg["overlay_layer"] = bool(boot["overlay_layer"])
    return cfg


def input_events(code: int, value: int, now: Optional[float] = None) -> bytes:
    """A key event and its SYN_REPORT as struct input_event records (native layout)."""
    t = time.time() if now is None else now
    sec = int(t)
    usec = int((t - sec) * 1e6)
    fmt = "llHHi"
    return struct.pack(fmt, sec, usec, EV_KEY, code, value) + struct.pack(fmt, sec, usec, EV_SYN, 0, 0)


def raw_events(items: List[Tuple[int, int, int]], now: Optional[float] = None) -> bytes:
    """An "events" step's items as struct input_event records, as written (no SYN_REPORT added)."""
    t = time.time() if now is None else now
    sec = int(t)
    usec = int((t - sec) * 1e6)
    return b"".join(struct.pack("llHHi", sec, usec, typ, code, value) for typ, code, value in items)


class Events:
    """Tails nano-headless's event log."""

    def __init__(self, path: str):
        self.path = path
        self.offset = 0
        self.partial = b""
        self.all: List[Dict[str, Any]] = []

    def poll(self) -> List[Dict[str, Any]]:
        try:
            with open(self.path, "rb") as f:
                f.seek(self.offset)
                data = f.read()
        except OSError:
            return []
        self.offset += len(data)
        data = self.partial + data
        lines = data.split(b"\n")
        self.partial = lines.pop()
        new = []
        for raw in lines:
            if not raw.strip():
                continue
            try:
                new.append(json.loads(raw.decode("utf-8", "replace")))
            except ValueError:
                new.append({"ev": "unparsed", "line": raw.decode("utf-8", "replace")})
        self.all.extend(new)
        return new

    def since_start(self) -> List[Dict[str, Any]]:
        """The events of the current nano-headless process (after its last "start")."""
        for i in range(len(self.all) - 1, -1, -1):
            if self.all[i].get("ev") == "start":
                return self.all[i:]
        return list(self.all)


class HeadlessRun:
    """Plays one scenario. `binary` is nano-headless; `work` an empty folder for the jail and logs."""

    def __init__(self, binary: str, steps: List[Dict[str, Any]], work: str, assets: Optional[str] = None,
                 fonts: Optional[str] = None, time_scale: float = 1.0, env: Optional[Dict[str, str]] = None):
        self.binary = os.path.abspath(binary)
        self.steps = steps
        self.work = os.path.abspath(work)
        self.boot = steps[0]["boot"]
        self.time_scale = time_scale
        self.env = dict(env or {})
        devices = [d["node"] for d in self.boot.get("devices", [DEFAULT_PAD])]
        self.layout = JailLayout(os.path.join(self.work, "root"), devices=devices, assets=assets, fonts=fonts,
                                 binary_dir=os.path.dirname(self.binary))
        self.jail = Jail(self.layout, os.path.join(self.work, "jail"))
        self.events = Events(self.layout.path(HEADLESS_DIR + "/events.jsonl"))
        self.fifos: Optional[Fifos] = None
        self.proc: Optional[subprocess.Popen] = None
        self.log_path = os.path.join(self.work, "nano-headless.log")
        self.starts = 0
        self.quit_sent = False   # a quit was asked for: a process still there is stuck
        self.end_expected = False   # a step had this process end (quit, or expect's exited)
        self.captures: List[str] = []   # the files the capture steps asked for
        # (start number, status) of every process that has ended: Popen's returncode, so -N for
        # a signal. check_exits() fails the scenario on any but 0.
        self.exits: List[Tuple[int, int]] = []
        self.checked_exits = 0
        # Launches count only from this index of events.all on: the current process's start, or
        # just past the launch the last expect_launch matched (test-quality-6).
        self.launch_from = 0
        self.launch_matched = -1
        self.start_index = 0
        # expect_order looks from this index of events.all on: the current process's start, or just
        # past the last event the previous expect_order matched. expect_no_event looks from
        # order_mark on: the first event the last expect_order matched, or the process's start.
        self.order_from = 0
        self.order_mark = 0
        self.http_server = None   # the fixture server for boot.http, while the scenario runs

    # -- life cycle
    def prepare(self) -> None:
        self.layout.build()
        props = dict(BOOT_PROPS)
        if self.boot.get("overlay", False):
            props.update(OVERLAY_PROPS)
        props.update(self.boot.get("props", {}))
        self.layout.write_props(props)
        for inside, text in self.boot.get("files", {}).items():
            if inside.startswith(SYSTEM_ETC):
                self.layout.write_image_file(inside, text)
                continue
            p = self.layout.resolve(inside)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "w", encoding="utf-8", newline="") as f:
                f.write(text)
        write_shader_bundles(self.boot.get("shader_bundles", []), self.layout)
        with open(self.layout.path(HEADLESS_DIR + "/host.json"), "w", encoding="utf-8") as f:
            json.dump(host_config(self.boot), f, indent=1)
        self.fifos = Fifos(self.layout, control=self.layout.path(HEADLESS_DIR + "/ctl"))
        if "http" in self.boot:
            self.start_http()

    def start_http(self) -> None:
        """Serves boot.http from <work>/http-root on a loopback port for every Nano start of the
        scenario (the jail shares the host's network), and names it in THIMSY_HTTP_FIXTURE."""
        root = os.path.join(self.work, "http-root")
        os.makedirs(root, exist_ok=True)
        write_http_root(self.boot["http"], root)
        fixture = load_http_fixture()
        self.http_server = fixture.make_server(root)
        fixture.serve_in_thread(self.http_server)
        host, port = self.http_server.server_address[:2]
        self.env[HTTP_FIXTURE_ENV] = "http://%s:%d" % (host, port)

    def stop_http(self) -> None:
        if self.http_server is not None:
            self.http_server.shutdown()
            self.http_server.server_close()
            self.http_server = None

    def start(self) -> None:
        env = {"ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1:handle_abort=1", "UBSAN_OPTIONS": "print_stacktrace=1",
               "GLSTUB_QUIET": "0",
               "NANO_HOST_UPDATE_DIR": "/storage/1234-ABCD"}   # the host's Updater looks on the fixture drive
        env.update(self.env)
        self.starts += 1
        self.end_expected = False
        log = open(self.log_path, "ab")
        try:
            argv = ["/opt/nano/" + os.path.basename(self.binary), "--host-config", HEADLESS_DIR + "/host.json"]
            if self.boot.get("overlay", False):
                argv.append("--overlay")
            self.proc = self.jail.spawn(argv, env, aslr_off=True,
                                        name="nano-%d" % self.starts, stdout=log, stderr=subprocess.STDOUT)
        finally:
            log.close()
        try:
            self.wait_for(lambda: self._started(), 10000 * self.time_scale, "nano-headless's start event")
        except ScenarioFailure:
            if any(SETUP_FAILED in ln for ln in self.output()):
                raise ScenarioFailure("the jail could not be set up, so nano-headless never ran") from None
            raise
        starts = [i for i, e in enumerate(self.events.all) if e.get("ev") == "start"]
        self.start_index = starts[-1] if starts else len(self.events.all)
        self.launch_from = max(self.launch_from, self.start_index)

    def _started(self) -> bool:
        self.events.poll()
        return sum(1 for e in self.events.all if e.get("ev") == "start") >= self.starts

    def running(self) -> bool:
        return self.proc is not None and self.proc.poll() is None

    def output(self) -> List[str]:
        """The lines written so far by the jail's set-up and by every nano-headless of the scenario."""
        try:
            with open(self.log_path, "r", encoding="utf-8", errors="replace") as f:
                return [ln.rstrip() for ln in f]
        except OSError:
            return []

    def _reap(self) -> None:
        """Records the current process's status once it has ended."""
        if self.proc is None or self.proc.poll() is None:
            return
        if not any(n == self.starts for n, _ in self.exits):
            self.exits.append((self.starts, self.proc.returncode))

    def check_exits(self) -> None:
        """Fails on a process that ended other than with status 0 (or boot.exit_status), and on a sanitizer report in
        the output (the scenarios run nano-headless with ASan and abort_on_error=1)."""
        self._reap()
        problems = []
        want = self.boot.get("exit_status", 0)
        for n, status in self.exits[self.checked_exits:]:
            if status < 0:
                problems.append("nano-headless #%d died of signal %d" % (n, -status))
            elif status != want:
                problems.append("nano-headless #%d exited with status %d" % (n, status))
        self.checked_exits = len(self.exits)
        reports = [ln for ln in self.output() if any(m in ln for m in SANITIZER_MARKERS)]
        if reports:
            problems.append("sanitizer reports in %s:\n    %s" % (self.log_path, "\n    ".join(reports[:10])))
        if problems:
            raise ScenarioFailure("; ".join(problems))

    def launched_out(self) -> bool:
        """Whether this process may have ended for a game it launched: the home does, the overlay
        instance stays."""
        return not self.boot.get("overlay", False) and \
            any(e.get("ev") == "launch" for e in self.events.since_start())

    def check_alive(self, kind: str, before: str, ends: bool = False) -> None:
        """Fails when Nano has ended though nothing had it end (a quit, expect's exited, a launch): a
        clean end too, since what the process did before it would go on meeting the steps that follow.
        ENDS: the step to come is expect's exited, and a process that ends by itself may be faster."""
        if self.proc is None or self.running():
            return
        self.check_exits()   # a signal or another status says more
        self.events.poll()   # all it wrote: it has ended
        if not ends and not self.end_expected and not self.launched_out():
            raise ScenarioFailure("nano-headless ended by itself (status %d) before %s" % (self.exits[-1][1], before))
        if kind in STEPS_NANO_TAKES:
            raise ScenarioFailure("nano-headless has ended: nothing takes %s" % before)

    def check_captures(self) -> None:
        """Every capture a step asked for was written (a "capture" event, ok)."""
        written = [e.get("path") for e in self.events.all if e.get("ev") == "capture" and e.get("ok") is True]
        missing = [p for p in self.captures if p not in written]
        if missing:
            raise ScenarioFailure("captures that were not written: %s" % ", ".join(missing))

    def check_control(self) -> None:
        """nano-headless took every control line the steps wrote (a refused one did nothing, and a
        check for what must not happen would pass on that), and every event line could be read."""
        bad = [e for e in self.events.all if e.get("ev") in ("control_error", "unparsed")]
        if bad:
            raise ScenarioFailure("control lines nano-headless refused, or event lines that cannot be read:\n  %s"
                                  % "\n  ".join(json.dumps(e) for e in bad[:10]))

    def abort_stuck(self) -> None:
        """Nano did not end: the names and wait channels of its threads, then SIGABRT, on which the
        sanitizer writes the main thread's stack to the output (handle_abort)."""
        below = self.jail.descendants(self.proc.pid)
        if not below:
            return
        try:
            tids = sorted(os.listdir("/proc/%d/task" % below[-1]), key=int)
        except OSError:
            tids = []   # it ended meanwhile: the failure that brought us here is the one to report
        with open(self.log_path, "a", encoding="utf-8") as log:
            for tid in tids:
                info = []
                for what in ("comm", "wchan"):
                    try:
                        with open("/proc/%d/task/%s/%s" % (below[-1], tid, what), encoding="utf-8") as f:
                            info.append(f.read().strip())
                    except OSError:
                        info.append("?")
                log.write("stuck: thread %s %s in %s\n" % (tid, info[0], info[1]))
        try:
            os.kill(below[-1], signal.SIGABRT)
            self.proc.wait(timeout=10)
        except (OSError, subprocess.TimeoutExpired):
            pass

    def stop(self) -> None:
        if self.running() and self.fifos is not None:
            self.quit_sent = True
            try:
                self.fifos.control("quit")
                self.proc.wait(timeout=10 * self.time_scale)
            except (OSError, subprocess.TimeoutExpired):
                self.abort_stuck()
        self._reap()
        if self.running():
            self.proc.kill()
            self.proc.wait()
            self._reap()
        if self.fifos is not None:
            self.fifos.close()

    def play(self) -> None:
        """Prepares the jail, runs every step, stops Nano, and checks the shell commands."""
        self.prepare()
        try:
            self.start()
            for step in self.steps[1:]:
                self.check_alive(step["_kind"], step["_where"],
                                 step["_kind"] == "expect" and step["expect"].get("exited") is True)
                self.do(step)
            self.check_alive("", "the scenario's end")
            self.stop()   # a quit; a process that does not end on it is killed, and that fails below
            self.check_exits()
            self.events.poll()   # what it logged since the last step's look, its way out included
            self.check_control()
            self.check_captures()
            self.check_shell()   # last: Nano's way out runs commands too
        except ScenarioFailure as e:
            raise ScenarioFailure("%s\n%s" % (e, self.context()))
        finally:
            self.stop()
            self.stop_http()

    # -- steps
    def within(self, step: Dict[str, Any]) -> float:
        return step.get("within_ms", DEFAULT_WITHIN_MS) * self.time_scale

    def wait_for(self, cond: Callable[[], bool], ms: float, what: Union[str, Callable[[], str]]) -> None:
        """Waits until COND holds. WHAT says what for in a failure; a function is called only then, so
        that it can show the values as they are at the end of the wait."""
        end = time.monotonic() + ms / 1000.0
        while True:
            self.events.poll()
            if cond():
                return
            if time.monotonic() >= end:
                raise ScenarioFailure("timed out after %d ms waiting for %s" % (ms, what() if callable(what) else what))
            if self.proc is not None and self.proc.poll() is not None and not cond():
                # One last look: the process may have written its last events just before it ended.
                self.events.poll()
                if cond():
                    return
                # Only Nano's own process changes what a step waits for: it will not come any more.
                raise ScenarioFailure("nano-headless ended (status %s) before %s" % (
                    self.proc.poll(), what() if callable(what) else what))
            time.sleep(0.02)

    def presents(self) -> int:
        return sum(1 for e in self.events.since_start() if e.get("ev") == "present")

    def prop_now(self, key: str) -> str:
        return self.layout.prop(key)

    def do(self, step: Dict[str, Any]) -> None:
        kind = step["_kind"]
        v = step[kind]
        where = step["_where"]
        if kind == "expect":
            self.wait_for(lambda: self._expect(v), self.within(step), "%s %s" % (where, json.dumps(v)))
            self.end_expected = self.end_expected or v.get("exited") is True
        elif kind == "expect_prop":
            self.wait_for(lambda: match_value(self.prop_now(v["key"]), v), self.within(step),
                          lambda: "%s %s (now %r)" % (where, json.dumps(v), self.prop_now(v["key"])))
        elif kind == "expect_persist":
            p = self.layout.path(PERSIST_FILE)
            self.wait_for(lambda: os.path.exists(p) and match_value(read_persist(p).get(v["key"], ""), v),
                          self.within(step), "%s %s in persist.props" % (where, json.dumps(v)))
        elif kind == "expect_file":
            self.wait_for(lambda: self._file_holds(v), self.within(step), "%s %s" % (where, json.dumps(v)))
        elif kind == "expect_shader":
            read: List[Dict[str, str]] = [{}]   # the last answer

            def holds() -> bool:
                read[0] = self.shader_settings()
                return shader_matches(read[0], v)
            self.wait_for(holds, self.within(step),
                          lambda: "%s %s (the runner reads %s)" % (where, json.dumps(v), json.dumps(read[0])))
        elif kind == "expect_launch":
            self.wait_for(lambda: self._launched(v), self.within(step),
                          lambda: "%s launch %s (launches %s; handshake now %s)" % (
                              where, json.dumps(v), json.dumps([e for _, e in self.launches()]),
                              json.dumps(self.handshake())))
            self.launch_from = self.launch_matched + 1   # this launch is used up
        elif kind == "expect_no_launch":
            # No launch since this process started or since the last one an expect_launch matched.
            self.events.poll()
            got = [e for _, e in self.launches()]
            if got:
                raise ScenarioFailure("%s: launches that must not happen: %s" % (where, json.dumps(got)))
        elif kind == "expect_no_shell":
            self.events.poll()
            bad = [e["cmd"] for e in self.events.all if e.get("ev") == "shell"
                   and any(str(e.get("cmd", "")).startswith(p) for p in v)]
            if bad:
                raise ScenarioFailure("%s: shell commands that must not run: %s" % (where, bad))
        elif kind == "expect_order":
            self.wait_for(lambda: self._in_order(v) is not None, self.within(step),
                          "%s these events in this order: %s" % (where, json.dumps(v)))
            first, last = self._in_order(v)
            self.order_mark = first
            self.order_from = last + 1
        elif kind == "expect_no_event":
            # No event of the current process matches, as expect's event matches one that does,
            # counting from the first event the last expect_order matched: a negative the
            # scenario places after the step that must not have caused it.
            self.events.poll()
            current = len(self.events.all) - len(self.events.since_start())
            since = max(self.order_mark, self.start_index, current)
            bad = [e for e in self.events.all[since:] if event_matches(e, v)]
            if bad:
                raise ScenarioFailure("%s: events that must not happen: %s" % (where, json.dumps(bad)))
        elif kind == "press":
            self.press(key_code(v), step.get("hold_ms", 80), step.get("device"))
        elif kind == "events":
            self.fifos.write(step.get("device") or self.layout.devices[0], raw_events(event_items(v)))
        elif kind == "feed":
            for item in v:
                for line in feed_lines(item):
                    if isinstance(line, int):
                        time.sleep(line * self.time_scale / 1000.0)
                    else:
                        self.fifos.control(line)
        elif kind == "frames":
            target = self.presents() + v
            self.fifos.control("grant %d" % v)
            self.wait_for(lambda: self.presents() >= target, self.within(step), "%s %d frames" % (where, v))
        elif kind == "barrier":
            self.fifos.control("barrier %s" % ("on" if v else "off"))
        elif kind == "capture":
            self.captures.append(HEADLESS_DIR + "/" + v)
            self.fifos.control("capture %s" % self.captures[-1])
        elif kind == "wait_ms":
            time.sleep(v * self.time_scale / 1000.0)
        elif kind == "set_prop":
            self.layout.write_props(v)
        elif kind == "write_file":
            p = self.layout.resolve(v["path"])
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "w", encoding="utf-8", newline="") as f:
                f.write(v["text"])
        elif kind == "child_exit":
            self.child_exit(v, step)
        elif kind == "quit":
            self.quit_sent = True
            self.fifos.control("quit")
            self.wait_for(lambda: not self.running(), self.within(step), "%s nano-headless to exit" % where)
            self.end_expected = True
            self.check_exits()

    def shader_settings(self) -> Dict[str, str]:
        """The settings libthimsy-shade's runner reads from the jail's store (thimsy-shade-settings)."""
        tool = os.environ.get(SHADE_SETTINGS_ENV, "")
        if not tool:
            raise ScenarioFailure("%s is not set: build libthimsy-shade's thimsy-shade-settings "
                                  "(make -C linux/src/libthimsy-shade tools) and name it there" % SHADE_SETTINGS_ENV)
        try:
            r = subprocess.run([tool, "--persist", self.layout.path(PERSIST_FILE), "--run-dir",
                                self.layout.path(RUN_DIR)], capture_output=True, text=True, timeout=30)
        except subprocess.TimeoutExpired:
            raise ScenarioFailure("thimsy-shade-settings did not end in 30 s")
        if r.returncode != 0:
            raise ScenarioFailure("thimsy-shade-settings failed (%d): %s" % (r.returncode, r.stderr.strip()))
        return parse_shade_settings(r.stdout)

    def _in_order(self, wants: List[Dict[str, Any]]) -> Optional[Tuple[int, int]]:
        """The indexes in events.all of the first and the last of `wants` when each matched an event
        of the current process after the one before it (from order_from on), else None."""
        i = max(self.order_from, self.start_index)
        found: List[int] = []
        for want in wants:
            while i < len(self.events.all) and not event_matches(self.events.all[i], want):
                i += 1
            if i >= len(self.events.all):
                return None
            found.append(i)
            i += 1
        return found[0], found[-1]

    def _expect(self, v: Dict[str, Any]) -> bool:
        if "present_count_at_least" in v and self.presents() < v["present_count_at_least"]:
            return False
        if "prop" in v and not match_value(self.prop_now(v["prop"]["key"]), v["prop"]):
            return False
        evs = self.events.since_start()
        if "event" in v:
            start = 0
            if "after" in v:   # later than the last event matching "after"
                last = [i for i, e in enumerate(evs) if event_matches(e, v["after"])]
                if not last:
                    return False
                start = last[-1] + 1
            if not any(event_matches(e, v["event"]) for e in evs[start:]):
                return False
        if "none" in v and any(event_matches(e, v["none"]) for e in evs):
            return False
        if "exited" in v and (not self.running()) != bool(v["exited"]):
            return False
        return True

    def _file_holds(self, v: Dict[str, Any]) -> bool:
        p = self.layout.resolve(v["path"])
        if v.get("exists") is False:
            return not os.path.lexists(p)   # a folder of that name is there too
        if not os.path.isfile(p):
            return False
        with open(p, "r", encoding="utf-8", errors="replace") as f:
            text = f.read()
        if "equals" in v:
            return text == v["equals"]
        if "contains" in v:
            return v["contains"] in text
        if "lacks" in v:   # the file is there without this text (now: wait for what comes before it first)
            return v["lacks"] not in text
        return True

    def handshake(self) -> Dict[str, str]:
        """The launch handshake's keys as Nano last wrote them (the store keeps them across a
        restart), for failure messages."""
        keys: Dict[str, str] = {}
        for e in self.events.all:
            if e.get("ev") == "prop" and str(e.get("key", "")).startswith(LAUNCH_PREFIX):
                keys[e["key"][len(LAUNCH_PREFIX):]] = e.get("value", "")
        return keys

    def launches(self) -> List[Tuple[int, Dict[str, Any]]]:
        """The launches since launch_from, with their index in events.all: the host platform's fake
        launcher (platform/host/FakeLauncher.h) records each one with a {"ev":"launch"} event when a
        commit writes the handshake's trigger (do_launch=1 or service.bootanim.nano_retroarch=1), as
        the Linux launcher starts a game then (G7-launch-b). The handshake's keys alone, or Nano
        exiting after writing them, are no launch; a crash never is (test-quality-3); an earlier
        process's launch, or one an earlier expect_launch matched, does not count again."""
        return [(i, e) for i, e in enumerate(self.events.all)
                if i >= self.launch_from and e.get("ev") == "launch"]

    @staticmethod
    def launch_matches(e: Dict[str, Any], v: Dict[str, Any]) -> bool:
        if e.get("kind") != v.get("kind", "Core"):
            return False
        if "core" in v and v["core"] not in os.path.basename(str(e.get("core", ""))):
            return False
        if "rom_endswith" in v and not str(e.get("rom", "")).endswith(v["rom_endswith"]):
            return False
        if "package" in v and e.get("package", "") != v["package"]:
            return False
        return True

    def _launched(self, v: Dict[str, Any]) -> bool:
        for i, e in self.launches():
            if self.launch_matches(e, v):
                self.launch_matched = i
                return True
        return False

    def press(self, code: int, hold_ms: int, device: Optional[str]) -> None:
        node = device or self.layout.devices[0]
        self.fifos.write(node, input_events(code, 1))
        time.sleep(hold_ms * self.time_scale / 1000.0)   # as a feed press's and wait_ms
        self.fifos.write(node, input_events(code, 0))

    def child_exit(self, v: Dict[str, Any], step: Dict[str, Any]) -> None:
        """The launched game ends. Nano's launch sites still exit after a launch (G7-launch-b moved
        the launch behind the fake launcher, not the exit), and the session restarts Nano, as init
        does on Android: so wait for Nano to end, wait after_ms, and start it again in the same
        jail. (Once Nano stays up through a launch, the fake launcher's pollChild reports the exit
        instead, and this step writes a control line.)"""
        self.quit_sent = True    # it ends by itself: one still there is stuck
        self.wait_for(lambda: not self.running(), self.within(step), "%s Nano to exit after the launch"
                      % step["_where"])
        self.quit_sent = False
        self.check_exits()   # the hand-off is a clean exit, never a crash
        self.events.poll()
        if not self.launched_out():
            raise ScenarioFailure("%s: Nano ended without a launch" % step["_where"])
        time.sleep(v.get("after_ms", 500) * self.time_scale / 1000.0)
        self.layout.write_props(CHILD_END_PROPS)
        self.start()

    def check_shell(self) -> None:
        self.events.poll()
        if self.boot.get("shell", {}).get("unexpected", "fail") == "allow":
            return
        bad = sorted({str(e.get("cmd")) for e in self.events.all if e.get("ev") == "shell" and e.get("rule") == -1})
        if bad:
            raise ScenarioFailure("shell commands no rule answers (add a boot.shell rule, or "
                                  "\"unexpected\": \"allow\"):\n  " + "\n  ".join(bad[:40]))

    def context(self) -> str:
        if self.quit_sent and self.running():
            self.abort_stuck()
        self.events.poll()
        # Without the frames and the stubs' notices, which push everything else out of the tail.
        tail = [e for e in self.events.all if e.get("ev") != "present"][-40:]
        log = [ln for ln in self.output() if not any(m in ln for m in LOG_NOISE)]
        return "last events (%d frames presented):\n  %s\nnano-headless output (tail):\n%s" % (
            self.presents(), "\n  ".join(json.dumps(e) for e in tail), "\n".join(log[-90:]))
