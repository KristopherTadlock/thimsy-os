import 'dart:math' show max;

import 'package:flutter/services.dart' show Clipboard, ClipboardData;
import 'package:material_ui/material_ui.dart';
import 'package:file_selector/file_selector.dart';
import 'package:provider/provider.dart';
import 'package:url_launcher/url_launcher.dart';

import '../engine/engine.dart';
import '../l10n/app_localizations.dart';
import '../state/app_state.dart';

String formatBytes(int bytes) {
  if (bytes <= 0) return '—';
  const units = ['B', 'KB', 'MB', 'GB', 'TB'];
  var v = bytes.toDouble();
  var u = 0;
  // From 999.5 on it would be shown as 1000 of this unit.
  while (v >= 999.5 && u < units.length - 1) {
    v /= 1000;
    u++;
  }
  return '${v.toStringAsFixed(v >= 100 || u == 0 ? 0 : 1)} ${units[u]}';
}

/// Localized label of a walkthrough step.
String stepLabel(AppLocalizations l, WizardStep s) => switch (s) {
  WizardStep.device => l.stepDevice,
  WizardStep.linuxCard => l.stepLinuxCard,
  WizardStep.profile => l.stepProfile,
  WizardStep.journey => l.stepJourney,
  WizardStep.build => l.stepBuild,
  WizardStep.backup => l.stepBackup,
  WizardStep.unlock => l.stepUnlock,
  WizardStep.connect => l.stepConnect,
  WizardStep.review => l.stepReview,
  WizardStep.install => l.stepInstall,
  WizardStep.firstBoot => l.stepFirstBoot,
  WizardStep.done => l.stepDone,
};

/// The needs-Windows text for [d]: the catalog's own message, else ours.
String needsWindowsText(AppLocalizations l, DeviceInfo? d) =>
    d?.hostMessage ?? l.needsWindowsDefault;

/// What is said of a kept games library, from a card job's result: also how
/// to get the emulators, when the library has none of them.
String adoptedText(AppLocalizations l, Map<String, dynamic>? data) => [
  l.linuxAdoptedNote,
  if (data?['programs'] == 'missing') l.linuxProgramsMissing,
].join('\n\n');

/// [onWindows], or "Use another PC" on [host] Windows itself: a PC there
/// that can't install a device (its processor is ARM) needs another PC.
String otherPcText(AppLocalizations l, String host, String onWindows) =>
    host == 'windows' ? l.useAnotherPc : onWindows;

/// Title, optional subtitle and a scrolling body for one step.
class StepPage extends StatelessWidget {
  final String title;
  final String? subtitle;
  final List<Widget> children;
  const StepPage({
    super.key,
    required this.title,
    this.subtitle,
    required this.children,
  });

  @override
  Widget build(BuildContext context) {
    final t = Theme.of(context).textTheme;
    return ListView(
      padding: const EdgeInsetsDirectional.fromSTEB(32, 28, 32, 24),
      children: [
        Text(title, style: t.headlineSmall),
        if (subtitle != null) ...[
          const SizedBox(height: 6),
          Text(subtitle!, style: t.bodyMedium),
        ],
        const SizedBox(height: 20),
        ...children,
      ],
    );
  }
}

/// How a path is aligned. It is drawn left to right in every language, and
/// stays on the side where the page's text starts (beside its label).
TextAlign pathAlign(BuildContext context) =>
    Directionality.of(context) == TextDirection.rtl
    ? TextAlign.right
    : TextAlign.left;

/// A coloured information card (info, warning or error).
class Notice extends StatelessWidget {
  final IconData icon;
  final String title;
  final String? body;

  /// [body] is a path: drawn left to right in every language.
  final bool bodyIsPath;
  final Color? color;
  final Widget? action;

  /// Shown under the body, before [action] (e.g. an expandable "Details").
  final Widget? footer;
  const Notice({
    super.key,
    required this.icon,
    required this.title,
    this.body,
    this.bodyIsPath = false,
    this.color,
    this.action,
    this.footer,
  });

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final c = color ?? scheme.primary;
    return Card(
      color: c.withValues(alpha: 0.12),
      shape: RoundedRectangleBorder(
        side: BorderSide(color: c.withValues(alpha: 0.5)),
        borderRadius: BorderRadius.circular(12),
      ),
      child: Padding(
        padding: const EdgeInsets.all(16),
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Icon(icon, color: c),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(title, style: Theme.of(context).textTheme.titleMedium),
                  if (body != null && body!.isNotEmpty) ...[
                    const SizedBox(height: 4),
                    Text(
                      body!,
                      textDirection: bodyIsPath ? TextDirection.ltr : null,
                      textAlign: bodyIsPath ? pathAlign(context) : null,
                    ),
                  ],
                  ?footer,
                  if (action != null) ...[const SizedBox(height: 8), action!],
                ],
              ),
            ),
          ],
        ),
      ),
    );
  }
}

