#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings. Players follow their device (padmerge56 design
# section 15.9, owner decision Q13): Thimsy writes player 1's and player 2's
# input devices as the descriptors of its "Thimsy Player 1" and
# "Thimsy Player 2" slot devices (pref_player1_inputdevice and
# pref_player2_inputdevice). Before this patch player 2 attached only if
# present when updateInputDevice ran at game start, and any other gamepad
# could drive a player. Now:
#
# - an InputDeviceListener watches for a device with player 1's or player
#   2's stored descriptor: added mid-game, it attaches to that player at
#   once (updateInputDevice again); removed, that player's held buttons are
#   released (synthetic ACTION_UP for every key seen down from it, through
#   the normal dispatch path) and updateInputDevice runs again;
# - key and generic-motion input from any other gamepad or joystick device
#   (SOURCE_GAMEPAD or SOURCE_JOYSTICK) goes to no player, the menu
#   included: it is consumed in dispatchKeyEvent / dispatchGenericMotionEvent
#   before the pads see it;
# - keyboard-source input is not filtered by descriptor: it keeps its
#   existing path unchanged, so Thimsy's injected F2-F8 hotkeys from
#   VIRTUAL_KEYBOARD (patch 0005) keep working exactly as today. The same
#   goes for touch and any device that is not a gamepad or joystick, and
#   for a device Android no longer reports (the synthetic releases above).
# - if neither descriptor is stored (an install Thimsy has not
#   provisioned), nothing is filtered: the app behaves as upstream.
#
# Hotkeys and menu are otherwise untouched (design req 10): the menu is on
# Back, which slots 2 and up never send. Cost: callbacks on hotplug only,
# plus a cached descriptor lookup per key or motion event (the stored
# descriptors are re-read at most once a second, and on every hotplug).
#
# DEFERRED / UNVERIFIED (not in patches/series, not in shipped build 7; padmerge56 phase 9): written without the YabaSanshiro source tree at hand; the
# design's citations (Yabause.kt:2613-2668 for the preference keys and
# updateInputDevice, PadManagerV16.kt:540 for two players) were themselves
# not re-verified against build 7. In particular: updateInputDevice is
# assumed to take no arguments and to attach whichever of the stored
# devices are present when called again (this script fails loudly if no
# such function exists, but cannot check its signature or semantics); the
# synthetic ACTION_UP releases assume the pad path keys held buttons by
# device id and key code and accepts them for a device that is gone (if
# PadManager instead looks the descriptor up and drops them, the release
# must move to a PadManager call); dispatchGenericMotionEvent and
# onDestroy are handled whether or not Yabause.kt already defines them,
# but an existing dispatchGenericMotionEvent is assumed to name its
# parameter and open its body on the declaration line. The anchors that
# are known are the ones patches 0005 and 0007 already rely on
# (dispatchKeyEvent's menuShowing block, the menuShowing field, and the
# TestCase line in onCreate). See the README beside this patch.
set -euo pipefail
exec python3 -I - "$1/yabause/src/android/app/src/main/java/org/uoyabause/android/Yabause.kt" <<'PY'
import re
import sys

path = sys.argv[1]
data = open(path, "rb").read()
assert data.count(b"thimsyPlayerDescriptors") == 0, "Yabause.kt: already patched"
# The attach entry point the design names (Yabause.kt:2658-2668). Its
# signature is UNVERIFIED (see the header): fail here, at patch time, rather
# than leave a compile error for the build to find, if it is not there.
assert b"fun updateInputDevice" in data, "Yabause.kt: no updateInputDevice to re-run on hotplug"


def lines(*ls):
    return b"".join(l.encode() + b"\r\n" for l in ls)


# 1. Register the listener in onCreate, at the anchor 0007 uses, before the
# game is set up: a player device joining from then on attaches at once.
anchor = lines('        testCase = intent.getStringExtra("TestCase")')
assert data.count(anchor) == 1, "Yabause.kt: not the expected onCreate"
data = data.replace(anchor, lines(
    "        // Thimsy (0012): watch for the player 1 and 2 devices joining or leaving.",
    "        thimsyRegisterPlayerListener()",
) + anchor)

# 2. Filter keys before the menu and the pads: an extra gamepad drives
# nobody, menu included. Keyboard-source input (Thimsy's VIRTUAL_KEYBOARD
# hotkeys, 0005) is never filtered and falls through unchanged.
anchor = lines(
    "        if (menuShowing) {",
    "            return super.dispatchKeyEvent(event)",
    "        }",
    "",
)
assert data.count(anchor) == 1, "Yabause.kt: not the expected dispatchKeyEvent"
data = data.replace(anchor, lines(
    "        // Thimsy (0012): a gamepad or joystick that is neither player 1 nor player 2",
    "        // drives nobody. Keyboard-source input is not filtered by descriptor, so",
    "        // the injected F2-F8 hotkeys above keep their existing path.",
    "        if (!thimsyAllowInput(event.deviceId)) {",
    "            return true",
    "        }",
    "        thimsyTrackKey(event)",
    "",
) + anchor)

