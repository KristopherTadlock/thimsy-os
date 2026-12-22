#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings. Players follow their device (padmerge56 design
# section 15.9, owner decision Q13; owner 2026-12-20: this patch may be
# made, Dolphin's may not).
#
# Checked against the pinned 1.20.55 source (2026-12-20): the game screen
# already registers an InputDeviceListener (onResume/onPause) and
# onInputDeviceAdded/Removed already re-run updateInputDevice(), which
# re-reads pref_player1_inputdevice/pref_player2_inputdevice (the stored
# descriptors Thimsy's provisioning writes for its Thimsy Player 1/2 slot
# devices) and re-attaches whichever are present. Player 2 joining mid-game
# therefore already works; what upstream does not do is keep other gamepads
# out and release held buttons:
#
# - PadManagerV16 routes keys/motion only to the pad whose selectedDeviceId
#   matches, so an extra gamepad already drives no player in game; but with
#   the menu (or a waiting dialog) up, dispatchKeyEvent/onGenericMotionEvent
#   hand its input to super, so slots 3+ could navigate menus. Now key and
#   motion input from a gamepad/joystick whose descriptor is neither stored
#   player descriptor is consumed before any of that, menu included.
# - onInputDeviceRemoved now first releases that device's held keys
#   (synthetic ACTION_UP through padManager.onKeyUp, while the old pad is
#   still selected) so no Saturn button sticks, then updateInputDevice().
#
# The stored descriptors must not lock the player out when no slot device
# exists to match them (PR #145 review, thread 5): with Controller Enable
# stored Off there are no Thimsy Player devices at all, and a slot whose
# phys was overwritten carries a different descriptor. Filtering alone
# would leave the raw pad unable to drive even the menu, and PadManager
# would still not route it to player 1 (selectedDeviceId -1 for an absent
# descriptor). So:
#
# - updateInputDevice() attaches player 1 to a fallback pad for the
#   session when the stored player-1 descriptor is not connected: the
#   device named "Thimsy Player 1" if there is one (the phys case), else
#   the first connected gamepad/joystick that is not player 2's stored
#   device. The preference is not written, so the stored slot device takes
#   player 1 back as soon as it appears (onInputDeviceAdded/Changed re-run
#   updateInputDevice()). An on-screen pad pick ("-1") and an unset
#   preference ("65535", upstream's first-run pick) get no fallback.
# - thimsyAllowInput() also lets every gamepad through when no connected
#   device carries a stored descriptor (upstream behaviour), and always
#   lets the fallback pad through.
#
# Keyboard-source input is never filtered by descriptor: a device with no
# gamepad/joystick source (Thimsy's virtual keyboard sending F2-F8, patch
# 0005; a real keyboard) keeps its existing path. If neither descriptor is
# stored ("65535" unset, "-1" on-screen pad), nothing is filtered: upstream
# behaviour. Stored descriptors are re-read at most once a second.
set -euo pipefail
exec python3 -I - "$1/yabause/src/android/app/src/main/java/org/uoyabause/android/Yabause.kt" <<'PY'
import sys
path = sys.argv[1]
data = open(path, "rb").read()


def lines(*ls):
    return b"".join(l.encode() + b"\r\n" for l in ls)


assert data.count(b"thimsyPlayerDescriptors") == 0, "Yabause.kt: already patched"

# 1. Filter at the top of dispatchKeyEvent, and track held keys of allowed devices.
anchor = lines(
    "    override fun dispatchKeyEvent(event: KeyEvent): Boolean {",
    "        val action = event.action",
    "        val keyCode = event.keyCode",
    "",
)
assert data.count(anchor) == 1, "Yabause.kt: not the expected dispatchKeyEvent"
hook = lines(
    "        // Thimsy (0012): an extra gamepad drives no player and no menu.",
    "        // A release of a held key always passes, even if the device has",
    "        // since become a non-player: filtering it would stick the button.",
    "        val thimsyHeld = thimsyHeldKeys[event.deviceId]?.containsKey(keyCode) == true",
    "        if (!thimsyHeld && !thimsyAllowInput(event.deviceId)) return true",
    "        if (action == KeyEvent.ACTION_DOWN) thimsyHeldKeys.getOrPut(event.deviceId) { mutableMapOf() }[keyCode] = event.source",
    "        if (action == KeyEvent.ACTION_UP) thimsyHeldKeys[event.deviceId]?.remove(keyCode)",
    "",
)
data = data.replace(anchor, anchor + hook)