/// Numbered guide steps from the plan (texts come from the engine, already
/// in the chosen language).
class GuideList extends StatelessWidget {
  final List<GuideStep> steps;
  const GuideList(this.steps, {super.key});

  @override
  Widget build(BuildContext context) => Column(
    children: [
      for (final (i, step) in steps.indexed)
        Card(
          child: ListTile(
            leading: CircleAvatar(child: Text('${i + 1}')),
            title: Text(step.title),
            subtitle: Text(step.body),
            trailing: _openButton(context, webLink(step.link)),
          ),
        ),
    ],
  );

  Widget? _openButton(BuildContext context, Uri? link) {
    if (link == null) return null;
    final l = AppLocalizations.of(context);
    return IconButton(
      tooltip: l.open,
      icon: const Icon(Icons.open_in_new),
      onPressed: () =>
          tryOrSay(context, l.openFailed('$link'), () => openLink(link)),
    );
  }
}

/// [link] as the address of a web page; null when it isn't one.
Uri? webLink(String? link) {
  final uri = Uri.tryParse(link ?? '');
  if (uri == null || uri.host.isEmpty) return null;
  return uri.isScheme('https') || uri.isScheme('http') ? uri : null;
}

/// Live view of a streaming engine command: stage, progress, prompts,
/// errors and the log. The error a run ended with is always shown here,
/// also when the shell shows a dialog about it: the dialog gets closed.
class RunView extends StatelessWidget {
  final RunState run;
  final String idleText;

  /// Shown in the error notice, for the error the run ended with.
  final Widget? Function(ErrorEvent e)? errorAction;

  /// Added to the error notice's text, for the error the run ended with.
  final String? Function(ErrorEvent e)? errorExtra;

  /// How many log lines are shown, the last ones: they are laid out again
  /// with every event. "Copy details" and the log file have them all.
  static const shownLogLines = 500;
  const RunView(
    this.run, {
    super.key,
    this.idleText = '',
    this.errorAction,
    this.errorExtra,
  });

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final scheme = Theme.of(context).colorScheme;
    final children = <Widget>[];
    if (run.stageTitle != null) {
      children.add(
        Text(run.stageTitle!, style: Theme.of(context).textTheme.titleMedium),
      );
      children.add(const SizedBox(height: 8));
    }
    if (run.running) {
      children.add(LinearProgressIndicator(value: run.fraction));
      if (run.label != null) {
        final pct = run.fraction == null
            ? ''
            : ' — ${(run.fraction! * 100).toStringAsFixed(0)}%';
        children.add(
          Padding(
            padding: const EdgeInsets.only(top: 6),
            child: Text(
              '${run.label}$pct',
              style: Theme.of(context).textTheme.bodySmall,
            ),
          ),
        );
      }
    } else if (run.result == null && idleText.isNotEmpty) {
      children.add(Text(idleText));
    }
    if (run.prompt != null) {
      children.add(const SizedBox(height: 12));
      children.add(
        // Read out by a screen reader when it appears, as is the error.
        Semantics(
          container: true,
          liveRegion: true,
          child: Notice(
            key: const ValueKey('prompt'),
            icon: Icons.back_hand,
            title: run.prompt!.title,
            body: run.prompt!.body,
            color: scheme.tertiary,
          ),
        ),
      );
    }
    final e = run.error;
    if (e != null) {
      children.add(const SizedBox(height: 12));
      children.add(
        Semantics(
          container: true,
          liveRegion: true,
          child: ErrorNotice(
            key: const ValueKey('run-error'),
            error: e,
            run: run,
            extra: errorExtra?.call(e),
            action: errorAction?.call(e),
          ),
        ),
      );
    }
    if (run.log.isNotEmpty) {
      children.add(const SizedBox(height: 12));
      children.add(
        ExpansionTile(
          title: Text(l.details),
          tilePadding: EdgeInsets.zero,
          children: [
            Container(
              width: double.infinity,
              constraints: const BoxConstraints(maxHeight: 240),
              padding: const EdgeInsets.all(8),
              color: scheme.surfaceContainerHighest,
              child: SingleChildScrollView(
                reverse: true,
                child: SelectableText(
                  run.log
                      .skip(max(0, run.log.length - shownLogLines))
                      .join('\n'),
                  textDirection: TextDirection.ltr,
                  style: const TextStyle(fontFamily: 'monospace', fontSize: 12),
                ),
              ),
            ),
          ],
        ),
      );
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: children,
    );
  }
}

