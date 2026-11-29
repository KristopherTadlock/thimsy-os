import 'dart:ui' show AppExitResponse;

import 'package:flutter/foundation.dart'
    show TargetPlatform, defaultTargetPlatform, kIsWeb;
import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../l10n/app_localizations.dart';
import '../l10n/languages.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';
import '../widgets/free_up_space.dart';
import 'backup_screen.dart';
import 'build_screen.dart';
import 'card_done_screen.dart';
import 'card_review_screen.dart';
import 'card_screen.dart';
import 'card_write_screen.dart';
import 'connect_screen.dart';
import 'contents_screen.dart';
import 'device_screen.dart';
import 'done_screen.dart';
import 'first_boot_screen.dart';
import 'install_screen.dart';
import 'journey_screen.dart';
import 'profile_screen.dart';
import 'review_screen.dart';
import 'unlock_screen.dart';

/// The single installer window: step rail at the start side, the current
/// step beside it, Back / Next at the bottom. Mirrors for RTL languages.
class HomeShell extends StatefulWidget {
  /// Whether closing the window during a real install asks first (null:
  /// [defaultGuardWindowClose]). Either way, the engine runs are stopped
  /// before the app exits.
  final bool? guardWindowClose;

  const HomeShell({super.key, this.guardWindowClose});

  /// Windows and Linux, where the close button goes through the app; on
  /// macOS the window is gone before the app is asked, so there's nothing
  /// to show the question in.
  static bool get defaultGuardWindowClose =>
      !kIsWeb &&
      (defaultTargetPlatform == TargetPlatform.windows ||
          defaultTargetPlatform == TargetPlatform.linux);

  @override
  State<HomeShell> createState() => _HomeShellState();
}

class _HomeShellState extends State<HomeShell> {
  bool _dialogOpen = false;
  late final AppLifecycleListener _lifecycle;
  late final AppState _state;

  @override
  void initState() {
    super.initState();
    final s = context.read<AppState>();
    if (s.catalog == null) {
      WidgetsBinding.instance.addPostFrameCallback((_) => s.loadCatalog());
    }
    _state = s;
    _lifecycle = AppLifecycleListener(
      onExitRequested: _onExitRequested,
      // Wherever the app gets a last chance (macOS may never ask first):
      // the engines are stopped, so none can go on writing the device.
      onDetach: s.shutdown,
    );
  }

  @override
  void dispose() {
    _lifecycle.dispose();
    _state.shutdown();
    super.dispose();
  }

  bool get _guardClose =>
      widget.guardWindowClose ?? HomeShell.defaultGuardWindowClose;

  /// Closing the window: mid-install or mid-write, the same question as
  /// Stop. Whatever is still running (install, build, unlock, card write,
  /// device or drive watch) is stopped before the app exits.
  Future<AppExitResponse> _onExitRequested() async {
    final s = context.read<AppState>();
    if (_guardClose &&
        s.stopNeedsConfirmation &&
        !await confirmStop(context, s)) {
      return AppExitResponse.cancel;
    }
    await s.shutdown();
    return AppExitResponse.exit;
  }

  /// Review and Done are shared by both flows, with a screen each.
  Widget _screen(AppState s) => switch (s.step) {
    WizardStep.device => const DeviceScreen(),
    WizardStep.profile => const ProfileScreen(),
    WizardStep.journey => const JourneyScreen(),
    WizardStep.build => const BuildScreen(),
    WizardStep.backup => const BackupScreen(),
    WizardStep.unlock => const UnlockScreen(),
    WizardStep.connect => const ConnectScreen(),
    WizardStep.card => const CardScreen(),
    WizardStep.contents => const ContentsScreen(),
    WizardStep.review =>
      s.linux ? const CardReviewScreen() : const ReviewScreen(),
    WizardStep.install => const InstallScreen(),
    WizardStep.write => const CardWriteScreen(),
    WizardStep.firstBoot => const FirstBootScreen(),
    WizardStep.done => s.linux ? const CardDoneScreen() : const DoneScreen(),
  };