# 3. The same filter for generic motion (sticks, triggers, hats). If the
# game screen already overrides dispatchGenericMotionEvent, hook its first
# line; otherwise add the override with the helpers below.
motion_override = []
motion = re.compile(rb"fun dispatchGenericMotionEvent\(\s*(\w+)\s*:[^{]*\{\r\n")
found = motion.findall(data)
if found:
    assert len(found) == 1, "Yabause.kt: more than one dispatchGenericMotionEvent"
    name = found[0].decode()
    data = motion.sub(
        lambda m: m.group(0) + lines(
            f"        if (!thimsyAllowInput({name}.deviceId)) return true  // Thimsy (0012)",
        ),
        data,
        count=1,
    )
else:
    motion_override = [
        "    // Thimsy (0012): sticks and triggers of an extra gamepad go to no player.",
        "    override fun dispatchGenericMotionEvent(event: android.view.MotionEvent): Boolean {",
        "        if (!thimsyAllowInput(event.deviceId)) return true",
        "        return super.dispatchGenericMotionEvent(event)",
        "    }",
        "",
    ]

# 4. Unregister with the activity. If onDestroy already exists, hook it;
# otherwise add the override with the helpers below.
destroy_override = []
if b"fun onDestroy" in data:
    destroy = re.compile(rb"([ \t]*)super\.onDestroy\(\)\r\n")
    assert len(destroy.findall(data)) == 1, "Yabause.kt: onDestroy without one super call"
    data = destroy.sub(
        lambda m: m.group(1) + b"thimsyUnregisterPlayerListener()  // Thimsy (0012)\r\n" + m.group(0),
        data,
        count=1,
    )
else:
    destroy_override = [
        "    override fun onDestroy() {",
        "        thimsyUnregisterPlayerListener()  // Thimsy (0012)",
        "        super.onDestroy()",
        "    }",
        "",
    ]