/// The needs-Windows dialog: shown when this computer can't install the
/// device, from the device step or from an engine `unsupported_host` error.
Future<void> showNeedsWindowsDialog(
  BuildContext context, {
  required String host,
  required String message,
  required bool offerExport,
  required VoidCallback onExport,
}) {
  final l = AppLocalizations.of(context);
  return showDialog<void>(
    context: context,
    // The second click of a double-click on Next lands beside the dialog.
    barrierDismissible: false,
    builder: (ctx) => AlertDialog(
      key: const ValueKey('needs-windows-dialog'),
      icon: const Icon(Icons.desktop_windows),
      title: Text(otherPcText(l, host, l.needsWindowsTitle)),
      content: Text(message),
      actions: [
        if (offerExport)
          TextButton(
            key: const ValueKey('export-anyway'),
            onPressed: () {
              Navigator.of(ctx).pop();
              onExport();
            },
            child: Text(l.buildExportAnyway),
          ),
        FilledButton(
          key: const ValueKey('needs-windows-ok'),
          onPressed: () => Navigator.of(ctx).pop(),
          child: Text(l.ok),
        ),
      ],
    ),
  );
}

/// Asks before stopping a real install mid-way (the Stop button, or
/// closing the window). True when the user chose to stop.
Future<bool> confirmStopInstall(BuildContext context) async {
  final l = AppLocalizations.of(context);
  final stop = await showDialog<bool>(
    context: context,
    barrierDismissible: false,
    builder: (ctx) => AlertDialog(
      key: const ValueKey('confirm-stop'),
      icon: const Icon(Icons.warning_amber),
      title: Text(l.stopInstallTitle),
      content: Text(l.stopInstallBody),
      actions: [
        TextButton(
          key: const ValueKey('confirm-stop-yes'),
          onPressed: () => Navigator.of(ctx).pop(true),
          child: Text(l.stop),
        ),
        FilledButton(
          key: const ValueKey('confirm-stop-keep'),
          onPressed: () => Navigator.of(ctx).pop(false),
          child: Text(l.keepInstalling),
        ),
      ],
    ),
  );
  return stop ?? false;
}

/// Asks before another maker's USB driver is replaced. [what] is the
/// engine's text: which driver, and how to go back to it.
Future<bool> confirmReplaceDriver(BuildContext context, String what) async {
  final l = AppLocalizations.of(context);
  final replace = await showDialog<bool>(
    context: context,
    barrierDismissible: false,
    builder: (ctx) => AlertDialog(
      key: const ValueKey('confirm-replace-driver'),
      icon: const Icon(Icons.usb),
      title: Text(l.replaceDriverTitle),
      content: SingleChildScrollView(child: Text(what)),
      actions: [
        TextButton(
          key: const ValueKey('confirm-replace-driver-no'),
          onPressed: () => Navigator.of(ctx).pop(false),
          child: Text(l.cancel),
        ),
        FilledButton(
          key: const ValueKey('confirm-replace-driver-yes'),
          onPressed: () => Navigator.of(ctx).pop(true),
          child: Text(l.replaceDriver),
        ),
      ],
    ),
  );
  return replace ?? false;
}

/// What the user chose in the not-enough-space dialog.
enum SpaceChoice { chooseFolder, freeUp, checkAgain, cancel }

