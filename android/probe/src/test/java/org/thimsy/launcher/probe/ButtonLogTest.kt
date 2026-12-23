// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ButtonLogTest {
    @Test fun aButtonIsListedOnce() {
        val log = ButtonLog()
        repeat(3) { log.key(96, "BUTTON_A", 304) }
        assertEquals(listOf("Button BUTTON_A (code 96, scan code 304)"), log.notes())
    }

    @Test fun aStickAtRestIsNotListed() {
        val log = ButtonLog()
        log.axis("read by the service", "X", 0.1f)
        assertTrue(log.isEmpty)
    }

    @Test fun anAxisKeepsItsLargestValueInEitherDirection() {
        val log = ButtonLog()
        for (v in listOf(0.6f, -1f, 0.7f)) log.axis("read by the service", "LTRIGGER", v)
        assertEquals(listOf("Axis LTRIGGER, read by the service, up to 1.0"), log.notes())
    }
}
