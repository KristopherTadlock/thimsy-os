import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../engine/engine.dart';
import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';

/// Review for a Linux card: the device, the card, the downloads, what is
/// erased and what is kept, then Write (after a confirmation that names
/// the card, and for a risky drive needs its size typed).
class CardReviewScreen extends StatelessWidget {
  const CardReviewScreen({super.key});

  Future<void> _write(BuildContext context, AppState s) async {
    final d = s.drive;
    if (d == null) return;
    // A dry run writes nothing and asks for no permission.
    if (s.cardDryRun) {
      s.writeCard();
      return;
    }
    final library = s.cardLibrary;
    final confirmed = await showConfirmWriteDialog(
      context,
      drive: d,
      keep: library != null && s.keepLibrary,
      erasesLibrary: library != null && !s.keepLibrary,
    );
    if (confirmed != null && context.mounted) {
      s.writeCard(confirmSize: confirmed.typedGb);
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final scheme = Theme.of(context).colorScheme;
    final plan = s.cardPlan;
    final d = s.drive;
    final library = s.cardLibrary;
    final deviceName = plan?.deviceName ?? s.linuxProduct?.name ?? '—';
    Widget row(String k, String v, {Key? key}) => Padding(
      key: key,
      padding: const EdgeInsets.symmetric(vertical: 4),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          SizedBox(width: 160, child: Text(k)),
          Expanded(child: SelectableText(v)),
        ],
      ),
    );
    return StepPage(
      title: l.reviewTitle,
      children: [
        row(l.rowDevice, deviceName),
        row(
          l.rowCard,
          d == null ? '—' : describeDrive(l, d),
          key: const ValueKey('row-card'),
        ),
        row(
          l.rowDownloads,
          plan == null ? '—' : formatBytes(plan.downloadBytes),
        ),
        // The extras on the card, a default one too.
        if (plan != null && plan.packs.any((p) => p.on))
          row(
            l.packsTitle,
            plan.packs.where((p) => p.on).map((p) => p.name).join(', '),
            key: const ValueKey('row-packs'),
          ),
        if (d == null) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('drive-lost'),
            icon: Icons.sd_card_alert,
            title: l.driveChanged,
            color: scheme.tertiary,
            action: TextButton(
              key: const ValueKey('choose-card-again'),
              onPressed: () => s.goTo(WizardStep.card),
              child: Text(l.chooseCardAgain),
            ),
          ),
        ],
        const SizedBox(height: 16),
        if (library != null) ...[
          Notice(
            key: const ValueKey('library-found'),
            icon: Icons.sports_esports,
            title: l.libraryFound(
              formatBytes(library.bytes),
              library.label.isEmpty ? '—' : library.label,
            ),
            color: scheme.tertiary,
          ),
          RadioGroup<bool>(
            groupValue: s.keepLibrary,
            onChanged: (v) => s.setKeepLibrary(v ?? true),
            child: Column(
              children: [
                RadioListTile<bool>(
                  key: const ValueKey('keep-library'),
                  contentPadding: EdgeInsets.zero,
                  value: true,
                  title: Text(l.keepLibrary),
                ),
                RadioListTile<bool>(
                  key: const ValueKey('erase-library'),
                  contentPadding: EdgeInsets.zero,
                  value: false,
                  title: Text(l.eraseLibrary),
                ),
              ],
            ),
          ),
        ],
        if (library == null || !s.keepLibrary)
          Notice(
            key: const ValueKey('erase-card'),
            icon: Icons.warning_amber,
            title: library == null ? l.eraseCard : l.eraseCardLibrary,
            color: scheme.error,
          ),
        Notice(
          key: const ValueKey('device-untouched'),
          icon: Icons.check_circle_outline,
          title: l.deviceUntouched(deviceName),
          color: Colors.green,
        ),
        ExpansionTile(
          tilePadding: EdgeInsets.zero,
          title: Text(l.advanced),
          children: [
            SwitchListTile(
              key: const ValueKey('dry-run'),
              contentPadding: EdgeInsets.zero,
              title: Text(l.dryRun),
              subtitle: Text(l.cardDryRunHelp),
              value: s.cardDryRun,
              onChanged: s.setCardDryRun,
            ),
            SwitchListTile(
              key: const ValueKey('verify-card'),
              contentPadding: EdgeInsets.zero,
              title: Text(l.verifyCard),
              value: s.verifyCard,
              onChanged: s.setVerifyCard,
            ),
          ],
        ),
        const SizedBox(height: 16),
        Align(
          alignment: AlignmentDirectional.centerStart,
          child: FilledButton.icon(
            key: const ValueKey('write-button'),
            style: FilledButton.styleFrom(
              padding: const EdgeInsets.symmetric(horizontal: 32, vertical: 20),
            ),
            onPressed: s.canWriteCard ? () => _write(context, s) : null,
            icon: const Icon(Icons.sd_card),
            label: Text(s.cardDryRun ? l.startDryRun : l.writeButton),
          ),
        ),
      ],
    );
  }
}