/// The not-enough-space dialog (build check or flash error). [details] is
/// the engine's own (English) message, under an expandable "Details";
/// [logPath] the log of the run that failed, when there was one.
Future<SpaceChoice> showSpaceDialog(
  BuildContext context, {
  required String message,
  required bool offerFolder,
  bool offerFreeUp = true,
  String? details,
  String? logPath,
}) async {
  final l = AppLocalizations.of(context);
  final r = await showDialog<SpaceChoice>(
    context: context,
    barrierDismissible: false,
    builder: (ctx) => AlertDialog(
      key: const ValueKey('space-dialog'),
      icon: const Icon(Icons.sd_storage),
      title: Text(l.spaceTitle),
      content: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(message),
            if (details != null && details.isNotEmpty && details != message)
              ErrorDetails(details),
            if (logPath != null) ...[
              LogFileLine(logPath),
              OpenLogFolderButton(logPath),
            ],
          ],
        ),
      ),
      actions: [
        TextButton(
          key: const ValueKey('space-cancel'),
          onPressed: () => Navigator.of(ctx).pop(SpaceChoice.cancel),
          child: Text(l.cancel),
        ),
        if (offerFreeUp)
          TextButton(
            key: const ValueKey('space-free-up'),
            onPressed: () => Navigator.of(ctx).pop(SpaceChoice.freeUp),
            child: Text(l.freeUpSpaceButton),
          ),
        if (offerFolder)
          TextButton(
            key: const ValueKey('space-choose-folder'),
            onPressed: () => Navigator.of(ctx).pop(SpaceChoice.chooseFolder),
            child: Text(l.chooseAnotherFolder),
          ),
        FilledButton(
          key: const ValueKey('space-check-again'),
          onPressed: () => Navigator.of(ctx).pop(SpaceChoice.checkAgain),
          child: Text(l.checkAgain),
        ),
      ],
    ),
  );
  return r ?? SpaceChoice.cancel;
}

/// Stopping a real boot-card write (Stop button or window close): the
/// card's own warning, not Install's download-mode story.
Future<bool> confirmStopCard(BuildContext context) async {
  final l = AppLocalizations.of(context);
  final stop = await showDialog<bool>(
    context: context,
    barrierDismissible: false,
    builder: (ctx) => AlertDialog(
      key: const ValueKey('stop-card-dialog'),
      icon: const Icon(Icons.warning_amber),
      title: Text(l.linuxStopCardTitle),
      content: Text(l.linuxStopCardBody),
      actions: [
        TextButton(
          key: const ValueKey('stop-card-confirm'),
          onPressed: () => Navigator.of(ctx).pop(true),
          child: Text(l.stop),
        ),
        FilledButton(
          onPressed: () => Navigator.of(ctx).pop(false),
          child: Text(l.keepInstalling),
        ),
      ],
    ),
  );
  return stop ?? false;
}

/// Runs [action], something the computer may refuse (its file chooser, its
/// browser). When it fails, says [failed] at the bottom of the window and
/// returns null.
Future<T?> tryOrSay<T>(
  BuildContext context,
  String failed,
  Future<T> Function() action,
) async {
  final messenger = ScaffoldMessenger.maybeOf(context);
  try {
    return await action();
  } catch (_) {
    messenger?.showSnackBar(SnackBar(content: Text(failed)));
    return null;
  }
}

/// Opens the native folder picker. Returns null when cancelled, and throws
/// when there is no picker to open, as the two below do: call them through
/// [tryOrSay]. Replaceable in tests.
Future<String?> Function() pickDirectory = getDirectoryPath;

/// Opens the native picker for the Thimsy package: one `.tar` file or
/// several of its numbered parts (`.tar.001`, `.tar.002`, …). Returns the
/// chosen paths, empty when cancelled. Replaceable in tests.
Future<List<String>> Function(AppLocalizations l) pickPackFiles =
    _pickPackWithFileSelector;

Future<List<String>> _pickPackWithFileSelector(AppLocalizations l) async {
  final files = await openFiles(
    acceptedTypeGroups: [
      XTypeGroup(
        label: l.packFileType,
        extensions: [
          'tar',
          for (var i = 1; i < 100; i++) i.toString().padLeft(3, '0'),
        ],
      ),
      XTypeGroup(label: l.allFiles),
    ],
  );
  return [for (final f in files) f.path];
}

/// Opens the native picker for a Thimsy Linux card image file. Returns
/// the chosen path, or null when cancelled. Replaceable in tests.
Future<String?> Function(AppLocalizations l) pickImageFile =
    _pickImageWithFileSelector;

