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
import 'connect_screen.dart';
import 'device_screen.dart';
import 'done_screen.dart';
import 'first_boot_screen.dart';
import 'install_screen.dart';
import 'journey_screen.dart';
import 'linux_card_screen.dart';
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

  /// The desktops, where the close button goes through the app before the
  /// window is gone (on macOS MainFlutterWindow.swift sees to it).
  static bool get defaultGuardWindowClose =>
      !kIsWeb &&
      const {
        TargetPlatform.windows,
        TargetPlatform.macOS,
        TargetPlatform.linux,
      }.contains(defaultTargetPlatform);

  @override
  State<HomeShell> createState() => _HomeShellState();
}

class _HomeShellState extends State<HomeShell>
    with SingleTickerProviderStateMixin {
  bool _dialogOpen = false;

  /// Runs for as long as a double-click takes after Back or Next changed the
  /// step: its second click must not change the next one too.
  late final AnimationController _stepChanged;

  /// The question about closing is up, or was answered with Stop.
  bool _closeAsked = false;
  late final AppLifecycleListener _lifecycle;
  late final AppState _state;

  @override
  void initState() {
    super.initState();
    _stepChanged = AnimationController(
      vsync: this,
      duration: const Duration(milliseconds: 300),
      // As long when the system has animations turned off.
      animationBehavior: AnimationBehavior.preserve,
    );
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

  /// The engine's texts come in the language on screen, however it came
  /// about: chosen, back to the system's, or the system's own changed.
  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    _state.useEffectiveLocale(Localizations.localeOf(context));
  }

  @override
  void dispose() {
    _lifecycle.dispose();
    _stepChanged.dispose();
    _state.shutdown();
    super.dispose();
  }

  bool get _guardClose =>
      widget.guardWindowClose ?? HomeShell.defaultGuardWindowClose;

  /// Closing the window: mid-install, the same question as Stop. Whatever
  /// is still running (install, build, unlock, device watch) is stopped
  /// before the app exits.
  Future<AppExitResponse> _onExitRequested() async {
    final s = context.read<AppState>();
    if (_guardClose && s.stopNeedsConfirmation) {
      // The close button pressed again: the first press decides.
      if (_closeAsked) return AppExitResponse.cancel;
      _closeAsked = true;
      final cardWriting = s.cardRun.running && !s.cardRunDry;
      final stop = cardWriting
          ? await confirmStopCard(context)
          : await confirmStopInstall(context);
      _closeAsked = stop;
      if (!stop) return AppExitResponse.cancel;
    }
    await s.shutdown();
    return AppExitResponse.exit;
  }

  Widget _screen(WizardStep step) => switch (step) {
    WizardStep.device => const DeviceScreen(),
    WizardStep.linuxCard => const LinuxCardScreen(),
    WizardStep.profile => const ProfileScreen(),
    WizardStep.journey => const JourneyScreen(),
    WizardStep.build => const BuildScreen(),
    WizardStep.backup => const BackupScreen(),
    WizardStep.unlock => const UnlockScreen(),
    WizardStep.connect => const ConnectScreen(),
    WizardStep.review => const ReviewScreen(),
    WizardStep.install => const InstallScreen(),
    WizardStep.firstBoot => const FirstBootScreen(),
    WizardStep.done => const DoneScreen(),
  };

  /// One engine dialog at a time: [show] lasts until its answer is carried
  /// out, the folder chooser included. A problem found meanwhile stays in
  /// [AppState]; the rebuild at the end shows it.
  Future<void> _oneDialog(Future<void> Function() show) async {
    if (_dialogOpen) return;
    _dialogOpen = true;
    try {
      await show();
    } finally {
      _dialogOpen = false;
      if (mounted) setState(() {});
    }
  }

  Future<void> _needsWindows(AppState s, String message) => _oneDialog(
    () => showNeedsWindowsDialog(
      context,
      host: s.host,
      message: message,
      offerExport: s.device?.buildVerified ?? false,
      onExport: s.step == WizardStep.device
          ? s.continueExportOnly
          : s.exportAnyway,
    ),
  );

  Future<void> _space(AppState s, SpaceProblem p) async {
    final l = AppLocalizations.of(context);
    // FAT32 or an unreadable drive: freeing space doesn't help there.
    final driveProblem = p.reason == 'fat32' || p.reason == 'probe_failed';
    final message =
        p.kind == SpaceProblemKind.build && (p.need > 0 || driveProblem)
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
      offerFolder: p.kind == SpaceProblemKind.build,
      offerFreeUp: !driveProblem,
    );
    if (choice == SpaceChoice.freeUp && mounted) {
      // The problem stays until the user chooses.
      choice = await showFreeUpDialog(context)
          ? SpaceChoice.checkAgain
          : SpaceChoice.cancel;
    }
    switch (choice) {
      case SpaceChoice.checkAgain:
        await s.recheckSpace();
      case SpaceChoice.freeUp:
        s.clearSpaceProblem();
      case SpaceChoice.chooseFolder:
        s.clearSpaceProblem();
        if (!mounted) return;
        final dir = await tryOrSay(context, l.pickerFailed, pickDirectory);
        if (dir != null) s.setWorkspace(dir);
      case SpaceChoice.cancel:
        s.clearSpaceProblem();
    }
  }

  /// Back or Next, by [move].
  void _changeStep(AppState s, void Function(AppState) move) {
    if (_stepChanged.isAnimating) return;
    final from = s.step;
    move(s);
    if (s.step != from) _stepChanged.forward(from: 0);
  }

  void _next(AppState s) {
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
                  // Tapping the current one closes the dialog too.
                  toggleable: true,
                  title: Text(l.languageSystem),
                ),
                for (final lang in languages)
                  RadioListTile<String>(
                    key: ValueKey('lang-${lang.code}'),
                    value: lang.code,
                    toggleable: true,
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
    if (err != null && !_dialogOpen) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (!mounted || _dialogOpen || s.hostError != err) return;
        s.clearHostError();
        // The catalog's (translated) text; the engine's message is English.
        _needsWindows(s, needsWindowsText(l, s.device));
      });
    }
    final space = s.spaceProblem;
    if (space != null && !_dialogOpen) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (!mounted || s.spaceProblem != space) return;
        _oneDialog(() => _space(s, space));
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
                Expanded(child: _screen(s.step)),
                const Divider(height: 1),
                Padding(
                  padding: const EdgeInsets.symmetric(
                    horizontal: 32,
                    vertical: 12,
                  ),
                  child: Row(
                    children: [
                      if (s.step != WizardStep.device &&
                          s.step != WizardStep.install)
                        TextButton(
                          key: const ValueKey('back'),
                          onPressed: s.busy
                              ? null
                              : () => _changeStep(s, (s) => s.back()),
                          child: Text(l.back),
                        ),
                      const Spacer(),
                      if (showNext)
                        FilledButton(
                          key: const ValueKey('next'),
                          onPressed: !s.busy && s.canProceed(s.step)
                              ? () => _changeStep(s, _next)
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
