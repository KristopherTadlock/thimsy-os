import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';
import '../widgets/free_up_space.dart';

class DoneScreen extends StatelessWidget {
  const DoneScreen({super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final job = s.job;
    return StepPage(
      title: s.device?.linux == true
          ? l.stepDone
          : s.exportOnly
          ? l.imageReadyTitle
          : l.doneInstalledTitle,
      children: [
        if (s.device?.linux == true)
          // What Done may claim depends on what actually ran: a card
          // that still needs its BL31 is not ready, and storage/preseed
          // alone wrote no card at all.
          if (s.cardRun.ok && !s.cardRunDry)
            if (s.cardRun.result?.data['bl31_swap_required'] == true)
              Notice(
                key: const ValueKey('linux-done'),
                icon: Icons.warning_amber_outlined,
                title: l.linuxDoneBl31Title,
                body: l.linuxDoneBl31Body,
                color: Theme.of(context).colorScheme.error,
              )
            else
              Notice(
                key: const ValueKey('linux-done'),
                icon: Icons.celebration,
                title: l.allDone,
                // A kept library is not formatted at the first boot.
                body: s.cardRun.result?.data['games_adopted'] == true
                    ? adoptedText(l, s.cardRun.result?.data)
                    : l.linuxDoneBody,
                color: Colors.green,
              )
          else
            Notice(
              key: const ValueKey('linux-done'),
              icon: Icons.folder_copy_outlined,
              title: l.linuxDoneNoCardTitle,
              body: l.linuxDoneNoCardBody,
            )
        else if (s.exportOnly)
          Notice(
            key: const ValueKey('finish-on-windows'),
            icon: Icons.desktop_windows,
            title: otherPcText(l, s.host, l.finishOnWindows),
            body:
                '${needsWindowsText(l, s.device)}\n\n${l.finishOnWindowsBody}',
          )
        else ...[
          Notice(
            icon: Icons.celebration,
            title: l.allDone,
            body: l.allDoneBody,
            color: Colors.green,
          ),
          // Before "Delete backups…" below: an older one may be the only
          // backup that holds anything.
          if (s.backupBlank) ...[
            const SizedBox(height: 12),
            Notice(
              key: const ValueKey('backup-blank'),
              icon: Icons.warning_amber_outlined,
              title: l.backupBlankTitle,
              body: l.backupBlankBody,
              color: Theme.of(context).colorScheme.error,
            ),
          ],
        ],
        if (s.device?.linux == true && s.storageNotCopied > 0) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('linux-done-incomplete'),
            icon: Icons.warning_amber_outlined,
            title: l.linuxStorageIncomplete('${s.storageNotCopied}'),
            color: Theme.of(context).colorScheme.error,
          ),
        ],
        const SizedBox(height: 16),
        if (job != null) SelectableText(job, textDirection: TextDirection.ltr),
        const SizedBox(height: 12),
        if (job != null)
          Align(
            alignment: AlignmentDirectional.centerStart,
            child: FilledButton.icon(
              onPressed: () =>
                  tryOrSay(context, l.openFailed(job), () => openFolder(job)),
              icon: const Icon(Icons.folder_open),
              label: Text(l.openJobFolder),
            ),
          ),
        if (s.device?.linux != true) ...[
          const SizedBox(height: 24),
          const FreeUpSection(),
        ],
      ],
    );
  }
}
