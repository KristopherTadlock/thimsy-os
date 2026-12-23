import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../engine/engine.dart';
import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';

class InstallScreen extends StatelessWidget {
  const InstallScreen({super.key});

  /// Stop: once a real install is writing the device, asks first.
  Future<void> _stop(BuildContext context, AppState s) async {
    if (s.stopNeedsConfirmation && !await confirmStopInstall(context)) return;
    await s.cancelFlash();
  }

  /// Another maker's driver has the device: replaced only after a yes.
  Future<void> _replaceDriver(
    BuildContext context,
    AppState s,
    ErrorEvent e,
  ) async {
    if (await confirmReplaceDriver(context, e.hint ?? e.message)) {
      s.replaceDriver();
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final run = s.flashRun;
    // Replacing the driver, after an install that stopped for it.
    final driver = s.driverRun;
    final replaced = driver.ok;
    final code = run.failed ? run.error?.code : null;
    // The engine refused an update: repeating it would fail the same way.
    final needsFull = code == 'full_install_needed';
    final name = s.device?.name ?? '';
    final stage = run.stage;
    // What the page says follows what's happening: getting ready (nothing
    // touches the device), waiting for the device (nothing written yet),
    // then installing.
    final String title;
    String? subtitle;
    if (driver.running) {
      title = l.gettingReadyTitle;
    } else if (s.flashRunDry) {
      title = l.dryRun;
    } else if (run.running &&
        (stage == null ||
            stage == 'check' ||
            stage == 'driver' ||
            stage == 'prepare')) {
      title = l.gettingReadyTitle;
      subtitle = l.gettingReadyBody;
    } else if (run.running && stage == 'wait_device') {
      title = l.connectNowTitle(name);
      subtitle = l.waitingForDevice(name);
    } else {
      title = l.installingTitle;
      subtitle = run.running ? l.keepConnected : null;
    }
    return StepPage(
      title: title,
      subtitle: subtitle,
      children: [
        // The device is plugged in now: macOS may ask to allow it, and its
        // download mode doesn't wait long.
        if (run.running &&
            stage == 'wait_device' &&
            s.host == 'macos' &&
            s.plan?.connectFirst == false) ...[
          MacAccessoryNotice(name),
          const SizedBox(height: 12),
        ],
        if (driver.running || driver.result != null) ...[
          RunView(driver),
          if (replaced)
            Notice(
              key: const ValueKey('driver-replaced'),
              icon: Icons.check_circle,
              title: l.driverReplaced,
              body: l.driverReplacedBody,
              color: Colors.green,
            ),
          const SizedBox(height: 12),
        ],
        // Once its driver was replaced, that install's error is dealt with.
        if (!driver.running && !replaced)
          RunView(
            run,
            idleText: l.ready,
            errorExtra: (e) => e.code == 'full_install_needed'
                ? l.fullInstallNeededBody
                : null,
            errorAction: (e) => switch (e.code) {
              'full_install_needed' => FilledButton(
                key: const ValueKey('switch-to-full'),
                onPressed: s.busy ? null : s.switchToFullInstall,
                child: Text(l.switchToFull),
              ),
              'other_driver' => FilledButton(
                key: const ValueKey('replace-driver'),
                onPressed: s.busy ? null : () => _replaceDriver(context, s, e),
                child: Text(l.replaceDriver),
              ),
              _ => null,
            },
          ),
        // The device never entered download mode, wasn't the only one there,
        // or was written wrong: the steps again, then Run again (the same
        // confirmed install).
        if (const {
          'device_not_found',
          'more_than_one_device',
          'install_not_verified',
        }.contains(code)) ...[
          const SizedBox(height: 12),
          Text(
            l.downloadModeAgain,
            key: const ValueKey('download-mode-again'),
            style: Theme.of(context).textTheme.titleSmall,
          ),
          const SizedBox(height: 8),
          GuideList(s.plan?.guides.downloadMode ?? const []),
        ],
        if (run.ok)
          Notice(
            key: const ValueKey('install-complete'),
            icon: Icons.check_circle,
            title: s.flashRunDry ? l.dryRunComplete : l.installWritten,
            body: s.flashRunDry
                ? l.dryRunCompleteBody
                : run.result?.data['restarted'] == false
                ? l.installRestartBody
                : l.installWrittenBody,
            color: Colors.green,
          ),
        if (run.ok &&
            !s.flashRunDry &&
            run.result?.data['verified'] == false) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('install-unchecked'),
            icon: Icons.warning_amber_outlined,
            title: l.installUncheckedTitle,
            body: l.installUncheckedBody,
          ),
        ],
        const SizedBox(height: 12),
        Row(
          children: [
            // "Run again" repeats only what was confirmed on Review.
            if ((run.failed || (run.ok && s.flashRunDry)) &&
                s.canRunAgain &&
                !needsFull) ...[
              FilledButton(
                key: const ValueKey('run-again'),
                onPressed: s.runAgain,
                child: Text(l.runAgain),
              ),
              const SizedBox(width: 12),
            ],
            if (!run.running &&
                !driver.running &&
                !(run.ok && !s.flashRunDry))
              OutlinedButton(
                key: const ValueKey('back-to-review'),
                onPressed: () => s.goTo(WizardStep.review),
                child: Text(l.backToReview),
              ),
            if (run.running || driver.running)
              OutlinedButton(
                key: const ValueKey('stop-install'),
                onPressed: () => _stop(context, s),
                child: Text(l.stop),
              ),
          ],
        ),
      ],
    );
  }
}
