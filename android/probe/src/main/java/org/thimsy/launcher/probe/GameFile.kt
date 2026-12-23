// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

/**
 * A game the user picked, by its document id at Android's own storage provider ("primary:ROMs/a.nes",
 * "1234-ABCD:ROMs/a.nes"). Pure text, so it is tested without a device.
 */
class GameFile private constructor(private val volume: String, private val relative: String) {
    val name: String = relative.substringAfterLast('/')

    /** The path apps with file access see. */
    val path: String =
        (if (volume == "primary") "/storage/emulated/0/" else "/storage/$volume/") + relative

    /** The address Thimsy OS sends (NanoLaunch.h safContentUri): the game inside its folder's tree. */
    val treeUri: String
        get() {
            val folder = encode("$volume:" + relative.substringBeforeLast('/', ""))
            return "content://$AUTHORITY/tree/$folder/document/" + encode("$volume:$relative")
        }

    companion object {
        const val AUTHORITY = "com.android.externalstorage.documents"

        fun fromDocument(authority: String?, documentId: String?): GameFile? {
            if (authority != AUTHORITY || documentId == null) return null
            val volume = documentId.substringBefore(':', "")
            val relative = documentId.substringAfter(':', "")
            if (volume.isEmpty() || !Regex("[A-Za-z0-9-]+").matches(volume)) return null
            if (relative.isEmpty() || relative.any { it.isISOControl() }) return null
            if (relative.split('/').any { it.isEmpty() || it == "." || it == ".." }) return null
            return GameFile(volume, relative)
        }

        /** Percent-encodes all but RFC 3986's unreserved characters, byte by byte, as Nano's urlEncode. */
        fun encode(s: String): String = buildString {
            for (b in s.toByteArray()) {
                val c = (b.toInt() and 0xFF).toChar()
                if (c in 'A'..'Z' || c in 'a'..'z' || c in '0'..'9' || c in "-._~") append(c)
                else append('%').append("%02X".format(b.toInt() and 0xFF))
            }
        }
    }
}