# 2. The same filter for motion (the pinned source has onGenericMotionEvent,
#    no dispatchGenericMotionEvent override).
anchor = lines(
    "    override fun onGenericMotionEvent(event: MotionEvent): Boolean {",
)
assert data.count(anchor) == 1, "Yabause.kt: not the expected onGenericMotionEvent"
hook = lines(
    "        if (!thimsyAllowInput(event.deviceId)) return true  // Thimsy (0012)",
)
data = data.replace(anchor, anchor + hook)

# 3. Release held keys before the removal re-attaches the pads; a changed
#    device (its descriptor rewritten) re-attaches too.
anchor = lines(
    "    override fun onInputDeviceRemoved(i: Int) {",
    "        updateInputDevice()",
    "    }",
)
assert data.count(anchor) == 1, "Yabause.kt: not the expected onInputDeviceRemoved"
data = data.replace(anchor, lines(
    "    override fun onInputDeviceRemoved(i: Int) {",
    "        thimsyReleaseHeld(i)  // Thimsy (0012): no stuck Saturn button",
    "        thimsyDescriptorsAt = 0",
    "        updateInputDevice()",
    "    }",
))
anchor = lines(
    "    override fun onInputDeviceAdded(i: Int) {",
    "        updateInputDevice()",
    "    }",
)
assert data.count(anchor) == 1, "Yabause.kt: not the expected onInputDeviceAdded"
data = data.replace(anchor, lines(
    "    override fun onInputDeviceAdded(i: Int) {",
    "        thimsyDescriptorsAt = 0  // Thimsy (0012)",
    "        updateInputDevice()",
    "    }",
))
anchor = lines("    override fun onInputDeviceChanged(i: Int) {}")
assert data.count(anchor) == 1, "Yabause.kt: not the expected onInputDeviceChanged"
data = data.replace(anchor, lines(
    "    override fun onInputDeviceChanged(i: Int) {",
    "        thimsyDescriptorsAt = 0  // Thimsy (0012): a rewritten descriptor",
    "        updateInputDevice()",
    "    }",
))

# 4. Player 1's fallback pad in updateInputDevice(): attach it (and name it
#    in the menu) when the stored descriptor is not connected, without
#    writing the preference.
anchor = lines(
    "        if (padManager.getDeviceCount() > 0 && selInputdevice != \"-1\") {",
    "            pad.show(false)",
    "            Log.d(TAG, \"ScreenPad Disable\")",
    "            padManager.setPlayer1InputDevice(selInputdevice)",
    "            for (inputType in 0 until padManager.getDeviceCount()) {",
    "                if (padManager.getId(inputType) == selInputdevice) {",
)
assert data.count(anchor) == 1, "Yabause.kt: not the expected updateInputDevice"
data = data.replace(anchor, lines(
    "        // Thimsy (0012): the stored player-1 device is not connected",
    "        // (Controller Enable Off, a rewritten slot descriptor): attach a",
    "        // fallback pad for the session, preference untouched.",
    "        val thimsyEffectiveP1 = thimsyFallbackP1(selInputdevice) ?: selInputdevice",
    "        if (padManager.getDeviceCount() > 0 && selInputdevice != \"-1\") {",
    "            pad.show(false)",
    "            Log.d(TAG, \"ScreenPad Disable\")",
    "            padManager.setPlayer1InputDevice(thimsyEffectiveP1)",
    "            for (inputType in 0 until padManager.getDeviceCount()) {",
    "                if (padManager.getId(inputType) == thimsyEffectiveP1) {",
))

