// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Test

class ManifestTest {
    private val manifest = File("src/main/AndroidManifest.xml").readText()

    /** An emulator missing from <queries> would look "not installed" on every device. */
    @Test fun everyEmulatorCanBeSeen() {
        val seen = Regex("<package android:name=\"([^\"]+)\"").findAll(manifest).map { it.groupValues[1] }.toSet()
        assertEquals((RetroArch.packages + emulatorLaunches.map { it.packageName }).toSet(), seen)
    }

    @Test fun theServiceCannotReadTheScreen() {
        val service = File("src/main/res/xml/probe_service.xml").readText()
        assertEquals(true, service.contains("android:canRetrieveWindowContent=\"false\""))
        assertFalse(manifest.contains("MANAGE_EXTERNAL_STORAGE"))
    }
}
