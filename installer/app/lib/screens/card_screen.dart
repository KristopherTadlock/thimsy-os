import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../engine/engine.dart';
import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';

/// Choose the microSD card: a live list of the SD card slots and USB card
/// readers the engine finds, empty ones too (never the computer's own
/// disks, USB flash drives or external disks: OA-61). Empty slots,
/// devices that don't answer, write-protected and too small cards can't be
/// picked. "My card isn't listed" says what to try.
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
          DrivesErrorNotice(s),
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
        const CardHelp(),
      ],
    );
  }
}

/// "My card isn't listed": what to try, in order.
class CardHelp extends StatelessWidget {
  const CardHelp({super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final steps = [
      l.cardHelpInsert,
      l.cardHelpReinsert,
      l.cardHelpReader,
      l.cardHelpNoCard,
      l.cardHelpSdOnly,
      l.cardHelpMac,
    ];
    return ExpansionTile(
      key: const ValueKey('card-help'),
      tilePadding: EdgeInsets.zero,
      childrenPadding: const EdgeInsets.only(bottom: 8),
      leading: const Icon(Icons.help_outline),
      title: Text(l.cardHelpTitle),
      expandedCrossAxisAlignment: CrossAxisAlignment.start,
      children: [
        for (final (i, step) in steps.indexed)
          ListTile(
            key: ValueKey('card-help-$i'),
            dense: true,
            contentPadding: EdgeInsets.zero,
            leading: CircleAvatar(radius: 12, child: Text('${i + 1}')),
            title: Text(step),
          ),
      ],
    );
  }
}

/// One drive: what it is, its size, its maker, the volumes on it now, and
/// why it can't be picked (no card in it, not answering, write-protected,
/// too small) or needs the typed confirmation (a USB device that may not be
/// a card reader, a large card, other volumes on it).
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
      'system' => l.driveSystem,
      'not_responding' => l.driveNotResponding,
      'no_card' => l.driveNoCard,
      'read_only' => l.driveReadOnly,
      'too_small' => l.driveTooSmall(formatBytes(minBytes)),
      null => null,
      _ => l.errTitleUnknown,
    };
    // Why it didn't answer, in the user's language. The host's own words
    // (`d.problem`) aren't shown: they may be in another language.
    final problem = switch (d.probe) {
      'timeout' => l.driveProbeTimeout,
      'error' => l.driveProbeError,
      _ => null,
    };
    final lines = [
      if (d.product.isNotEmpty) d.product,
      if (d.labels.isNotEmpty) l.driveLabels(d.labels.join(', ')),
      if (d.mounted.isNotEmpty) l.driveMounted(d.mounted.join(', ')),
      if (d.library != null) l.driveHasLibrary,
      ?refusal,
      ?problem,
      if (refusal == null && d.unsure) l.driveMaybeNote,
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
          [
            driveKindLabel(l, d),
            if (d.media && d.bytes > 0) formatBytes(d.bytes),
          ].join(' · '),
        ),
        subtitle: lines.isEmpty ? null : Text(lines.join('\n')),
        trailing: Icon(
          d.refused == 'not_responding'
              ? Icons.sd_card_alert
              : d.empty
              ? Icons.sd_card_outlined
              : d.unsure
              ? Icons.usb
              : Icons.sd_card,
        ),
      ),
    );
  }
}
