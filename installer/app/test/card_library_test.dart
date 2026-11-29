// A card that already has a Thimsy games drive: Keep is the default (OA-7),
// Erase is the other choice, and the confirmation, the write and Stop say
// which.
import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';

import 'linux_test_helpers.dart';

const libPath = '/dev/mmcblk0';

void main() {
  testWidgets('a card with a games drive keeps it by default', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toCard(tester);
    expect(find.textContaining('Has a Thimsy games drive'), findsOneWidget);
    await tap(tester, key('drive-card-lib'));
    await next(tester);
    await next(tester);

    expect(key('library-found'), findsOneWidget);
    expect(
      find.text('This card has a Thimsy games drive (29.4 GB, THIMSY).'),
      findsOneWidget,
    );
    expect(key('keep-library'), findsOneWidget);
    expect(key('erase-library'), findsOneWidget);
    expect(s.keepLibrary, isTrue);
    expect(key('erase-card'), findsNothing);

    await tap(tester, key('write-button'));
    expect(find.text('Write Thimsy Linux to this card?'), findsOneWidget);
    expect(
      find.textContaining('The games drive on SD card · 31.9 GB'),
      findsOneWidget,
    );
    await tap(tester, key('confirm-write-yes'));
    expect(engine.calls, contains('card-write $arcS $libPath keep'));
    expect(key('card-written'), findsOneWidget);
    await next(tester);
    expect(
      find.text('The first start finds your games drive and keeps it.'),
      findsOneWidget,
    );
  });

  testWidgets('Erase everything erases the games drive too', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toReview(tester, drive: 'card-lib');
    await tap(tester, key('erase-library'));
    expect(s.keepLibrary, isFalse);
    expect(key('erase-card'), findsOneWidget);
    await tap(tester, key('write-button'));
    expect(
      find.text('Erase this card and write Thimsy Linux?'),
      findsOneWidget,
    );
    await tap(tester, key('confirm-write-yes'));
    expect(engine.calls, contains('card-write $arcS $libPath erase'));
  });

  testWidgets('a card without a games drive passes neither flag', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    await startApp(tester, engine);
    await toReview(tester);
    expect(key('keep-library'), findsNothing);
    await confirmWrite(tester);
    expect(engine.calls, contains('card-write $arcS /dev/sdb none'));
  });

  testWidgets('picking another card goes back to keeping', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toReview(tester, drive: 'card-lib');
    await tap(tester, key('erase-library'));
    await tap(tester, key('rail-card'));
    await tap(tester, key('drive-card-32'));
    await tap(tester, key('drive-card-lib'));
    expect(s.keepLibrary, isTrue);
  });

  testWidgets('Stop while keeping says the games drive is kept', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero)
      ..cardWriteGate = Completer<void>();
    final s = await startApp(tester, engine);
    await toReview(tester, drive: 'card-lib');
    await confirmWriteHeld(tester);
    expect(s.stopNeedsConfirmation, isTrue);
    await tapRunning(tester, key('stop-write'));
    expect(
      find.text(
        "The card won't start, but its games drive is kept. You can write "
        'it again.',
      ),
      findsOneWidget,
    );
    await tapRunning(tester, key('confirm-stop-yes'));
    await tester.pumpAndSettle();
    expect(s.busy, isFalse);
  });

  testWidgets('a failed keep run offers Keep again on the wiped card', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    engine.cardErrors.add(
      const FakeCardError('write', 'write_failed', driveAfter: true),
    );
    await toReview(tester, drive: 'card-lib');
    await confirmWrite(tester);
    expect(key('run-error'), findsOneWidget);
    // The card has no partition table now: the listing shows no games
    // drive, but it is still there.
    engine.pushDrives(drivesWith('card-lib', wiped('card-lib')));
    await tester.pumpAndSettle();
    expect(
      s.pickedDrive?.fingerprint,
      FakeEngine.wipedFingerprint('card-lib'),
    );
    expect(s.pickedDrive?.library, isNull);
    expect(s.cardLibrary, isNotNull);

    await tap(tester, key('card-try-again'));
    expect(key('library-found'), findsOneWidget);
    expect(s.keepLibrary, isTrue);
    await confirmWrite(tester);
    expect(
      engine.calls.where((c) => c == 'card-write $arcS $libPath keep'),
      hasLength(2),
    );
  });

  testWidgets('after a failed erase run the games drive is gone', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    engine.cardErrors.add(
      const FakeCardError('verify', 'verify_failed', driveAfter: true),
    );
    await toReview(tester, drive: 'card-lib');
    await tap(tester, key('erase-library'));
    await confirmWrite(tester);
    engine.pushDrives(drivesWith('card-lib', wiped('card-lib')));
    await tester.pumpAndSettle();
    expect(s.pickedDrive?.id, 'card-lib');
    expect(s.cardLibrary, isNull);
    await tap(tester, key('card-try-again'));
    expect(key('library-found'), findsNothing);
    await confirmWrite(tester);
    expect(engine.calls.last, 'card-write $arcS $libPath none');
  });
}
