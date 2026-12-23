// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import java.util.concurrent.atomic.AtomicBoolean

/** Runs check C1's commands while RetroArch is in front: Android stops a plain app in the background. */
class CommandService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val channel = NotificationChannel(CHANNEL, getString(R.string.channel_name), NotificationManager.IMPORTANCE_LOW)
        getSystemService(NotificationManager::class.java).createNotificationChannel(channel)
        val notification = Notification.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_probe)
            .setContentTitle(getString(R.string.channel_name))
            .setContentText(getString(R.string.channel_text))
            .build()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            startForeground(1, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
        } else {
            startForeground(1, notification)
        }
        if (!running.compareAndSet(false, true)) return START_NOT_STICKY

        val withConfig = intent?.getBooleanExtra(WITH_CONFIG, false) ?: false
        val saveState = intent?.getBooleanExtra(SAVE_STATE, false) ?: false
        val shader = intent?.getStringExtra(SHADER)?.takeIf(RetroArch::isPreset)
        Thread({
            val result = try {
                RaClient().use { RaSequence(it, saveState, shader).run() }
            } catch (e: Exception) {
                Result(Outcome.FAIL, listOf("The check stopped: ${e.javaClass.simpleName}"))
            }
            val store = Store(this)
            val way = if (withConfig) "with CONFIGFILE" else "without CONFIGFILE"
            val notes = store.result(Check.RETROARCH).notes.filterNot { it.startsWith("$way, ") }
            store.save(Check.RETROARCH, Result(result.outcome, notes + result.notes.map { "$way, $it" }))
            running.set(false)
            stopSelf()
        }, "ra-commands").start()
        return START_NOT_STICKY
    }

    companion object {
        private const val CHANNEL = "commands"
        private const val WITH_CONFIG = "config"
        private const val SAVE_STATE = "save"
        private const val SHADER = "shader"
        private val running = AtomicBoolean(false)

        val isRunning get() = running.get()

        fun start(context: Context, withConfig: Boolean, saveState: Boolean, shader: String?) {
            context.startForegroundService(
                Intent(context, CommandService::class.java)
                    .putExtra(WITH_CONFIG, withConfig)
                    .putExtra(SAVE_STATE, saveState)
                    .putExtra(SHADER, shader),
            )
        }
    }
}