/// The user's Write in [showConfirmWriteDialog]: [typedGb] is the size in
/// GB they typed for a drive the engine marks `typed` (null for the rest).
typedef ConfirmedWrite = ({int? typedGb});

/// "Erase this card and write Thimsy Linux?" (or, keeping its games drive,
/// "Write Thimsy Linux to this card?"), naming the card; [erasesLibrary]
/// when a games drive on it is erased too. For a drive the engine marks
/// `typed`, Write stays off until its size in GB is typed. Null when the
/// user didn't choose Write.
Future<ConfirmedWrite?> showConfirmWriteDialog(
  BuildContext context, {
  required DriveInfo drive,
  required bool keep,
  bool erasesLibrary = false,
}) => showDialog<ConfirmedWrite>(
  context: context,
  builder: (ctx) => _ConfirmWriteDialog(
    drive: drive,
    keep: keep,
    erasesLibrary: erasesLibrary,
  ),
);

class _ConfirmWriteDialog extends StatefulWidget {
  final DriveInfo drive;
  final bool keep;
  final bool erasesLibrary;
  const _ConfirmWriteDialog({
    required this.drive,
    required this.keep,
    required this.erasesLibrary,
  });

  @override
  State<_ConfirmWriteDialog> createState() => _ConfirmWriteDialogState();
}

class _ConfirmWriteDialogState extends State<_ConfirmWriteDialog> {
  final _typed = TextEditingController();

  @override
  void dispose() {
    _typed.dispose();
    super.dispose();
  }

  bool get _confirmed =>
      !widget.drive.typed || _typed.text.trim() == widget.drive.wholeGb;

  /// What Write answers: the typed size, for a `typed` drive.
  ConfirmedWrite get _answer => (
    typedGb: widget.drive.typed ? int.tryParse(_typed.text.trim()) : null,
  );

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final d = widget.drive;
    final name = describeDrive(l, d);
    return AlertDialog(
      key: const ValueKey('confirm-write'),
      icon: const Icon(Icons.warning_amber),
      title: Text(widget.keep ? l.confirmWriteKeepTitle : l.confirmWriteTitle),
      content: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(
              widget.keep
                  ? l.confirmWriteKeepBody(name)
                  : widget.erasesLibrary
                  ? l.confirmWriteLibraryBody(name)
                  : l.confirmWriteBody(name),
            ),
            if (d.unsure) ...[
              const SizedBox(height: 16),
              Text(
                l.driveMaybeNote,
                key: const ValueKey('confirm-write-unsure'),
              ),
            ],
            if (d.typed) ...[
              const SizedBox(height: 16),
              Text(l.typeSizeToConfirm(d.wholeGb)),
              const SizedBox(height: 8),
              TextField(
                key: const ValueKey('typed-size'),
                controller: _typed,
                autofocus: true,
                keyboardType: TextInputType.number,
                textDirection: TextDirection.ltr,
                decoration: const InputDecoration(
                  border: OutlineInputBorder(),
                ),
                onChanged: (_) => setState(() {}),
              ),
            ],
          ],
        ),
      ),
      actions: [
        TextButton(
          key: const ValueKey('confirm-write-cancel'),
          onPressed: () => Navigator.of(context).pop(),
          child: Text(l.cancel),
        ),
        FilledButton(
          key: const ValueKey('confirm-write-yes'),
          onPressed: _confirmed
              ? () => Navigator.of(context).pop(_answer)
              : null,
          child: Text(l.writeButton),
        ),
      ],
    );
  }
}
