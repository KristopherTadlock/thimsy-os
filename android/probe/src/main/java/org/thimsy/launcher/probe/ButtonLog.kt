// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

/** What check C3 saw. Fed on the main thread; pure, so it is tested without a device. */
class ButtonLog {
    private val keys = sortedMapOf<Int, Pair<String, Int>>()
    private val axes = sortedMapOf<String, Float>()

    fun key(code: Int, name: String, scanCode: Int) {
        keys[code] = name to scanCode
    }

    /** [way] is how the value came: by the service, or by the test's own window. */
    fun axis(way: String, name: String, value: Float) {
        val id = "$name, $way"
        val size = kotlin.math.abs(value)
        if (size >= USED && size > (axes[id] ?: 0f)) axes[id] = size
    }

    val isEmpty get() = keys.isEmpty() && axes.isEmpty()

    fun notes(): List<String> =
        keys.map { (code, k) -> "Button ${k.first} (code $code, scan code ${k.second})" } +
            axes.map { (id, v) -> "Axis $id, up to %.1f".format(java.util.Locale.ROOT, v) }

    private companion object {
        const val USED = 0.5f
    }
}
