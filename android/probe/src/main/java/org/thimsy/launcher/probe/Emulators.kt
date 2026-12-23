// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

/** How a game file is named to an emulator. */
enum class FileForm(val label: String) {
    SHARED("Shared File"),    // the picked file, with permission to read it given to the emulator
    FOLDER("Folder Address"), // the address Thimsy OS sends; the emulator needs the folder granted in itself
    PATH("Path"),             // for an emulator with file access of its own
}

/** One emulator's start as Thimsy OS does it. [extra] names the extra that takes the game; null: the data. */
data class EmulatorLaunch(
    val name: String,
    val packageName: String,
    val activity: String,
    val action: String? = null,
    val extra: String? = null,
    val mime: String? = null,
    val clearTask: Boolean = false,
    val usual: FileForm = FileForm.FOLDER,
)

private const val VIEW = "android.intent.action.VIEW"
private const val MAIN = "android.intent.action.MAIN"

/**
 * From mods/nano-systems.txt and nano/ps3xmb/daijishou. ScummVM and Vita3K are not here: they start a
 * game by an id from their own list, not a file.
 */
val emulatorLaunches = listOf(
    EmulatorLaunch("Dolphin", "org.dolphinemu.dolphinemu", "org.dolphinemu.dolphinemu.ui.main.MainActivity",
        action = MAIN, extra = "AutoStartFile"),
    EmulatorLaunch("Azahar", "org.azahar_emu.azahar", "org.citra.citra_emu.activities.EmulationActivity",
        action = VIEW, clearTask = true),
    EmulatorLaunch("PPSSPP", "org.ppsspp.ppsspp", "org.ppsspp.ppsspp.PpssppActivity",
        action = VIEW, mime = "application/octet-stream", clearTask = true),
    EmulatorLaunch("Flycast", "com.flycast.emulator", "com.flycast.emulator.MainActivity", action = VIEW),
    EmulatorLaunch("ARMSX2", "com.armsx2", "com.armsx2.MainActivity", action = VIEW, clearTask = true),
    EmulatorLaunch("WatermelonDS", "me.magnum.melondualds", "me.magnum.melonds.ui.emulator.EmulatorActivity",
        action = "me.magnum.melonds.dev.LAUNCH_ROM", extra = "uri"),
    EmulatorLaunch("M64Plus FZ", "org.mupen64plusae.v3.fzurita", "paulscode.android.mupen64plusae.SplashActivity",
        action = VIEW),
    EmulatorLaunch("hakuX", "com.rfandango.haku_x", "com.rfandango.haku_x.LauncherActivity"),
    EmulatorLaunch("SeedlessDS", "com.seedlessds.app", "com.seedlessds.app.LaunchGame",
        extra = "rom_path", clearTask = true, usual = FileForm.PATH),
    EmulatorLaunch("Joey64", "com.joeysretro.joey64", "com.joeysretro.joey64.MainActivity", action = VIEW),
    EmulatorLaunch("YabaSanshiro 2", "org.devmiyax.yabasanshioro2", "org.uoyabause.android.Yabause",
        action = VIEW, extra = "org.uoyabause.android.FileNameEx", clearTask = true, usual = FileForm.PATH),
)

/** What the user saw after a start in check C4. */
enum class LaunchSeen(val label: String) {
    STARTED("The game started"),
    NO_GAME("The emulator opened without the game"),
    NOTHING("Nothing opened, or it closed"),
}
