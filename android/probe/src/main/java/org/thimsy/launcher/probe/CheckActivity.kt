// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
package org.thimsy.launcher.probe

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.DocumentsContract
import android.provider.Settings
import android.widget.TextView
import android.widget.Toast

/** One check: what it does, its buttons, its result. */
class CheckActivity : Activity() {
    private lateinit var check: Check
    private lateinit var store: Store
    private lateinit var status: TextView
    private var gameLine: TextView? = null
    private var asking: EmulatorLaunch? = null
    private var askingForm = FileForm.SHARED
    private var leftForGame = false
    private val main = Handler(Looper.getMainLooper())

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val found = Check.byId(intent.getStringExtra(CHECK))
        if (found == null) {
            finish()
            return
        }
        check = found
        store = Store(this)
        savedInstanceState?.getString("asking")?.let { pkg ->
            asking = emulatorLaunches.firstOrNull { it.packageName == pkg }
            askingForm = FileForm.entries.firstOrNull { it.name == savedInstanceState.getString("form") } ?: askingForm
            leftForGame = asking != null
        }
        val page = Page(this)
        page.title("${check.id} ${check.title}")
        page.text(check.about)
        when (check) {
            Check.RETROARCH -> retroArch(page)
            Check.PERMISSIONS -> permissions(page)
            Check.BUTTONS -> page.button("Start") { recordButtons() }
            Check.LAUNCHING -> launching(page)
            Check.OVERLAY -> overlay(page)
            Check.DOLPHIN -> dolphin(page)
        }
        status = page.text("")
        page.text("Set the result yourself where the app cannot tell:")
        for (o in listOf(Outcome.PASS, Outcome.FAIL, Outcome.SKIPPED)) {
            page.button(o.label) {
                store.setOutcome(check, o)
                refresh()
            }
        }
        page.button("Clear This Result") {
            store.clear(check)
            refresh()
        }
        page.show()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putString("asking", asking?.packageName)
        outState.putString("form", askingForm.name)
    }

    override fun onStop() {
        super.onStop()
        if (asking != null) leftForGame = true
    }

    override fun onResume() {
        super.onResume()
        refresh()
        if (leftForGame) askWhatHappened()
        if (check == Check.RETROARCH) watchCommands()
    }

    override fun onPause() {
        super.onPause()
        main.removeCallbacksAndMessages(null)
    }

    private fun refresh() {
        val r = store.result(check)
        val lines = mutableListOf("Result: ${r.outcome.label}")
        if (check == Check.RETROARCH && CommandService.isRunning) lines += "Commands are being sent..."
        if (check == Check.BUTTONS || check == Check.OVERLAY || check == Check.PERMISSIONS) {
            lines += "Accessibility switch: " + if (ProbeService.instance != null) "on" else "off"
        }
        lines += r.notes
        status.text = lines.joinToString("\n")
        gameLine?.text = store.game?.let { "Game: ${it.name}" } ?: "No game picked"
    }

    private fun say(text: String) = Toast.makeText(this, text, Toast.LENGTH_LONG).show()

    /** A settings page may be missing on a maker's Android. */
    private fun open(intent: Intent) {
        Launches.start(this, intent)?.let { say("This page could not be opened: $it") }
    }

    // --- picking a game (C1, C4) -------------------------------------------------------------------

    private fun gamePicker(page: Page) {
        gameLine = page.text("")
        page.button("Pick a Game") {
            startActivityForResult(
                Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION),
                PICK_GAME,
            )
        }
    }

    // --- C1 ----------------------------------------------------------------------------------------

    private fun retroArch(page: Page) {
        gamePicker(page)
        page.text("Core, by its file name without the ending:")
        val core = page.field("snes9x", store.game?.let { RetroArch.suggestCore(it.name) } ?: "snes9x")
        coreField = core
        val save = page.checkBox("Also test Save State. It replaces the state in RetroArch's current slot.")
        page.text("Shader preset to try, as a full path (may be empty):")
        val shader = page.field("/storage/emulated/0/...", "")
        val installed = RetroArch.packages.filter { installedVersion(this, it) != null }
        if (installed.isEmpty()) page.text("RetroArch is not installed.")
        for (pkg in installed) for (withConfig in listOf(false, true)) {
            val way = if (withConfig) "Naming Its Config" else "Without a Config"
            page.button("Start $pkg $way") {
                val game = store.game
                val corePath = RetroArch.corePath(pkg, core.text.toString().trim())
                val preset = shader.text.toString().trim()
                when {
                    CommandService.isRunning -> say("The last check is still running. Try again in a minute.")
                    game == null -> say("Pick a game first")
                    corePath == null -> say("That is not a core's name")
                    preset.isNotEmpty() && !RetroArch.isPreset(preset) -> say("That is not a shader preset's path")
                    else -> {
                        CommandService.start(this, withConfig, save.isChecked, preset.ifEmpty { null })
                        val failed = Launches.start(this, Launches.retroArch(pkg, corePath, game.path, withConfig))
                        val key = "Start ${if (withConfig) "naming its config" else "without a config"}"
                        store.note(check, "$key: ${failed ?: "accepted"}")
                    }
                }
            }
        }
        page.text(
            "Close RetroArch before each start. Afterwards look in RetroArch's Settings for something you " +
                "changed before, to see whether it used your own config, and choose the matching line:",
        )
        for (withConfig in listOf(false, true)) for (own in listOf(true, false)) {
            val way = if (withConfig) "Naming its config" else "Without a config"
            page.button("$way: it used ${if (own) "my settings" else "other settings"}") {
                store.note(check, "$way, settings used: ${if (own) "the user's own" else "others"}")
                refresh()
            }
        }
    }

    private var coreField: TextView? = null

    private fun watchCommands() {
        main.postDelayed({
            refresh()
            watchCommands()
        }, 1000)
    }

    // --- C2 ----------------------------------------------------------------------------------------

    private fun permissions(page: Page) {
        page.text("Installed by: ${installedBy(this)}")
        page.button("Open Accessibility") { open(Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS)) }
        page.button("Open Display Over Other Apps") { open(Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, self())) }
        page.button("Open App Info") { open(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, self())) }
        for (what in listOf("Accessibility", "Display over other apps")) {
            page.text("$what:")
            page.button("Worked at Once") { permission(what, "worked at once") }
            page.button("Blocked Until Allow Restricted Settings") { permission(what, "needed Allow restricted settings") }
            page.button("Not Possible") { permission(what, "not possible") }
        }
    }

    private fun self() = Uri.fromParts("package", packageName, null)

    private fun permission(what: String, how: String) {
        val on = if (what == "Accessibility") ProbeService.instance != null else Settings.canDrawOverlays(this)
        store.note(check, "$what: $how, now ${if (on) "on" else "off"}, installed by ${installedBy(this)}")
        refresh()
    }

    // --- C3 ----------------------------------------------------------------------------------------

    private fun recordButtons() {
        val service = ProbeService.instance ?: return say("Turn on the Accessibility switch first (check C2)")
        say("Recording for ten seconds")
        service.startLog { log ->
            val newest = Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE
            val sticks = "Sticks and analog triggers: " +
                if (newest) "asked for" else "not available to the service on this Android version"
            store.save(check, Result(if (log.isEmpty) Outcome.FAIL else Outcome.PASS, log.notes() + sticks))
            if (!isDestroyed) refresh()
        }
    }

    // --- C4 ----------------------------------------------------------------------------------------

    private fun launching(page: Page) {
        gamePicker(page)
        page.text(
            "Thimsy OS uses the folder address for most emulators. That needs the games folder set up in the " +
                "emulator. Shared File gives it permission for this one game.",
        )
        val installed = emulatorLaunches.filter { installedVersion(this, it.packageName) != null }
        if (installed.isEmpty()) page.text("None of the known emulators is installed.")
        for (launch in installed) {
            page.text(launch.name, 18f)
            for (form in FileForm.entries) {
                val usual = if (form == launch.usual) " (Thimsy OS)" else ""
                page.button("${form.label}$usual") { startGame(launch, form) }
            }
        }
    }

    private fun startGame(launch: EmulatorLaunch, form: FileForm) {
        val game = store.game
        val uri = store.gameUri
        if (game == null || uri == null) return say("Pick a game first")
        asking = launch
        askingForm = form
        val failed = Launches.start(this, Launches.game(launch, form, game, uri)) ?: return
        asking = null
        noteLaunch(launch, form, failed)
    }

    private fun askWhatHappened() {
        val launch = asking ?: return
        val form = askingForm
        asking = null
        leftForGame = false
        val answers = LaunchSeen.entries
        AlertDialog.Builder(this)
            .setTitle("${launch.name}: what happened?")
            .setItems(answers.map { it.label }.toTypedArray()) { _, i -> noteLaunch(launch, form, answers[i].label.lowercase()) }
            .show()
    }

    private fun noteLaunch(launch: EmulatorLaunch, form: FileForm, what: String) {
        store.note(check, "${launch.name}, ${form.label.lowercase()}: $what")
        refresh()
    }

    // --- C5 ----------------------------------------------------------------------------------------

    private fun overlay(page: Page) {
        page.button("Open in 15 Seconds") {
            val service = ProbeService.instance
            if (service == null) {
                say("Turn on the Accessibility switch first (check C2)")
            } else {
                service.openOverlayIn(15_000)
                say("Start a game now")
            }
        }
        page.text("What you saw:")
        for ((label, note) in listOf(
            "The Game Did Not React" to "Game while the window was open: did not react",
            "The Game Reacted to Buttons" to "Game while the window was open: reacted",
            "The Game Kept Running" to "Game picture: kept running",
            "The Game Paused by Itself" to "Game picture: paused by itself",
            "Buttons Worked Again Afterwards" to "After closing: buttons worked again",
            "Buttons Were Stuck or Lost Afterwards" to "After closing: buttons stuck or lost",
        )) {
            page.button(label) {
                store.note(check, note)
                refresh()
            }
        }
    }

    // --- C6 ----------------------------------------------------------------------------------------

    private fun dolphin(page: Page) {
        page.button("Pick Dolphin's Folder") {
            val root = DocumentsContract.buildRootUri("org.dolphinemu.dolphinemu.user", "root")
            startActivityForResult(
                Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).putExtra(DocumentsContract.EXTRA_INITIAL_URI, root),
                PICK_DOLPHIN,
            )
        }
        page.button("Run") { runDolphin("first run") }
        page.button("Run Again After a Restart") { runDolphin("after a restart") }
        page.button("Run Again After a Dolphin Update") { runDolphin("after an update") }
    }

    private fun runDolphin(whenRun: String) {
        val tree = store.dolphinTree ?: return say("Pick Dolphin's folder first")
        val resolver = applicationContext.contentResolver
        Thread {
            val r = DolphinFolder.check(resolver, tree)
            runOnUiThread {
                for (n in r.notes) store.note(check, "$whenRun, $n")
                store.setOutcome(check, r.outcome)
                if (!isDestroyed) refresh()
            }
        }.start()
    }

    // --- answers from Android's pickers --------------------------------------------------------------

    @Deprecated("Android's own form; the app uses no library")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        val uri = data?.data ?: return
        if (resultCode != RESULT_OK) return
        when (requestCode) {
            PICK_GAME -> pickedGame(uri)
            PICK_DOLPHIN -> pickedDolphin(uri)
        }
    }

    private fun pickedGame(uri: Uri) {
        val file = runCatching { GameFile.fromDocument(uri.authority, DocumentsContract.getDocumentId(uri)) }.getOrNull()
        if (file == null) return say("Pick it from internal storage or a card, not from ${providerName(uri)}")
        keep(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
        store.gameUri = uri
        coreField?.text = RetroArch.suggestCore(file.name)
        refresh()
    }

    private fun providerName(uri: Uri): String =
        if (uri.authority == "com.android.providers.downloads.documents") "Downloads or Recent" else "another app"

    private fun pickedDolphin(uri: Uri) {
        if (!DolphinFolder.isDolphins(uri)) return say("That is not Dolphin's own folder")
        val kept = keep(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION)
        store.dolphinTree = uri
        store.note(check, "Folder picked: " + if (kept) "Android keeps the access" else "Android did not keep the access")
        refresh()
    }

    private fun keep(uri: Uri, flags: Int): Boolean = try {
        contentResolver.takePersistableUriPermission(uri, flags)
        true
    } catch (e: SecurityException) {
        false
    }

    companion object {
        const val CHECK = "check"
        private const val PICK_GAME = 1
        private const val PICK_DOLPHIN = 2
    }
}
