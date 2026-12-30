import 'package:material_ui/material_ui.dart';
import 'package:provider/provider.dart';

import '../l10n/app_localizations.dart';
import '../state/app_state.dart';
import '../widgets/common.dart';

/// The Thimsy Linux boot-card job: write the card (Linux host only),
/// prepare its storage on a mounted folder, and save the first-boot
/// profile. Nothing here formats a drive or deletes a file:
/// the games drive's exFAT format and the pack-in copy stay with the
/// device's first boot, and the BL31 swap is not in the installer yet.
class LinuxCardScreen extends StatefulWidget {
  const LinuxCardScreen({super.key});

  @override
  State<LinuxCardScreen> createState() => _LinuxCardScreenState();
}

class _LinuxCardScreenState extends State<LinuxCardScreen> {
  /// Lines a field's help may take. Without a number Flutter cuts it after
  /// one, and these say which drives are refused and what isn't checked.
  static const _helpLines = 10;

  // One controller per text field, kept in step with AppState the same
  // way the build step keeps its workspace field.
  final Map<String, TextEditingController> _fields = {};
  late final AppState _state;

  TextEditingController _field(String key, String value) =>
      _fields.putIfAbsent(key, () => TextEditingController(text: value));

  void _sync() {
    final values = {
      'card-image': _state.cardImage,
      'card-drive': _state.cardDrive,
      'card-size': _state.cardConfirmSize,
      'storage-root': _state.storageRoot,
      'storage-packins': _state.storagePackins,
      'storage-roms': _state.storageRoms,
      'storage-bios': _state.storageBios,
      'preseed-root': _state.preseedRoot,
    };
    for (final e in values.entries) {
      final c = _fields[e.key];
      if (c != null && c.text != e.value) c.text = e.value;
    }
  }

  @override
  void initState() {
    super.initState();
    _state = context.read<AppState>();
    _state.addListener(_sync);
  }

  @override
  void dispose() {
    _state.removeListener(_sync);
    for (final c in _fields.values) {
      c.dispose();
    }
    super.dispose();
  }

  Future<void> _pickFolder(void Function(String) set) async {
    final dir = await tryOrSay(
      context,
      AppLocalizations.of(context).pickerFailed,
      pickDirectory,
    );
    if (dir != null) set(dir);
  }


