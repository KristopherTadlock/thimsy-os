// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import android.content.ActivityNotFoundException
import android.content.ClipData
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.net.Uri

/** Builds the starts Thimsy OS makes with `am start`, as intents. No shell. */
object Launches {
    fun game(launch: EmulatorLaunch, form: FileForm, file: GameFile, picked: Uri): Intent {
        val value = when (form) {
            FileForm.SHARED -> picked.toString()
            FileForm.FOLDER -> file.treeUri
            FileForm.PATH -> file.path
        }
        val intent = Intent(launch.action).setComponent(ComponentName(launch.packageName, launch.activity))
        if (launch.extra != null) {
            intent.putExtra(launch.extra, value)
        } else {
            val data = if (form == FileForm.PATH) Uri.fromParts("file", file.path, null) else Uri.parse(value)
            if (launch.mime != null) intent.setDataAndType(data, launch.mime) else intent.data = data
        }
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        if (launch.clearTask) intent.addFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP)
        if (form == FileForm.SHARED) {
            // An address in an extra carries no permission by itself; the clip does.
            intent.clipData = ClipData.newRawUri("", picked)
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        return intent
    }

    fun retroArch(packageName: String, corePath: String, romPath: String, withConfig: Boolean): Intent {
        val intent = Intent(Intent.ACTION_MAIN)
            .setComponent(ComponentName(packageName, RetroArch.ACTIVITY))
            .putExtra("ROM", romPath)
            .putExtra("LIBRETRO", corePath)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        if (withConfig) intent.putExtra("CONFIGFILE", RetroArch.defaultConfig(packageName))
        return intent
    }

    /** Null when Android took the start; else why not, in words that name no file. */
    fun start(context: Context, intent: Intent): String? = try {
        context.startActivity(intent)
        null
    } catch (e: ActivityNotFoundException) {
        "not found"
    } catch (e: SecurityException) {
        "refused by Android"
    } catch (e: RuntimeException) {   // FileUriExposedException for a plain path as data
        "not allowed (${e.javaClass.simpleName})"
    }
}
