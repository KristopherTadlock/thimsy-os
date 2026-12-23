// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.SocketException
import java.util.concurrent.CopyOnWriteArrayList
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

/** Answers as RetroArch 1.22's command.c does. */
private class FakeRetroArch(
    @Volatile var state: String = "PLAYING",
    private val pauseWorks: Boolean = true,
    private val dropFirst: Int = 0,
    private val lateFirst: String? = null,
) : AutoCloseable {
    private val socket = DatagramSocket(0, InetAddress.getByName("127.0.0.1"))
    val port get() = socket.localPort
    val got = CopyOnWriteArrayList<String>()

    private val thread = Thread {
        try {
            while (true) {
                val p = DatagramPacket(ByteArray(1024), 1024)
                socket.receive(p)
                val command = String(p.data, 0, p.length)
                got += command
                if (got.size <= dropFirst) continue
                if (lateFirst != null && got.size == 1) reply(p, lateFirst)
                when (command) {
                    "VERSION" -> reply(p, "1.22.2\n")
                    "GET_STATUS" -> reply(
                        p,
                        if (state == "CONTENTLESS") "GET_STATUS CONTENTLESS"
                        else "GET_STATUS $state super_nes,Secret Game Name,crc32=1234abcd\n",
                    )
                    "PAUSE_TOGGLE" -> if (pauseWorks) state = if (state == "PLAYING") "PAUSED" else "PLAYING"
                }
            }
        } catch (e: SocketException) {
            // closed
        }
    }.apply { isDaemon = true; start() }

    private fun reply(to: DatagramPacket, text: String) {
        val b = text.toByteArray()
        socket.send(DatagramPacket(b, b.size, to.address, to.port))
    }

    override fun close() {
        socket.close()
        thread.join(1000)
    }
}

class RetroArchTest {
    private fun client(port: Int) = RaClient(port, timeoutMs = 150, tries = 3)

    private fun run(fake: FakeRetroArch, save: Boolean = false, shader: String? = null) =
        client(fake.port).use { RaSequence(it, save, shader, readyMs = 1000, settleMs = 20).run() }

    @Test fun readsTheVersion() = FakeRetroArch().use { f ->
        client(f.port).use { assertEquals("1.22.2", it.version()) }
    }

    @Test fun asksAgainWhenAPacketIsLost() = FakeRetroArch(dropFirst = 1).use { f ->
        client(f.port).use { assertEquals(RaState.PLAYING, it.state()) }
        assertEquals(listOf("GET_STATUS", "GET_STATUS"), f.got.toList())
    }

    @Test fun passesOverALateAnswerToAnotherQuestion() = FakeRetroArch(lateFirst = "1.22.2\n").use { f ->
        client(f.port).use { assertEquals(RaState.PLAYING, it.state()) }
    }

    @Test fun nothingListeningIsNoAnswer() {
        val free = DatagramSocket(0, InetAddress.getByName("127.0.0.1")).use { it.localPort }
        client(free).use { assertNull(it.version()) }
    }

    @Test fun oneCommandPerPacket() {
        client(9).use { c -> assertThrows(IllegalArgumentException::class.java) { c.send("SAVE_STATE\nQUIT") } }
    }

    @Test fun statusAnswers() {
        assertEquals(RaState.PLAYING, RaClient.parseStatus("GET_STATUS PLAYING nes,A Game,crc32=0"))
        assertEquals(RaState.PAUSED, RaClient.parseStatus("GET_STATUS PAUSED nes,A Game,crc32=0"))
        assertEquals(RaState.NO_GAME, RaClient.parseStatus("GET_STATUS CONTENTLESS"))
        assertNull(RaClient.parseStatus("GET_STATUS"))
        assertNull(RaClient.parseStatus("1.22.2"))
    }

    @Test fun pausesResumesAndPasses() = FakeRetroArch().use { f ->
        assertEquals(Outcome.PASS, run(f).outcome)
        assertEquals("PLAYING", f.state)
        assertEquals(2, f.got.count { it == "PAUSE_TOGGLE" })
    }

    @Test fun aPauseThatDoesNothingIsSentOnceAndFails() = FakeRetroArch(pauseWorks = false).use { f ->
        assertEquals(Outcome.FAIL, run(f).outcome)
        assertEquals(1, f.got.count { it == "PAUSE_TOGGLE" })
    }

    @Test fun noGameFailsAndSendsNoAction() = FakeRetroArch(state = "CONTENTLESS").use { f ->
        assertEquals(Outcome.FAIL, run(f, save = true).outcome)
        assertTrue(f.got.all { it == "GET_STATUS" })
    }

    @Test fun savesOnlyWhenAsked() {
        FakeRetroArch().use { f -> run(f); assertFalse("SAVE_STATE" in f.got) }
        FakeRetroArch().use { f -> run(f, save = true); assertEquals(1, f.got.count { it == "SAVE_STATE" }) }
    }

    @Test fun sendsTheChosenShader() = FakeRetroArch().use { f ->
        run(f, shader = "/storage/emulated/0/a b.slangp")
        // The packet has no answer; the questions before it were answered, so give it a moment.
        Thread.sleep(50)
        assertTrue("SET_SHADER /storage/emulated/0/a b.slangp" in f.got)
    }

    @Test fun theGamesNameNeverReachesTheNotes() = FakeRetroArch().use { f ->
        assertFalse(run(f, save = true).notes.joinToString().contains("Secret"))
    }

    @Test fun corePathTakesOnlyACoresName() {
        assertEquals(
            "/data/data/com.retroarch/cores/snes9x_libretro_android.so",
            RetroArch.corePath("com.retroarch", "snes9x"),
        )
        for (bad in listOf("", "../x", "a/b", "a b", "snes9x\n")) assertNull(RetroArch.corePath("com.retroarch", bad))
    }

    @Test fun presetPaths() {
        assertTrue(RetroArch.isPreset("/storage/emulated/0/shaders/crt.slangp"))
        for (bad in listOf("crt.slangp", "/a/b.txt", "/a\nQUIT.slangp", "")) assertFalse(bad, RetroArch.isPreset(bad))
    }
}
