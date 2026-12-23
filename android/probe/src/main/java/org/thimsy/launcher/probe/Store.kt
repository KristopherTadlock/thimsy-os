// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract

/** Results and the picked game, in the app's own preferences. Nothing leaves the device by itself. */
class Store(context: Context) {
    private val prefs = context.applicationContext.getSharedPreferences("checks", Context.MODE_PRIVATE)

    fun result(check: Check) = Result(
        Outcome.byName(prefs.getString("${check.id}.outcome", null)),
        prefs.getString("${check.id}.notes", null)?.split('\n')?.filter { it.isNotBlank() } ?: emptyList(),
    )

    fun save(check: Check, result: Result) {
        prefs.edit()
            .putString("${check.id}.outcome", result.outcome.name)
            .putString("${check.id}.notes", result.notes.joinToString("\n") { it.replace('\n', ' ') })
            .apply()
    }

    fun setOutcome(check: Check, outcome: Outcome) = save(check, result(check).copy(outcome = outcome))

    /** Adds a note; one that starts the same up to its first ": " is replaced, so a rerun updates it. */
    fun note(check: Check, note: String) {
        val key = note.substringBefore(": ")
        val old = result(check)
        save(check, old.copy(notes = old.notes.filter { it.substringBefore(": ") != key } + note))
    }

    fun clear(check: Check) = save(check, Result())

    var gameUri: Uri?
        get() = prefs.getString("game", null)?.let(Uri::parse)
        set(value) = prefs.edit().putString("game", value?.toString()).apply()

    val game: GameFile?
        get() = gameUri?.let { uri ->
            runCatching { GameFile.fromDocument(uri.authority, DocumentsContract.getDocumentId(uri)) }.getOrNull()
        }

    var dolphinTree: Uri?
        get() = prefs.getString("dolphin", null)?.let(Uri::parse)
        set(value) = prefs.edit().putString("dolphin", value?.toString()).apply()
}
