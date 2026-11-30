// Trying again after a write that wiped the card's partition table: the
// card's fingerprint changed, and the error's drive_after says to what.
// Like the real `drives --watch`, the fake lists the wiped card while the
// write runs (after its `probe` stage) and sends nothing after the error.
import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';

import 'linux_test_helpers.dart';

void main() {
  testWidgets('a verify_failed with drive_after keeps the picked card', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    engine.cardErrors.add(
      const FakeCardError(
        'verify',
        'verify_failed',
        message: 'mismatch at 0x1f400000',
        hint: 'The card may be failing.',
        driveAfter: true,
      ),
    );
    await toReview(tester);
    await confirmWrite(tester);
    expect(s.cardRun.error?.driveAfter?.fingerprint, 'fp-card-32-wiped');
    expect(
      find.text("The card doesn't read back what was written"),
      findsOneWidget,
    );
    expect(find.textContaining('The card may be failing.'), findsOneWidget);

    // No listing came after the error: the wiped card the watch listed
    // during the write is rebound when the write ends.
    expect(s.pickedDrive?.id, 'card-32');
    expect(s.pickedDrive?.fingerprint, 'fp-card-32-wiped');
    expect(s.drive, isNotNull);
    expect(s.driveLost, isFalse);

    // Try again asks for the confirmation again.
    await tap(tester, key('card-try-again'));
    expect(
      tester.widget<FilledButton>(key('write-button')).onPressed,
      isNotNull,
    );
    await tap(tester, key('write-button'));
    expect(key('confirm-write'), findsOneWidget);
    await tap(tester, key('confirm-write-yes'));
    expect(
      engine.calls.where((c) => c == 'card-write $arcS /dev/sdb none'),
      hasLength(2),
    );
    expect(key('card-written'), findsOneWidget);
  });

  testWidgets('the 1 TB card needs its size typed again on the retry', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    engine.cardErrors.add(
      const FakeCardError('write', 'write_failed', driveAfter: true),
    );
    await toReview(tester, drive: 'card-1tb');
    await confirmWrite(tester, typed: '1000');
    expect(engine.lastConfirmSize, 1000);
    expect(
      s.pickedDrive?.fingerprint,
      FakeEngine.wipedFingerprint('card-1tb'),
    );
    await tap(tester, key('card-try-again'));
    await tap(tester, key('write-button'));
    expect(key('typed-size'), findsOneWidget);
    expect(
      tester.widget<FilledButton>(key('confirm-write-yes')).onPressed,
      isNull,
    );
    await tester.enterText(key('typed-size'), '1000');
    await tester.pumpAndSettle();
    await tap(tester, key('confirm-write-yes'));
    expect(
      engine.calls.where((c) => c == 'card-write $arcS /dev/sde none'),
      hasLength(2),
    );
    expect(engine.lastConfirmSize, 1000);
    expect(key('card-written'), findsOneWidget);
  });

  testWidgets('a failed keep run rebinds the card with its games drive', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    engine.cardErrors.add(
      const FakeCardError('verify', 'verify_failed', driveAfter: true),
    );
    await toReview(tester, drive: 'card-lib');
    await confirmWrite(tester);
    expect(s.cardRun.error?.code, 'verify_failed');
    // The wiped card (no table) is rebound, and the games drive the write
    // kept is still listed on it.
    expect(s.pickedDrive?.id, 'card-lib');
    expect(
      s.pickedDrive?.fingerprint,
      FakeEngine.wipedFingerprint('card-lib'),
    );
    expect(s.driveLost, isFalse);
    expect(s.cardLibrary?.label, 'THIMSY');
    expect(s.keepLibrary, isTrue);
    // The retry keeps it again.
    await tap(tester, key('card-try-again'));
    await confirmWrite(tester);
    expect(
      engine.calls.where((c) => c == 'card-write $arcS /dev/mmcblk0 keep'),
      hasLength(2),
    );
    expect(key('card-written'), findsOneWidget);
  });

  testWidgets('a listing with another fingerprint clears the pick', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    engine.cardErrors.add(
      const FakeCardError('verify', 'verify_failed', driveAfter: true),
    );
    await toReview(tester);
    await confirmWrite(tester);
    expect(s.pickedDrive?.fingerprint, 'fp-card-32-wiped');
    engine.pushDrives(
      drivesWith('card-32', {
        ...wiped('card-32'),
        'fingerprint': 'fp-card-32-something-else',
      }),
    );
    await tester.pumpAndSettle();
    expect(s.pickedDrive, isNull);
    expect(s.driveLost, isTrue);
    // Try again goes to the card step: the card has to be chosen again.
    await tap(tester, key('card-try-again'));
    expect(find.text('Choose the microSD card'), findsOneWidget);
    expect(key('drive-lost'), findsOneWidget);
    expect(tester.widget<ListTile>(key('rail-review')).enabled, isFalse);
  });

  testWidgets('without drive_after a wiped card is not rebound', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    engine.cardErrors.add(const FakeCardError('probe', 'drive_busy'));
    await toReview(tester);
    await confirmWrite(tester);
    expect(s.cardRun.error?.driveAfter, isNull);
    // The watch listed the wiped card during the write; nothing more comes.
    expect(s.pickedDrive, isNull);
    expect(s.driveLost, isTrue);
    await tap(tester, key('card-try-again'));
    expect(find.text('Choose the microSD card'), findsOneWidget);
    expect(key('drive-lost'), findsOneWidget);
  });

  testWidgets('a drive watch that ended during the write starts again', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero)
      ..cardWriteGate = Completer<void>();
    final s = await startApp(tester, engine);
    engine.cardErrors.add(
      const FakeCardError('verify', 'verify_failed', driveAfter: true),
    );
    await toReview(tester);
    await confirmWriteHeld(tester);
    // Past the wipe, the watch ends by itself.
    expect(s.cardRun.stage, 'probe');
    await engine.endDriveWatches();
    await pumpFor(tester);
    expect(s.drivesError?.code, 'drives_stopped');
    expect(engine.driveWatches, 0);
    engine.cardWriteGate!.complete();
    await tester.pumpAndSettle();

    // The failed write started the watch again, and its first listing
    // rebound the wiped card.
    expect(s.cardRun.error?.code, 'verify_failed');
    expect(engine.driveWatches, 1);
    expect(s.drivesError, isNull);
    expect(key('drives-error'), findsNothing);
    expect(s.pickedDrive?.fingerprint, 'fp-card-32-wiped');
    await tap(tester, key('card-try-again'));
    expect(key('write-button'), findsOneWidget);
  });

  testWidgets('a finished card that is ejected is just gone', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toReview(tester);
    await confirmWrite(tester);
    expect(s.cardRun.ok, isTrue);
    // The wiped card listed during the write is not the picked one, and
    // nothing has to be chosen again.
    expect(s.pickedDrive, isNull);
    expect(s.driveLost, isFalse);
    engine.pushDrives(drivesWith('card-32'));
    await tester.pumpAndSettle();
    expect(s.pickedDrive, isNull);
    expect(s.driveLost, isFalse);
    // Next still goes on to Done.
    await next(tester);
    expect(find.text('Your card is ready'), findsOneWidget);
  });
}
