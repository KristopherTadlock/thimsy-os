import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';

/// What will be downloaded for the card: the release's parts, the device's
/// firmware (each file with where it comes from and its licence), optional
/// packs and the total. Advanced: keep a copy on this computer.
class ContentsScreen extends StatelessWidget {
  const ContentsScreen({super.key});

  Future<void> _changeFolder(AppState s) async {
    final dir = await pickDirectory();
    if (dir != null) s.setWorkspace(dir);
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final scheme = Theme.of(context).colorScheme;
    final t = Theme.of(context).textTheme;
    final error = s.cardPlanError;
    if (error != null) {
      return StepPage(
        title: l.contentsTitle,
        children: [
          ErrorNotice(
            key: const ValueKey('contents-error'),
            title: l.contentsError,
            error: errorEventOf(error),
            action: OutlinedButton(
              onPressed: s.loadCardPlan,
              child: Text(l.tryAgain),
            ),
          ),
        ],
      );
    }
    final plan = s.cardPlan;
    if (plan == null) return const Center(child: CircularProgressIndicator());
    final partsBytes = plan.parts.fold<int>(0, (n, p) => n + p.downloadBytes);
    final fw = plan.firmware;
    final space = plan.space;
    return StepPage(
      title: l.contentsTitle,
      children: [
        if (plan.untested) ...[
          Notice(
            key: const ValueKey('untested-notice'),
            icon: Icons.science_outlined,
            title: l.untestedTitle,
            body: l.untestedBody,
            color: scheme.tertiary,
          ),
          const SizedBox(height: 12),
        ],
        if (!plan.installable) ...[
          Notice(
            key: const ValueKey('plan-not-installable'),
            icon: Icons.block,
            title: plan.reason ?? l.linuxNotOffered,
            color: scheme.error,
          ),
          const SizedBox(height: 12),
        ],
        Card(
          child: ExpansionTile(
            key: const ValueKey('contents-parts'),
            leading: const Icon(Icons.sd_card),
            title: Text(l.contentsRelease(plan.release, plan.deviceName)),
            subtitle: Text(
              '${formatBytes(partsBytes)} · '
              '${l.contentsParts(plan.parts.map((p) => p.title).join(', '))}',
            ),
            children: [
              for (final p in plan.parts)
                ListTile(
                  key: ValueKey('part-${p.name}'),
                  dense: true,
                  title: Text(p.title),
                  trailing: Text(formatBytes(p.downloadBytes)),
                ),
            ],
          ),
        ),
        Card(
          child: ExpansionTile(
            key: const ValueKey('contents-firmware'),
            leading: const Icon(Icons.memory),
            title: Text(l.contentsFirmware(fw.sources.join(', '))),
            subtitle: Text(
              '${formatBytes(fw.bytes)} · ${l.contentsFiles('${fw.files}')}',
            ),
            children: [
              for (final f in fw.list)
                ListTile(
                  dense: true,
                  title: Text(f.path, textDirection: TextDirection.ltr),
                  subtitle: Text(
                    [
                      f.purpose,
                      f.source,
                      f.licence,
                    ].where((x) => x.isNotEmpty).join(' · '),
                  ),
                  trailing: Text(formatBytes(f.bytes)),
                ),
            ],
          ),
        ),
        if (plan.packs.isNotEmpty) ...[
          const SizedBox(height: 12),
          Text(l.packsTitle, style: t.titleMedium),
          for (final pack in plan.packs)
            SwitchListTile(
              key: ValueKey('pack-${pack.id}'),
              contentPadding: EdgeInsets.zero,
              title: Text(pack.name),
              subtitle: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(
                    [
                      pack.summary,
                      if (pack.downloadBytes > 0)
                        formatBytes(pack.downloadBytes),
                    ].where((x) => x.isNotEmpty).join(' · '),
                  ),
                  // Why it is always on, or why it can't be added.
                  if (pack.note != null)
                    Text(
                      pack.note!,
                      key: ValueKey('pack-note-${pack.id}'),
                      style: TextStyle(
                        color: pack.fits ? null : scheme.error,
                      ),
                    ),
                ],
              ),
              // A default pack is always on the card; one that doesn't fit
              // can't be turned on.
              value: pack.defaultOn || s.packs.contains(pack.id),
              onChanged: s.busy || !pack.switchable
                  ? null
                  : (v) => s.setPack(pack.id, v),
            ),
        ],
        const SizedBox(height: 16),
        Text(
          s.keepCopy
              ? l.contentsTotalKeep(formatBytes(plan.downloadBytes))
              : l.contentsTotal(formatBytes(plan.downloadBytes)),
          key: const ValueKey('contents-total'),
          style: t.titleMedium,
        ),
        if (plan.minBytes > 0) ...[
          const SizedBox(height: 4),
          Text(
            l.contentsCardSize(
              formatBytes(plan.minBytes),
              formatBytes(
                plan.recommendedBytes > 0
                    ? plan.recommendedBytes
                    : plan.minBytes,
              ),
            ),
          ),
        ],
        const SizedBox(height: 8),
        ExpansionTile(
          key: const ValueKey('contents-advanced'),
          tilePadding: EdgeInsets.zero,
          title: Text(l.advanced),
          initiallyExpanded: s.keepCopy,
          children: [
            SwitchListTile(
              key: const ValueKey('keep-copy'),
              contentPadding: EdgeInsets.zero,
              title: Text(l.keepCopy),
              subtitle: Text(l.keepCopyHelp),
              value: s.keepCopy,
              onChanged: s.busy ? null : s.setKeepCopy,
            ),
            if (s.keepCopy) ...[
              Row(
                children: [
                  Expanded(
                    child: SelectableText(
                      s.workspace.trim().isEmpty ? '—' : s.workspace,
                      key: const ValueKey('keep-copy-folder'),
                      textDirection: TextDirection.ltr,
                    ),
                  ),
                  TextButton(
                    key: const ValueKey('keep-copy-change'),
                    onPressed: s.busy ? null : () => _changeFolder(s),
                    child: Text(l.changeFolder),
                  ),
                ],
              ),
              if (space != null)
                Padding(
                  padding: const EdgeInsets.only(top: 4, bottom: 8),
                  child: Text(
                    l.spaceSummary(
                      formatBytes(space.need),
                      formatBytes(space.free),
                      driveOf(s.workspace),
                    ),
                    key: const ValueKey('keep-copy-space'),
                    style: TextStyle(color: space.ok ? null : scheme.error),
                  ),
                )
              else if (s.cardPlanLoading)
                Padding(
                  padding: const EdgeInsets.only(top: 4, bottom: 8),
                  child: Text(l.spaceChecking),
                ),
            ],
          ],
        ),
      ],
    );
  }
}
