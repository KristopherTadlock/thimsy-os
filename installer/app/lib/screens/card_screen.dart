import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../engine/engine.dart';
import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';

/// Choose the microSD card: a live list of the cards and USB drives the
/// engine lists (never the computer's own disks). Write-protected and too
/// small drives can't be picked.
class CardScreen extends StatelessWidget {
  const CardScreen({super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final scheme = Theme.of(context).colorScheme;
    final error = s.drivesError;
    final picked = s.pickedDrive;
    final minBytes = s.cardPlan?.minBytes ?? s.linuxDevice?.minBytes ?? 0;
    return StepPage(
      title: l.cardTitle,
      subtitle: l.cardSubtitle,
      children: [
        if (s.driveLost) ...[
          Notice(
            key: const ValueKey('drive-lost'),
            icon: Icons.sd_card_alert,
            title: l.driveChanged,
            color: scheme.tertiary,
          ),
          const SizedBox(height: 12),
        ],
        if (error != null) ...[
          ErrorNotice(
            key: const ValueKey('drives-error'),
            icon: Icons.sd_card_alert,
            title: l.drivesStopped,
            error: error,
            action: TextButton(
              key: const ValueKey('drives-retry'),
              onPressed: s.restartDrives,
              child: Text(l.tryAgain),
            ),
          ),
          const SizedBox(height: 12),
        ],
        if (s.drives.isEmpty && error == null)
          Padding(
            key: const ValueKey('no-card'),
            padding: const EdgeInsets.symmetric(vertical: 32),
            child: Column(
              children: [
                Icon(Icons.sd_card_outlined, size: 56, color: scheme.outline),
                const SizedBox(height: 12),
                Text(
                  l.cardNone,
                  style: Theme.of(context).textTheme.titleMedium,
                  textAlign: TextAlign.center,
                ),
                const SizedBox(height: 4),
                Text(l.cardSubtitle, textAlign: TextAlign.center),
              ],
            ),
          ),
        for (final d in s.drives)
          DriveTile(
            drive: d,
            minBytes: minBytes,
            selected:
                picked != null &&
                picked.id == d.id &&
                picked.fingerprint == d.fingerprint,
            onTap: d.refused == null && !s.busy
                ? () => s.selectDrive(d.id)
                : null,
          ),
        const SizedBox(height: 8),
        SwitchListTile(
          key: const ValueKey('drives-show-all'),
          contentPadding: EdgeInsets.zero,
          title: Text(l.drivesShowAll),
          subtitle: Text(l.drivesShowAllHelp),
          value: s.drivesShowAll,
          onChanged: s.busy ? null : s.setDrivesShowAll,
        ),
      ],
    );
  }
}

/// One drive: what it is, its size, its maker, the volumes on it now, and
/// why it can't be picked or needs the typed confirmation.
class DriveTile extends StatelessWidget {
  final DriveInfo drive;

  /// The chosen device's smallest card, for "Too small: needs …".
  final int minBytes;
  final bool selected;
  final VoidCallback? onTap;
  const DriveTile({
    super.key,
    required this.drive,
    required this.minBytes,
    required this.selected,
    required this.onTap,
  });

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final scheme = Theme.of(context).colorScheme;
    final d = drive;
    final refusal = switch (d.refused) {
      'read_only' => l.driveReadOnly,
      'too_small' => l.driveTooSmall(formatBytes(minBytes)),
      null => null,
      _ => l.errTitleUnknown,
    };
    final lines = [
      if (d.product.isNotEmpty) d.product,
      if (d.labels.isNotEmpty) l.driveLabels(d.labels.join(', ')),
      if (d.mounted.isNotEmpty) l.driveMounted(d.mounted.join(', ')),
      if (d.library != null) l.driveHasLibrary,
      ?refusal,
      if (refusal == null && d.typed) l.driveTyped,
    ];
    return Card(
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(12),
        side: BorderSide(
          color: selected ? scheme.primary : scheme.outlineVariant,
          width: selected ? 2 : 1,
        ),
      ),
      child: ListTile(
        key: ValueKey('drive-${d.id}'),
        enabled: d.refused == null,
        selected: selected,
        onTap: onTap,
        leading: Icon(
          selected ? Icons.radio_button_checked : Icons.radio_button_unchecked,
        ),
        title: Text(
          '${driveKindLabel(l, d.kind)} · ${formatBytes(d.bytes)}',
        ),
        subtitle: lines.isEmpty ? null : Text(lines.join('\n')),
        trailing: Icon(switch (d.kind) {
          'card' => Icons.sd_card,
          'usb_flash' || 'usb_disk' => Icons.usb,
          _ => Icons.storage,
        }),
      ),
    );
  }
}
