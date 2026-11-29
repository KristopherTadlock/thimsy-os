// Trying again after a write that wiped the card's partition table: the
// card's fingerprint changed, and the error's drive_after says to what.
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

    // The wiped card shows up with the fingerprint the engine reported.
    engine.pushDrives(drivesWith('card-32', wiped('card-32')));
    await tester.pumpAndSettle();
    expect(s.pickedDrive?.id, 'card-32');
    expect(s.pickedDrive?.fingerprint, 'fp-card-32-wiped');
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

  testWidgets('the USB disk needs its size typed again on the retry', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    engine.cardErrors.add(
      const FakeCardError('write', 'write_failed', driveAfter: true),
    );
    await toReview(tester, drive: 'usb-1tb');
    await confirmWrite(tester, typed: '1000');
    engine.pushDrives(drivesWith('usb-1tb', wiped('usb-1tb')));
    await tester.pumpAndSettle();
    expect(
      s.pickedDrive?.fingerprint,
      FakeEngine.wipedFingerprint('usb-1tb'),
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

  testWidgets('without drive_after a wiped-looking card is not rebound', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    engine.cardErrors.add(const FakeCardError('probe', 'drive_busy'));
    await toReview(tester);
    await confirmWrite(tester);
    expect(s.cardRun.error?.driveAfter, isNull);
    engine.pushDrives(drivesWith('card-32', wiped('card-32')));
    await tester.pumpAndSettle();
    expect(s.pickedDrive, isNull);
    expect(s.driveLost, isTrue);
  });

  testWidgets('a finished card that is ejected is just gone', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toReview(tester);
    await confirmWrite(tester);
    expect(s.cardRun.ok, isTrue);
    engine.pushDrives(drivesWith('card-32'));
    await tester.pumpAndSettle();
    expect(s.pickedDrive, isNull);
    expect(s.driveLost, isFalse);
    // Next still goes on to Done.
    await next(tester);
    expect(find.text('Your card is ready'), findsOneWidget);
  });
}
