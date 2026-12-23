// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

data class DeviceFacts(val maker: String, val model: String, val android: String, val api: Int)

data class InstalledEmulator(val name: String, val packageName: String, val version: String)

/** The text Export Report writes, as docs/android-launcher/results/ keeps it. */
object Report {
    fun text(
        appVersion: String,
        device: DeviceFacts,
        installedBy: String,
        emulators: List<InstalledEmulator>,
        results: Map<Check, Result>,
    ): String = buildString {
        appendLine("# ${line(device.maker)} ${line(device.model)}")
        appendLine()
        appendLine("- Android ${line(device.android)} (API ${device.api})")
        appendLine("- Thimsy Device Checks ${line(appVersion)}, installed by: ${line(installedBy)}")
        appendLine()
        appendLine("## Emulators")
        appendLine()
        if (emulators.isEmpty()) appendLine("None of the known emulators is installed.")
        for (e in emulators) appendLine("- ${line(e.name)}: `${line(e.packageName)}` ${line(e.version)}")
        for (check in Check.entries) {
            val r = results[check] ?: Result()
            appendLine()
            appendLine("## ${check.id} ${check.title}: ${r.outcome.label}")
            if (r.notes.isNotEmpty()) appendLine()
            for (n in r.notes) appendLine("- ${line(n)}")
        }
    }

    /** One line, whatever the device or an app put in its name. */
    private fun line(s: String) = s.replace(Regex("[\\p{Cntrl}`]+"), " ").trim()
}
