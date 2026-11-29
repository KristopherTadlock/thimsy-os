// The Linux device list: products that can't get a card, search, and the
// variant questions whose answers pick one exact device.
import 'package:flutter_test/flutter_test.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';
import 'package:thimsy_installer/state/app_state.dart';

import 'linux_test_helpers.dart';

const plus = 'anbernic-rg35xx-plus';

void main() {
  testWidgets('a product with variants asks until one device is picked', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await tap(tester, key('target-linux'));
    await tap(tester, key('linux-device-$plus'));

    expect(
      find.text('Which memory does your RG35XX Plus have?'),
      findsOneWidget,
    );
    expect(find.text('Which screen does it have?'), findsOneWidget);
    expect(
      find.text('The label under the battery says DDR3.'),
      findsOneWidget,
    );
    expect(key('variant-answer-all'), findsOneWidget);
    expect(s.linuxDevice, isNull);
    expect(nextEnabled(tester), isFalse);

    // One answer is not enough.
    await tap(tester, key('variant-memory-ddr4'));
    expect(s.linuxDevice, isNull);
    expect(nextEnabled(tester), isFalse);

    await tap(tester, key('variant-screen-v1'));
    expect(key('variant-answer-all'), findsNothing);
    expect(s.linuxDevice?.id, 'anbernic-rg35xx-plus-ddr4-v1');
    expect(nextEnabled(tester), isTrue);

    // A tested model goes straight on, and the watch is for that device.
    await next(tester);
    expect(key('untested-dialog'), findsNothing);
    expect(engine.calls, contains('drives anbernic-rg35xx-plus-ddr4-v1'));
  });

  testWidgets('answers that pick a device without a card say why', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await tap(tester, key('target-linux'));
    await tap(tester, key('linux-device-$plus'));
    await tap(tester, key('variant-memory-ddr3'));
    await tap(tester, key('variant-screen-v2'));
    expect(s.linuxDevice?.installable, isFalse);
    expect(key('linux-device-not-offered'), findsOneWidget);
    expect(find.text('Not ready yet: wave 2'), findsOneWidget);
    expect(nextEnabled(tester), isFalse);

    // Another answer: an untested model, asked about on Next.
    await tap(tester, key('variant-screen-v1'));
    expect(key('linux-device-not-offered'), findsNothing);
    await next(tester);
    expect(key('untested-dialog'), findsOneWidget);
    await tap(tester, key('untested-cancel'));
    expect(s.step, WizardStep.device);
    await next(tester);
    await tap(tester, key('untested-continue'));
    expect(s.step, WizardStep.card);
  });

  testWidgets('changing an answer resets the plan and the steps after it', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await tap(tester, key('target-linux'));
    await tap(tester, key('linux-device-$plus'));
    await tap(tester, key('variant-memory-ddr4'));
    await tap(tester, key('variant-screen-v1'));
    await next(tester);
    await tap(tester, key('drive-card-32'));
    await next(tester);
    expect(s.cardPlan?.device, 'anbernic-rg35xx-plus-ddr4-v1');
    expect(s.furthest, WizardStep.contents);

    await tap(tester, key('rail-device'));
    await tap(tester, key('variant-screen-v2'));
    expect(s.cardPlan, isNull);
    expect(s.furthest, WizardStep.device);
    expect(s.linuxDevice?.id, 'anbernic-rg35xx-plus-ddr4-v2');
    // The card stays picked; the new device's plan is fetched.
    await next(tester);
    expect(s.pickedDrive?.id, 'card-32');
    await next(tester);
    expect(engine.calls, contains('card-plan anbernic-rg35xx-plus-ddr4-v2'));
  });

  testWidgets('show all lists the devices that are coming, disabled', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await tap(tester, key('target-linux'));
    expect(key('linux-device-anbernic-rg353v'), findsNothing);
    await tap(tester, key('linux-show-all'));
    expect(key('linux-device-anbernic-rg353v'), findsOneWidget);
    expect(find.text('Not ready yet: wave 1'), findsOneWidget);
    expect(
      find.text('Not offered: needs OpenABL written to internal storage'),
      findsOneWidget,
    );
    await tap(tester, key('linux-device-anbernic-rg353v'));
    expect(s.linuxProductId, isNull);
    expect(nextEnabled(tester), isFalse);
  });

  testWidgets('search finds products by name, maker or chip', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    await startApp(tester, engine);
    await tap(tester, key('target-linux'));
    await tester.enterText(key('linux-search'), 'h700');
    await tester.pumpAndSettle();
    expect(key('linux-device-$plus'), findsOneWidget);
    expect(key('linux-device-$arcD'), findsNothing);
    await tester.enterText(key('linux-search'), 'zzz');
    await tester.pumpAndSettle();
    expect(key('linux-no-results'), findsOneWidget);
    expect(find.text('No devices match “zzz”'), findsOneWidget);
  });
}
