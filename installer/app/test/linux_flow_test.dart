// The Linux microSD card flow, start to finish, with the fake engine:
// device, card, downloads, review, write, done.
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';
import 'package:thimsy_installer/state/app_state.dart';

import 'linux_test_helpers.dart';

void main() {
  testWidgets('Linux card walkthrough with the fake engine', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);

    // Android is the default; Linux has its own catalog.
    expect(key('device-anbernic-rg-cube'), findsOneWidget);
    await tap(tester, key('target-linux'));
    expect(engine.calls, contains('linux-catalog'));
    expect(key('device-anbernic-rg-cube'), findsNothing);

    // The rail shows only the Linux steps.
    for (final step in ['device', 'card', 'contents', 'review', 'write']) {
      expect(key('rail-$step'), findsOneWidget, reason: step);
    }
    expect(key('rail-done'), findsOneWidget);
    for (final step in [
      'profile',
      'journey',
      'build',
      'backup',
      'unlock',
      'connect',
      'install',
      'firstBoot',
    ]) {
      expect(key('rail-$step'), findsNothing, reason: step);
    }

    // Only products that can get a card are listed.
    expect(key('linux-device-$arcD'), findsOneWidget);
    expect(key('linux-device-anbernic-rg353v'), findsNothing);
    expect(key('linux-device-retroid-pocket-5'), findsNothing);
    expect(nextEnabled(tester), isFalse);
    expect(key('linux-note-$arcD'), findsOneWidget);
    expect(find.text('Untested'), findsWidgets);

    // The ARC-D was never reported working: Next asks first.
    await tap(tester, key('linux-device-$arcD'));
    expect(nextEnabled(tester), isTrue);
    await next(tester);
    expect(key('untested-dialog'), findsOneWidget);
    expect(
      find.text('This device hasn\'t been tested with Thimsy Linux yet'),
      findsOneWidget,
    );
    await tap(tester, key('untested-continue'));

    // The card step lists the SD cards and card readers, empty ones too.
    expect(find.text('Choose the microSD card'), findsOneWidget);
    expect(engine.calls, contains('drives $arcD'));
    expect(key('drive-card-32'), findsOneWidget);
    expect(key('drive-card-1tb'), findsOneWidget);
    expect(key('drive-maybe-64'), findsOneWidget);
    expect(key('drive-slot-empty'), findsOneWidget);
    expect(find.textContaining('Names: NO NAME'), findsOneWidget);
    expect(nextEnabled(tester), isFalse);
    await tap(tester, key('drive-card-32'));
    expect(nextEnabled(tester), isTrue);
    await next(tester);

    // Downloads: the release's parts, the firmware, the total.
    expect(find.text('What will be downloaded'), findsOneWidget);
    expect(engine.calls, contains('card-plan $arcD'));
    expect(
      find.text('Thimsy Linux 0.1.0-alpha1 for the Anbernic RG ARC-D'),
      findsOneWidget,
    );
    expect(
      find.textContaining(
        'Card parts: Boot loader, Boot loader (second stage), Linux kernel '
        'and device tree, System, Settings partition',
      ),
      findsOneWidget,
    );
    expect(
      find.text(
        'Device firmware from linux-firmware 20260309, ROCKNIX 20261101',
      ),
      findsOneWidget,
    );
    expect(find.textContaining('Files and licences (3)'), findsOneWidget);
    expect(
      find.text('Total: 656 MB, written straight to the card.'),
      findsOneWidget,
    );
    expect(key('untested-notice'), findsOneWidget);
    // The firmware list opens to each file, its source and licence.
    await tap(tester, key('contents-firmware'));
    expect(find.text('rtw88/rtw8821c_fw.bin'), findsOneWidget);
    expect(
      find.text('wifi · linux-firmware 20260309 · Redistributable, Realtek'),
      findsOneWidget,
    );
    await next(tester);

    // Review: what is erased, and that the device itself isn't changed.
    expect(find.text('Review'), findsWidgets);
    expect(key('erase-card'), findsOneWidget);
    expect(key('device-untouched'), findsOneWidget);
    expect(
      find.text(
        'Your Anbernic RG ARC-D is not changed: its internal storage stays '
        'as it is.',
      ),
      findsOneWidget,
    );
    expect(key('keep-library'), findsNothing);
    expect(key('next'), findsNothing);
    await tap(tester, key('write-button'));
    expect(key('confirm-write'), findsOneWidget);
    expect(
      find.text('Erase this card and write Thimsy Linux?'),
      findsOneWidget,
    );
    expect(
      find.text(
        'Everything on SD card · 31.9 GB · Generic STORAGE DEVICE · NO NAME '
        'is erased.',
      ),
      findsOneWidget,
    );
    // A plain card needs no typing.
    expect(key('typed-size'), findsNothing);
    await tap(tester, key('confirm-write-yes'));

    // Write: every stage, then the card is written.
    expect(engine.calls, contains('card-write $arcD /dev/sdb none'));
    for (final st in [
      'check',
      'fetch_firmware',
      'unmount',
      'elevate',
      'probe',
      'write',
      'verify',
      'firmware',
      'finish',
      'eject',
    ]) {
      expect(key('card-stage-$st'), findsOneWidget, reason: st);
    }
    expect(
      find.text('Downloading and writing: Settings partition'),
      findsOneWidget,
    );
    expect(key('card-written'), findsOneWidget);
    expect(key('stop-write'), findsNothing);
    expect(key('back'), findsNothing);
    expect(s.cardRun.logPath, endsWith('-card-write-$arcD.log'));
    await next(tester);

    // Done: what to do with the card.
    expect(find.text('Your card is ready'), findsOneWidget);
    expect(find.text('Take the card out of this computer.'), findsOneWidget);
    expect(
      find.text('Put it in slot 1 (TF1) of your Anbernic RG ARC-D.'),
      findsOneWidget,
    );
    expect(
      find.text(
        'Turn the Anbernic RG ARC-D on. It starts Thimsy from the card.',
      ),
      findsOneWidget,
    );
    expect(find.textContaining('The first start takes longer'), findsOneWidget);
    expect(find.textContaining('To start Android again'), findsOneWidget);
    expect(
      find.textContaining(
        'This card only starts on this model: Anbernic RG ARC-D.',
      ),
      findsOneWidget,
    );
    expect(key('not-ejected'), findsNothing);
    // Nothing was kept on this computer: nothing to free up.
    expect(key('free-up-space'), findsNothing);
    expect(engine.calls.where((c) => c.startsWith('clean')), isEmpty);

    // Write another card: the card step again, same device.
    await tap(tester, key('write-another'));
    expect(find.text('Choose the microSD card'), findsOneWidget);
    expect(s.linuxDevice?.id, arcD);
    expect(s.pickedDrive, isNull);
    expect(nextEnabled(tester), isFalse);

    // The untested question is asked once per device.
    await tap(tester, key('rail-device'));
    await next(tester);
    expect(key('untested-dialog'), findsNothing);
    expect(find.text('Choose the microSD card'), findsOneWidget);
  });

  testWidgets('a dry run writes nothing and shows the plan', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toReview(tester);
    await tap(tester, find.text('Advanced'));
    await tap(tester, key('dry-run'));
    expect(find.text('Start dry run'), findsOneWidget);
    // No confirmation: nothing is written and no permission is asked.
    await tap(tester, key('write-button'));
    expect(key('confirm-write'), findsNothing);
    expect(engine.calls, contains('card-write $arcS /dev/sdb none dry'));
    expect(key('card-stage-check'), findsOneWidget);
    expect(key('card-stage-write'), findsNothing);
    expect(find.text('Dry run finished: nothing was written'), findsOneWidget);
    expect(key('card-plan-lines'), findsOneWidget);
    expect(find.textContaining('root: System'), findsOneWidget);
    // There's no card to go on with.
    expect(nextEnabled(tester), isFalse);
    expect(s.canProceed(WizardStep.write), isFalse);
    await tap(tester, key('back-to-review'));
    expect(key('write-button'), findsOneWidget);
  });

  testWidgets('without checking, the write passes --no-verify', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    await startApp(tester, engine);
    await toReview(tester);
    await tap(tester, find.text('Advanced'));
    await tap(tester, key('verify-card'));
    await confirmWrite(tester);
    expect(engine.calls, contains('card-write $arcS /dev/sdb none no-verify'));
    expect(key('card-stage-verify'), findsNothing);
    expect(key('card-written'), findsOneWidget);
  });

  testWidgets('keeping a copy checks the space first, then frees up on Done', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero, freeBytes: 1000);
    final s = await startApp(tester, engine);
    await toCard(tester);
    await tap(tester, key('drive-card-32'));
    await next(tester);
    await tap(tester, key('contents-advanced'));
    await tap(tester, key('keep-copy'));
    expect(engine.calls, contains('card-plan $arcS keep-in'));
    expect(
      find.text(
        'Total: 656 MB, saved on this computer, then written to the card.',
      ),
      findsOneWidget,
    );
    expect(key('keep-copy-space'), findsOneWidget);

    // Not enough room: the space dialog, and Next stays on Downloads.
    await next(tester);
    expect(key('space-dialog'), findsOneWidget);
    expect(s.step, WizardStep.contents);
    engine.freeBytes = 100000000000;
    await tap(tester, key('space-check-again'));
    expect(key('space-dialog'), findsNothing);
    expect(s.step, WizardStep.review);

    await confirmWrite(tester);
    expect(engine.calls, contains('card-write $arcS /dev/sdb none keep-in'));
    await next(tester);
    expect(find.text('Your card is ready'), findsOneWidget);
    expect(key('free-up-space'), findsOneWidget);
    expect(engine.calls, contains('clean dry'));
  });

  testWidgets('the Android flow keeps its steps', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    expect(s.target, InstallTarget.android);
    for (final step in ['card', 'contents', 'write']) {
      expect(key('rail-$step'), findsNothing, reason: step);
    }
    for (final step in ['device', 'profile', 'journey', 'build', 'review']) {
      expect(key('rail-$step'), findsOneWidget, reason: step);
    }
    expect(s.isSkipped(WizardStep.card), isTrue);
    expect(s.isSkipped(WizardStep.contents), isTrue);
    expect(s.isSkipped(WizardStep.write), isTrue);
    await tap(tester, key('device-anbernic-rg-cube'));
    await next(tester);
    expect(find.text('Choose an experience'), findsOneWidget);
    expect(engine.calls.where((c) => c.startsWith('drives')), isEmpty);
    expect(engine.calls, isNot(contains('linux-catalog')));
  });
}