  Future<void> _needsWindows(AppState s, String message) async {
    if (_dialogOpen) return;
    _dialogOpen = true;
    await showNeedsWindowsDialog(
      context,
      message: message,
      offerExport: s.device?.buildVerified ?? false,
      onExport: s.step == WizardStep.device
          ? s.continueExportOnly
          : s.exportAnyway,
    );
    _dialogOpen = false;
  }

  Future<void> _space(AppState s, SpaceProblem p) async {
    if (_dialogOpen) return;
    _dialogOpen = true;
    final l = AppLocalizations.of(context);
    // FAT32 or an unreadable drive: freeing space doesn't help there.
    final driveProblem = p.reason == 'fat32' || p.reason == 'probe_failed';
    // The build's check and a card's kept copy know the sizes; a failed
    // flash or write has the engine's message.
    final message =
        p.kind != SpaceProblemKind.flash && (p.need > 0 || driveProblem)
        ? spaceProblemText(
            l,
            reason: p.reason,
            need: p.need,
            free: p.free,
            drive: driveOf(s.workspace),
          )
        : l.spaceFlashBody(p.message ?? l.spaceTitle);
    var choice = await showSpaceDialog(
      context,
      message: message,
      details: p.details,
      logPath: p.logPath,
      offerFolder: p.kind != SpaceProblemKind.flash,
      offerFreeUp: !driveProblem,
    );
    if (choice == SpaceChoice.freeUp && mounted) {
      // Still "open": the problem stays until the user chooses.
      choice = await showFreeUpDialog(context)
          ? SpaceChoice.checkAgain
          : SpaceChoice.cancel;
    }
    _dialogOpen = false;
    switch (choice) {
      case SpaceChoice.checkAgain:
        await s.recheckSpace();
      case SpaceChoice.freeUp:
        s.clearSpaceProblem();
      case SpaceChoice.chooseFolder:
        final dir = await pickDirectory();
        s.clearSpaceProblem();
        if (dir != null) s.setWorkspace(dir);
      case SpaceChoice.cancel:
        s.clearSpaceProblem();
    }
  }