Future<String?> _pickImageWithFileSelector(AppLocalizations l) async {
  final file = await openFile(
    acceptedTypeGroups: [
      XTypeGroup(label: l.linuxImageFileType, extensions: ['img']),
      XTypeGroup(label: l.allFiles),
    ],
  );
  return file?.path;
}

/// The translated title of every error code the engine sends (see
/// installer/engine/crates/thimsy-engine/src/error.rs and
/// docs/engine-protocol.md); null for a code this app doesn't know.
String? errorTitleFor(AppLocalizations l, String code) => switch (code) {
  'device_not_found' => l.errTitleDeviceNotFound,
  'wrong_device' => l.errTitleWrongDevice,
  'more_than_one_device' => l.errTitleMoreThanOneDevice,
  'install_not_verified' => l.errTitleInstallNotVerified,
  'other_driver' => l.errTitleOtherDriver,
  'newer_package' => l.errTitleNewerPackage,
  'download_failed' => l.errTitleDownloadFailed,
  'hash_mismatch' => l.errTitleHashMismatch,
  'not_enough_space' => l.spaceTitle,
  'tool_missing' => l.errTitleToolMissing,
  'tool_failed' => l.errTitleToolFailed,
  'unsupported_host' => l.errTitleUnsupportedHost,
  'profile_unavailable' => l.errTitleProfileUnavailable,
  'unlock_guided' => l.errTitleUnlockGuided,
  'cancelled' => l.errCancelled,
  'bad_input' => l.errTitleBadInput,
  'bad_package' => l.errTitleBadPackage,
  'internal' => l.errTitleInternal,
  'busy' => l.errTitleBusy,
  'full_install_needed' => l.errTitleFullInstallNeeded,
  'drive_protected' => l.errTitleDriveProtected,
  'drive_too_small' => l.errTitleDriveTooSmall,
  'drive_changed' => l.errTitleDriveChanged,
  'write_failed' => l.errTitleWriteFailed,
  'verify_failed' => l.errTitleVerifyFailed,
  'preseed_exists' => l.errTitlePreseedExists,
  _ => null,
};

/// The heading for [e]: the app's translation for its code (the engine's
/// `message` stays English, so it's never the heading). Errors the app
/// raised itself have their own translated text.
String errorTitle(AppLocalizations l, ErrorEvent e) {
  if (e.local) return errorMessage(l, e);
  return errorTitleFor(l, e.code) ?? l.errTitleUnknown;
}

/// The app's translation for an error it raised itself; for engine errors,
/// [errorTitle].
String errorMessage(AppLocalizations l, ErrorEvent e) {
  if (!e.local) return errorTitle(l, e);
  return switch (e.code) {
    'engine_crashed' => l.errEngineCrashed(e.args['exit'] ?? '?'),
    'engine_missing' => l.errEngineMissing,
    'cancelled' => l.errCancelled,
    'no_answer' => l.errNoAnswer,
    'detect_stopped' => l.detectStopped,
    'check_no_hash' => l.errCheckNoHash,
    _ => e.message,
  };
}

/// What to do about [e]: the engine's hint (translated by the engine), or
/// the app's own for errors it raised.
String? errorHint(AppLocalizations l, ErrorEvent e) {
  if (!e.local) return e.hint;
  return switch (e.code) {
    'engine_crashed' => l.errEngineCrashedHint,
    'engine_missing' => l.errEngineMissingHint(e.args['path'] ?? ''),
    _ => null,
  };
}

/// The engine's (English) message for [e], for "Details"; null when it adds
/// nothing.
String? errorDetails(ErrorEvent e) =>
    e.message.trim().isEmpty ? null : e.message;

/// [error] (from a one-shot engine call, or anything else thrown) as an
/// error event.
ErrorEvent errorEventOf(Object error) => error is EngineException
    ? error.event
    : ErrorEvent(code: 'internal', message: '$error');

