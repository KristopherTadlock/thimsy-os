import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';

class UnlockScreen extends StatefulWidget {
  const UnlockScreen({super.key});

  @override
  State<UnlockScreen> createState() => _UnlockScreenState();
}

class _UnlockScreenState extends State<UnlockScreen> {
  final _componentDir = TextEditingController();
  bool _componentDirSeeded = false;

  @override
  void dispose() {
    _componentDir.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    if (!_componentDirSeeded) {
      _componentDirSeeded = true;
      _componentDir.text = s.unlockComponentDir;
    }
    final guides = s.plan?.guides;
    final route = s.unlockRoute;
    final explain = Notice(
      icon: Icons.lock_open,
      title: l.unlockExplainTitle,
      body: l.unlockExplainBody,
    );
    // The Unisoc T820 unlock: prompted here, run by the engine over the
    // same USB driver as flashing, once the user consents to the erase
    // for this device and (until the tool is pinned) chooses the folder
    // holding the external unlock tool.
    if (s.unlockAutomatedHere && s.unlockMethod == 'spd-t820') {
      final deviceName = s.device?.name ?? '';
      final pinned = guides?.unlockComponentPinned ?? false;
      final canRun =
          !s.unlockRun.running &&
          !s.unlockRun.ok &&
          s.unlockConsentErase &&
          (pinned || s.unlockComponentDir.trim().isNotEmpty);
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
          if (!pinned) ...[
            const SizedBox(height: 12),
            Text(
              l.unlockComponentTitle,
              style: Theme.of(context).textTheme.titleSmall,
            ),
            const SizedBox(height: 4),
            Text(l.unlockComponentBody),
            const SizedBox(height: 8),
            Row(
              children: [
                Expanded(
                  child: TextField(
                    key: const ValueKey('unlock-component-dir'),
                    controller: _componentDir,
                    decoration: InputDecoration(
                      labelText: l.unlockComponentTitle,
                      border: const OutlineInputBorder(),
                    ),
                    onChanged: s.setUnlockComponentDir,
                  ),
                ),
                const SizedBox(width: 8),
                OutlinedButton(
                  key: const ValueKey('unlock-component-choose'),
                  onPressed: () async {
                    final dir = await pickDirectory();
                    if (dir != null) {
                      _componentDir.text = dir;
                      s.setUnlockComponentDir(dir);
                    }
                  },
                  child: Text(l.changeFolder),
                ),
              ],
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
