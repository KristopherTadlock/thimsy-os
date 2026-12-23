// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import android.content.ContentResolver
import android.net.Uri
import android.provider.DocumentsContract
import java.io.IOException
import java.util.UUID

/** Check C6: one new file of our own in Dolphin's folder, written, read back and deleted. */
object DolphinFolder {
    private const val AUTHORITY = "org.dolphinemu.dolphinemu.user"

    /** Any other folder is refused, so the check can't write somewhere unexpected. */
    fun isDolphins(tree: Uri?) = tree?.authority == AUTHORITY && DocumentsContract.isTreeUri(tree)

    /** Reads or writes files: not for the main thread. */
    fun check(resolver: ContentResolver, tree: Uri): Result {
        val text = "Thimsy Device Checks ${UUID.randomUUID()}"
        var file: Uri? = null
        val notes = mutableListOf<String>()
        var ok = false
        try {
            val folder = DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree))
            file = DocumentsContract.createDocument(
                resolver, folder, "text/plain", "thimsy-check-${UUID.randomUUID().toString().take(8)}.txt",
            )
            if (file == null) {
                notes += "Write: refused"
            } else {
                resolver.openOutputStream(file, "wt")!!.use { it.write(text.toByteArray()) }
                val back = resolver.openInputStream(file)!!.use { it.readBytes().decodeToString() }
                ok = back == text
                notes += if (ok) "Write: written and read back" else "Write: read back something else"
            }
        } catch (e: IOException) {
            notes += "Write: failed (${e.javaClass.simpleName})"
        } catch (e: RuntimeException) {   // a provider's own errors, and SecurityException after access was lost
            notes += "Write: failed (${e.javaClass.simpleName})"
        }
        if (file != null) {
            val gone = try {
                DocumentsContract.deleteDocument(resolver, file)
            } catch (e: Exception) {
                false
            }
            notes += if (gone) "Delete: done" else "Delete: failed, a thimsy-check file is left in Dolphin's folder"
            ok = ok && gone
        }
        return Result(if (ok) Outcome.PASS else Outcome.FAIL, notes)
    }
}