/// An expandable "Details" holding the engine's English message.
class ErrorDetails extends StatelessWidget {
  final String text;
  const ErrorDetails(this.text, {super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return ExpansionTile(
      key: const ValueKey('error-details'),
      title: Text(l.details),
      tilePadding: EdgeInsets.zero,
      childrenPadding: const EdgeInsets.only(bottom: 8),
      expandedAlignment: AlignmentDirectional.centerStart,
      children: [
        SelectableText(
          text,
          key: const ValueKey('error-details-text'),
          textDirection: TextDirection.ltr,
          style: Theme.of(context).textTheme.bodySmall,
        ),
      ],
    );
  }
}

/// The folder holding the file at [path], whichever separator it uses.
String logFolderOf(String path) {
  final i = path.lastIndexOf(RegExp(r'[\\/]'));
  if (i < 0) return '.';
  // Keep the root's separator: `/x.log` is in `/`, `C:\x.log` in `C:\`.
  final root = i == 0 || (i == 2 && path[1] == ':');
  return path.substring(0, root ? i + 1 : i);
}

/// Opens [dir] in the computer's file browser. Throws when that fails: call
/// it through [tryOrSay]. Replaceable in tests.
Future<void> Function(String dir) openFolder = _openFolderWithLauncher;

Future<void> _openFolderWithLauncher(String dir) => _launch(Uri.directory(dir));

/// Opens a web page in the browser, otherwise like [openFolder].
Future<void> Function(Uri link) openLink = _launch;

Future<void> _launch(Uri uri) async {
  if (!await launchUrl(uri)) throw StateError('nothing opens $uri');
}

/// "Log: `path`", for the log file the engine wrote for a run. The path is
/// its own selectable text, left to right in every language, so copying it
/// gives exactly the path (no direction marks).
class LogFileLine extends StatelessWidget {
  final String path;
  const LogFileLine(this.path, {super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final style = Theme.of(context).textTheme.bodySmall;
    // The translated text around the path.
    const marker = '\u{FFFC}';
    final text = l.errorLogLine(marker);
    final at = text.indexOf(marker);
    final before = at < 0 ? text : text.substring(0, at);
    final after = at < 0 ? '' : text.substring(at + marker.length);
    return Padding(
      key: const ValueKey('log-file-line'),
      padding: const EdgeInsets.only(top: 4),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          if (before.isNotEmpty) Text(before, style: style),
          Flexible(
            child: SelectableText(
              path,
              key: const ValueKey('log-file-path'),
              textDirection: TextDirection.ltr,
              style: style,
            ),
          ),
          if (after.isNotEmpty) Text(after, style: style),
        ],
      ),
    );
  }
}

/// "Open log folder": shows the folder of the log file at [path].
class OpenLogFolderButton extends StatelessWidget {
  final String path;
  const OpenLogFolderButton(this.path, {super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final dir = logFolderOf(path);
    return TextButton.icon(
      key: const ValueKey('open-log-folder'),
      icon: const Icon(Icons.folder_open, size: 18),
      label: Text(l.openLogFolder),
      onPressed: () =>
          tryOrSay(context, l.openFailed(dir), () => openFolder(dir)),
    );
  }
}

/// An error notice: the translated title, the hint as the body, the
/// engine's English message under "Details", the run's log file (with
/// "Open log folder") when the engine wrote one, and "Copy details" (the
/// engine's stderr log plus [run]'s log, for a report).
class ErrorNotice extends StatelessWidget {
  final ErrorEvent error;
  final RunState? run;

  /// A heading for where it happened (e.g. "The device list could not be
  /// loaded"); the error's own title then goes in the body.
  final String? title;

  /// More text after the hint.
  final String? extra;
  final IconData icon;
  final Widget? action;
  const ErrorNotice({
    super.key,
    required this.error,
    this.run,
    this.title,
    this.extra,
    this.icon = Icons.error_outline,
    this.action,
  });

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final own = errorTitle(l, error);
    final heading = title ?? own;
    final hint = errorHint(l, error);
    final details = errorDetails(error);
    final shown = details == own ? null : details;
    final logPath = run?.logPath;
    return Notice(
      icon: icon,
      title: heading,
      body: [
        if (own != heading) own,
        ?hint,
        ?extra,
      ].where((t) => t.trim().isNotEmpty).join('\n'),
      color: Theme.of(context).colorScheme.error,
      footer: shown == null && logPath == null
          ? null
          : Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                if (shown != null) ErrorDetails(shown),
                if (logPath != null) LogFileLine(logPath),
              ],
            ),
      action: Wrap(
        spacing: 8,
        runSpacing: 8,
        crossAxisAlignment: WrapCrossAlignment.center,
        children: [
          ?action,
          if (logPath != null) OpenLogFolderButton(logPath),
          // A one-shot call has no run: the error itself is copied.
          CopyDetailsButton(run: run ?? (RunState()..apply(error))),
        ],
      ),
    );
  }
}

