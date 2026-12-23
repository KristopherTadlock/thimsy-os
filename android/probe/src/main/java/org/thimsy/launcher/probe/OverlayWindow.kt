// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import android.content.Context
import android.graphics.Color
import android.graphics.PixelFormat
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.WindowManager
import android.widget.TextView

/**
 * Check C5's window: takes the controller and touch from the game for up to twenty seconds, then gives
 * them back. It closes on a button's release, so the game never gets half of a press.
 */
class OverlayWindow(context: Context, private val closed: (ButtonLog, String) -> Unit) {
    private val manager = context.getSystemService(WindowManager::class.java)
    private val main = Handler(Looper.getMainLooper())
    private val log = ButtonLog()
    private var shown = false
    private var closing = false   // the closing button was pressed here, not in the game before

    private val params = WindowManager.LayoutParams(
        WindowManager.LayoutParams.MATCH_PARENT,
        WindowManager.LayoutParams.MATCH_PARENT,
        WindowManager.LayoutParams.TYPE_ACCESSIBILITY_OVERLAY,
        WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
        PixelFormat.TRANSLUCENT,
    )

    private val view = object : TextView(context) {
        override fun dispatchKeyEvent(event: KeyEvent): Boolean {
            val code = event.keyCode
            if (ProbeService.isSystemKey(code)) return super.dispatchKeyEvent(event)
            if (event.action == KeyEvent.ACTION_DOWN && !ProbeService.isTextKey(event)) {
                log.key(code, KeyEvent.keyCodeToString(code).removePrefix("KEYCODE_"), event.scanCode)
            }
            if (code == KeyEvent.KEYCODE_BUTTON_B || code == KeyEvent.KEYCODE_BACK) {
                if (event.action == KeyEvent.ACTION_DOWN && event.repeatCount == 0) closing = true
                if (event.action == KeyEvent.ACTION_UP && closing) finish("a button")
            }
            return true
        }

        override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
            ProbeService.recordAxes(log, "read by the window", event)
            return true
        }

        override fun performClick(): Boolean {
            super.performClick()
            finish("touch")
            return true
        }
    }.apply {
        text = "Thimsy test window\n\nPress some buttons and move the sticks. The game should not react.\n\n" +
            "Close with B, Back or a tap."
        textSize = 20f
        gravity = Gravity.CENTER
        setTextColor(Color.WHITE)
        setBackgroundColor(Color.argb(215, 12, 24, 32))
        isFocusable = true
        isFocusableInTouchMode = true
        setOnClickListener { }
    }

    private val timeout = Runnable { finish("the time limit") }

    fun open(): Boolean {
        try {
            manager.addView(view, params)
        } catch (e: RuntimeException) {   // BadTokenException, or a maker's own refusal
            return false
        }
        shown = true
        view.requestFocus()
        main.postDelayed(timeout, LIMIT_MS)
        return true
    }

    fun close() = finish("the service")

    private fun finish(how: String) {
        if (!shown) return
        shown = false
        main.removeCallbacks(timeout)
        // Focus goes back to the game first, then the window goes.
        params.flags = params.flags or WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
        manager.updateViewLayout(view, params)
        main.post {
            manager.removeView(view)
            closed(log, how)
        }
    }

    private companion object {
        const val LIMIT_MS = 20_000L
    }
}
