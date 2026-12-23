// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class GameFileTest {
    private fun file(id: String?) = GameFile.fromDocument(GameFile.AUTHORITY, id)

    @Test fun internalStorage() {
        val f = file("primary:ROMs/nes/A Game (USA).nes")!!
        assertEquals("A Game (USA).nes", f.name)
        assertEquals("/storage/emulated/0/ROMs/nes/A Game (USA).nes", f.path)
        assertEquals(
            "content://com.android.externalstorage.documents/tree/primary%3AROMs%2Fnes/document/" +
                "primary%3AROMs%2Fnes%2FA%20Game%20%28USA%29.nes",
            f.treeUri,
        )
    }

    @Test fun card() = assertEquals("/storage/1234-ABCD/ROMs/a.iso", file("1234-ABCD:ROMs/a.iso")!!.path)

    @Test fun fileAtTheTop() {
        val f = file("primary:a.nes")!!
        assertEquals("/storage/emulated/0/a.nes", f.path)
        assertEquals("content://com.android.externalstorage.documents/tree/primary%3A/document/primary%3Aa.nes", f.treeUri)
    }

    @Test fun lettersBeyondAscii() = assertEquals("Pok%C3%A9", GameFile.encode("Pok\u00e9"))

    @Test fun othersAreRefused() {
        assertNull(GameFile.fromDocument("com.android.providers.downloads.documents", "primary:a.nes"))
        for (bad in listOf(null, "", "primary:", "a.nes", "primary:../a", "pri/mary:a", "primary:a//b", "primary:a\nb")) {
            assertNull(bad, file(bad))
        }
    }
}