/// Copies the engine's stderr log and [run]'s log to the clipboard.
class CopyDetailsButton extends StatelessWidget {
  final RunState? run;
  const CopyDetailsButton({super.key, this.run});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return TextButton.icon(
      key: const ValueKey('copy-details'),
      icon: const Icon(Icons.copy, size: 18),
      label: Text(l.copyDetails),
      onPressed: () async {
        final text = context.read<AppState>().diagnostics(run);
        final messenger = ScaffoldMessenger.maybeOf(context);
        var said = l.detailsCopied;
        try {
          await Clipboard.setData(ClipboardData(text: text));
        } catch (_) {
          // On Windows another program can hold the clipboard.
          said = l.copyFailed;
        }
        messenger?.showSnackBar(SnackBar(content: Text(said)));
      },
    );
  }
}

/// Shown on Connect and Review when the device watch ended by itself: no
/// device list is shown from it any more, and "Try again" restarts it.
class DetectErrorNotice extends StatelessWidget {
  final AppState state;
  const DetectErrorNotice(this.state, {super.key});

  @override
  Widget build(BuildContext context) {
    final e = state.detectError;
    if (e == null) return const SizedBox.shrink();
    final l = AppLocalizations.of(context);
    return ErrorNotice(
      key: const ValueKey('detect-error'),
      icon: Icons.usb_off,
      title: l.detectStopped,
      error: e,
      action: TextButton(
        key: const ValueKey('detect-retry'),
        onPressed: state.restartDetect,
        child: Text(l.tryAgain),
      ),
    );
  }
}

/// The missing USB driver (Windows) or device rule (Linux), with its
/// install button; a failed install keeps it up with the hint. Shown on
/// Connect, and on Review for Linux devices that skip Connect.
class DriverNotice extends StatelessWidget {
  final AppState state;
  const DriverNotice(this.state, {super.key});

  @override
  Widget build(BuildContext context) {
    final s = state;
    final l = AppLocalizations.of(context);
    final scheme = Theme.of(context).colorScheme;
    // A failed install's English message, under "Details".
    final error = s.driverError;
    final details = error == null ? null : errorDetails(error);
    final logPath = error == null ? null : s.driverLogPath;
    final shown = details == s.driverDetail ? null : details;
    return Notice(
      key: const ValueKey('driver-notice'),
      icon: Icons.usb,
      title: s.host == 'linux' ? l.driverNeededLinux : l.driverNeeded,
      body: [
        if (s.host == 'linux') l.driverLinuxBody,
        ?s.driverDetail,
      ].where((t) => t.isNotEmpty).join('\n'),
      color: error == null ? scheme.tertiary : scheme.error,
      footer: shown == null && logPath == null
          ? null
          : Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                if (shown != null) ErrorDetails(shown),
                if (logPath != null) LogFileLine(logPath),
              ],
            ),
      action: Wrap(
        spacing: 8,
        runSpacing: 8,
        crossAxisAlignment: WrapCrossAlignment.center,
        children: [
          FilledButton(
            key: const ValueKey('install-driver'),
            onPressed: s.driverBusy ? null : () => s.checkDriver(install: true),
            child: Text(s.host == 'linux' ? l.installButton : l.installDriver),
          ),
          if (logPath != null) OpenLogFolderButton(logPath),
        ],
      ),
    );
  }
}

/// The space check's answer as a sentence, for a check that said no.
String spaceProblemText(
  AppLocalizations l, {
  required String? reason,
  required int need,
  required int free,
  required String drive,
}) => switch (reason) {
  'fat32' => l.spaceFat32,
  'probe_failed' => l.spaceProbeFailed,
  // A full drive has 0 bytes free, which is not "unknown".
  _ => l.spaceBody(
    formatBytes(need),
    free > 0 ? formatBytes(free) : '0 B',
    drive,
  ),
};

/// macOS on Apple silicon asks before a new USB accessory may connect, and
/// a Unisoc device leaves download mode within seconds if it isn't answered.
class MacAccessoryNotice extends StatelessWidget {
  final String device;
  const MacAccessoryNotice(this.device, {super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return Notice(
      key: const ValueKey('mac-accessory'),
      icon: Icons.laptop_mac,
      title: l.macAccessoryTitle,
      body: l.macAccessoryBody(device),
      color: Theme.of(context).colorScheme.tertiary,
    );
  }
}
