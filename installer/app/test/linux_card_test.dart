// The Thimsy Linux boot-card job: device -> Linux card -> Done, with
// the check-before-erase safety binding, Prepare storage preview and
// report, and the preseed profile choice.
import 'package:material_ui/material_ui.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:thimsy_installer/engine/engine.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';
import 'package:thimsy_installer/main.dart';
import 'package:thimsy_installer/state/app_state.dart';

Finder key(String k) => find.byKey(ValueKey(k));

Future<AppState> start(WidgetTester tester, FakeEngine engine) async {
  tester.view.physicalSize = const Size(1600, 2200);
  tester.view.devicePixelRatio = 1;
  addTearDown(tester.view.reset);
  final state = AppState(engine, onAndroid: false);
  await tester.pumpWidget(ThimsyInstallerApp(state: state));
  await tester.pumpAndSettle();
  return state;
}

Future<void> tap(WidgetTester tester, Finder f) async {
  await tester.ensureVisible(f);
  await tester.pumpAndSettle();
  await tester.tap(f);
  await tester.pumpAndSettle();
}

Future<AppState> toLinuxCard(
  WidgetTester tester,
  FakeEngine engine, {
  String device = 'anbernic-rg-arc-d',
}) async {
  final state = await start(tester, engine);
  await tap(tester, key('device-$device'));
  await tap(tester, key('next'));
  expect(state.step, WizardStep.linuxCard);
  expect(find.text('Make a Thimsy Linux card'), findsOneWidget);
  return state;
}

Future<void> fillCard(WidgetTester tester) async {
  await tester.enterText(key('card-image'), '/dl/thimsy-linux.img');
  await tester.enterText(key('card-drive'), '/dev/sdb');
  await tester.enterText(key('card-size'), '31914983424');
  await tester.pumpAndSettle();
}

