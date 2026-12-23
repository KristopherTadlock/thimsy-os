// The shared widgets and texts of lib/widgets/common.dart that no walkthrough
// test reaches: guide links, sizes, and errors that have no run.
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:thimsy_installer/engine/engine.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';
import 'package:thimsy_installer/l10n/app_localizations.dart';
import 'package:thimsy_installer/main.dart';
import 'package:thimsy_installer/state/app_state.dart';
import 'package:thimsy_installer/widgets/common.dart';

Finder key(String k) => find.byKey(ValueKey(k));

final en = lookupAppLocalizations(const Locale('en'));

/// Its engine program can't be started.
class _BlockedEngine extends FakeEngine {
  _BlockedEngine() : super(step: Duration.zero);

  @override
  Future<Catalog> catalog() async => throw const EngineException(
    ErrorEvent(
      code: 'engine_missing',
      message: 'Access is denied',
      local: true,
      args: {'path': '/opt/engine'},
    ),
  );
}

void main() {
  test('sizes round up into the next unit', () {
    expect(formatBytes(999), '999 B');
    expect(formatBytes(999499), '999 KB');
    expect(formatBytes(999500), '1.0 MB');
    expect(formatBytes(999999999), '1.0 GB');
  });

  test('a full drive has 0 B free', () {
    final text = spaceProblemText(
      en,
      reason: 'not_enough_space',
      need: 20500000000,
      free: 0,
      drive: 'D:',
    );
    expect(text, contains('needs 20.5 GB, 0 B available on D:'));
  });

  test('only web addresses are links', () {
    expect(webLink('https://x.org/a#b')?.host, 'x.org');
    expect(webLink('http://x.org')?.host, 'x.org');
    for (final not in [null, '', 'x.org', 'file:///etc', 'app:x', 'http://[']) {
      expect(webLink(not), isNull, reason: '$not');
    }
  });

  testWidgets('a guide link opens in the browser, or says it did not', (
    tester,
  ) async {
    final original = openLink;
    addTearDown(() => openLink = original);
    final opened = <String>[];
    openLink = (link) async => opened.add('$link');
    await tester.pumpWidget(
      const MaterialApp(
        localizationsDelegates: [
          AppLocalizations.delegate,
          ...GlobalMaterialLocalizations.delegates,
        ],
        supportedLocales: AppLocalizations.supportedLocales,
        home: Scaffold(
          body: GuideList([
            GuideStep('One', 'first', 'https://x.org/guide'),
            GuideStep('Two', 'second', 'file:///tmp/run'),
          ]),
        ),
      ),
    );
    // The second step's text is there, without a button.
    expect(find.text('second'), findsOneWidget);
    expect(find.byIcon(Icons.open_in_new), findsOneWidget);
    await tester.tap(find.byIcon(Icons.open_in_new));
    await tester.pumpAndSettle();
    expect(opened, ['https://x.org/guide']);
    expect(find.byType(SnackBar), findsNothing);

    openLink = (link) async => throw StateError('no browser');
    await tester.tap(find.byIcon(Icons.open_in_new));
    await tester.pumpAndSettle();
    expect(find.text(en.openFailed('https://x.org/guide')), findsOneWidget);
  });

  testWidgets("why the engine didn't start is shown, and copied", (
    tester,
  ) async {
    tester.view.physicalSize = const Size(1600, 1400);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    final messenger = tester.binding.defaultBinaryMessenger;
    String? copied;
    var refuse = true;
    messenger.setMockMethodCallHandler(SystemChannels.platform, (call) async {
      if (call.method != 'Clipboard.setData') return null;
      if (refuse) throw PlatformException(code: 'Clipboard error');
      copied = (call.arguments as Map)['text'] as String?;
      return null;
    });
    addTearDown(
      () => messenger.setMockMethodCallHandler(SystemChannels.platform, null),
    );
    final state = AppState(_BlockedEngine(), onAndroid: false);
    await tester.pumpWidget(ThimsyInstallerApp(state: state));
    await tester.pumpAndSettle();

    await tester.tap(key('error-details'));
    await tester.pumpAndSettle();
    expect(find.text('Access is denied'), findsOneWidget);

    // Another program holds the clipboard, then lets go of it.
    await tester.tap(key('copy-details'));
    await tester.pumpAndSettle();
    expect(find.text(en.copyFailed), findsOneWidget);
    refuse = false;
    await tester.tap(key('copy-details'));
    await tester.pumpAndSettle();
    expect(copied, contains('engine_missing: Access is denied'));
  });
}
