// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import android.app.Activity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.WindowInsets
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/** A plain scrolling page of Android's own views, so a D-pad and A work with nothing added. */
class Page(private val activity: Activity) {
    private val dp = activity.resources.displayMetrics.density
    private val column = LinearLayout(activity).apply {
        orientation = LinearLayout.VERTICAL
        val p = (16 * dp).toInt()
        setPadding(p, p, p, p)
    }

    fun show() {
        val scroll = ScrollView(activity).apply { addView(column) }
        scroll.setOnApplyWindowInsetsListener { v, insets ->
            val i = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
            v.setPadding(i.left, i.top, i.right, i.bottom)
            WindowInsets.CONSUMED
        }
        activity.setContentView(scroll)
    }

    fun title(text: String) = text(text, 22f)

    fun text(text: String, size: Float = 15f): TextView = add(TextView(activity).apply {
        this.text = text
        textSize = size
        setPadding(0, (6 * dp).toInt(), 0, (6 * dp).toInt())
    })

    fun button(text: String, onClick: () -> Unit): Button = add(Button(activity).apply {
        this.text = text
        isAllCaps = false
        setOnClickListener { onClick() }
    })

    fun checkBox(text: String): CheckBox = add(CheckBox(activity).apply { this.text = text })

    fun field(hint: String, value: String): EditText = add(EditText(activity).apply {
        this.hint = hint
        setText(value)
        isSingleLine = true
    })

    private fun <T : View> add(view: T): T {
        column.addView(view, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        return view
    }
}
