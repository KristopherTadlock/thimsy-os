// A card that already has a Thimsy games drive: Keep is the default (OA-7),
// Erase is the other choice, and the confirmation, the write and Stop say
// which. A keep run that fails or is stopped after the wipe leaves the
// games drive out of the card's table: the engine can't keep it then, so
// the next write erases it, and Review says so first.
import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:thimsy_installer/engine/engine.dart';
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
    expect(
      find.text('Everything on this card is erased, the games drive too.'),
      findsOneWidget,
    );
    await tap(tester, key('write-button'));
    expect(
      find.text('Erase this card and write Thimsy Linux?'),
      findsOneWidget,
    );
    expect(
      find.textContaining('is erased, the games drive too.'),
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

  testWidgets('Stop while keeping says the next write erases the games drive', (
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
        "The card won't start, and writing it again erases its games drive.",
      ),
      findsOneWidget,
    );
    await tapRunning(tester, key('confirm-stop-yes'));
    await tester.pumpAndSettle();
    expect(s.busy, isFalse);
    expect(s.cardRun.error?.code, 'cancelled');

    // A stopped run has no drive_after: the wiped card is chosen again.
    expect(s.pickedDrive, isNull);
    expect(s.driveLost, isTrue);
    await tap(tester, key('card-try-again'));
    expect(find.text('Choose the microSD card'), findsOneWidget);
    // The same card, picked again: its games drive is remembered.
    await tap(tester, key('drive-card-lib'));
    await next(tester);
    await next(tester);
    expect(s.cardLibrary, isNull);
    expect(s.wipedLibrary?.label, 'THIMSY');
    expect(key('library-wiped'), findsOneWidget);
    expect(key('keep-library'), findsNothing);
    expect(key('erase-card'), findsNothing);
    await tap(tester, key('write-button'));
    expect(
      find.textContaining('is erased, the games drive too.'),
      findsOneWidget,
    );
    await tap(tester, key('confirm-write-yes'));
    expect(engine.calls.last, 'card-write $arcS $libPath none');
  });

  testWidgets('a failed keep run says the retry erases the games drive', (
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
    // The card has no partition table now: the listing (sent during the
    // write) shows no games drive. Its files are still there, but the
    // engine keeps only a games drive it finds in the table.
    expect(
      s.pickedDrive?.fingerprint,
      FakeEngine.wipedFingerprint('card-lib'),
    );
    expect(s.pickedDrive?.library, isNull);
    expect(s.cardLibrary, isNull);
    expect(s.wipedLibrary, isNotNull);

    await tap(tester, key('card-try-again'));
    expect(key('library-found'), findsNothing);
    expect(key('keep-library'), findsNothing);
    expect(key('library-wiped'), findsOneWidget);
    expect(
      find.text(
        'This card had a Thimsy games drive (29.4 GB, THIMSY). The last '
        "write stopped partway, so it can't be kept now. Writing the card "
        'erases it.',
      ),
      findsOneWidget,
    );
    await tap(tester, key('write-button'));
    expect(
      find.text('Erase this card and write Thimsy Linux?'),
      findsOneWidget,
    );
    expect(
      find.textContaining('is erased, the games drive too.'),
      findsOneWidget,
    );
    await tap(tester, key('confirm-write-yes'));
    // No --keep-library: the engine refuses it on a card without one.
    expect(engine.calls.last, 'card-write $arcS $libPath none');
    expect(key('card-written'), findsOneWidget);
    // Written again: nothing left to warn about.
    expect(s.wipedLibrary, isNull);
  });

  test('the fake engine refuses games drive flags like the engine', () async {
    final engine = FakeEngine(step: Duration.zero);
    Future<String?> refusal(String path, String fp, bool? keep) async {
      final events = await engine
          .cardWrite(
            device: arcS,
            drive: path,
            fingerprint: fp,
            keepLibrary: keep,
            dryRun: true,
          )
          .events
          .toList();
      return events.whereType<ErrorEvent>().firstOrNull?.code;
    }

    expect(await refusal('/dev/sdb', 'fp-card-32', true), 'bad_input');
    expect(await refusal(libPath, 'fp-card-lib', null), 'bad_input');
    expect(await refusal('/dev/sdb', 'fp-old', null), 'drive_changed');
    expect(await refusal(libPath, 'fp-card-lib', true), isNull);
    expect(await refusal('/dev/sdb', 'fp-card-32', null), isNull);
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
    expect(s.pickedDrive?.id, 'card-lib');
    expect(s.cardLibrary, isNull);
    // The user chose to erase it: no warning about a wiped games drive.
    expect(s.wipedLibrary, isNull);
    await tap(tester, key('card-try-again'));
    expect(key('library-found'), findsNothing);
    expect(key('library-wiped'), findsNothing);
    expect(key('erase-card'), findsOneWidget);
    await confirmWrite(tester);
    expect(engine.calls.last, 'card-write $arcS $libPath none');
  });
}
