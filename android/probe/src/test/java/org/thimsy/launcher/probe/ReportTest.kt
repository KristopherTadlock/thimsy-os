// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import org.junit.Assert.assertEquals
import org.junit.Test

class ReportTest {
    private val device = DeviceFacts("Maker", "Model 1", "14", 34)

    @Test fun wholeText() = assertEquals(
        """
        # Maker Model 1

        - Android 14 (API 34)
        - Thimsy Device Checks 0.1, installed by: com.android.chrome

        ## Emulators

        - PPSSPP: `org.ppsspp.ppsspp` 1.18

        ## C1 RetroArch commands: Pass

        - VERSION: 1.22.2

        ## C2 Permissions: Not run

        ## C3 Controller buttons: Not run

        ## C4 Starting games: Not run

        ## C5 Window over a game: Not run

        ## C6 Dolphin's folder: Not run

        """.trimIndent(),
        Report.text(
            "0.1", device, "com.android.chrome", listOf(InstalledEmulator("PPSSPP", "org.ppsspp.ppsspp", "1.18")),
            mapOf(Check.RETROARCH to Result(Outcome.PASS, listOf("VERSION: 1.22.2"))),
        ),
    )

    @Test fun aNameCannotBreakTheText() {
        val text = Report.text("0.1", device.copy(model = "X\n# Y"), "`a`", emptyList(), emptyMap())
        assertEquals("# Maker X # Y", text.lines().first())
        assertEquals("- Thimsy Device Checks 0.1, installed by: a", text.lines()[3])
    }
}
