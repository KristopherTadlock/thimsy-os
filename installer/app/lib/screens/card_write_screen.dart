import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../engine/engine.dart';
import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';

/// Writing the card: one line per engine stage so far (titles from the
/// engine), the current one with its progress, the engine's prompts, Stop,
/// and on a failure the error with what to do next.
class CardWriteScreen extends StatelessWidget {
  const CardWriteScreen({super.key});

  /// Stop: once the card is being written, asks first.
  Future<void> _stop(BuildContext context, AppState s) async {
    if (s.stopNeedsConfirmation &&
        !await confirmStopWrite(context, keep: s.cardRunKeep == true)) {
      return;
    }
    await s.cancelCardWrite();
  }

  /// The buttons for what went wrong (see the design's error table).
  Widget? _errorActions(AppLocalizations l, AppState s, ErrorEvent e) {
    // Review asks for the confirmation again; a card that went away or
    // changed meanwhile is chosen again first.
    Widget tryAgain() => FilledButton(
      key: const ValueKey('card-try-again'),
      onPressed: s.busy
          ? null
          : () => s.goTo(s.drive == null ? WizardStep.card : WizardStep.review),
      child: Text(l.tryAgain),
    );
    Widget another({bool filled = false}) {
      void onPressed() => s.goTo(WizardStep.card);
      final child = Text(l.chooseAnotherCard);
      const key = ValueKey('choose-another-card');
      return filled
          ? FilledButton(
              key: key,
              onPressed: s.busy ? null : onPressed,
              child: child,
            )
          : OutlinedButton(
              key: key,
              onPressed: s.busy ? null : onPressed,
              child: child,
            );
    }

    final List<Widget> buttons = switch (e.code) {
      'drive_changed' => [
        FilledButton(
          key: const ValueKey('choose-card-again'),
          onPressed: s.busy ? null : () => s.goTo(WizardStep.card),
          child: Text(l.chooseCardAgain),
        ),
      ],
      'drive_too_small' || 'drive_fake_capacity' => [another(filled: true)],
      'write_failed' || 'verify_failed' => [tryAgain(), another()],
      // A release this installer can't use: trying again fails the same.
      'bad_package' => const <Widget>[],
      _ => [tryAgain()],
    };
    if (buttons.isEmpty) return null;
    return Wrap(spacing: 8, runSpacing: 8, children: buttons);
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final scheme = Theme.of(context).colorScheme;
    final run = s.cardRun;
    final stages = run.stages;
    final e = run.error;
    // "System · 412 MB of 580 MB" for the part being written.
    final label = run.label;
    final counts = l.cardProgress(
      formatBytes(run.progressDone),
      formatBytes(run.progressTotal),
    );
    final progress = label == null
        ? null
        : run.progressTotal > 0
        ? '$label · $counts'
        : label;
    final planLines = [
      for (final line in (run.result?.data['plan'] as List?) ?? const [])
        '$line',
    ];
    return StepPage(
      title: s.cardRunDry ? l.dryRun : l.writeTitle,
      subtitle: run.running && !s.cardRunDry ? l.writeKeepCard : null,
      children: [
        if (run.prompt != null) ...[
          Notice(
            key: const ValueKey('prompt'),
            icon: Icons.back_hand,
            title: run.prompt!.title,
            body: run.prompt!.body,
            color: scheme.tertiary,
          ),
          const SizedBox(height: 12),
        ],
        for (final (i, st) in stages.indexed)
          _StageLine(
            key: ValueKey('card-stage-${st.stage}'),
            title: st.title,
            state: i < stages.length - 1 || run.ok
                ? _LineState.done
                : run.running
                ? _LineState.current
                : _LineState.failed,
            fraction: run.fraction,
            progress: progress,
          ),
        if (stages.isEmpty && run.running) const LinearProgressIndicator(),
        // not_enough_space opens the space dialog instead.
        if (e != null && e.code != 'not_enough_space') ...[
          const SizedBox(height: 12),
          ErrorNotice(
            key: const ValueKey('run-error'),
            error: e,
            run: run,
            action: _errorActions(l, s, e),
          ),
          // Without the drive watch the wiped card isn't found again, and
          // Try again would ask for the card.
          if (!run.running && s.drivesError != null) ...[
            const SizedBox(height: 12),
            DrivesErrorNotice(s),
          ],
        ],
        if (run.ok) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('card-written'),
            icon: Icons.check_circle,
            title: s.cardRunDry ? l.cardDryRunDone : l.cardWritten,
            color: Colors.green,
          ),
          if (s.cardRunDry && planLines.isNotEmpty) ...[
            const SizedBox(height: 12),
            Container(
              key: const ValueKey('card-plan-lines'),
              width: double.infinity,
              padding: const EdgeInsets.all(8),
              color: scheme.surfaceContainerHighest,
              child: SelectableText(
                planLines.join('\n'),
                textDirection: TextDirection.ltr,
                style: const TextStyle(fontFamily: 'monospace', fontSize: 12),
              ),
            ),
          ],
        ],
        if (run.log.isNotEmpty) ...[
          const SizedBox(height: 12),
          ExpansionTile(
            title: Text(l.details),
            tilePadding: EdgeInsets.zero,
            children: [
              Container(
                width: double.infinity,
                constraints: const BoxConstraints(maxHeight: 240),
                padding: const EdgeInsets.all(8),
                color: scheme.surfaceContainerHighest,
                child: SingleChildScrollView(
                  reverse: true,
                  child: SelectableText(
                    run.log.join('\n'),
                    textDirection: TextDirection.ltr,
                    style: const TextStyle(
                      fontFamily: 'monospace',
                      fontSize: 12,
                    ),
                  ),
                ),
              ),
            ],
          ),
        ],
        const SizedBox(height: 12),
        Row(
          children: [
            if (run.running)
              OutlinedButton(
                key: const ValueKey('stop-write'),
                onPressed: () => _stop(context, s),
                child: Text(l.stop),
              )
            else if (!(run.ok && !s.cardRunDry))
              OutlinedButton(
                key: const ValueKey('back-to-review'),
                onPressed: () => s.goTo(WizardStep.review),
                child: Text(l.backToReview),
              ),
          ],
        ),
      ],
    );
  }
}

enum _LineState { done, current, failed }

class _StageLine extends StatelessWidget {
  final String title;
  final _LineState state;
  final double? fraction;
  final String? progress;
  const _StageLine({
    super.key,
    required this.title,
    required this.state,
    this.fraction,
    this.progress,
  });

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final t = Theme.of(context).textTheme;
    final icon = switch (state) {
      _LineState.done => const Icon(Icons.check_circle, color: Colors.green),
      _LineState.current => Icon(
        Icons.radio_button_checked,
        color: scheme.primary,
      ),
      _LineState.failed => Icon(Icons.error, color: scheme.error),
    };
    final current = state == _LineState.current;
    return Padding(
      padding: const EdgeInsets.symmetric(vertical: 6),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          icon,
          const SizedBox(width: 12),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(
                  title,
                  style: current ? t.titleMedium : t.bodyLarge,
                ),
                if (current) ...[
                  const SizedBox(height: 6),
                  LinearProgressIndicator(value: fraction),
                  if (progress != null)
                    Padding(
                      padding: const EdgeInsets.only(top: 4),
                      child: Text(progress!, style: t.bodySmall),
                    ),
                ],
              ],
            ),
          ),
        ],
      ),
    );
  }
}