  /// A labelled path field with a folder-picker button. The text field
  /// always works, picker or not (as on the build step).
  Widget _pathField({
    required String key,
    required String value,
    required String label,
    String? help,
    required bool enabled,
    required void Function(String) onChanged,
    bool folder = true,
  }) {
    return Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Expanded(
          child: TextField(
            key: ValueKey(key),
            controller: _field(key, value),
            enabled: enabled,
            decoration: InputDecoration(
              labelText: label,
              helperText: help,
              helperMaxLines: _helpLines,
            ),
            onChanged: onChanged,
          ),
        ),
        if (folder) ...[
          const SizedBox(width: 8),
          OutlinedButton(
            key: ValueKey('$key-pick'),
            onPressed: enabled ? () => _pickFolder(onChanged) : null,
            child: Text(AppLocalizations.of(context).changeFolder),
          ),
        ],
      ],
    );
  }

  List<String> _reportList(AppState s, String key) {
    final v = s.storageRun.result?.data[key];
    return v is List ? [for (final x in v) x.toString()] : const [];
  }

  /// One list of the storage report under its heading, cut at 50 paths
  /// with the number left out; nothing when it is empty.
  List<Widget> _pathList(AppLocalizations l, String title, List<String> paths) {
    const shown = 50;
    return [
      if (paths.isNotEmpty) ...[
        const SizedBox(height: 12),
        Text(title, style: Theme.of(context).textTheme.titleSmall),
        for (final path in paths.take(shown))
          Text(path, textDirection: TextDirection.ltr),
        if (paths.length > shown)
          Text(l.linuxListMore('${paths.length - shown}')),
      ],
    ];
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = context.watch<AppState>();
    final device = s.device;
    final busy = s.busy;
    final card = s.cardRun;
    final storage = s.storageRun;
    final gamesBytes = card.result?.data['games_bytes'];
    final games = gamesBytes is num ? formatBytes(gamesBytes.toInt()) : '—';
    final keptChanged = _reportList(s, 'kept_changed');
    final unplaced = _reportList(s, 'unplaced');
    final failed = _reportList(s, 'failed');
    // Files that did not land are never a success, though the job ran to
    // its end (a full or fake-capacity card).
    final incomplete = s.storageNotCopied > 0;
    return StepPage(
      title: l.linuxCardTitle,
      subtitle: l.linuxCardSubtitle,
      children: [
        if (device != null && device.status == 'candidate') ...[
          Notice(
            key: const ValueKey('linux-candidate'),
            icon: Icons.science_outlined,
            title: l.linuxCandidateTitle,
            body: l.linuxCandidateBody(device.name),
            color: Theme.of(context).colorScheme.tertiary,
          ),
          const SizedBox(height: 16),
        ],
        if (s.host != 'linux') ...[
          Notice(
            key: const ValueKey('linux-host-only'),
            icon: Icons.computer_outlined,
            title: l.linuxHostOnlyTitle,
            body: '${l.linuxHostOnlyBody}\n\n${l.linuxRawImageNote}',
          ),
          const SizedBox(height: 16),
        ],

        // --------------------------------------------------- boot card
        Text(
          l.linuxWriteTitle,
          style: Theme.of(context).textTheme.titleMedium,
        ),
        if (device?.linuxBl31Swap == true) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('card-bl31-before'),
            icon: Icons.warning_amber_outlined,
            title: l.linuxBl31Note,
            color: Theme.of(context).colorScheme.error,
          ),
        ],
        if ((device?.linuxMinCardBytes ?? 0) > 0) ...[
          const SizedBox(height: 8),
          Text(l.linuxMinCard(formatBytes(device!.linuxMinCardBytes))),
        ],
        const SizedBox(height: 12),
        Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Expanded(
              child: TextField(
                key: const ValueKey('card-image'),
                controller: _field('card-image', s.cardImage),
                enabled: !busy,
                decoration: InputDecoration(
                  labelText: l.linuxImageLabel,
                  helperText: l.linuxImageHelp,
                  helperMaxLines: _helpLines,
                ),
                onChanged: s.setCardImage,
              ),
            ),
            const SizedBox(width: 8),
            OutlinedButton(
              key: const ValueKey('card-image-pick'),
              onPressed: busy
                  ? null
                  : () async {
                      final path = await tryOrSay(
                        context,
                        l.pickerFailed,
                        () => pickImageFile(l),
                      );
                      if (path != null) s.setCardImage(path);
                    },
              child: Text(l.linuxChooseImage),
            ),
          ],
        ),
        const SizedBox(height: 12),
        _pathField(
          key: 'card-drive',
          value: s.cardDrive,
          label: l.linuxDriveLabel,
          help: l.linuxDriveHelp,
          enabled: !busy,
          onChanged: s.setCardDrive,
          folder: false,
        ),
        const SizedBox(height: 12),
        TextField(
          key: const ValueKey('card-size'),
          controller: _field('card-size', s.cardConfirmSize),
          enabled: !busy,
          keyboardType: TextInputType.number,
          decoration: InputDecoration(
            labelText: l.linuxConfirmSizeLabel,
            helperText: l.linuxConfirmSizeHelp,
            helperMaxLines: _helpLines,
          ),
          onChanged: s.setCardConfirmSize,
        ),
        const SizedBox(height: 12),
        // Wraps: in a narrow window Stop must not be cut off.
        Wrap(
          spacing: 12,
          runSpacing: 8,
          children: [
            OutlinedButton.icon(
              key: const ValueKey('check-card'),
              onPressed: busy || !s.cardInputsReady ? null : s.checkCard,
              icon: const Icon(Icons.fact_check_outlined),
              label: Text(l.linuxCheckCard),
            ),
            if (card.running)
              OutlinedButton(
                key: const ValueKey('stop-card'),
                onPressed: () async {
                  // Stopping a real write asks first, with the card's
                  // own warning (not Install's download-mode story).
                  if (!s.cardRunDry && !await confirmStopCard(context)) {
                    return;
                  }
                  await s.cancelCard();
                },
                child: Text(l.stop),
              ),
          ],
        ),
        if (s.cardChecked && card.ok && s.cardRunDry) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('card-checked'),
            icon: Icons.check_circle_outline,
            title: l.linuxCardChecked(games),
            color: Colors.green,
          ),
        ],
        if (s.cardChecked && card.result?.data['games_adopted'] == true) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('card-adopted'),
            icon: Icons.library_books_outlined,
            title: l.linuxAdoptedNote,
            // The emulators come behind the image, where a kept library is.
            body: card.result?.data['programs'] == 'missing'
                ? l.linuxProgramsMissing
                : null,
          ),
        ],
        // With no serial reported, or a USB reader's (the usual Linux
        // path), only the kernel's sequence number tells a same-size card
        // swapped in since the check, and an older kernel has none: that
        // card would be erased instead. Say so next to the erase
        // confirmation.
        if (s.cardChecked) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('card-swap-warning'),
            icon: Icons.warning_amber_outlined,
            title: s.checkedCardSerialReported
                ? l.linuxCardReaderSerial
                : l.linuxCardNoSerial,
            color: Theme.of(context).colorScheme.error,
          ),
        ],
        const SizedBox(height: 8),
        CheckboxListTile(
          key: const ValueKey('card-erase-confirm'),
          contentPadding: EdgeInsets.zero,
          value: s.cardEraseConfirmed,
          // Only the checked drive and size can be confirmed for erasing.
          onChanged: busy || !s.cardChecked
              ? null
              : (v) => s.setCardEraseConfirmed(v ?? false),
          title: Text(
            l.linuxEraseConfirm(
              s.cardDrive.trim(),
              // The exact byte count the engine binds to, not a rounded
              // size two different drives could share.
              s.cardConfirmBytes == null
                  ? s.cardConfirmSize.trim()
                  : '${s.cardConfirmBytes}',
            ),
          ),
        ),
        FilledButton.icon(
          key: const ValueKey('write-card'),
          onPressed: s.canWriteCard ? s.writeCard : null,
          icon: const Icon(Icons.sd_storage),
          label: Text(l.linuxWriteCard),
        ),
        const SizedBox(height: 12),
        RunView(card),
        if (card.ok && !s.cardRunDry) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('card-written'),
            icon: Icons.check_circle,
            title: l.linuxCardWritten,
            body: card.result?.data['games_adopted'] == true
                ? adoptedText(l, card.result?.data)
                : l.linuxCardWrittenBody(games),
            color: Colors.green,
          ),
          if (card.result?.data['bl31_swap_required'] == true) ...[
            const SizedBox(height: 12),
            Notice(
              key: const ValueKey('card-bl31'),
              icon: Icons.warning_amber_outlined,
              title: l.linuxBl31Note,
              color: Theme.of(context).colorScheme.error,
            ),
          ],
        ],
        const SizedBox(height: 24),

        // ----------------------------------------------------- storage
        Text(
          l.linuxStorageTitle,
          style: Theme.of(context).textTheme.titleMedium,
        ),
        const SizedBox(height: 4),
        Text(l.linuxStorageHelp),
        const SizedBox(height: 12),
        _pathField(
          key: 'storage-root',
          value: s.storageRoot,
          label: l.linuxStorageRootLabel,
          enabled: !busy,
          onChanged: s.setStorageRoot,
        ),
        const SizedBox(height: 12),
        _pathField(
          key: 'storage-packins',
          value: s.storagePackins,
          label: l.linuxPackinsLabel,
          help: l.linuxPackinsHelp,
          enabled: !busy,
          onChanged: s.setStoragePackins,
        ),
        const SizedBox(height: 12),
        _pathField(
          key: 'storage-roms',
          value: s.storageRoms,
          label: l.linuxRomsLabel,
          enabled: !busy,
          onChanged: s.setStorageRoms,
        ),
        const SizedBox(height: 12),
        _pathField(
          key: 'storage-bios',
          value: s.storageBios,
          label: l.linuxBiosLabel,
          help: l.linuxStorageOptionalHelp,
          enabled: !busy,
          onChanged: s.setStorageBios,
        ),
        // The same unbound swap as the card write, one step down: a
        // preview that reported no root identity binds preparing only
        // to "still no identity" at this path.
        if (s.storagePreviewed && !s.previewedStorageRootIdReported) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('storage-swap-warning'),
            icon: Icons.warning_amber_outlined,
            title: l.linuxStorageNoRootId,
            color: Theme.of(context).colorScheme.error,
          ),
        ],
        const SizedBox(height: 12),
        Wrap(
          spacing: 12,
          runSpacing: 8,
          children: [
            OutlinedButton.icon(
              key: const ValueKey('preview-storage'),
              onPressed: busy || s.storageRoot.trim().isEmpty
                  ? null
                  : () => s.startStorage(dryRun: true),
              icon: const Icon(Icons.preview_outlined),
              label: Text(l.linuxPreviewStorage),
            ),
            FilledButton.icon(
              key: const ValueKey('prepare-storage'),
              onPressed: s.canPrepareStorage
                  ? () => s.startStorage(dryRun: false)
                  : null,
              icon: const Icon(Icons.folder_copy_outlined),
              label: Text(l.linuxPrepareStorage),
            ),
            if (storage.running)
              OutlinedButton(
                key: const ValueKey('stop-storage'),
                onPressed: s.cancelStorage,
                child: Text(l.stop),
              ),
          ],
        ),
        const SizedBox(height: 12),
        RunView(
          storage,
          // A stopped preview copied nothing.
          errorExtra: (e) => e.code == 'cancelled' && !s.storageRunDry
              ? l.linuxStorageCancelled
              : null,
        ),
        if (storage.ok) ...[
          const SizedBox(height: 12),
          Notice(
            key: ValueKey(incomplete ? 'storage-incomplete' : 'storage-done'),
            icon: incomplete ? Icons.warning_amber_outlined : Icons.check_circle,
            title: incomplete
                ? l.linuxStorageIncomplete('${failed.length}')
                : s.storageRunDry
                ? l.linuxStoragePreviewDone
                : l.linuxStorageDone,
            body: (s.storageRunDry
                    ? l.linuxStoragePreviewReport
                    : l.linuxStorageReport)(
              '${_reportList(s, 'folders_made').length}',
              '${_reportList(s, 'copied').length}',
              '${_reportList(s, 'kept_identical').length}',
              '${keptChanged.length}',
              '${unplaced.length}',
            ),
            color: incomplete
                ? Theme.of(context).colorScheme.error
                : Colors.green,
          ),
          ..._pathList(l, l.linuxStorageFailed, failed),
          ..._pathList(
            l,
            s.storageRunDry ? l.linuxStorageWouldCopy : l.linuxStorageCopied,
            _reportList(s, 'copied'),
          ),
          ..._pathList(l, l.linuxStorageKeptChanged, keptChanged),
          ..._pathList(l, l.linuxStorageUnplaced, unplaced),
        ],
        const SizedBox(height: 24),

        // ----------------------------------------------------- preseed
        Text(
          l.linuxPreseedTitle,
          style: Theme.of(context).textTheme.titleMedium,
        ),
        const SizedBox(height: 4),
        Text(l.linuxPreseedHelp),
        const SizedBox(height: 12),
        _pathField(
          key: 'preseed-root',
          value: s.preseedRoot,
          label: l.linuxPreseedRootLabel,
          enabled: !busy,
          onChanged: s.setPreseedRoot,
        ),
        const SizedBox(height: 16),
        // Beside its only use: neither the card write nor Prepare storage
        // saves the profile.
        Text(
          l.linuxProfileTitle,
          style: Theme.of(context).textTheme.titleSmall,
        ),
        const SizedBox(height: 4),
        Text(l.linuxProfileHelp),
        RadioGroup<String>(
          groupValue: s.linuxProfileId ?? '',
          onChanged: (v) {
            if (v != null) s.selectLinuxProfile(v);
          },
          child: Column(
            children: [
              for (final profile in device?.linuxProfiles ?? const <String>[])
                RadioListTile<String>(
                  key: ValueKey('linux-profile-$profile'),
                  contentPadding: EdgeInsets.zero,
                  value: profile,
                  enabled: !busy,
                  title: Text(profile),
                ),
            ],
          ),
        ),
        // Replacing is offered only after the engine kept an existing
        // choice, never as a pre-ticked override, nor for a refusal that
        // replacing does not answer (the wrong card or folder).
        if (s.preseedError?.code == 'preseed_exists')
          CheckboxListTile(
            key: const ValueKey('preseed-force'),
            contentPadding: EdgeInsets.zero,
            value: s.preseedForce,
            onChanged: busy ? null : (v) => s.setPreseedForce(v ?? false),
            title: Text(l.linuxPreseedForce),
          ),
        FilledButton.icon(
          key: const ValueKey('run-preseed'),
          onPressed:
              busy ||
                  s.preseedRoot.trim().isEmpty ||
                  s.linuxProfileId == null
              ? null
              : s.runPreseed,
          icon: const Icon(Icons.save_outlined),
          label: Text(l.linuxPreseedButton),
        ),
        if (s.preseedBusy) ...[
          const SizedBox(height: 12),
          const LinearProgressIndicator(),
        ],
        if (s.preseedError != null) ...[
          const SizedBox(height: 12),
          ErrorNotice(
            key: const ValueKey('preseed-error'),
            error: s.preseedError!,
            // Its log, for the button and "Copy details" too.
            run: RunState()
              ..apply(s.preseedError!)
              ..logPath = s.preseedLogPath,
          ),
        ],
        if (s.preseedResult?.ok == true) ...[
          const SizedBox(height: 12),
          Notice(
            key: const ValueKey('preseed-done'),
            icon: Icons.check_circle,
            title: l.linuxPreseedDone(
              s.preseedResult!.str('profile') ?? '',
              s.preseedResult!.str('path') ?? '',
            ),
            color: Colors.green,
          ),
        ],
      ],
    );
  }
}
