import 'dart:io' show File;

import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../engine/engine.dart';
import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../state/device_search.dart';
import '../widgets/common.dart';
import 'device_screen.dart' show hostNames;

/// Narrowest a product card gets before the grid drops a column.
const _minCardWidth = 220.0;
const _cardGap = 16.0;

/// The Linux half of the Device step: the products of the Linux catalog
/// (only the ones that can get a card, unless "show all"), then the chosen
/// product's variant questions. The answers pick one exact device.
class LinuxDeviceList extends StatefulWidget {
  const LinuxDeviceList({super.key});

  @override
  State<LinuxDeviceList> createState() => _LinuxDeviceListState();
}

class _LinuxDeviceListState extends State<LinuxDeviceList> {
  final _search = TextEditingController();

  @override
  void initState() {
    super.initState();
    _search.addListener(_onSearchChanged);
  }

  @override
  void dispose() {
    _search.removeListener(_onSearchChanged);
    _search.dispose();
    super.dispose();
  }

  void _onSearchChanged() => setState(() {});

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final t = Theme.of(context).textTheme;
    final header = <Widget>[
      Text(l.deviceTitle, style: t.headlineSmall),
      const SizedBox(height: 12),
      const TargetChoice(),
      const SizedBox(height: 12),
      Text(l.runningOn(hostNames[s.host] ?? s.host), style: t.bodyMedium),
      const SizedBox(height: 20),
    ];
    const pad = EdgeInsetsDirectional.fromSTEB(32, 28, 32, 24);
    final error = s.linuxCatalogError;
    if (error != null) {
      return ListView(
        padding: pad,
        children: [
          ...header,
          ErrorNotice(
            key: const ValueKey('linux-catalog-error'),
            title: l.linuxListError,
            error: errorEventOf(error),
            action: OutlinedButton(
              onPressed: s.loadLinuxCatalog,
              child: Text(l.tryAgain),
            ),
          ),
        ],
      );
    }
    final catalog = s.linuxCatalog;
    if (catalog == null) {
      return ListView(
        padding: pad,
        children: [
          ...header,
          const Center(child: CircularProgressIndicator()),
        ],
      );
    }
    final shown = [
      for (final p in catalog.products)
        if ((p.installable || s.linuxShowAll) &&
            productMatches(p, _search.text))
          p,
    ]..sort(_byMakerThenName);
    final product = s.linuxProduct;
    return LayoutBuilder(
      builder: (context, box) {
        final width = box.maxWidth - pad.horizontal;
        return ListView(
          padding: pad,
          children: [
            ...header,
            TextField(
              key: const ValueKey('linux-search'),
              controller: _search,
              decoration: InputDecoration(
                prefixIcon: const Icon(Icons.search),
                hintText: l.deviceSearchHint,
                border: const OutlineInputBorder(),
                suffixIcon: _search.text.isEmpty
                    ? null
                    : IconButton(
                        tooltip: l.deviceSearchClear,
                        icon: const Icon(Icons.close),
                        onPressed: _search.clear,
                      ),
              ),
            ),
            const SizedBox(height: 4),
            SwitchListTile(
              key: const ValueKey('linux-show-all'),
              contentPadding: EdgeInsets.zero,
              title: Text(l.linuxShowAll),
              value: s.linuxShowAll,
              onChanged: s.setLinuxShowAll,
            ),
            const SizedBox(height: 8),
            if (shown.isEmpty)
              _empty(l)
            else
              _grid(s, shown, width),
            if (product != null && product.questions.isNotEmpty) ...[
              const SizedBox(height: 24),
              const Divider(height: 1),
              const SizedBox(height: 16),
              for (final q in product.questions) _question(s, q, width),
            ],
            if (product != null) ..._selection(l, s, product),
          ],
        );
      },
    );
  }

  static int _byMakerThenName(LinuxProduct a, LinuxProduct b) {
    final m = a.maker.toLowerCase().compareTo(b.maker.toLowerCase());
    return m != 0 ? m : a.name.toLowerCase().compareTo(b.name.toLowerCase());
  }

  Widget _empty(AppLocalizations l) {
    final searching = _search.text.trim().isNotEmpty;
    return Padding(
      key: const ValueKey('linux-no-results'),
      padding: const EdgeInsets.symmetric(vertical: 32, horizontal: 16),
      child: Column(
        children: [
          Icon(
            Icons.search_off,
            size: 48,
            color: Theme.of(context).colorScheme.outline,
          ),
          const SizedBox(height: 12),
          Text(
            searching
                ? l.deviceNoMatchTitle(_search.text.trim())
                : l.linuxNoneTitle,
            style: Theme.of(context).textTheme.titleMedium,
            textAlign: TextAlign.center,
          ),
          if (searching) ...[
            const SizedBox(height: 4),
            Text(l.deviceNoMatchBody, textAlign: TextAlign.center),
          ],
        ],
      ),
    );
  }

  Widget _grid(AppState s, List<LinuxProduct> shown, double width) {
    final columns = ((width + _cardGap) / (_minCardWidth + _cardGap))
        .floor()
        .clamp(1, 6);
    final cardWidth = (width - _cardGap * (columns - 1)) / columns;
    return Wrap(
      spacing: _cardGap,
      runSpacing: _cardGap,
      children: [
        for (final p in shown)
          _ProductCard(
            product: p,
            width: cardWidth,
            selected: p.id == s.linuxProductId,
            onTap: p.installable && !s.busy
                ? () => s.selectLinuxProduct(p.id)
                : null,
          ),
      ],
    );
  }

  /// One variant question: its answers side by side, each with its picture
  /// and how to tell.
  Widget _question(AppState s, VariantQuestion q, double width) {
    final t = Theme.of(context).textTheme;
    final cardWidth = width >= 2 * 240 + _cardGap ? 240.0 : width;
    return Padding(
      key: ValueKey('variant-${q.id}'),
      padding: const EdgeInsets.only(bottom: 16),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(q.text, style: t.titleMedium),
          const SizedBox(height: 8),
          Wrap(
            spacing: _cardGap,
            runSpacing: _cardGap,
            children: [
              for (final a in q.answers)
                _AnswerCard(
                  key: ValueKey('variant-${q.id}-${a.value}'),
                  answer: a,
                  width: cardWidth,
                  selected: s.variantAnswers[q.id] == a.value,
                  onTap: s.busy
                      ? null
                      : () => s.setVariantAnswer(q.id, a.value),
                ),
            ],
          ),
        ],
      ),
    );
  }

  /// What the selection still needs, or why its device can't get a card.
  List<Widget> _selection(
    AppLocalizations l,
    AppState s,
    LinuxProduct product,
  ) {
    final scheme = Theme.of(context).colorScheme;
    if (!product.answeredAll(s.variantAnswers)) {
      return [
        Text(
          l.variantAnswerAll,
          key: const ValueKey('variant-answer-all'),
          style: Theme.of(context).textTheme.bodyMedium,
        ),
      ];
    }
    final d = s.linuxDevice;
    if (d != null && d.installable) return const [];
    return [
      const SizedBox(height: 8),
      Notice(
        key: const ValueKey('linux-device-not-offered'),
        icon: Icons.block,
        title: d?.reason ?? l.linuxNotOffered,
        color: scheme.error,
      ),
    ];
  }
}