# 5. The helpers, before the menu's state (next to Thimsy's hotkeys, 0005).
anchor = lines("    private var menuShowing = false")
assert data.count(anchor) == 1, "Yabause.kt: no menuShowing field"
helpers = lines(
    "    // Thimsy (0012): players follow their device (padmerge56 design section 15.9).",
    "    // The stored descriptors of player 1's and player 2's devices, cached: key and",
    "    // motion events are frequent, the preferences change rarely. Re-read at most",
    "    // once a second, and at once on every hotplug.",
    "    private var thimsyPlayerDescriptorCache: Set<String> = emptySet()",
    "    private var thimsyPlayerDescriptorCacheAt = -10000L",
    "    // Device ids known to be a player's, so a removal (when Android no longer",
    "    // reports the device or its descriptor) still names its player.",
    "    private val thimsyKnownPlayerDevices = mutableMapOf<Int, String>()",
    "    // Keys seen down per device, to release a player's held buttons when its",
    "    // device is removed.",
    "    private val thimsyHeldKeys = mutableMapOf<Int, MutableSet<Int>>()",
    "    private var thimsyPlayerListener:",
    "        android.hardware.input.InputManager.InputDeviceListener? = null",
    "",
    "    private fun thimsyPlayerDescriptors(): Set<String> {",
    "        val now = android.os.SystemClock.uptimeMillis()",
    "        if (now - thimsyPlayerDescriptorCacheAt < 1000L) return thimsyPlayerDescriptorCache",
    "        thimsyPlayerDescriptorCacheAt = now",
    "        val prefs =",
    "            getSharedPreferences(",
    '                "org.devmiyax.yabasanshioro2_preferences",',
    "                android.content.Context.MODE_PRIVATE,",
    "            )",
    "        thimsyPlayerDescriptorCache =",
    '            listOf("pref_player1_inputdevice", "pref_player2_inputdevice")',
    "                .mapNotNull { key ->",
    "                    try {",
    "                        prefs.getString(key, null)",
    "                    } catch (e: ClassCastException) {",
    "                        null",
    "                    }",
    "                }",
    "                .filter { it.isNotEmpty() }",
    "                .toSet()",
    "        return thimsyPlayerDescriptorCache",
    "    }",
    "",
    "    private fun thimsyRefreshPlayerDescriptors() {",
    "        thimsyPlayerDescriptorCacheAt = -10000L",
    "        thimsyPlayerDescriptors()",
    "    }",
    "",
    "    // Whether input from this device may reach the pads. Only a gamepad or",
    "    // joystick device that is neither player's is turned away; keyboard-source",
    "    // input (the injected hotkeys), touch, and a device Android no longer",
    "    // reports keep their existing path, as does everything when no player",
    "    // descriptor is stored.",
    "    private fun thimsyAllowInput(deviceId: Int): Boolean {",
    "        if (deviceId == android.view.KeyCharacterMap.VIRTUAL_KEYBOARD) return true",
    "        val device = android.view.InputDevice.getDevice(deviceId) ?: return true",
    "        val gamepadSources =",
    "            android.view.InputDevice.SOURCE_GAMEPAD or",
    "                android.view.InputDevice.SOURCE_JOYSTICK",
    "        if (device.sources and gamepadSources == 0) return true",
    "        val players = thimsyPlayerDescriptors()",
    "        if (players.isEmpty()) return true",
    "        if (device.descriptor !in players) return false",
    "        thimsyKnownPlayerDevices[deviceId] = device.descriptor",
    "        return true",
    "    }",
    "",
    "    private fun thimsyTrackKey(event: KeyEvent) {",
    "        when (event.action) {",
    "            KeyEvent.ACTION_DOWN ->",
    "                thimsyHeldKeys.getOrPut(event.deviceId) { mutableSetOf() }.add(event.keyCode)",
    "            KeyEvent.ACTION_UP -> thimsyHeldKeys[event.deviceId]?.remove(event.keyCode)",
    "        }",
    "    }",
    "",
    "    // A removed player's held buttons come up through the normal dispatch path,",
    "    // so the pad state the game reads is the one a real release would leave.",
    "    private fun thimsyReleaseHeldKeys(deviceId: Int) {",
    "        val held = thimsyHeldKeys.remove(deviceId) ?: return",
    "        val now = android.os.SystemClock.uptimeMillis()",
    "        for (keyCode in held) {",
    "            dispatchKeyEvent(",
    "                KeyEvent(",
    "                    now,",
    "                    now,",
    "                    KeyEvent.ACTION_UP,",
    "                    keyCode,",
    "                    0,",
    "                    0,",
    "                    deviceId,",
    "                    0,",
    "                    0,",
    "                    android.view.InputDevice.SOURCE_GAMEPAD,",
    "                )",
    "            )",
    "        }",
    "    }",
    "",
    "    private fun thimsyRegisterPlayerListener() {",
    "        if (thimsyPlayerListener != null) return",
    "        thimsyRefreshPlayerDescriptors()",
    "        for (deviceId in android.view.InputDevice.getDeviceIds()) {",
    "            val device = android.view.InputDevice.getDevice(deviceId) ?: continue",
    "            if (device.descriptor in thimsyPlayerDescriptorCache) {",
    "                thimsyKnownPlayerDevices[deviceId] = device.descriptor",
    "            }",
    "        }",
    "        val listener =",
    "            object : android.hardware.input.InputManager.InputDeviceListener {",
    "                override fun onInputDeviceAdded(deviceId: Int) {",
    "                    thimsyRefreshPlayerDescriptors()",
    "                    val device = android.view.InputDevice.getDevice(deviceId) ?: return",
    "                    if (device.descriptor in thimsyPlayerDescriptorCache) {",
    "                        thimsyKnownPlayerDevices[deviceId] = device.descriptor",
    "                        // Player 2 joining mid-game attaches now; before 0012 it",
    "                        // attached only if present when the game started.",
    "                        updateInputDevice()",
    "                    }",
    "                }",
    "",
    "                override fun onInputDeviceRemoved(deviceId: Int) {",
    "                    if (thimsyKnownPlayerDevices.remove(deviceId) == null) return",
    "                    thimsyReleaseHeldKeys(deviceId)",
    "                    thimsyRefreshPlayerDescriptors()",
    "                    updateInputDevice()",
    "                }",
    "",
    "                override fun onInputDeviceChanged(deviceId: Int) {",
    "                    thimsyRefreshPlayerDescriptors()",
    "                    val device = android.view.InputDevice.getDevice(deviceId)",
    "                    val isPlayer =",
    "                        device != null && device.descriptor in thimsyPlayerDescriptorCache",
    "                    if (isPlayer) {",
    "                        thimsyKnownPlayerDevices[deviceId] = device!!.descriptor",
    "                        updateInputDevice()",
    "                    } else if (thimsyKnownPlayerDevices.remove(deviceId) != null) {",
    "                        thimsyReleaseHeldKeys(deviceId)",
    "                        updateInputDevice()",
    "                    }",
    "                }",
    "            }",
    "        thimsyPlayerListener = listener",
    "        val inputManager =",
    "            getSystemService(android.content.Context.INPUT_SERVICE)",
    "                as? android.hardware.input.InputManager",
    "        inputManager?.registerInputDeviceListener(",
    "            listener,",
    "            android.os.Handler(android.os.Looper.getMainLooper()),",
    "        )",
    "    }",
    "",
    "    private fun thimsyUnregisterPlayerListener() {",
    "        val listener = thimsyPlayerListener ?: return",
    "        thimsyPlayerListener = null",
    "        val inputManager =",
    "            getSystemService(android.content.Context.INPUT_SERVICE)",
    "                as? android.hardware.input.InputManager",
    "        inputManager?.unregisterInputDeviceListener(listener)",
    "    }",
    "",
    *motion_override,
    *destroy_override,
)
data = data.replace(anchor, helpers + anchor)
open(path, "wb").write(data)
PY