# 5. The helpers, before the menu's state (patch 0005's anchor).
anchor = lines("    private var menuShowing = false")
assert data.count(anchor) == 1, "Yabause.kt: no menuShowing field"
helpers = lines(
    "    // Thimsy (0012): players follow their device (padmerge56 section 15.9).",
    "    private var thimsyDescriptors: Set<String> = emptySet()",
    "    private var thimsyDescriptorsAt = 0L",
    "    private var thimsyAnyStoredPresent = false",
    "    private var thimsyFallbackDescriptor: String? = null",
    "    private val thimsyHeldKeys = mutableMapOf<Int, MutableMap<Int, Int>>()",
    "",
    "    // Mask equality, not any-bit: SOURCE_GAMEPAD (0x401) shares its class",
    "    // bit with SOURCE_KEYBOARD (0x101), so a keyboard would otherwise",
    "    // count as a gamepad and be filtered.",
    "    private fun thimsyIsGamepad(device: android.view.InputDevice): Boolean =",
    "        device.sources and android.view.InputDevice.SOURCE_GAMEPAD ==",
    "                android.view.InputDevice.SOURCE_GAMEPAD ||",
    "            device.sources and android.view.InputDevice.SOURCE_JOYSTICK ==",
    "                android.view.InputDevice.SOURCE_JOYSTICK",
    "",
    "    private fun thimsyConnectedGamepads(): List<android.view.InputDevice> =",
    "        android.view.InputDevice.getDeviceIds().toList()",
    "            .mapNotNull { android.view.InputDevice.getDevice(it) }",
    "            .filter { thimsyIsGamepad(it) }",
    "",
    "    private fun thimsyPlayerDescriptors(): Set<String> {",
    "        val now = android.os.SystemClock.uptimeMillis()",
    "        if (now - thimsyDescriptorsAt < 1000) return thimsyDescriptors",
    "        thimsyDescriptorsAt = now",
    "        val prefs = PreferenceManager.getDefaultSharedPreferences(this)",
    "        thimsyDescriptors = listOf(",
    "            prefs.getString(\"pref_player1_inputdevice\", \"65535\"),",
    "            prefs.getString(\"pref_player2_inputdevice\", \"65535\"),",
    "        ).filterNotNull().filter { it != \"65535\" && it != \"-1\" && it.isNotEmpty() }.toSet()",
    "        thimsyAnyStoredPresent = thimsyDescriptors.isNotEmpty() &&",
    "            android.view.InputDevice.getDeviceIds().any { id ->",
    "                android.view.InputDevice.getDevice(id)?.descriptor in thimsyDescriptors",
    "            }",
    "        return thimsyDescriptors",
    "    }",
    "",
    "    // Player 1's fallback pad descriptor when the stored one is not",
    "    // connected, else null (the stored device, an on-screen pick, or no",
    "    // pad to fall back to). Recorded for thimsyAllowInput; the stored",
    "    // preference is never written here.",
    "    private fun thimsyFallbackP1(selInputdevice: String?): String? {",
    "        thimsyFallbackDescriptor = null",
    "        if (selInputdevice.isNullOrEmpty() || selInputdevice == \"65535\" ||",
    "            selInputdevice == \"-1\") return null",
    "        val pads = thimsyConnectedGamepads()",
    "        if (pads.any { it.descriptor == selInputdevice }) return null",
    "        val prefs = PreferenceManager.getDefaultSharedPreferences(this)",
    "        val player2 = prefs.getString(\"pref_player2_inputdevice\", \"65535\")",
    "        val fallback = pads.firstOrNull { it.name == \"Thimsy Player 1\" }",
    "            ?: pads.firstOrNull { it.descriptor != player2 }",
    "        thimsyFallbackDescriptor = fallback?.descriptor",
    "        return thimsyFallbackDescriptor",
    "    }",
    "",
    "    // True when this device may send input: not a gamepad/joystick",
    "    // (keyboard, touch, Thimsy's virtual keyboard), no descriptors stored",
    "    // (upstream), one of the two stored player descriptors, player 1's",
    "    // fallback pad, or no stored device is connected at all (upstream:",
    "    // Controller Enable Off must not lock the raw pad out).",
    "    private fun thimsyAllowInput(deviceId: Int): Boolean {",
    "        val stored = thimsyPlayerDescriptors()",
    "        if (stored.isEmpty()) return true",
    "        val device = android.view.InputDevice.getDevice(deviceId) ?: return true",
    "        if (!thimsyIsGamepad(device)) return true",
    "        return device.descriptor in stored ||",
    "            device.descriptor == thimsyFallbackDescriptor ||",
    "            !thimsyAnyStoredPresent",
    "    }",
    "",
    "    private fun thimsyReleaseHeld(deviceId: Int) {",
    "        val held = thimsyHeldKeys.remove(deviceId) ?: return",
    "        if (!::padManager.isInitialized) return",
    "        val now = android.os.SystemClock.uptimeMillis()",
    "        for ((keyCode, source) in held) {",
    "            val up = KeyEvent(now, now, KeyEvent.ACTION_UP, keyCode, 0, 0, deviceId, 0,",
    "                KeyEvent.FLAG_FROM_SYSTEM, source)",
    "            padManager.onKeyUp(keyCode, up)",
    "        }",
    "    }",
    "",
)
data = data.replace(anchor, helpers + anchor)

open(path, "wb").write(data)
print("0012: Yabause.kt patched")
PY
