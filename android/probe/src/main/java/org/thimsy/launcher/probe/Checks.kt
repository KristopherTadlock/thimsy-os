// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

/** The checks of the main design's section 16, first group. */
enum class Check(val id: String, val title: String, val about: String) {
    RETROARCH(
        "C1", "RetroArch commands",
        "Starts a game in RetroArch and sends it test commands. First turn on Network Commands in " +
            "RetroArch: Settings > Network > Network Commands. While it is on, other devices on the same " +
            "network can control RetroArch too, so turn it off again after the check.",
    ),
    PERMISSIONS(
        "C2", "Permissions",
        "Open each settings page and try to turn the switch on for Thimsy Device Checks. Note whether " +
            "Android blocked it first and asked for Allow restricted settings in App info.",
    ),
    BUTTONS(
        "C3", "Controller buttons",
        "Needs the Accessibility switch from C2. Start, then press every button within ten seconds: the " +
            "function button, L2 and R2 too, and both sticks. Buttons do nothing else during that time.",
    ),
    LAUNCHING(
        "C4", "Starting games",
        "Pick a game, then start it in its emulator. Come back here and say what happened.",
    ),
    OVERLAY(
        "C5", "Window over a game",
        "Needs the Accessibility switch from C2. Press Open in 15 Seconds, then start any game yourself. " +
            "A test window opens over it. Press buttons, then close it with B or Back, and play on.",
    ),
    DOLPHIN(
        "C6", "Dolphin's folder",
        "Pick Dolphin's own folder in the page that opens (Dolphin Emulator in the side menu). The check " +
            "writes one small new file there, reads it back and deletes it. It changes no Dolphin setting. " +
            "Run it again after a restart and after a Dolphin update.",
    );

    companion object {
        fun byId(id: String?): Check? = entries.firstOrNull { it.id == id }
    }
}

enum class Outcome(val label: String) {
    NOT_RUN("Not run"),
    PASS("Pass"),
    FAIL("Fail"),
    SKIPPED("Skipped");

    companion object {
        fun byName(name: String?): Outcome = entries.firstOrNull { it.name == name } ?: NOT_RUN
    }
}

/** One check's outcome and what the app itself noted. Notes never hold a game's or a person's name. */
data class Result(val outcome: Outcome = Outcome.NOT_RUN, val notes: List<String> = emptyList())
