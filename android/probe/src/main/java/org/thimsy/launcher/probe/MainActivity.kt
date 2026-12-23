// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.widget.Button
import android.widget.Toast
import java.io.IOException

/** The list of checks, and Export Report. */
class MainActivity : Activity() {
    private lateinit var store: Store
    private val rows = mutableMapOf<Check, Button>()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        store = Store(this)
        val page = Page(this)
        page.title(getString(R.string.app_name))
        page.text(
            "Finds out what this device allows, for the Thimsy Launcher design. A test tool: it includes no " +
                "games, and sends nothing anywhere.",
        )
        for (check in Check.entries) {
            rows[check] = page.button("") {
                startActivity(Intent(this, CheckActivity::class.java).putExtra(CheckActivity.CHECK, check.id))
            }
        }
        page.button("Export Report", ::export)
        page.text(
            "The report holds the device model, Android version, emulator versions and the results. It holds " +
                "no names of people, games or networks, and no serial number.",
        )
        page.show()
    }

    override fun onResume() {
        super.onResume()
        for ((check, row) in rows) {
            row.text = getString(R.string.check_row, check.id, check.title, store.result(check).outcome.label)
        }
    }

    private fun export() {
        val name = "thimsy-checks-${Build.MODEL}.md".replace(Regex("[^A-Za-z0-9._-]+"), "-").lowercase()
        startActivityForResult(
            Intent(Intent.ACTION_CREATE_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType("text/markdown")
                .putExtra(Intent.EXTRA_TITLE, name),
            EXPORT,
        )
    }

    @Deprecated("Android's own form; the app uses no library")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        val uri = data?.data ?: return
        if (requestCode != EXPORT || resultCode != RESULT_OK) return
        val done = try {
            contentResolver.openOutputStream(uri, "wt")?.use { it.write(reportText(this, store).toByteArray()) } != null
        } catch (e: IOException) {
            false
        } catch (e: SecurityException) {
            false
        }
        Toast.makeText(this, if (done) "Report saved" else "The report could not be saved", Toast.LENGTH_LONG).show()
    }

    private companion object {
        const val EXPORT = 1
    }
}

fun installedVersion(context: Context, packageName: String): String? = try {
    context.packageManager.getPackageInfo(packageName, 0).versionName ?: "unknown version"
} catch (e: PackageManager.NameNotFoundException) {
    null
}

/** Which app installed this one: it decides whether Android restricts the Accessibility switch. */
fun installedBy(context: Context): String = try {
    context.packageManager.getInstallSourceInfo(context.packageName).installingPackageName ?: "USB or unknown"
} catch (e: PackageManager.NameNotFoundException) {
    "unknown"
}

fun reportText(context: Context, store: Store): String {
    val known = RetroArch.packages.map { "RetroArch" to it } + emulatorLaunches.map { it.name to it.packageName }
    return Report.text(
        appVersion = installedVersion(context, context.packageName) ?: "unknown",
        device = DeviceFacts(Build.MANUFACTURER, Build.MODEL, Build.VERSION.RELEASE, Build.VERSION.SDK_INT),
        installedBy = installedBy(context),
        emulators = known.mapNotNull { (name, pkg) -> installedVersion(context, pkg)?.let { InstalledEmulator(name, pkg, it) } },
        results = Check.entries.associateWith(store::result),
    )
}