void main() {
  test('catalog linux devices carry their preseed profiles', () async {
    final cat = await FakeEngine(step: Duration.zero).catalog();
    final arcD = cat.devices.firstWhere((d) => d.id == 'anbernic-rg-arc-d');
    final arcS = cat.devices.firstWhere((d) => d.id == 'anbernic-rg-arc-s');
    final cube = cat.devices.firstWhere((d) => d.id == 'anbernic-rg-cube');
    expect(arcD.linux, isTrue);
    expect(arcD.linuxProfiles, ['small', 'medium']);
    expect(arcS.linuxProfiles, ['small']);
    expect(cube.linux, isFalse);
    expect(cube.linuxProfiles, isEmpty);
  });

  testWidgets('ARC-D: candidate notice, profiles, check then erase then '
      'write, BL31 note, Done', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(tester, engine);
    expect(key('linux-candidate'), findsOneWidget);
    expect(find.textContaining('untested'), findsWidgets);
    // BL31 is warned about before any erase, not only after the write.
    expect(key('card-bl31-before'), findsOneWidget);
    expect(key('linux-profile-small'), findsOneWidget);
    expect(key('linux-profile-medium'), findsOneWidget);
    expect(state.linuxProfileId, 'small');
    // No flashing steps on the rail for a Linux device.
    expect(key('rail-profile'), findsNothing);
    expect(key('rail-install'), findsNothing);
    expect(key('rail-linuxCard'), findsOneWidget);
    // Nothing can be erased before the check passes.
    expect(
      tester.widget<FilledButton>(key('write-card')).onPressed,
      isNull,
    );
    expect(
      tester.widget<CheckboxListTile>(key('card-erase-confirm')).onChanged,
      isNull,
    );
    await fillCard(tester);
    await tap(tester, key('check-card'));
    expect(key('card-checked'), findsOneWidget);
    expect(find.textContaining('nothing was written'), findsOneWidget);
    expect(state.cardChecked, isTrue);
    // Next to the erase confirmation: the reported serial may be the
    // reader's, so the write may not be bound to this card.
    expect(key('card-swap-warning'), findsOneWidget);
    expect(find.textContaining('Do not swap cards'), findsOneWidget);
    expect(find.textContaining("card reader's"), findsOneWidget);
    const card =
        'sdcard-write anbernic-rg-arc-d /dl/thimsy-linux.img /dev/sdb '
        '31914983424';
    expect(engine.calls.last, '$card dry-run');
    expect(state.canProceed(WizardStep.linuxCard), isFalse);
    // The question names the drive and size that are sent.
    expect(
      find.descendant(
        of: key('card-erase-confirm'),
        matching: find.textContaining('/dev/sdb (31914983424)'),
      ),
      findsOneWidget,
    );
    // Still not writable until the erase tick.
    expect(
      tester.widget<FilledButton>(key('write-card')).onPressed,
      isNull,
    );
    await tap(tester, key('card-erase-confirm'));
    expect(state.canWriteCard, isTrue);
    await tap(tester, key('write-card'));
    expect(key('card-written'), findsOneWidget);
    expect(key('card-bl31'), findsOneWidget);
    // The write is for what was checked: the same image, drive and size,
    // the serial and sequence number the check reported of the drive, and
    // the hash it reported of the image.
    expect(
      engine.calls.last,
      '$card confirm-serial=FAKE-CARD-0001 confirm-seq=23 '
      'expect-sha256=${engine.cardImageSha}',
    );
    // One approval, one write.
    expect(state.cardChecked, isFalse);
    expect(state.cardEraseConfirmed, isFalse);
    expect(state.linuxJobDone, isTrue);
    await tap(tester, key('next'));
    expect(state.step, WizardStep.done);
    expect(key('linux-done'), findsOneWidget);
    // Done does not celebrate a card that cannot boot yet.
    expect(find.text('Card written — not ready to use'), findsOneWidget);
    expect(key('linux-done-incomplete'), findsNothing);
    expect(find.text('Thimsy is installed'), findsNothing);
  });

  testWidgets('a games library on the card is said to be kept, never to be '
      'formatted: at the check, after the write and on Done', (tester) async {
    final engine = FakeEngine(step: Duration.zero)
      ..cardResult = {'games_adopted': true, 'bl31_swap_required': false};
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    await tap(tester, key('check-card'));
    expect(key('card-adopted'), findsOneWidget);
    await tap(tester, key('card-erase-confirm'));
    await tap(tester, key('write-card'));
    final kept = find.textContaining('It is kept, not erased');
    expect(
      find.descendant(of: key('card-written'), matching: kept),
      findsOneWidget,
    );
    expect(find.textContaining('intended to format'), findsNothing);
    await tap(tester, key('next'));
    expect(state.step, WizardStep.done);
    expect(
      find.descendant(of: key('linux-done'), matching: kept),
      findsOneWidget,
    );
    expect(find.textContaining('intended to format'), findsNothing);
  });

  testWidgets('a kept library without the emulators says how to get them: at '
      'the check, after the write and on Done', (tester) async {
    final engine = FakeEngine(step: Duration.zero)
      ..cardResult = {
        'games_adopted': true,
        'programs': 'missing',
        'bl31_swap_required': false,
      };
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    await tap(tester, key('check-card'));
    final how = find.textContaining('Settings > Programs > Get All Back');
    expect(
      find.descendant(of: key('card-adopted'), matching: how),
      findsOneWidget,
    );
    await tap(tester, key('card-erase-confirm'));
    await tap(tester, key('write-card'));
    expect(
      find.descendant(of: key('card-written'), matching: how),
      findsOneWidget,
    );
    await tap(tester, key('next'));
    expect(state.step, WizardStep.done);
    expect(
      find.descendant(of: key('linux-done'), matching: how),
      findsOneWidget,
    );
  });

  testWidgets('changing the drive after the check drops the erase '
      'confirmation', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    await tap(tester, key('check-card'));
    await tap(tester, key('card-erase-confirm'));
    expect(state.canWriteCard, isTrue);
    await tester.enterText(key('card-drive'), '/dev/sdc');
    await tester.pumpAndSettle();
    expect(state.cardChecked, isFalse);
    expect(state.cardEraseConfirmed, isFalse);
    expect(state.canWriteCard, isFalse);
    expect(
      tester.widget<FilledButton>(key('write-card')).onPressed,
      isNull,
    );
  });

  testWidgets('a protected drive shows its own error, no Windows dialog',
      (tester) async {
    final engine = FakeEngine(step: Duration.zero)
      ..cardFailure = const ErrorEvent(
        code: 'drive_protected',
        message: 'that is the system drive',
      );
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    await tap(tester, key('check-card'));
    expect(find.text("That drive can't be written"), findsOneWidget);
    expect(find.text('Use a Windows PC'), findsNothing);
    expect(state.cardChecked, isFalse);
    expect(state.hostError, isNull);
  });

  testWidgets('on a non-Linux host the card step says so and the check '
      'fails inline', (tester) async {
    final engine = FakeEngine(step: Duration.zero, host: 'macos');
    final state = await toLinuxCard(tester, engine);
    expect(key('linux-host-only'), findsOneWidget);
    await fillCard(tester);
    await tap(tester, key('check-card'));
    expect(find.text("This computer can't do that step"), findsOneWidget);
    expect(state.cardChecked, isFalse);
  });

  testWidgets('Prepare storage: preview writes nothing, report lists '
      'kept and unplaced, real run finishes the job', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(tester, engine);
    await tester.enterText(key('storage-root'), '/media/card');
    await tester.enterText(key('storage-roms'), '/home/you/ROMs');
    await tester.pumpAndSettle();
    // Prepare only repeats a preview the user has seen.
    expect(
      tester.widget<FilledButton>(key('prepare-storage')).onPressed,
      isNull,
    );
    await tap(tester, key('preview-storage'));
    expect(key('storage-done'), findsOneWidget);
    expect(find.text('Preview only: nothing was written.'), findsOneWidget);
    expect(find.textContaining('Would make folders'), findsOneWidget);
    expect(find.text('ROMs/gb/notes.txt'), findsOneWidget);
    expect(find.text('mystery.zip'), findsOneWidget);
    // The list of a preview does not say "Copied", and a file that stays
    // says that the user's own of that name did not go on the card.
    expect(find.text('Would copy:'), findsOneWidget);
    expect(find.text('Copied:'), findsNothing);
    expect(find.textContaining('same name is not copied'), findsOneWidget);
    expect(state.linuxJobDone, isFalse);
    expect(engine.calls.last, contains('dry-run'));
    // The preview reported a root identity, so no swap warning.
    expect(key('storage-swap-warning'), findsNothing);
    await tap(tester, key('prepare-storage'));
    expect(find.text('Storage prepared'), findsOneWidget);
    expect(find.text('Copied:'), findsOneWidget);
    expect(find.text('Would copy:'), findsNothing);
    expect(state.linuxJobDone, isTrue);
    // The previewed folders, and the previewed root's identity.
    expect(
      engine.calls.last,
      'storage /media/card roms=/home/you/ROMs confirm-root-id=fake-root-1',
    );
  });

  testWidgets('a failed re-preview spends the storage approval',
      (tester) async {
    // Like the card check: previewing again and failing must not
    // leave the older preview preparable -- what is on the card now
    // is not what that preview reported.
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(tester, engine);
    await tester.enterText(key('storage-root'), '/media/card');
    await tester.pumpAndSettle();
    await tap(tester, key('preview-storage'));
    expect(state.storagePreviewed, isTrue);
    expect(state.canPrepareStorage, isTrue);
    engine.storageFailure = const ErrorEvent(
      code: 'bad_input',
      message: 'the card cannot be read',
    );
    await tap(tester, key('preview-storage'));
    expect(state.storagePreviewed, isFalse);
    expect(state.canPrepareStorage, isFalse);
    expect(
      tester.widget<FilledButton>(key('prepare-storage')).onPressed,
      isNull,
    );
    // Files that do not fit: said here, not as the workspace's problem.
    engine.storageFailure = const ErrorEvent(
      code: 'not_enough_space',
      message: 'the files need 40 GB on the card; only 32 GB is free',
    );
    await tap(tester, key('preview-storage'));
    expect(key('run-error'), findsOneWidget);
    expect(state.spaceProblem, isNull);
  });

  testWidgets('a same-size card swapped since the check is refused, '
      'and a swapped storage card too', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    await tap(tester, key('check-card'));
    await tap(tester, key('card-erase-confirm'));
    expect(state.canWriteCard, isTrue);
    // Same path, same size, another card: the serial the write
    // repeats no longer matches the drive that is there.
    engine.cardSerial = 'FAKE-CARD-9999';
    await tap(tester, key('write-card'));
    expect(state.cardChecked, isFalse);
    expect(state.linuxJobDone, isFalse);
    expect(key('card-written'), findsNothing);
    expect(state.cardRun.error?.code, 'drive_changed');

    // An image file swapped since the check is refused the same way.
    engine.cardSerial = 'FAKE-CARD-0001';
    await tap(tester, key('check-card'));
    await tap(tester, key('card-erase-confirm'));
    engine.cardImageSha = 'f' * 64;
    await tap(tester, key('write-card'));
    expect(state.linuxJobDone, isFalse);
    expect(state.cardRun.error?.code, 'hash_mismatch');

    await tester.enterText(key('storage-root'), '/media/card');
    await tester.pumpAndSettle();
    await tap(tester, key('preview-storage'));
    expect(state.storagePreviewed, isTrue);
    engine.storageRootId = 'fake-root-2';
    await tap(tester, key('prepare-storage'));
    expect(state.linuxJobDone, isFalse);
    expect(state.storageRun.error?.code, 'drive_changed');
  });

  testWidgets('a card swapped in a USB reader since the check is refused, '
      'though the reader reports one serial for both', (tester) async {
    final engine = FakeEngine(step: Duration.zero)..cardSerial = 'READER';
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    await tap(tester, key('check-card'));
    await tap(tester, key('card-erase-confirm'));
    engine.cardSeq = '24';
    await tap(tester, key('write-card'));
    expect(state.cardRun.error?.code, 'drive_changed');
    expect(key('card-written'), findsNothing);
    expect(state.canWriteCard, isFalse);
    expect(state.linuxJobDone, isFalse);
    // Checked and ticked again, that card is written.
    await tap(tester, key('check-card'));
    await tap(tester, key('card-erase-confirm'));
    await tap(tester, key('write-card'));
    expect(key('card-written'), findsOneWidget);
  });

  testWidgets('preseed saves the chosen profile; a refusal is shown',
      (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(tester, engine);
    await tap(tester, key('linux-profile-medium'));
    expect(state.linuxProfileId, 'medium');
    await tester.enterText(key('preseed-root'), '/media/data');
    await tester.pumpAndSettle();
    await tap(tester, key('run-preseed'));
    expect(key('preseed-done'), findsOneWidget);
    expect(find.textContaining('medium'), findsWidgets);
    expect(engine.calls.last, 'preseed anbernic-rg-arc-d medium /media/data');
    expect(state.linuxJobDone, isTrue);

    // Replacing is not offered before a refusal.
    expect(key('preseed-force'), findsNothing);
    engine.preseedFailure = const ErrorEvent(
      code: 'preseed_exists',
      message: 'an existing different install.json is kept',
    );
    await tap(tester, key('run-preseed'));
    expect(key('preseed-force'), findsOneWidget);
    await tap(tester, key('preseed-force'));
    await tap(tester, key('run-preseed'));
    expect(key('preseed-done'), findsOneWidget);
    expect(engine.calls.last, contains('force'));
  });

  testWidgets('replacing is offered for an existing choice only, and one '
      'tick covers one run', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(tester, engine);
    await tester.enterText(key('preseed-root'), '/media/data');
    await tester.pumpAndSettle();
    const wrongCard = ErrorEvent(
      code: 'bad_input',
      message: 'that card is for another device',
    );
    // The wrong card: replacing would not help, so it is not offered.
    engine.preseedFailure = wrongCard;
    await tap(tester, key('run-preseed'));
    expect(key('preseed-error'), findsOneWidget);
    expect(key('preseed-force'), findsNothing);
    // Replace ticked, then another card is there: the tick is spent.
    engine.preseedFailure = const ErrorEvent(
      code: 'preseed_exists',
      message: 'an existing different install.json is kept',
    );
    await tap(tester, key('run-preseed'));
    await tap(tester, key('preseed-force'));
    engine.preseedFailure = wrongCard;
    await tap(tester, key('run-preseed'));
    expect(engine.calls.last, contains('force'));
    expect(key('preseed-force'), findsNothing);
    expect(state.preseedForce, isFalse);
    await tap(tester, key('run-preseed'));
    expect(engine.calls.last, isNot(contains('force')));
  });

  testWidgets('files that were not copied: a warning, not the green notice',
      (tester) async {
    final engine = FakeEngine(step: Duration.zero)
      ..storageFailed = [for (var i = 0; i < 52; i++) 'ROMs/gb/lost$i.gb'];
    final state = await toLinuxCard(tester, engine);
    // Tall enough for the whole report: the page builds what it shows.
    tester.view.physicalSize = const Size(1600, 6000);
    await tester.enterText(key('storage-root'), '/media/card');
    await tester.pumpAndSettle();
    await tap(tester, key('preview-storage'));
    await tap(tester, key('prepare-storage'));
    expect(key('storage-done'), findsNothing);
    expect(find.text('Storage prepared'), findsNothing);
    expect(key('storage-incomplete'), findsOneWidget);
    expect(find.textContaining('missing: 52'), findsOneWidget);
    // Under their own heading, cut at 50 with the rest counted; the
    // user's kept file is still the only one "kept as yours".
    expect(find.textContaining('may be full or faulty'), findsOneWidget);
    expect(find.text('ROMs/gb/lost0.gb'), findsOneWidget);
    expect(find.text('ROMs/gb/lost50.gb'), findsNothing);
    expect(find.text('…and 2 more'), findsOneWidget);
    expect(find.text('ROMs/gb/notes.txt'), findsOneWidget);
    // The rest did land, so the job may still be finished; Done says again
    // that files are missing.
    expect(state.linuxJobDone, isTrue);
    await tap(tester, key('next'));
    expect(state.step, WizardStep.done);
    expect(key('linux-done-incomplete'), findsOneWidget);
    expect(find.textContaining('missing: 52'), findsOneWidget);
  });

  testWidgets('ARC-S offers only the small profile', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(
      tester,
      engine,
      device: 'anbernic-rg-arc-s',
    );
    expect(key('linux-profile-small'), findsOneWidget);
    expect(key('linux-profile-medium'), findsNothing);
    expect(state.linuxProfileId, 'small');
  });

  testWidgets('no serial reported: the erase warning says the write is '
      'not bound to this card', (tester) async {
    final engine = FakeEngine(step: Duration.zero)
      ..cardSerial = null
      ..cardSeq = null;
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    expect(key('card-swap-warning'), findsNothing);
    await tap(tester, key('check-card'));
    expect(state.cardChecked, isTrue);
    expect(state.checkedCardSerialReported, isFalse);
    expect(key('card-swap-warning'), findsOneWidget);
    expect(
      find.textContaining('reports no serial number'),
      findsOneWidget,
    );
    expect(find.textContaining('Do not swap cards'), findsOneWidget);
    // "None" is repeated too, not left out: the engine then refuses a
    // drive that does report one.
    await tap(tester, key('card-erase-confirm'));
    await tap(tester, key('write-card'));
    expect(
      engine.calls.last,
      contains(' confirm-serial= confirm-seq= expect-sha256='),
    );
  });

  testWidgets('a check reporting no image hash approves nothing',
      (tester) async {
    final engine = FakeEngine(step: Duration.zero)..cardImageSha = null;
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    await tap(tester, key('check-card'));
    // Not a passed check: no erase tick, no write, and the reason is
    // shown instead of the write silently omitting --expect-sha256.
    expect(state.cardChecked, isFalse);
    expect(state.canWriteCard, isFalse);
    expect(key('card-checked'), findsNothing);
    expect(key('card-swap-warning'), findsNothing);
    expect(state.cardRun.error?.code, 'check_no_hash');
    expect(find.textContaining('did not report the image'), findsOneWidget);
    expect(
      tester.widget<CheckboxListTile>(key('card-erase-confirm')).onChanged,
      isNull,
    );
    expect(
      tester.widget<FilledButton>(key('write-card')).onPressed,
      isNull,
    );
    expect(
      engine.calls.where(
        (c) => c.contains('sdcard-write') && !c.contains('dry-run'),
      ),
      isEmpty,
    );
  });

  testWidgets('a preview reporting no root identity warns not to swap '
      'cards before preparing', (tester) async {
    final engine = FakeEngine(step: Duration.zero)..storageRootId = null;
    final state = await toLinuxCard(tester, engine);
    await tester.enterText(key('storage-root'), '/media/card');
    await tester.pumpAndSettle();
    await tap(tester, key('preview-storage'));
    expect(state.storagePreviewed, isTrue);
    expect(state.previewedStorageRootIdReported, isFalse);
    expect(key('storage-swap-warning'), findsOneWidget);
    expect(find.textContaining('Do not swap cards'), findsOneWidget);
    await tap(tester, key('prepare-storage'));
    expect(engine.calls.last, 'storage /media/card confirm-root-id=');
  });

  testWidgets('a failed re-check spends the erase approval', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    await tap(tester, key('check-card'));
    await tap(tester, key('card-erase-confirm'));
    expect(state.canWriteCard, isTrue);
    engine.cardFailure = const ErrorEvent(
      code: 'drive_changed',
      message: 'the drive changed',
    );
    await tap(tester, key('check-card'));
    expect(state.cardChecked, isFalse);
    expect(state.cardEraseConfirmed, isFalse);
    expect(state.canWriteCard, isFalse);
    expect(
      tester.widget<FilledButton>(key('write-card')).onPressed,
      isNull,
    );
  });

  testWidgets('the profile is chosen beside the button that saves it', (
    tester,
  ) async {
    // Writing a card or preparing storage saves no profile: at the top of
    // the page the choice looked like part of both.
    await toLinuxCard(tester, FakeEngine(step: Duration.zero));
    double y(String k) => tester.getTopLeft(key(k)).dy;
    expect(y('linux-profile-small'), greaterThan(y('write-card')));
    expect(y('linux-profile-small'), greaterThan(y('prepare-storage')));
    expect(y('linux-profile-small'), greaterThan(y('preseed-root')));
    expect(y('linux-profile-medium'), lessThan(y('run-preseed')));
  });

  testWidgets("the fields' help is shown whole, not cut after a line", (
    tester,
  ) async {
    await toLinuxCard(tester, FakeEngine(step: Duration.zero));
    for (final help in [
      'cannot check the image is for this device',
      'drives with anything mounted are refused',
      'so this can duplicate them',
    ]) {
      // One line of it is 16 high.
      final size = tester.getSize(find.textContaining(help));
      expect(size.height, greaterThan(24), reason: help);
    }
  });

  testWidgets('another device drops the image chosen for the last one', (
    tester,
  ) async {
    final state = await toLinuxCard(tester, FakeEngine(step: Duration.zero));
    await fillCard(tester);
    await tap(tester, key('back'));
    await tap(tester, key('device-anbernic-rg-arc-s'));
    await tap(tester, key('next'));
    expect(state.step, WizardStep.linuxCard);
    expect(state.cardImage, isEmpty);
    expect(find.text('/dl/thimsy-linux.img'), findsNothing);
    expect(
      tester.widget<OutlinedButton>(key('check-card')).onPressed,
      isNull,
    );
    // The card reader is still the same one.
    expect(state.cardDrive, '/dev/sdb');
  });

  testWidgets('files put on a card after the erase tick need a new one', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    await tap(tester, key('check-card'));
    await tap(tester, key('card-erase-confirm'));
    await tester.enterText(key('storage-root'), '/media/card');
    await tester.pumpAndSettle();
    await tap(tester, key('preview-storage'));
    // A preview writes nothing.
    expect(state.canWriteCard, isTrue);
    await tap(tester, key('prepare-storage'));
    expect(state.storageRun.ok, isTrue);
    expect(state.cardChecked, isFalse);
    expect(state.cardEraseConfirmed, isFalse);
    expect(state.canWriteCard, isFalse);
  });

  testWidgets('a size pasted with separators is the same size', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final state = await toLinuxCard(tester, engine);
    await fillCard(tester);
    await tester.enterText(key('card-size'), '31,914,983,424');
    await tester.pumpAndSettle();
    await tap(tester, key('check-card'));
    expect(engine.calls.last, contains('/dev/sdb 31914983424'));
    expect(state.cardChecked, isTrue);
    for (final size in [
      '31.914.983.424',
      '31 914 983 424',
      '31\u202f914\u202f983\u202f424',
      '31\u00a0914\u00a0983\u00a0424',
      '31’914’983’424',
      '31,91,49,83,424',
    ]) {
      state.setCardConfirmSize(size);
      expect(state.cardConfirmBytes, 31914983424, reason: size);
    }
    for (final other in ['', '0', '31.9', '32,00', '32 GB', '-31914983424']) {
      state.setCardConfirmSize(other);
      expect(state.cardConfirmBytes, isNull, reason: other);
    }
    await tester.pumpAndSettle();
  });

  testWidgets('Stop is in reach in a narrow window; a stopped preview does '
      'not speak of copied files', (tester) async {
    // Slow enough to press Stop while it runs.
    final engine = FakeEngine(step: const Duration(seconds: 1));
    final state = await toLinuxCard(tester, engine);
    tester.view.physicalSize = const Size(800, 8000);
    await tester.enterText(key('storage-root'), '/media/card');
    await tester.pumpAndSettle();

    Future<void> startAndStop(String button) async {
      await tester.ensureVisible(key(button));
      await tester.pumpAndSettle();
      await tester.tap(key(button));
      await tester.pump(const Duration(milliseconds: 100));
      expect(state.storageRun.running, isTrue);
      // A row that is too long fails the test by itself.
      await tester.tap(key('stop-storage'));
      await tester.pumpAndSettle();
      expect(state.storageRun.running, isFalse);
      expect(state.storageRun.error?.code, 'cancelled');
    }

    await startAndStop('preview-storage');
    expect(key('run-error'), findsOneWidget);
    expect(find.textContaining('Files already copied stay'), findsNothing);

    await tap(tester, key('preview-storage'));
    expect(state.canPrepareStorage, isTrue);
    await startAndStop('prepare-storage');
    expect(find.textContaining('Files already copied stay'), findsOneWidget);
  });
}
