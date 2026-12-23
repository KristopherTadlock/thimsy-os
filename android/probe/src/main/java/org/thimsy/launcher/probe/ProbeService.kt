// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import android.accessibilityservice.AccessibilityService
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.accessibility.AccessibilityEvent

/**
 * The Accessibility service of checks C3 and C5. Outside a check it passes every key on and keeps only
 * which of the known emulators was last in front. All of it runs on the main thread.
 */
class ProbeService : AccessibilityService() {
    private val main = Handler(Looper.getMainLooper())
    private var log: ButtonLog? = null
    private var logDone: ((ButtonLog) -> Unit)? = null
    private val taken = mutableSetOf<Int>()   // keys whose press this service took: their release too
    private var overlay: OverlayWindow? = null
    private var pendingOverlay: Runnable? = null
    private var front: String? = null

    override fun onServiceConnected() {
        instance = this
    }

    override fun onDestroy() {
        if (instance === this) instance = null
        main.removeCallbacksAndMessages(null)
        overlay?.close()
        super.onDestroy()
    }

    override fun onInterrupt() = Unit

    override fun onAccessibilityEvent(event: AccessibilityEvent?) {
        val name = event?.packageName?.toString() ?: return
        if (name != packageName) front = name
    }

    /** For the report: a known emulator by name, any other app only as such. */
    private fun frontName(): String {
        if (front in RetroArch.packages) return "RetroArch"
        return emulatorLaunches.firstOrNull { it.packageName == front }?.name ?: "another app"
    }

    // --- C3: which buttons the service sees -------------------------------------------------------

    fun startLog(done: (ButtonLog) -> Unit) {
        if (log != null) return
        log = ButtonLog()
        logDone = done
        sticks(true)
        main.postDelayed(::endLog, LOG_MS)
    }

    private fun endLog() {
        val finished = log ?: return
        log = null
        sticks(false)
        logDone?.invoke(finished)
        logDone = null
    }

    /** Android 14 and newer can give the service the sticks and analog triggers. They leave the app meanwhile. */
    private fun sticks(on: Boolean) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.UPSIDE_DOWN_CAKE) return
        serviceInfo = serviceInfo?.apply { motionEventSources = if (on) InputDevice.SOURCE_JOYSTICK else 0 }
    }

    override fun onKeyEvent(event: KeyEvent): Boolean {
        val code = event.keyCode
        // A release goes where its press went, whether or not the check runs by then.
        if (event.action != KeyEvent.ACTION_DOWN) return taken.remove(code)
        val to = log ?: return code in taken
        if (isTextKey(event) || isSystemKey(code)) return false
        if (event.repeatCount > 0 && code !in taken) return false
        to.key(code, KeyEvent.keyCodeToString(code).removePrefix("KEYCODE_"), event.scanCode)
        taken += code
        return true
    }

    override fun onMotionEvent(event: MotionEvent) {
        log?.let { recordAxes(it, "read by the service", event) }
    }

    // --- C5: a window over a game ------------------------------------------------------------------

    fun openOverlayIn(delayMs: Long) {
        pendingOverlay?.let(main::removeCallbacks)
        val open = Runnable {
            pendingOverlay = null
            overlay?.close()
            val over = frontName()
            val window = OverlayWindow(this) { seen, how ->
                overlay = null
                val store = Store(this)
                store.note(Check.OVERLAY, "Window over $over: opened, closed by $how")
                store.note(Check.OVERLAY, "Input over $over: " + seen.notes().joinToString("; ").ifEmpty { "none" })
            }
            if (window.open()) overlay = window
            else Store(this).note(Check.OVERLAY, "Window over $over: Android refused to show it")
        }
        pendingOverlay = open
        main.postDelayed(open, delayMs)
    }

    companion object {
        const val LOG_MS = 10_000L

        /** The service while the user has it switched on. Main thread only. */
        var instance: ProbeService? = null
            private set

        /** A key that types something is never recorded or taken. */
        fun isTextKey(event: KeyEvent) = event.unicodeChar != 0 || event.keyCode == KeyEvent.KEYCODE_DEL

        /** Volume and power stay the user's, also during the check. */
        fun isSystemKey(code: Int) = code == KeyEvent.KEYCODE_POWER || code == KeyEvent.KEYCODE_VOLUME_UP ||
            code == KeyEvent.KEYCODE_VOLUME_DOWN || code == KeyEvent.KEYCODE_VOLUME_MUTE

        private val axes = listOf(
            MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_Z, MotionEvent.AXIS_RX, MotionEvent.AXIS_RY,
            MotionEvent.AXIS_RZ, MotionEvent.AXIS_HAT_X, MotionEvent.AXIS_HAT_Y, MotionEvent.AXIS_LTRIGGER,
            MotionEvent.AXIS_RTRIGGER, MotionEvent.AXIS_BRAKE, MotionEvent.AXIS_GAS,
        )

        fun recordAxes(log: ButtonLog, way: String, event: MotionEvent) {
            if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK)) return
            for (a in axes) log.axis(way, MotionEvent.axisToString(a).removePrefix("AXIS_"), event.getAxisValue(a))
        }
    }
}