class _ProductCard extends StatelessWidget {
  final LinuxProduct product;
  final double width;
  final bool selected;
  final VoidCallback? onTap;
  const _ProductCard({
    required this.product,
    required this.width,
    required this.selected,
    required this.onTap,
  });

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final scheme = Theme.of(context).colorScheme;
    final t = Theme.of(context).textTheme;
    final p = product;
    final untested = p.installable &&
        p.devices.where((d) => d.installable).every((d) => d.untested);
    final note = !p.installable
        ? (p.reason ?? l.linuxNotOffered)
        : untested
        ? l.linuxUntested
        : null;
    return SizedBox(
      width: width,
      child: Opacity(
        opacity: p.installable ? 1.0 : 0.6,
        child: Card(
          key: ValueKey('linux-device-${p.id}'),
          clipBehavior: Clip.antiAlias,
          shape: RoundedRectangleBorder(
            borderRadius: BorderRadius.circular(16),
            side: BorderSide(
              color: selected ? scheme.primary : scheme.outlineVariant,
              width: selected ? 2 : 1,
            ),
          ),
          child: InkWell(
            onTap: onTap,
            child: Padding(
              padding: const EdgeInsets.all(16),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Row(
                    children: [
                      Icon(Icons.sd_card, size: 32, color: scheme.primary),
                      const Spacer(),
                      if (selected)
                        Icon(
                          Icons.check_circle,
                          key: ValueKey('linux-selected-${p.id}'),
                          color: scheme.primary,
                        ),
                    ],
                  ),
                  const SizedBox(height: 12),
                  Text(p.name, style: t.titleMedium),
                  if (p.soc.isNotEmpty) Text(p.soc, style: t.bodySmall),
                  if (note != null) ...[
                    const SizedBox(height: 10),
                    Text(
                      note,
                      key: ValueKey('linux-note-${p.id}'),
                      style: t.bodySmall?.copyWith(
                        color: p.installable ? scheme.tertiary : scheme.error,
                      ),
                    ),
                  ],
                ],
              ),
            ),
          ),
        ),
      ),
    );
  }
}

class _AnswerCard extends StatelessWidget {
  final VariantAnswer answer;
  final double width;
  final bool selected;
  final VoidCallback? onTap;
  const _AnswerCard({
    super.key,
    required this.answer,
    required this.width,
    required this.selected,
    required this.onTap,
  });

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final t = Theme.of(context).textTheme;
    final path = answer.picturePath;
    // The engine fetches and checks pictures; until it has, an icon.
    final picture = path == null
        ? Icon(Icons.memory, size: 48, color: scheme.outline)
        : Image.file(
            File(path),
            height: 96,
            fit: BoxFit.contain,
            errorBuilder: (_, _, _) =>
                Icon(Icons.memory, size: 48, color: scheme.outline),
          );
    return SizedBox(
      width: width,
      child: Card(
        clipBehavior: Clip.antiAlias,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(12),
          side: BorderSide(
            color: selected ? scheme.primary : scheme.outlineVariant,
            width: selected ? 2 : 1,
          ),
        ),
        child: InkWell(
          onTap: onTap,
          child: Padding(
            padding: const EdgeInsets.all(12),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Row(
                  children: [
                    Icon(
                      selected
                          ? Icons.radio_button_checked
                          : Icons.radio_button_unchecked,
                      color: selected ? scheme.primary : null,
                    ),
                    const SizedBox(width: 8),
                    Expanded(child: Text(answer.text, style: t.titleSmall)),
                  ],
                ),
                const SizedBox(height: 8),
                Center(child: picture),
                if (answer.howToTell != null) ...[
                  const SizedBox(height: 8),
                  Text(answer.howToTell!, style: t.bodySmall),
                ],
              ],
            ),
          ),
        ),
      ),
    );
  }
}
