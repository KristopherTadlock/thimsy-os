// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import java.io.Closeable
import java.io.IOException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.SocketTimeoutException

object RetroArch {
    const val ACTIVITY = "com.retroarch.browser.retroactivity.RetroActivityFuture"
    val packages = listOf("com.retroarch.aarch64", "com.retroarch", "com.retroarch.ra32")

    private val coreName = Regex("[a-z0-9_-]{1,64}")
    private val preset = Regex("/[^\\p{Cntrl}]{1,500}\\.(slangp|glslp|cgp)")

    /** Where RetroArch keeps a core it downloaded; null for a name that is not one. */
    fun corePath(packageName: String, core: String): String? =
        if (coreName.matches(core)) "/data/data/$packageName/cores/${core}_libretro_android.so" else null

    /** The config Thimsy OS's launches name; the check starts once with it and once without. */
    fun defaultConfig(packageName: String) = "/storage/emulated/0/Android/data/$packageName/files/retroarch.cfg"

    fun isPreset(path: String) = preset.matches(path)

    /** A core to offer first for a game file's ending. The user can type another. */
    fun suggestCore(fileName: String): String = when (fileName.substringAfterLast('.', "").lowercase()) {
        "nes" -> "fceumm"
        "sfc", "smc" -> "snes9x"
        "gb", "gbc" -> "gambatte"
        "gba" -> "mgba"
        "md", "gen", "sms", "gg" -> "genesis_plus_gx"
        else -> "snes9x"
    }
}

enum class RaState { PLAYING, PAUSED, NO_GAME }

/** RetroArch's network command interface (its command.c), on this device only. Not for the main thread. */
class RaClient(
    private val port: Int = 55355,
    private val timeoutMs: Int = 300,
    private val tries: Int = 3,
) : Closeable {
    private val address: InetAddress = InetAddress.getByAddress(byteArrayOf(127, 0, 0, 1))
    private val socket = DatagramSocket(0, address)   // answers from this device only

    /** Sends an action once. RetroArch answers none of these, so this says nothing about its effect. */
    fun send(command: String): Boolean {
        require(command.none { it.isISOControl() }) { "one command per packet" }
        val bytes = command.toByteArray()
        return try {
            socket.send(DatagramPacket(bytes, bytes.size, address, port))
            true
        } catch (e: IOException) {
            false
        }
    }

    fun version(): String? = ask("VERSION") { reply ->
        reply.takeIf { it.length <= 32 && Regex("\\d+\\.\\d+[0-9A-Za-z.\\-]*").matches(it) }
    }

    fun state(): RaState? = ask("GET_STATUS", ::parseStatus)

    /** Asking changes nothing, so a question may be repeated; a late answer to another one is passed over. */
    private fun <T : Any> ask(command: String, parse: (String) -> T?): T? {
        repeat(tries) {
            if (!send(command)) return@repeat
            val end = System.nanoTime() + timeoutMs * 1_000_000L
            while (true) {
                val left = (end - System.nanoTime()) / 1_000_000L
                if (left <= 0) break
                val packet = DatagramPacket(ByteArray(4096), 4096)
                try {
                    socket.soTimeout = left.toInt().coerceAtLeast(1)
                    socket.receive(packet)
                } catch (e: SocketTimeoutException) {
                    break
                } catch (e: IOException) {
                    // Nothing listens yet: the system may report that here. Wait out this try.
                    Thread.sleep(left.coerceAtMost(50))
                    continue
                }
                parse(String(packet.data, 0, packet.length).trim())?.let { return it }
            }
        }
        return null
    }

    override fun close() = socket.close()

    companion object {
        /** Only the state is kept: the answer's system and game name are dropped here. */
        fun parseStatus(reply: String): RaState? {
            val words = reply.split(' ', limit = 3)
            if (words.size < 2 || words[0] != "GET_STATUS") return null
            return when (words[1]) {
                "PLAYING" -> RaState.PLAYING
                "PAUSED" -> RaState.PAUSED
                "CONTENTLESS" -> RaState.NO_GAME
                else -> null
            }
        }
    }
}

/** What check C1 sends once a game is starting, in order. */
class RaSequence(
    private val client: RaClient,
    private val saveState: Boolean,
    private val shader: String?,
    private val readyMs: Long = 40_000,
    private val settleMs: Long = 700,
) {
    fun run(): Result {
        val notes = mutableListOf<String>()
        val end = System.nanoTime() + readyMs * 1_000_000L
        var state: RaState? = null
        while (System.nanoTime() < end) {
            state = client.state()
            if (state == RaState.PLAYING || state == RaState.PAUSED) break
            Thread.sleep(settleMs.coerceAtMost(500))
        }
        when (state) {
            null -> return Result(Outcome.FAIL, listOf("No answer: Network Commands is off, or RetroArch did not start"))
            RaState.NO_GAME -> return Result(Outcome.FAIL, listOf("RetroArch answers, but no game was running"))
            else -> Unit
        }
        notes += "VERSION: " + (client.version() ?: "no answer")
        notes += "GET_STATUS: answered"
        client.send("SHOW_MSG Thimsy Device Checks")
        notes += "SHOW_MSG: sent (a message should show in the game)"

        val paused = pauseAndBack(state!!, notes)
        if (saveState) {
            client.send("SAVE_STATE")
            Thread.sleep(settleMs)
            notes += "SAVE_STATE: sent (RetroArch should say that it saved)"
        }
        if (shader != null) {
            client.send("SET_SHADER $shader")
            Thread.sleep(settleMs)
            notes += "SET_SHADER: sent (the picture should change)"
        }
        return Result(if (paused) Outcome.PASS else Outcome.FAIL, notes)
    }

    /** PAUSE_TOGGLE is a switch, so it is sent a second time only after the first is seen to have worked. */
    private fun pauseAndBack(before: RaState, notes: MutableList<String>): Boolean {
        val other = if (before == RaState.PLAYING) RaState.PAUSED else RaState.PLAYING
        client.send("PAUSE_TOGGLE")
        Thread.sleep(settleMs)
        if (client.state() != other) {
            notes += "PAUSE_TOGGLE: no change seen"
            return false
        }
        client.send("PAUSE_TOGGLE")
        Thread.sleep(settleMs)
        val back = client.state() == before
        notes += if (back) "PAUSE_TOGGLE: paused and resumed" else "PAUSE_TOGGLE: did not return to the state before"
        return back
    }
}
