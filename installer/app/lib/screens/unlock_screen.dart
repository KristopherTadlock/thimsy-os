import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';

class UnlockScreen extends StatelessWidget {
  const UnlockScreen({super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final guides = s.plan?.guides;
    final route = s.unlockRoute;
    final explain = Notice(
      icon: Icons.lock_open,
      title: l.unlockExplainTitle,
      body: l.unlockExplainBody,
    );
    // The Unisoc T820 unlock: prompted here, run by the engine over the
    // same USB driver as flashing with the bundled, catalog-pinned
    // unlock tool, once the user consents to the erase for this device
    // (and, when a driver conflict is known, to the driver fix).
    if (s.unlockAutomatedHere && s.unlockMethod == 'spd-t820') {
      final deviceName = s.device?.name ?? '';
      final driverConflict = s.driverStatus == 'conflict';
      final canRun =
          !s.unlockRun.running &&
          !s.unlockRun.ok &&
          s.unlockConsentErase &&
          s.unlockConsentModel &&
          (!driverConflict || s.unlockConsentDriverFix);
      return StepPage(
        title: l.unlockTitle,
        children: [
          explain,
          const SizedBox(height: 12),
          Notice(
            icon: Icons.usb,
            title: l.unlockSpdTitle,
            body: l.unlockSpdBody(deviceName),
          ),
          const SizedBox(height: 12),
          Notice(
            icon: Icons.inventory_2_outlined,
            title: l.unlockBundledTitle,
            body: l.unlockBundledBody,
          ),
          if (!s.unlockValidated) ...[
            const SizedBox(height: 12),
            Notice(
              icon: Icons.science_outlined,
              title: l.unlockUnvalidatedTitle,
              body: l.unlockUnvalidatedBody(deviceName),
            ),
          ],
          if (driverConflict) ...[
            const SizedBox(height: 12),
            Notice(
              icon: Icons.usb_off,
              title: l.driverConflictTitle,
              body: s.driverDetail ?? '',
              color: Theme.of(context).colorScheme.error,
            ),
          ],
          CheckboxListTile(
            key: const ValueKey('unlock-consent-erase'),
            contentPadding: EdgeInsets.zero,
            value: s.unlockConsentErase,
            onChanged: s.unlockRun.running
                ? null
                : (v) => s.setUnlockConsentErase(v ?? false),
            title: Text(l.unlockConsentErase(deviceName)),
          ),
          CheckboxListTile(
            key: const ValueKey('unlock-consent-model'),
            contentPadding: EdgeInsets.zero,
            value: s.unlockConsentModel,
            onChanged: s.unlockRun.running
                ? null
                : (v) => s.setUnlockConsentModel(v ?? false),
            title: Text(l.unlockConsentModel(deviceName)),
          ),
          CheckboxListTile(
            key: const ValueKey('unlock-consent-driver-fix'),
            contentPadding: EdgeInsets.zero,
            value: s.unlockConsentDriverFix,
            onChanged: s.unlockRun.running
                ? null
                : (v) => s.setUnlockConsentDriverFix(v ?? false),
            title: Text(l.unlockConsentDriverFix),
          ),
          const SizedBox(height: 12),
          FilledButton.icon(
            key: const ValueKey('run-unlock'),
            onPressed: canRun ? s.startUnlock : null,
            icon: const Icon(Icons.lock_open),
            label: Text(l.unlockButton),
          ),
          const SizedBox(height: 12),
          RunView(s.unlockRun),
          if (s.unlockRun.running)
            Align(
              alignment: AlignmentDirectional.centerStart,
              child: OutlinedButton(
                key: const ValueKey('stop-unlock'),
                onPressed: s.cancelUnlock,
                child: Text(l.stop),
              ),
            ),
          if (s.unlockRun.ok && s.unlockRun.result?.data['verified'] == true)
            Notice(
              icon: Icons.check_circle,
              title: l.unlocked,
              color: Colors.green,
            ),
          if (s.unlockRun.ok && s.unlockRun.result?.data['verified'] != true)
            Notice(
              icon: Icons.help_outline,
              title: l.unlockVerifyTitle,
              body: l.unlockVerifyBody,
            ),
          CheckboxListTile(
            key: const ValueKey('unlock-confirm'),
            contentPadding: EdgeInsets.zero,
            value: s.unlockConfirmed,
            onChanged: (v) => s.setUnlockConfirmed(v ?? false),
            title: Text(s.unlockRun.ok ? l.deviceUnlocked : l.alreadyUnlocked),
          ),
        ],
      );
    }
    if (s.unlockAutomatedHere) {
      return StepPage(
        title: l.unlockTitle,
        children: [
          explain,
          const SizedBox(height: 12),
          GuideList(guides?.unlock ?? const []),
          const SizedBox(height: 12),
          FilledButton.icon(
            key: const ValueKey('run-unlock'),
            onPressed: s.unlockRun.running || s.unlockRun.ok
                ? null
                : s.startUnlock,
            icon: const Icon(Icons.lock_open),
            label: Text(l.unlockButton),
          ),
          const SizedBox(height: 12),
          RunView(s.unlockRun),
          if (s.unlockRun.running)
            Align(
              alignment: AlignmentDirectional.centerStart,
              child: OutlinedButton(
                key: const ValueKey('stop-unlock'),
                onPressed: s.cancelUnlock,
                child: Text(l.stop),
              ),
            ),
          if (s.unlockRun.ok)
            Notice(
              icon: Icons.check_circle,
              title: l.unlocked,
              color: Colors.green,
            ),
          CheckboxListTile(
            contentPadding: EdgeInsets.zero,
            value: s.unlockConfirmed,
            onChanged: (v) => s.setUnlockConfirmed(v ?? false),
            title: Text(l.alreadyUnlocked),
          ),
        ],
      );
    }
    if (route == 'guided' || route == 'automated') {
      // Guided, or automated on another host: the steps are the route here.
      return StepPage(
        title: l.unlockTitle,
        subtitle: l.unlockGuidedSubtitle,
        children: [
          explain,
          const SizedBox(height: 12),
          GuideList(guides?.unlock ?? const []),
          CheckboxListTile(
            key: const ValueKey('unlock-confirm'),
            contentPadding: EdgeInsets.zero,
            value: s.unlockConfirmed,
            onChanged: (v) => s.setUnlockConfirmed(v ?? false),
            title: Text(l.deviceUnlocked),
          ),
        ],
      );
    }
    return StepPage(title: l.unlockTitle, children: [Text(l.noUnlockNeeded)]);
  }
}