  /// "This device hasn't been tested with Thimsy Linux yet", asked once
  /// per device on Next. True to go on.
  Future<bool> _confirmUntested() async {
    final l = AppLocalizations.of(context);
    final ok = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        key: const ValueKey('untested-dialog'),
        icon: const Icon(Icons.science_outlined),
        title: Text(l.untestedTitle),
        content: Text(l.untestedBody),
        actions: [
          TextButton(
            key: const ValueKey('untested-cancel'),
            onPressed: () => Navigator.of(ctx).pop(false),
            child: Text(l.cancel),
          ),
          FilledButton(
            key: const ValueKey('untested-continue'),
            onPressed: () => Navigator.of(ctx).pop(true),
            child: Text(l.continueButton),
          ),
        ],
      ),
    );
    return ok ?? false;
  }

  Future<void> _next(AppState s) async {
    if (s.step == WizardStep.device && s.linux) {
      if (s.needsUntestedConfirmation) {
        if (_dialogOpen) return;
        _dialogOpen = true;
        final ok = await _confirmUntested();
        _dialogOpen = false;
        if (!ok || !mounted) return;
        s.acceptUntested();
      }
      s.deviceNext();
      return;
    }
    if (s.step == WizardStep.device) {
      if (s.deviceNext() == DeviceNext.needsWindows) {
        _needsWindows(
          s,
          needsWindowsText(AppLocalizations.of(context), s.device),
        );
      }
      return;
    }
    s.next();
  }

  Future<void> _pickLanguage(AppState s) async {
    final l = AppLocalizations.of(context);
    final picked = await showDialog<String>(
      context: context,
      builder: (ctx) => SimpleDialog(
        key: const ValueKey('language-dialog'),
        title: Text(l.language),
        children: [
          RadioGroup<String>(
            groupValue: s.languageCode ?? 'system',
            onChanged: (v) => Navigator.of(ctx).pop(v),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                RadioListTile<String>(
                  key: const ValueKey('lang-system'),
                  value: 'system',
                  title: Text(l.languageSystem),
                ),
                for (final lang in languages)
                  RadioListTile<String>(
                    key: ValueKey('lang-${lang.code}'),
                    value: lang.code,
                    title: Text(lang.nativeName),
                  ),
              ],
            ),
          ),
        ],
      ),
    );
    if (picked == null) return;
    s.setLanguage(picked == 'system' ? null : picked);
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final err = s.hostError;
    if (err != null) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (!mounted) return;
        s.clearHostError();
        // The catalog's (translated) text; the engine's message is English.
        _needsWindows(s, needsWindowsText(l, s.device));
      });
    }
    final space = s.spaceProblem;
    if (space != null && !_dialogOpen) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (!mounted || s.spaceProblem != space) return;
        _space(s, space);
      });
    }
    final scheme = Theme.of(context).colorScheme;
    final showNext = s.step != WizardStep.review && s.step != WizardStep.done;
    return Scaffold(
      body: Row(
        children: [
          Material(
            color: scheme.surfaceContainerLow,
            child: SizedBox(
              width: 240,
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Padding(
                    padding: const EdgeInsetsDirectional.fromSTEB(
                      20,
                      20,
                      8,
                      12,
                    ),
                    child: Row(
                      children: [
                        Expanded(
                          child: Text(
                            l.appTitle,
                            style: Theme.of(context).textTheme.titleLarge,
                          ),
                        ),
                        IconButton(
                          key: const ValueKey('language-button'),
                          tooltip: l.language,
                          icon: const Icon(Icons.language),
                          onPressed: () => _pickLanguage(s),
                        ),
                      ],
                    ),
                  ),
                  Expanded(
                    child: ListView(
                      children: [
                        for (final step in WizardStep.values)
                          if (!s.isSkipped(step))
                            ListTile(
                              key: ValueKey('rail-${step.name}'),
                              dense: true,
                              selected: step == s.step,
                              // Locked while a build or install runs.
                              enabled: s.canGoTo(step),
                              leading: Icon(
                                step.index < s.furthest.index
                                    ? Icons.check_circle
                                    : step == s.step
                                    ? Icons.radio_button_checked
                                    : Icons.radio_button_unchecked,
                                size: 20,
                              ),
                              title: Text(stepLabel(l, step)),
                              onTap: () => s.goTo(step),
                            ),
                      ],
                    ),
                  ),
                  if (s.catalog != null)
                    Padding(
                      padding: const EdgeInsets.all(16),
                      child: Text(
                        l.catalogVersion(s.catalog!.version),
                        style: Theme.of(context).textTheme.labelSmall,
                      ),
                    ),
                ],
              ),
            ),
          ),
          Expanded(
            child: Column(
              children: [
                Expanded(child: _screen(s)),
                const Divider(height: 1),
                Padding(
                  padding: const EdgeInsets.symmetric(
                    horizontal: 32,
                    vertical: 12,
                  ),
                  child: Row(
                    children: [
                      if (s.step != WizardStep.device &&
                          s.step != WizardStep.install &&
                          s.step != WizardStep.write)
                        TextButton(
                          key: const ValueKey('back'),
                          onPressed: s.busy ? null : s.back,
                          child: Text(l.back),
                        ),
                      const Spacer(),
                      if (showNext)
                        FilledButton(
                          key: const ValueKey('next'),
                          onPressed: !s.busy && s.canProceed(s.step)
                              ? () => _next(s)
                              : null,
                          child: Text(l.next),
                        ),
                    ],
                  ),
                ),
              ],
            ),
          ),
        ],
      ),
    );
  }
}

/// Shown on Android until the engine sidecar ships there.
class AndroidNotice extends StatelessWidget {
  const AndroidNotice({super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return Scaffold(
      body: Center(
        child: Padding(
          padding: const EdgeInsets.all(32),
          child: Notice(
            key: const ValueKey('android-notice'),
            icon: Icons.phone_android,
            title: l.androidTitle,
            body: l.androidBody,
          ),
        ),
      ),
    );
  }
}
