import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../engine/engine.dart';
import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';
import '../widgets/free_up_space.dart';

/// The card is ready: what to do with it (from the engine's guides: which
/// slot, how to start the device, the first start), what to know (getting
/// back to Android, it starts only on this model), and Write another card.
class CardDoneScreen extends StatelessWidget {
  const CardDoneScreen({super.key});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final scheme = Theme.of(context).colorScheme;
    final guides = s.cardGuides;
    // The write's own steps say how to eject a card it couldn't; the
    // plan's say to take it out, so their first step becomes the eject.
    final ejectFirst = !s.cardEjected && !s.cardGuidesFromWrite;
    final steps = ejectFirst
        ? [
            GuideStep(l.notEjectedBody, ''),
            ...guides.insert.skip(1),
            ...guides.boot,
            ...guides.firstBoot,
          ]
        : guides.steps;
    return StepPage(
      title: l.cardReadyTitle,
      children: [
        if (!s.cardEjected) ...[
          Notice(
            key: const ValueKey('not-ejected'),
            icon: Icons.eject,
            title: l.notEjected,
            body: ejectFirst ? null : l.notEjectedBody,
            color: scheme.tertiary,
          ),
          const SizedBox(height: 12),
        ],
        GuideList(steps, key: const ValueKey('card-steps')),
        if (guides.notes.isNotEmpty) ...[
          const SizedBox(height: 16),
          Text(l.cardNotes, style: Theme.of(context).textTheme.titleMedium),
          const SizedBox(height: 8),
          for (final n in guides.notes)
            Padding(
              padding: const EdgeInsets.only(bottom: 6),
              child: Text(
                '• ${[n.title, n.body].where((x) => x.isNotEmpty).join(' ')}',
              ),
            ),
        ],
        const SizedBox(height: 24),
        Align(
          alignment: AlignmentDirectional.centerStart,
          child: FilledButton.icon(
            key: const ValueKey('write-another'),
            onPressed: s.busy ? null : s.writeAnother,
            icon: const Icon(Icons.sd_card),
            label: Text(l.writeAnother),
          ),
        ),
        // Files are left on this computer only when a copy was kept.
        if (s.cardCopyKept) ...[
          const SizedBox(height: 24),
          const FreeUpSection(),
        ],
      ],
    );
  }
}
