// The Done step for a card: the engine's steps for this device and write.
import 'package:flutter_test/flutter_test.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';

import 'linux_test_helpers.dart';

void main() {
  testWidgets('a card that wasn\'t ejected says to eject it first', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero)..notEjected = true;
    final s = await startApp(tester, engine);
    await toReview(tester);
    await confirmWrite(tester);
    expect(key('card-written'), findsOneWidget);
    expect(s.cardEjected, isFalse);
    await next(tester);
    expect(key('not-ejected'), findsOneWidget);
    expect(
      find.text(
        "Thimsy Installer couldn't eject the card. The card is complete.",
      ),
      findsOneWidget,
    );
    expect(
      find.text(
        "Eject the card in your computer's file manager, then take it out.",
      ),
      findsOneWidget,
    );
    expect(find.text('Take the card out of this computer.'), findsNothing);
  });

  testWidgets('a device that starts with a key held shows the key step', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    await startApp(tester, engine);
    await toReview(tester, product: arcS);
    await confirmWrite(tester);
    await next(tester);
    expect(
      find.text(
        'Hold Vol- and turn the Anbernic RG ARC-S on. Let go when the '
        'screen lights up.',
      ),
      findsOneWidget,
    );
    expect(
      find.text('Put it in slot 1 (TF1) of your Anbernic RG ARC-S.'),
      findsOneWidget,
    );
    expect(key('not-ejected'), findsNothing);
    expect(find.text('Good to know'), findsOneWidget);
  });

  testWidgets('without the write\'s own steps, the eject comes first', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero)
      ..notEjected = true
      ..resultGuides = false;
    final s = await startApp(tester, engine);
    await toReview(tester);
    await confirmWrite(tester);
    expect(s.cardEjected, isFalse);
    expect(s.cardGuidesFromWrite, isFalse);
    await next(tester);
    expect(key('not-ejected'), findsOneWidget);
    // The plan's steps don't know the card is still in: their step 1 (take
    // it out) becomes the eject, said once (not also in the notice).
    expect(
      find.text("Eject it in your computer's file manager, then take it out."),
      findsOneWidget,
    );
    expect(find.text('Take the card out of this computer.'), findsNothing);
    final first = tester.getTopLeft(
      find.text("Eject it in your computer's file manager, then take it out."),
    );
    final second = tester.getTopLeft(
      find.text('Put it in slot 1 (TF1) of your Anbernic RG ARC-S.'),
    );
    expect(first.dy, lessThan(second.dy));
  });

  testWidgets('without the write\'s own steps, the plan\'s are shown', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    final s = await startApp(tester, engine);
    await toReview(tester);
    // Before any write, the Done texts come from the plan.
    expect(
      s.cardGuides.steps.map((g) => g.title),
      contains('Take the card out of this computer.'),
    );
  });
}
