// The firmware packs on the Downloads step and in Review, with the fake
// engine: the USB adapter pack when the device needs it (on by default),
// when it is optional, and when it doesn't fit the card.
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';

import 'linux_test_helpers.dart';

const pack = 'usb-adapters';
const always =
    'Always on for this device: its Wi-Fi comes from a USB adapter.';
const noRoom = "It doesn't fit on this device's card, so it can't be added.";

/// The pack as `card-plan` lists it (the fake adds `on`).
Map<String, dynamic> usbAdapters({
  bool isDefault = false,
  bool fits = true,
  String? note,
}) => {
  'id': pack,
  'name': 'USB Wi-Fi and Bluetooth adapters',
  'summary': 'Firmware for USB Wi-Fi and Bluetooth adapters',
  'note': note,
  'default': isDefault,
  'fits': fits,
  'bytes': 4864795,
};

/// Device → card → Downloads.
Future<void> toContents(WidgetTester tester) async {
  await toCard(tester);
  await tap(tester, key('drive-card-32'));
  await next(tester);
  expect(find.text('What will be downloaded'), findsOneWidget);
}

SwitchListTile packSwitch(WidgetTester tester) =>
    tester.widget<SwitchListTile>(key('pack-$pack'));

Iterable<String> planCalls(FakeEngine e) =>
    e.calls.where((c) => c.startsWith('card-plan'));

void main() {
  testWidgets('a default pack is on, can\'t be turned off, and says why', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero)
      ..cardPacks = [usbAdapters(isDefault: true, note: always)];
    await startApp(tester, engine);
    await toContents(tester);
    expect(find.text('USB Wi-Fi and Bluetooth adapters'), findsOneWidget);
    expect(
      find.text('Firmware for USB Wi-Fi and Bluetooth adapters · 4.9 MB'),
      findsOneWidget,
    );
    expect(find.text(always), findsOneWidget);
    expect(packSwitch(tester).value, isTrue);
    expect(packSwitch(tester).onChanged, isNull);
    // The engine adds a default pack itself: it is never passed.
    expect(planCalls(engine), everyElement(isNot(contains('packs'))));

    await next(tester);
    expect(key('row-packs'), findsOneWidget);
    expect(
      find.descendant(
        of: key('row-packs'),
        matching: find.text('USB Wi-Fi and Bluetooth adapters'),
      ),
      findsOneWidget,
    );
    await confirmWrite(tester);
    expect(engine.calls, contains('card-write $arcS /dev/sdb none'));
  });

  testWidgets('an optional pack is off until it is turned on', (tester) async {
    final engine = FakeEngine(step: Duration.zero)
      ..cardPacks = [usbAdapters()];
    await startApp(tester, engine);
    await toContents(tester);
    expect(packSwitch(tester).value, isFalse);
    expect(packSwitch(tester).onChanged, isNotNull);
    expect(key('pack-note-$pack'), findsNothing);

    await tap(tester, key('pack-$pack'));
    expect(engine.calls, contains('card-plan $arcS packs $pack'));
    expect(packSwitch(tester).value, isTrue);

    await next(tester);
    expect(key('row-packs'), findsOneWidget);
    await confirmWrite(tester);
    expect(
      engine.calls,
      contains('card-write $arcS /dev/sdb none packs $pack'),
    );
  });

  testWidgets('a pack that doesn\'t fit can\'t be turned on, and says so', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero)
      ..cardPacks = [usbAdapters(fits: false, note: noRoom)];
    final s = await startApp(tester, engine);
    await toContents(tester);
    expect(find.text(noRoom), findsOneWidget);
    expect(packSwitch(tester).value, isFalse);
    expect(packSwitch(tester).onChanged, isNull);

    // Never asked for, not even by a stray call.
    final before = planCalls(engine).length;
    await tap(tester, key('pack-$pack'));
    s.setPack(pack, true);
    await tester.pumpAndSettle();
    expect(s.packs, isEmpty);
    expect(planCalls(engine).length, before);

    await next(tester);
    expect(key('row-packs'), findsNothing);
    await confirmWrite(tester);
    expect(engine.calls, contains('card-write $arcS /dev/sdb none'));
  });
}
