// Guards for writing a card: drives that can't be picked, the typed
// confirmation, a card that is unplugged or swapped, Stop, the rail while
// writing, every error's buttons, and switching flows.
import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:thimsy_installer/engine/engine.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';
import 'package:thimsy_installer/state/app_state.dart';

import 'linux_test_helpers.dart';

void main() {
  testWidgets('write-protected and too small drives can\'t be picked', (
    tester,
  ) async {
    final s = await startApp(tester, FakeEngine(step: Duration.zero));
    await toCard(tester);
    expect(
      find.textContaining("Write-protected: slide the card's lock switch up"),
      findsOneWidget,
    );
    expect(find.textContaining('Too small: needs 7.0 GB'), findsOneWidget);
    expect(tester.widget<ListTile>(key('drive-card-ro')).enabled, isFalse);
    expect(tester.widget<ListTile>(key('drive-usb-4')).enabled, isFalse);
    await tester.tap(key('drive-card-ro'), warnIfMissed: false);
    await tester.pumpAndSettle();
    await tester.tap(key('drive-usb-4'), warnIfMissed: false);
    await tester.pumpAndSettle();
    expect(s.pickedDrive, isNull);
    expect(nextEnabled(tester), isFalse);
    // The USB disk is listed, with the typed confirmation said up front.
    expect(
      find.textContaining("You'll type its size to confirm"),
      findsWidgets,
    );
  });

  testWidgets('show all adds the other external drives', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toCard(tester);
    expect(key('drive-other-500'), findsNothing);
    await tap(tester, key('drives-show-all'));
    expect(engine.calls, contains('drives all $arcS'));
    expect(key('drive-other-500'), findsOneWidget);
    // Only one watch runs at a time.
    expect(engine.driveWatches, 1);
    await tap(tester, key('drive-other-500'));
    expect(s.pickedDrive?.id, 'other-500');
    // Hiding them again drops that pick; it wasn't removed.
    await tap(tester, key('drives-show-all'));
    expect(s.pickedDrive, isNull);
    expect(key('drive-lost'), findsNothing);
  });

  for (final (drive, size, path) in [
    ('usb-1tb', '1000', '/dev/sde'),
    ('other-500', '500', '/dev/sdf'),
  ]) {
    testWidgets('the $drive needs its size typed before Write', (
      tester,
    ) async {
      final engine = FakeEngine(step: Duration.zero);
      await startApp(tester, engine);
      await toCard(tester);
      if (drive == 'other-500') await tap(tester, key('drives-show-all'));
      await tap(tester, key('drive-$drive'));
      await next(tester);
      await next(tester);
      await tap(tester, key('write-button'));
      expect(key('typed-size'), findsOneWidget);
      expect(
        find.text("To confirm, type the card's size in GB: $size"),
        findsOneWidget,
      );
      FilledButton yes() =>
          tester.widget<FilledButton>(key('confirm-write-yes'));
      expect(yes().onPressed, isNull);
      await tester.enterText(key('typed-size'), '${int.parse(size) - 1}');
      await tester.pumpAndSettle();
      expect(yes().onPressed, isNull);
      await tester.enterText(key('typed-size'), size);
      await tester.pumpAndSettle();
      expect(yes().onPressed, isNotNull);
      await tap(tester, key('confirm-write-yes'));
      expect(engine.calls, contains('card-write $arcS $path none'));
      // The size typed goes to the engine (`--confirm-size`), which writes
      // a typed drive only with it.
      expect(engine.lastConfirmSize, int.parse(size));
      expect(key('card-written'), findsOneWidget);
    });
  }

  test('the fake engine refuses a typed drive without its size, '
      'like the engine', () async {
    final engine = FakeEngine(step: Duration.zero);
    Future<String?> refusal(int? size, {bool dryRun = false}) async {
      final events = await engine
          .cardWrite(
            device: arcS,
            drive: '/dev/sde',
            fingerprint: 'fp-usb-1tb',
            keepLibrary: null,
            confirmSize: size,
            dryRun: dryRun,
          )
          .events
          .toList();
      return events.whereType<ErrorEvent>().firstOrNull?.code;
    }

    expect(await refusal(null), 'bad_input');
    expect(await refusal(999), 'bad_input');
    // A dry run writes nothing and needs none.
    expect(await refusal(null, dryRun: true), isNull);
    // Last: a real write wipes the drive, which changes its fingerprint.
    expect(await refusal(1000), isNull);
  });

  test("the typed size rounds as the engine's whole_gb", () {
    DriveInfo drive(int bytes) => DriveInfo(
      id: 'd',
      path: '/dev/d',
      kind: 'usb_disk',
      bytes: bytes,
      fingerprint: 'fp',
    );
    expect(drive(31914983424).sizeGb, 32);
    expect(drive(1000204886016).wholeGb, '1000');
    expect(drive(499999999).sizeGb, 0);
    expect(drive(500000000).sizeGb, 1);
    expect(drive(1500000000).sizeGb, 2);
  });

  testWidgets('cancelling the confirmation writes nothing', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toReview(tester);
    await tap(tester, key('write-button'));
    await tap(tester, key('confirm-write-cancel'));
    expect(engine.calls.where((c) => c.startsWith('card-write')), isEmpty);
    expect(s.step, WizardStep.review);
  });

  testWidgets('unplugging the picked card clears it', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toCard(tester);
    await tap(tester, key('drive-card-32'));
    expect(nextEnabled(tester), isTrue);
    engine.pushDrives(drivesWith('card-32'));
    await tester.pumpAndSettle();
    expect(s.pickedDrive, isNull);
    expect(key('drive-lost'), findsOneWidget);
    expect(
      find.text('The card was removed or changed. Choose it again.'),
      findsOneWidget,
    );
    expect(nextEnabled(tester), isFalse);
    // Picking a card again clears the notice.
    await tap(tester, key('drive-card-lib'));
    expect(key('drive-lost'), findsNothing);
  });

  testWidgets('another card in the same reader is not the picked one', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toCard(tester);
    await tap(tester, key('drive-card-32'));
    engine.pushDrives(
      drivesWith('card-32', {
        ...FakeEngine.fakeDrive('card-32'),
        'fingerprint': 'fp-another-card',
      }),
    );
    await tester.pumpAndSettle();
    expect(s.pickedDrive, isNull);
    expect(key('drive-lost'), findsOneWidget);
    expect(nextEnabled(tester), isFalse);
  });

  testWidgets('a card unplugged on Review disables Write', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toReview(tester);
    // Review still watches the drives.
    expect(engine.driveWatches, 1);
    engine.pushDrives(drivesWith('card-32'));
    await tester.pumpAndSettle();
    expect(
      tester.widget<FilledButton>(key('write-button')).onPressed,
      isNull,
    );
    expect(key('drive-lost'), findsOneWidget);
    expect(s.furthest, WizardStep.card);
    await tap(tester, key('choose-card-again'));
    expect(find.text('Choose the microSD card'), findsOneWidget);
  });

  testWidgets('leaving the card steps stops the drive watch', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    await startApp(tester, engine);
    await toCard(tester);
    expect(engine.driveWatches, 1);
    await tap(tester, key('rail-device'));
    expect(engine.driveWatches, 0);
  });

  testWidgets('Stop asks first only once the card is being written', (
    tester,
  ) async {
    final engine = HeldCardEngine();
    final s = await startApp(tester, engine);
    await toReview(tester);
    await confirmWriteHeld(tester);
    final run = engine.writes.single;
    run.add(const StageEvent('check', 'Checking'));
    await pumpFor(tester);
    expect(s.busy, isTrue);
    expect(s.stopNeedsConfirmation, isFalse);
    // Before the card is touched, Stop stops at once.
    await tapRunning(tester, key('stop-write'));
    expect(key('confirm-stop'), findsNothing);
    expect(run.cancelled, isTrue);
    await run.finish(failed());
    await tester.pumpAndSettle();
    expect(s.busy, isFalse);

    // Again, now writing: Stop asks.
    await tap(tester, key('back-to-review'));
    await confirmWriteHeld(tester);
    final second = engine.writes.last;
    second.add(const StageEvent('write', 'Downloading and writing: System'));
    second.add(
      const ProgressEvent(
        stage: 'write',
        label: 'System',
        done: 412000000,
        total: 580000000,
      ),
    );
    await pumpFor(tester);
    expect(s.stopNeedsConfirmation, isTrue);
    expect(find.text('System · 412 MB of 580 MB'), findsOneWidget);
    expect(find.text("Don't remove the card."), findsOneWidget);
    await tapRunning(tester, key('stop-write'));
    expect(key('confirm-stop'), findsOneWidget);
    expect(find.text('Stop writing?'), findsOneWidget);
    expect(
      find.text('The card will be left empty, and you can write it again.'),
      findsOneWidget,
    );
    await tapRunning(tester, key('confirm-stop-keep'));
    expect(second.cancelled, isFalse);
    await tapRunning(tester, key('stop-write'));
    await tapRunning(tester, key('confirm-stop-yes'));
    expect(second.cancelled, isTrue);
    await second.finish(failed());
    await tester.pumpAndSettle();
  });

  testWidgets('a write stopped after the wipe asks for the card again', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero)
      ..cardWriteGate = Completer<void>();
    final s = await startApp(tester, engine);
    await toReview(tester);
    await tap(tester, key('write-button'));
    await tapRunning(tester, key('confirm-write-yes'));
    expect(s.cardRun.stage, 'probe');
    await pumpFor(tester);
    expect(key('card-stage-probe'), findsOneWidget);
    await s.cancelCardWrite();
    await tester.pumpAndSettle();
    expect(s.busy, isFalse);
    expect(s.cardRun.error?.code, 'cancelled');
    expect(find.text('Cancelled.'), findsWidgets);
    // A stop has no drive_after, and the card was wiped: it is no longer
    // the card that was picked, so it is chosen again.
    await tap(tester, key('card-try-again'));
    expect(s.step, WizardStep.card);
    expect(key('drive-lost'), findsOneWidget);
    await tap(tester, key('drive-card-32'));
    expect(s.pickedDrive?.fingerprint, FakeEngine.wipedFingerprint('card-32'));
  });

  testWidgets('the rail and the device choice are locked while writing', (
    tester,
  ) async {
    final engine = HeldCardEngine();
    final s = await startApp(tester, engine);
    await toReview(tester);
    await confirmWriteHeld(tester);
    engine.writes.single.add(const StageEvent('write', 'Downloading'));
    await pumpFor(tester);
    bool railEnabled(String step) =>
        tester.widget<ListTile>(key('rail-$step')).enabled;
    for (final step in ['device', 'card', 'contents', 'review']) {
      expect(railEnabled(step), isFalse, reason: step);
    }
    expect(key('back'), findsNothing);
    expect(tester.widget<FilledButton>(key('next')).onPressed, isNull);
    await tester.tap(key('rail-device'), warnIfMissed: false);
    await pumpFor(tester);
    expect(s.step, WizardStep.write);
    // Nothing that would change the card under the run.
    await s.selectTarget(InstallTarget.android);
    expect(s.target, InstallTarget.linux);
    s.selectDrive('card-lib');
    expect(s.pickedDrive?.id, 'card-32');
    await engine.writes.single.finish(failed());
    await tester.pumpAndSettle();
  });

  testWidgets('events from a replaced write are ignored', (tester) async {
    final engine = HeldCardEngine();
    final s = await startApp(tester, engine);
    await toReview(tester);
    await confirmWriteHeld(tester);
    final first = engine.writes.single;
    first.add(const ErrorEvent(code: 'drive_busy', message: 'busy'));
    first.add(failed());
    await tester.pumpAndSettle();
    await tap(tester, key('card-try-again'));
    await confirmWriteHeld(tester);
    final second = engine.writes.last;
    second.add(const StageEvent('check', 'Checking'));
    await pumpFor(tester);
    // The old run says more: none of it reaches the new one.
    first.add(const StageEvent('finish', 'Finishing the card'));
    first.add(ResultEvent(true, {'type': 'result', 'ok': true}));
    await pumpFor(tester);
    expect(s.cardRun.stage, 'check');
    expect(s.cardRun.running, isTrue);
    expect(s.cardRun.result, isNull);
    await first.finish();
    await second.finish(failed());
    await tester.pumpAndSettle();
  });

  testWidgets('each write error has its title and its buttons', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toReview(tester);
    const tryAgain = 'card-try-again';
    const another = 'choose-another-card';
    const again = 'choose-card-again';
    final cases = [
      ('drive_changed', 'The card was removed or changed', [again]),
      ('drive_protected', 'The card is write-protected', [tryAgain]),
      ('drive_too_small', 'This card is too small', [another]),
      ('drive_busy', 'Another program is using the card', [tryAgain]),
      ('drive_fake_capacity', 'This card is smaller than it says', [another]),
      (
        'elevation_declined',
        'Thimsy Installer needs your permission to write the card',
        [tryAgain],
      ),
      ('download_failed', 'A download failed', [tryAgain]),
      ('hash_mismatch', "A file didn't pass its integrity check", [tryAgain]),
      ('write_failed', "The card couldn't be written", [tryAgain, another]),
      (
        'verify_failed',
        "The card doesn't read back what was written",
        [tryAgain, another],
      ),
      (
        'bad_package',
        "This isn't a Thimsy package the installer can use",
        <String>[],
      ),
    ];
    for (final (code, title, buttons) in cases) {
      engine.cardErrors.add(
        FakeCardError('check', code, message: code, hint: 'hint for $code'),
      );
      if (s.step != WizardStep.review) {
        await tap(tester, key('back-to-review'));
      }
      await confirmWrite(tester);
      expect(key('run-error'), findsOneWidget, reason: code);
      expect(find.text(title), findsOneWidget, reason: code);
      expect(find.textContaining('hint for $code'), findsOneWidget);
      for (final b in [tryAgain, another, again]) {
        expect(
          key(b),
          buttons.contains(b) ? findsOneWidget : findsNothing,
          reason: '$code: $b',
        );
      }
      // The card wasn't wiped: still picked.
      expect(s.pickedDrive?.id, 'card-32', reason: code);
    }
    // "Choose another card" goes back to the card step.
    engine.cardErrors.add(const FakeCardError('probe', 'drive_fake_capacity'));
    await tap(tester, key('back-to-review'));
    await confirmWrite(tester);
    await tap(tester, key('choose-another-card'));
    expect(find.text('Choose the microSD card'), findsOneWidget);
  });

  testWidgets('a card write\'s unsupported_host is no Windows question', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    await startApp(tester, engine);
    engine.cardErrors.add(
      const FakeCardError(
        'check',
        'unsupported_host',
        message: 'no UDisks2',
        hint: 'Install UDisks2, then try again.',
      ),
    );
    await toReview(tester);
    await confirmWrite(tester);
    expect(key('needs-windows-dialog'), findsNothing);
    expect(key('run-error'), findsOneWidget);
    expect(find.textContaining('Install UDisks2'), findsOneWidget);
  });

  testWidgets('switching to Android and back resets the plan', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toCard(tester);
    await tap(tester, key('drive-card-32'));
    await next(tester);
    expect(s.cardPlan, isNotNull);
    await tap(tester, key('rail-device'));
    await tap(tester, key('target-android'));
    expect(s.target, InstallTarget.android);
    expect(s.cardPlan, isNull);
    expect(s.furthest, WizardStep.device);
    expect(key('device-anbernic-rg-cube'), findsOneWidget);
    expect(key('rail-card'), findsNothing);
    await tap(tester, key('target-linux'));
    // The product is still chosen; the steps after it start again.
    expect(s.linuxProductId, arcS);
    expect(s.furthest, WizardStep.device);
    expect(tester.widget<ListTile>(key('rail-contents')).enabled, isFalse);
    await next(tester);
    expect(find.text('Choose the microSD card'), findsOneWidget);
  });
}
