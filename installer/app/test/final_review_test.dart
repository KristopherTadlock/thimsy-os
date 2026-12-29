// Final review round: update mode, translated error titles, failed driver
// installs and cleans, download mode again, Linux device access, picked
// files in the space check, freeing space before a build, deleting
// backups, the Review partitions row and "Copy details".
import 'dart:async';

import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:thimsy_installer/engine/engine.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';
import 'package:thimsy_installer/l10n/app_localizations.dart';
import 'package:thimsy_installer/main.dart';
import 'package:thimsy_installer/screens/review_screen.dart';
import 'package:thimsy_installer/state/app_state.dart';
import 'package:thimsy_installer/widgets/common.dart';

Finder key(String k) => find.byKey(ValueKey(k));

const cube = 'anbernic-rg-cube';
final en = lookupAppLocalizations(const Locale('en'));

class MemoryStore implements LanguageStore {
  String? value;
  MemoryStore([this.value]);
  @override
  String? load() => value;
  @override
  Future<void> save(String? code) async => value = code;
}

Future<AppState> start(
  WidgetTester tester,
  FakeEngine engine, {
  String? language,
  String workspace = '',
}) async {
  tester.view.physicalSize = const Size(1600, 1400);
  tester.view.devicePixelRatio = 1;
  addTearDown(tester.view.reset);
  final state = AppState(
    engine,
    onAndroid: false,
    workspace: workspace,
    languageStore: language == null ? null : MemoryStore(language),
  );
  await tester.pumpWidget(ThimsyInstallerApp(state: state));
  await tester.pumpAndSettle();
  return state;
}

Future<void> tap(WidgetTester tester, Finder f) async {
  await tester.ensureVisible(f);
  await tester.pumpAndSettle();
  await tester.tap(f);
  await tester.pumpAndSettle();
}

Future<void> next(WidgetTester tester) => tap(tester, key('next'));

/// Device → Profile → Journey → Build step (not built yet).
Future<void> toBuildStep(
  WidgetTester tester, {
  String journey = 'first_time',
  String workspace = '/ws',
}) async {
  await tap(tester, key('device-$cube'));
  await next(tester);
  await next(tester);
  await tap(tester, key('journey-$journey'));
  await next(tester);
  await tester.enterText(key('workspace-field'), workspace);
  await tester.pumpAndSettle();
}

/// … → Build → Backup → (Unlock) → Connect.
Future<void> toConnect(
  WidgetTester tester, {
  String journey = 'first_time',
}) async {
  await toBuildStep(tester, journey: journey);
  await tap(tester, key('start-build'));
  expect(key('build-complete'), findsOneWidget);
  await next(tester);
  await tap(tester, key('backed-up'));
  await next(tester);
  if (journey == 'first_time') {
    await tap(tester, key('unlock-confirm'));
    await next(tester);
  }
  expect(find.text(en.connectTitle), findsOneWidget);
}

Future<void> toReview(
  WidgetTester tester, {
  String journey = 'first_time',
}) async {
  await toConnect(tester, journey: journey);
  expect(key('device-connected'), findsOneWidget);
  await next(tester);
  expect(key('install-button'), findsOneWidget);
}

Future<void> install(WidgetTester tester) async {
  await tap(tester, key('install-button'));
  await tap(tester, key('confirm-install-yes'));
}

List<String> flashes(FakeEngine e) =>
    e.calls.where((c) => c.startsWith('flash')).toList();

FlashMode selectedMode(WidgetTester tester) => tester
    .widget<RadioGroup<FlashMode>>(find.byType(RadioGroup<FlashMode>))
    .groupValue!;

String rowText(WidgetTester tester) => tester
    .widget<SelectableText>(
      find.descendant(
        of: key('row-partitions'),
        matching: find.byType(SelectableText),
      ),
    )
    .data!;

void main() {
  group('C-1 update mode', () {
    test(
      'the returning journey starts in full mode; update is offered',
      () async {
        final engine = FakeEngine(step: Duration.zero);
        final s = AppState(engine, onAndroid: false, workspace: '/ws');
        await s.loadCatalog();
        await s.selectDevice(cube);
        s.deviceNext();
        await s.loadPlans();
        s.selectJourney('returning');
        expect(s.allowedModes, containsAll([FlashMode.update, FlashMode.full]));
        expect(s.flashMode, FlashMode.full);
        s.setFlashMode(FlashMode.update);
        expect(s.flashMode, FlashMode.update);
        // Picking the journey again (another one, then back) resets to full.
        s.selectJourney('first_time');
        s.selectJourney('returning');
        expect(s.flashMode, FlashMode.full);
      },
    );

    testWidgets('full_install_needed: explained, Switch to full goes back to '
        'Review and needs a new confirmation', (tester) async {
      final engine = FakeEngine(step: Duration.zero)
        ..flashErrors.add(
          const ErrorEvent(
            code: 'full_install_needed',
            message: 'device runs GammaOS 1.0, update needs a 1.2 base',
            hint: 'Install with a full install instead.',
          ),
        );
      final s = await start(tester, engine);
      await toReview(tester, journey: 'returning');
      await tap(tester, key('mode-update'));
      await install(tester);
      expect(flashes(engine), ['flash update']);

      expect(find.text(en.errTitleFullInstallNeeded), findsOneWidget);
      expect(
        find.textContaining('Install with a full install instead.'),
        findsOneWidget,
      );
      expect(find.textContaining(en.fullInstallNeededBody), findsOneWidget);
      // Repeating the update would fail again: no Run again.
      expect(key('run-again'), findsNothing);

      await tap(tester, key('switch-to-full'));
      expect(s.step, WizardStep.review);
      expect(s.flashMode, FlashMode.full);
      expect(selectedMode(tester), FlashMode.full);
      expect(find.text(en.eraseWarning), findsOneWidget);
      expect(s.canRunAgain, isFalse);
      // Nothing started without the user confirming the full install.
      expect(flashes(engine), ['flash update']);
      await tap(tester, key('install-button'));
      expect(key('confirm-install'), findsOneWidget);
      expect(find.text(en.confirmFullBody('Anbernic RG Cube')), findsOneWidget);
      await tap(tester, key('confirm-install-yes'));
      expect(flashes(engine), ['flash update', 'flash full']);
      expect(key('install-complete'), findsOneWidget);
    });
  });

  group('C-2 error titles', () {
    testWidgets('engine errors get a translated title; the hint is the body; '
        'the English message is under Details', (tester) async {
      final engine = FakeEngine(step: Duration.zero)
        ..flashErrors.add(
          const ErrorEvent(
            code: 'wrong_device',
            message: 'partition super: device 4.0 GiB, firmware 6.0 GiB',
            hint: 'Ein anderer Hinweis vom Engine.',
          ),
        );
      await start(tester, engine, language: 'de');
      final de = lookupAppLocalizations(const Locale('de'));
      await toBuildStep(tester);
      await tap(tester, key('start-build'));
      await next(tester);
      await tap(tester, key('backed-up'));
      await next(tester);
      await tap(tester, key('unlock-confirm'));
      await next(tester);
      await next(tester);
      await install(tester);

      expect(find.text(de.errTitleWrongDevice), findsOneWidget);
      expect(find.text('Ein anderer Hinweis vom Engine.'), findsOneWidget);
      // English stays out of sight until Details is opened.
      expect(find.textContaining('partition super'), findsNothing);
      await tap(
        tester,
        find.descendant(of: key('run-error'), matching: key('error-details')),
      );
      expect(find.textContaining('partition super'), findsOneWidget);
    });

    test('an unknown code gets a generic title, never the English message', () {
      const e = ErrorEvent(code: 'brand_new', message: 'English text');
      expect(errorTitleFor(en, 'brand_new'), isNull);
      expect(errorTitle(en, e), en.errTitleUnknown);
    });
  });

  group('C-3 failed driver installs and cleans are shown', () {
    testWidgets('a failed driver install keeps the notice, with the hint', (
      tester,
    ) async {
      final engine = FakeEngine(step: Duration.zero, host: 'windows')
        ..driversFailure = const ErrorEvent(
          code: 'tool_failed',
          message: 'pnputil exited with 5',
          hint: 'Accept the Windows prompt to install the driver.',
        );
      final s = await start(tester, engine);
      await toConnect(tester);
      expect(key('driver-notice'), findsOneWidget);
      expect(find.text(en.driverNeeded), findsOneWidget);
      await tap(tester, key('install-driver'));
      expect(engine.calls, contains('drivers $cube install'));
      expect(key('driver-notice'), findsOneWidget);
      expect(
        find.textContaining('Accept the Windows prompt to install the driver.'),
        findsOneWidget,
      );
      expect(s.driverError?.code, 'tool_failed');
      expect(s.driverStatus, 'missing');
      // Installing again (accepted this time) clears it.
      engine.driversFailure = null;
      await tap(tester, key('install-driver'));
      expect(key('driver-notice'), findsNothing);
      expect(s.driverError, isNull);
    });

    testWidgets('a failed clean shows an error, not "Freed"', (tester) async {
      final engine = FakeEngine(step: Duration.zero)
        ..cleanFailure = const ErrorEvent(
          code: 'internal',
          message: 'Permission denied (os error 13)',
          hint: 'Close programs using the workspace folder.',
        );
      final s = await start(tester, engine);
      await toReview(tester);
      await install(tester);
      await next(tester);
      await next(tester);
      expect(key('free-up-space'), findsOneWidget);
      await tap(tester, key('run-clean'));
      expect(key('freed'), findsNothing);
      expect(find.textContaining('Freed'), findsNothing);
      expect(key('clean-error'), findsOneWidget);
      expect(find.text(en.cleanFailed), findsOneWidget);
      expect(
        find.textContaining('Close programs using the workspace folder.'),
        findsOneWidget,
      );
      expect(s.freedBytes, isNull);
    });
  });

  group('C-4 device not found', () {
    testWidgets('shows the download-mode steps again and Run again repeats '
        'the confirmed install', (tester) async {
      final engine = FakeEngine(step: Duration.zero)
        ..flashErrors.add(
          const ErrorEvent(
            code: 'device_not_found',
            message: 'no device in download mode after 300 s',
            hint: 'Hold Vol− while plugging in the cable.',
          ),
        );
      await start(tester, engine);
      await toReview(tester);
      await install(tester);
      expect(find.text(en.errTitleDeviceNotFound), findsOneWidget);
      expect(key('download-mode-again'), findsOneWidget);
      // The plan's download-mode guide, again.
      expect(find.text('Enter download mode'), findsOneWidget);
      await tap(tester, key('run-again'));
      expect(flashes(engine), ['flash full', 'flash full']);
      expect(key('install-complete'), findsOneWidget);
      expect(key('download-mode-again'), findsNothing);
    });
  });

  testWidgets('a click beside the install question leaves it up', (
    tester,
  ) async {
    final engine = FakeEngine(step: Duration.zero);
    await start(tester, engine);
    await toReview(tester);
    await tap(tester, key('install-button'));
    await tester.tapAt(const Offset(5, 5));
    await tester.pumpAndSettle();
    expect(key('confirm-install'), findsOneWidget);

    await tap(tester, find.text(en.cancel));
    expect(key('confirm-install'), findsNothing);
    expect(flashes(engine), isEmpty);
  });

  testWidgets('two devices in download mode: refused by name, with the '
      'download-mode steps and Run again', (tester) async {
    final engine = FakeEngine(step: Duration.zero)
      ..flashErrors.add(
        const ErrorEvent(
          code: 'more_than_one_device',
          message: '2 devices are connected in download mode',
          hint: 'Unplug every device except the one you want to install on.',
        ),
      );
    await start(tester, engine);
    await toReview(tester);
    await install(tester);
    expect(find.text(en.errTitleMoreThanOneDevice), findsOneWidget);
    expect(find.textContaining('Unplug every device except'), findsOneWidget);
    expect(key('download-mode-again'), findsOneWidget);
    expect(key('install-complete'), findsNothing);
    await tap(tester, key('run-again'));
    expect(flashes(engine), ['flash full', 'flash full']);
    expect(key('install-complete'), findsOneWidget);
  });

  testWidgets('a partition that reads back wrong: says which and to keep the '
      'device connected, with the steps and Run again', (tester) async {
    final engine = FakeEngine(step: Duration.zero)
      ..flashErrors.add(
        const ErrorEvent(
          code: 'install_not_verified',
          message: "everything was written, but boot_a doesn't read back",
          hint:
              "boot_a didn't read back as it was written. Keep the device "
              "connected, and don't unplug or restart it yet.",
        ),
      );
    await start(tester, engine);
    await toReview(tester);
    await install(tester);
    expect(find.text(en.errTitleInstallNotVerified), findsOneWidget);
    expect(find.textContaining("boot_a didn't read back"), findsOneWidget);
    expect(key('download-mode-again'), findsOneWidget);
    expect(key('install-complete'), findsNothing);
    expect(key('run-again'), findsOneWidget);
  });

  group("another maker's driver on Windows", () {
    const what =
        'Windows uses another driver for the device in download mode: '
        "usbser. If you agree, the installer replaces it with Unisoc's.";
    FakeEngine blocked() => FakeEngine(step: Duration.zero)
      ..flashErrors.add(
        const ErrorEvent(
          code: 'other_driver',
          message: 'Windows gives it another driver (usbser)',
          hint: what,
        ),
      );
    List<String> driverCalls(FakeEngine e) =>
        e.calls.where((c) => c.startsWith('drivers')).toList();

    testWidgets('is replaced only after a yes, then Run again installs', (
      tester,
    ) async {
      final engine = blocked();
      await start(tester, engine);
      await toReview(tester);
      await install(tester);
      expect(find.text(en.errTitleOtherDriver), findsOneWidget);
      engine.calls.clear();

      // Asked first, with what is replaced; no changes nothing.
      await tap(tester, key('replace-driver'));
      expect(key('confirm-replace-driver'), findsOneWidget);
      expect(
        find.descendant(
          of: key('confirm-replace-driver'),
          matching: find.text(what),
        ),
        findsOneWidget,
      );
      // The second click of a double-click lands beside it: still asked.
      await tester.tapAt(const Offset(5, 5));
      await tester.pumpAndSettle();
      expect(key('confirm-replace-driver'), findsOneWidget);
      await tap(tester, key('confirm-replace-driver-no'));
      expect(driverCalls(engine), isEmpty);
      expect(key('replace-driver'), findsOneWidget);

      await tap(tester, key('replace-driver'));
      await tap(tester, key('confirm-replace-driver-yes'));
      expect(driverCalls(engine), ['drivers $cube replace']);
      expect(key('driver-replaced'), findsOneWidget);
      expect(find.text(en.errTitleOtherDriver), findsNothing);
      expect(flashes(engine), isEmpty);

      await tap(tester, key('run-again'));
      expect(flashes(engine), ['flash full']);
      expect(key('driver-replaced'), findsNothing);
      expect(key('install-complete'), findsOneWidget);
    });

    testWidgets('a replacement that fails says why and can be repeated', (
      tester,
    ) async {
      final engine = blocked()
        ..driversFailure = const ErrorEvent(
          code: 'tool_failed',
          message: "the driver wasn't replaced (declined)",
          hint: 'Accept the Windows permission prompt.',
        );
      await start(tester, engine);
      await toReview(tester);
      await install(tester);
      await tap(tester, key('replace-driver'));
      await tap(tester, key('confirm-replace-driver-yes'));
      expect(find.textContaining('Accept the Windows'), findsOneWidget);
      expect(key('driver-replaced'), findsNothing);
      expect(key('replace-driver'), findsOneWidget);
    });
  });

  testWidgets('an install that ends without a restart or a full check says '
      'so', (tester) async {
    final engine = FakeEngine(step: Duration.zero);
    await start(tester, engine);
    await toReview(tester);
    engine
      ..flashRestarts = false
      ..flashVerified = false;
    await install(tester);
    expect(key('install-complete'), findsOneWidget);
    expect(find.text(en.installRestartBody), findsOneWidget);
    expect(find.text(en.installWrittenBody), findsNothing);
    expect(key('install-unchecked'), findsOneWidget);
    expect(find.text(en.installUncheckedBody), findsOneWidget);
  });

  testWidgets('an install that ends well says nothing more', (tester) async {
    await start(tester, FakeEngine(step: Duration.zero));
    await toReview(tester);
    await install(tester);
    expect(find.text(en.installWrittenBody), findsOneWidget);
    expect(key('install-unchecked'), findsNothing);
  });

  // A path that starts with '/' would show that slash at its other end.
  for (final (language, direction, align) in [
    ('ar', TextDirection.rtl, TextAlign.right),
    ('he', TextDirection.rtl, TextAlign.right),
    ('en', TextDirection.ltr, TextAlign.left),
  ]) {
    testWidgets('the image path is drawn left to right ($language)', (
      tester,
    ) async {
      final s = await start(
        tester,
        FakeEngine(step: Duration.zero),
        language: language,
      );
      await toBuildStep(tester);
      await tap(tester, key('start-build'));
      final image = s.image!;
      expect(image, startsWith('/'));
      final built = find.descendant(
        of: key('build-complete'),
        matching: find.text(image),
      );
      expect(Directionality.of(tester.element(built)), direction);
      expect(tester.widget<Text>(built).textDirection, TextDirection.ltr);
      expect(tester.widget<Text>(built).textAlign, align);

      await next(tester);
      await tap(tester, key('backed-up'));
      await next(tester);
      await tap(tester, key('unlock-confirm'));
      await next(tester);
      await next(tester);
      expect(key('install-button'), findsOneWidget);
      SelectableText row() => tester.widget<SelectableText>(
        find.descendant(
          of: key('row-image'),
          matching: find.byType(SelectableText),
        ),
      );
      expect(row().data, image);
      expect(row().textDirection, TextDirection.ltr);
      expect(row().textAlign, align);

      // Without an image the row's dash is like any other text.
      s.buildRun.reset();
      s.setDryRun(true);
      await tester.pumpAndSettle();
      expect(row().data, '—');
      expect(row().textDirection, isNull);
      expect(row().textAlign, isNull);
    });
  }

  group('C-5 device access on Linux', () {
    testWidgets('Linux: "Allow access to the device" installs the rule', (
      tester,
    ) async {
      final engine = FakeEngine(step: Duration.zero, linuxRuleMissing: true);
      await start(tester, engine);
      await toConnect(tester);
      expect(engine.calls, contains('drivers $cube'));
      expect(key('driver-notice'), findsOneWidget);
      expect(find.text(en.driverNeededLinux), findsOneWidget);
      expect(find.textContaining(en.driverLinuxBody), findsOneWidget);
      expect(
        find.descendant(
          of: key('install-driver'),
          matching: find.text(en.installButton),
        ),
        findsOneWidget,
      );
      await tap(tester, key('install-driver'));
      expect(engine.calls, contains('drivers $cube install'));
      expect(key('driver-notice'), findsNothing);
    });

    testWidgets('Linux with the rule in place shows nothing', (tester) async {
      final engine = FakeEngine(step: Duration.zero);
      await start(tester, engine);
      await toConnect(tester);
      expect(engine.calls, contains('drivers $cube'));
      expect(key('driver-notice'), findsNothing);
    });

    testWidgets('macOS never checks or shows it', (tester) async {
      final engine = FakeEngine(step: Duration.zero, host: 'macos');
      await start(tester, engine);
      await toConnect(tester);
      expect(engine.calls.where((c) => c.startsWith('drivers')), isEmpty);
      expect(key('driver-notice'), findsNothing);
    });
  });

  group('C-6 picked files and the space check', () {
    testWidgets('picked files are passed to space as --import', (tester) async {
      final saved = pickPackFiles;
      addTearDown(() => pickPackFiles = saved);
      pickPackFiles = (_) async => ['/dl/rg.tar.002', '/dl/rg.tar.001'];
      final engine = FakeEngine(step: Duration.zero);
      await start(tester, engine);
      await toBuildStep(tester);
      await tap(tester, key('source-files'));
      expect(
        engine.calls,
        contains('space /ws import /dl/rg.tar.001 /dl/rg.tar.002'),
      );
      // Only what is still downloaded can be deleted afterwards.
      expect(find.textContaining('saves about 2.6 GB'), findsOneWidget);
      // The build-time check (Start build) passes them too.
      engine.calls.clear();
      await tap(tester, key('start-build'));
      expect(
        engine.calls.first,
        'space /ws import /dl/rg.tar.001 /dl/rg.tar.002',
      );
      // Back to downloading: checked again without them.
      engine.calls.clear();
      await tap(tester, key('source-download'));
      expect(engine.calls, ['space /ws']);
    });
  });

  group('C-7 freeing space before a build', () {
    testWidgets('space dialog → clean scratch → Check again starts the build', (
      tester,
    ) async {
      // 15 GB free, 20.5 GB needed; the scratch folder holds 5.9 GB.
      final engine = FakeEngine(step: Duration.zero, freeBytes: 15000000000);
      await start(tester, engine);
      await toBuildStep(tester);
      await tap(tester, key('start-build'));
      expect(key('space-dialog'), findsOneWidget);
      await tap(tester, key('space-free-up'));
      expect(key('free-up-dialog'), findsOneWidget);
      expect(engine.calls, contains('clean dry'));

      bool checked(String kind) =>
          tester.widget<CheckboxListTile>(key('free-up-kind-$kind')).value!;
      // Temporary files chosen; downloads and other jobs' images offered.
      expect(checked('scratch'), isTrue);
      expect(checked('downloads'), isFalse);
      expect(checked('image'), isFalse);
      expect(find.text('${en.cleanOtherImages} — 6.1 GB'), findsOneWidget);
      // Never backups, and never the image of this device and profile.
      expect(key('free-up-kind-backup'), findsNothing);
      expect(
        find.textContaining('jobs/anbernic-rg-cube-medium/out'),
        findsNothing,
      );
      expect(find.textContaining('/backup/run-'), findsNothing);

      await tap(tester, key('free-up-run'));
      expect(
        engine.calls,
        contains('clean --path /ws/jobs/anbernic-rg-cube-medium/work'),
      );
      expect(key('free-up-freed'), findsOneWidget);
      expect(engine.calls.any((c) => c.startsWith('build')), isFalse);

      await tap(tester, key('free-up-check-again'));
      expect(key('free-up-dialog'), findsNothing);
      expect(key('space-dialog'), findsNothing);
      expect(engine.calls, contains('build $cube medium'));
      expect(key('build-complete'), findsOneWidget);
    });

    testWidgets('the not-enough-space notice offers Free up space too', (
      tester,
    ) async {
      final engine = FakeEngine(step: Duration.zero, freeBytes: 15000000000);
      final s = await start(tester, engine);
      await toBuildStep(tester);
      expect(key('space-notice'), findsOneWidget);
      await tap(tester, key('space-notice-free-up'));
      await tap(tester, key('free-up-run'));
      await tap(tester, key('free-up-check-again'));
      // Checked again: enough room now, and no build until Start build.
      expect(s.space?.ok, isTrue);
      expect(key('space-notice'), findsNothing);
      expect(key('space-summary'), findsOneWidget);
      expect(engine.calls.any((c) => c.startsWith('build')), isFalse);
    });

    testWidgets('room made, then Cancel: the notice goes too', (tester) async {
      final engine = FakeEngine(step: Duration.zero, freeBytes: 15000000000);
      await start(tester, engine);
      await toBuildStep(tester);
      await tap(tester, key('space-notice-free-up'));
      await tap(tester, key('free-up-run'));
      expect(key('free-up-freed'), findsOneWidget);
      await tap(tester, key('free-up-close'));
      expect(key('space-notice'), findsNothing);
      expect(key('space-summary'), findsOneWidget);
      expect(engine.calls.any((c) => c.startsWith('build')), isFalse);
    });

    test('space freed on another step: Build asks for it again', () async {
      final engine = FakeEngine(step: Duration.zero);
      final s = AppState(engine, onAndroid: false, workspace: '/ws');
      await s.loadCatalog();
      await s.selectDevice(cube);
      s.deviceNext();
      await s.loadPlans();
      await s.checkSpace();
      expect(s.space, isNotNull);
      await s.loadCleanItems();
      expect(await s.cleanPaths(['/ws/jobs/$cube-medium/work']), isTrue);
      expect(s.space, isNull);
    });

    test('Free up again while the list is read anew does nothing', () async {
      final engine = _HeldListEngine();
      final s = AppState(engine, onAndroid: false, workspace: '/ws');
      await s.loadCleanItems();
      const work = ['/ws/jobs/$cube-medium/work'];
      final gate = engine.listGate = Completer<void>();
      final cleaning = s.cleanPaths(work);
      while (!engine.listHeld) {
        await Future<void>.delayed(Duration.zero);
      }
      // Removed, but still in the list shown.
      expect(s.cleanItems!.map((i) => i.path), contains(work.single));
      expect(s.busy, isTrue);
      expect(await s.cleanPaths(work), isFalse);
      gate.complete();
      expect(await cleaning, isTrue);
      expect(s.busy, isFalse);
      expect(s.cleanError, isNull);
      expect(s.freedBytes, greaterThan(0));
      expect(s.cleanItems!.map((i) => i.path), isNot(contains(work.single)));
      expect(
        engine.calls.where((c) => c.startsWith('clean --path')),
        hasLength(1),
      );
    });

    testWidgets('every file that would go is listed, however many', (
      tester,
    ) async {
      // The RG Cube's downloads: five parts and the Thimsy package.
      final engine = FakeEngine(step: Duration.zero, freeBytes: 15000000000);
      const files = [
        'RG_Cube_GammaOS_Next_Full_v1.2.7z.002',
        'RG_Cube_GammaOS_Next_Full_v1.2.7z.003',
        'RG_Cube_GammaOS_Next_Full_v1.2.7z.004',
        'RG_Cube_GammaOS_Next_Full_v1.2.7z.005',
        'Thimsy-1.0a-$cube-heavy.tar',
      ];
      for (final f in files) {
        engine.cleanable.add({
          'kind': 'downloads',
          'path': 'cache/$f',
          'bytes': 1000000,
        });
      }
      await start(tester, engine);
      await toBuildStep(tester);
      await tap(tester, key('space-notice-free-up'));
      final all = [
        '/ws/cache/RG_Cube_GammaOS_Next_Full_v1.2.7z.001',
        for (final f in files) '/ws/cache/$f',
      ].join('\n');
      expect(find.text(all), findsOneWidget);
    });

    testWidgets('opened again: the old list frees nothing until it is read', (
      tester,
    ) async {
      final engine = _HeldListEngine()..freeBytes = 15000000000;
      await start(tester, engine);
      await toBuildStep(tester);
      await tap(tester, key('space-notice-free-up'));
      await tap(tester, key('free-up-close'));
      final gate = engine.listGate = Completer<void>();
      await tester.tap(key('space-notice-free-up'));
      // Not pumpAndSettle: the progress bar never settles.
      await tester.pump();
      await tester.pump(const Duration(milliseconds: 500));
      expect(engine.listHeld, isTrue);
      bool runs() =>
          tester.widget<OutlinedButton>(key('free-up-run')).onPressed != null;
      final scratch = key('free-up-kind-scratch');
      bool ticks() =>
          tester.widget<CheckboxListTile>(scratch).onChanged != null;
      bool deletes() =>
          tester.widget<TextButton>(key('delete-backups')).onPressed != null;
      expect([runs(), ticks(), deletes()], [false, false, false]);
      gate.complete();
      await tester.pumpAndSettle();
      expect([runs(), ticks(), deletes()], [true, true, true]);
    });

    testWidgets('a list that could not be read does not say nothing is left', (
      tester,
    ) async {
      final engine = _HeldListEngine()..freeBytes = 15000000000;
      await start(tester, engine);
      await toBuildStep(tester);
      engine.listFailure = const ErrorEvent(code: 'internal', message: 'x');
      await tap(tester, key('space-notice-free-up'));
      expect(key('free-up-error'), findsOneWidget);
      expect(key('free-up-nothing'), findsNothing);
      // Read the next time: the error goes, the items are back.
      engine.listFailure = null;
      await tap(tester, key('free-up-close'));
      await tap(tester, key('space-notice-free-up'));
      expect(key('free-up-error'), findsNothing);
      expect(key('free-up-kind-scratch'), findsOneWidget);
    });

    test('an older list that arrives last is dropped', () async {
      final engine = _HeldListEngine();
      final s = AppState(engine, onAndroid: false, workspace: '/ws');
      final gate = engine.listGate = Completer<void>();
      engine.listFailure = const ErrorEvent(code: 'internal', message: 'x');
      final older = s.loadCleanItems();
      engine
        ..listGate = null
        ..listFailure = null;
      expect(s.cleanLoading, isTrue);
      expect(await s.loadCleanItems(), isTrue);
      expect(s.cleanLoading, isFalse);
      final items = s.cleanItems;
      expect(items, isNotEmpty);
      gate.complete();
      expect(await older, isFalse);
      expect(s.cleanItems, same(items));
      expect(s.cleanError, isNull);
    });

    testWidgets('FAT32: says so, and offers no Free up space', (tester) async {
      final engine = FakeEngine(step: Duration.zero)..spaceReason = 'fat32';
      await start(tester, engine);
      await toBuildStep(tester);
      expect(
        find.descendant(
          of: key('space-notice'),
          matching: find.text(en.spaceFat32),
        ),
        findsOneWidget,
      );
      expect(key('space-notice-free-up'), findsNothing);
      await tap(tester, key('start-build'));
      expect(
        find.descendant(
          of: key('space-dialog'),
          matching: find.text(en.spaceFat32),
        ),
        findsOneWidget,
      );
      expect(key('space-free-up'), findsNothing);
      expect(key('space-choose-folder'), findsOneWidget);
      await tap(tester, key('space-cancel'));
      expect(engine.calls.any((c) => c.startsWith('build')), isFalse);
    });
  });

  group('C-8 deleting backups', () {
    Future<FakeEngine> toDone(WidgetTester tester, [FakeEngine? fake]) async {
      final engine = fake ?? FakeEngine(step: Duration.zero);
      await start(tester, engine);
      await toReview(tester);
      await install(tester);
      await next(tester);
      await next(tester);
      expect(key('free-up-space'), findsOneWidget);
      return engine;
    }

    testWidgets('Done says so when the new backup holds nothing', (
      tester,
    ) async {
      await toDone(
        tester,
        FakeEngine(step: Duration.zero)..flashBlankBackups = ['prodnv'],
      );
      expect(key('backup-blank'), findsOneWidget);
    });

    testWidgets('Done says nothing about a good backup', (tester) async {
      await toDone(tester);
      expect(key('backup-blank'), findsNothing);
    });

    testWidgets('lists every backup folder; deletes only the chosen ones, '
        'after confirming', (tester) async {
      final engine = await toDone(tester);
      await tap(tester, key('delete-backups'));
      expect(key('delete-backups-dialog'), findsOneWidget);
      expect(find.text(en.deleteBackupsBody), findsOneWidget);
      // Device, time and path of each.
      expect(
        find.textContaining(
          'anbernic-rg-cube-medium · 2026-11-10 08:15:00 UTC',
        ),
        findsOneWidget,
      );
      expect(
        find.textContaining('Anbernic RG406H · 2026-10-01 19:30:00 UTC'),
        findsOneWidget,
      );
      expect(
        find.text(
          '/ws/jobs/anbernic-rg406h-medium/backup/'
          'run-20261001-193000',
        ),
        findsOneWidget,
      );
      // None chosen, so nothing can be deleted yet.
      bool checked(int i) =>
          tester.widget<CheckboxListTile>(key('backup-$i')).value!;
      expect(checked(0), isFalse);
      expect(checked(1), isFalse);
      expect(
        tester.widget<FilledButton>(key('delete-backups-confirm')).onPressed,
        isNull,
      );
      await tap(tester, key('backup-1'));
      await tap(tester, key('delete-backups-confirm'));
      expect(key('delete-backups-dialog'), findsNothing);
      final cleans = engine.calls.where((c) => c.startsWith('clean --path'));
      expect(cleans, [
        'clean --path /ws/jobs/anbernic-rg406h-medium/backup/'
            'run-20261001-193000',
      ]);
      // The other backup is still there.
      await tap(tester, key('delete-backups'));
      expect(find.textContaining('2026-11-10 08:15:00 UTC'), findsOneWidget);
      expect(find.textContaining('2026-10-01 19:30:00 UTC'), findsNothing);
    });

    testWidgets('both chosen and one stuck: the window stays, says so, and '
        'tries that one again', (tester) async {
      final engine = await toDone(tester);
      const stuck = 'jobs/anbernic-rg-cube-medium/backup/run-20261110-081500';
      // Another program has it open.
      engine.cleanStuck = stuck;
      await tap(tester, key('delete-backups'));
      await tap(tester, key('backup-0'));
      await tap(tester, key('backup-1'));
      await tap(tester, key('delete-backups-confirm'));
      expect(key('delete-backups-dialog'), findsOneWidget);
      final error = key('delete-backups-error');
      expect(error, findsOneWidget);
      await tap(
        tester,
        find.descendant(of: error, matching: key('error-details')),
      );
      expect(
        find.descendant(of: error, matching: find.textContaining(stuck)),
        findsOneWidget,
      );
      expect(key('freed'), findsNothing);
      // Only that one is left, still chosen.
      expect(key('backup-1'), findsNothing);
      expect(tester.widget<CheckboxListTile>(key('backup-0')).value, isTrue);
      // The other program is closed.
      engine.cleanStuck = null;
      await tap(tester, key('delete-backups-confirm'));
      expect(key('delete-backups-dialog'), findsNothing);
      expect(key('clean-error'), findsNothing);
      expect(
        engine.calls.lastWhere((c) => c.startsWith('clean --path')),
        'clean --path /ws/$stuck',
      );
    });

    testWidgets('nothing deleted: both stay chosen, and Cancel still works', (
      tester,
    ) async {
      final engine = await toDone(tester);
      engine.cleanFailure = const ErrorEvent(code: 'busy', message: 'x');
      await tap(tester, key('delete-backups'));
      expect(key('delete-backups-error'), findsNothing);
      await tap(tester, key('backup-0'));
      await tap(tester, key('backup-1'));
      await tap(tester, key('delete-backups-confirm'));
      expect(key('delete-backups-error'), findsOneWidget);
      for (final i in [0, 1]) {
        expect(tester.widget<CheckboxListTile>(key('backup-$i')).value, isTrue);
      }
      await tap(tester, key('delete-backups-cancel'));
      expect(key('delete-backups-dialog'), findsNothing);
      // Opened again: nothing chosen, and no old error in it.
      await tap(tester, key('delete-backups'));
      expect(key('delete-backups-error'), findsNothing);
      expect(
        tester.widget<FilledButton>(key('delete-backups-confirm')).onPressed,
        isNull,
      );
    });

    testWidgets('Done opened again: no button works until the list is read', (
      tester,
    ) async {
      final engine = _HeldListEngine();
      final s = await start(tester, engine);
      await toReview(tester);
      await install(tester);
      await next(tester);
      await next(tester);
      s.goTo(WizardStep.firstBoot);
      await tester.pumpAndSettle();
      final gate = engine.listGate = Completer<void>();
      s.goTo(WizardStep.done);
      await tester.pump();
      await tester.pump(const Duration(milliseconds: 500));
      bool runs() =>
          tester.widget<OutlinedButton>(key('run-clean')).onPressed != null;
      bool deletes() =>
          tester.widget<TextButton>(key('delete-backups')).onPressed != null;
      expect([runs(), deletes()], [false, false]);
      gate.complete();
      await tester.pumpAndSettle();
      expect([runs(), deletes()], [true, true]);
    });

    testWidgets('Delete pressed twice at once deletes once and stays on the '
        'page', (tester) async {
      final engine = await toDone(tester);
      await tap(tester, key('delete-backups'));
      await tap(tester, key('backup-1'));
      // Both presses arrive before the window is drawn again.
      await tester.tap(key('delete-backups-confirm'));
      await tester.tap(key('delete-backups-confirm'));
      await tester.pumpAndSettle();
      expect(
        engine.calls.where((c) => c.startsWith('clean --path')),
        hasLength(1),
      );
      expect(key('delete-backups-dialog'), findsNothing);
      expect(key('free-up-space'), findsOneWidget);
    });

    testWidgets('no button works until the list is read again', (tester) async {
      final engine = _HeldListEngine();
      await toDone(tester, engine);
      await tap(tester, key('delete-backups'));
      await tap(tester, key('backup-1'));
      final gate = engine.listGate = Completer<void>();
      await tester.tap(key('delete-backups-confirm'));
      // Not pumpAndSettle: the progress bar never settles.
      for (var i = 0; i < 50 && !engine.listHeld; i++) {
        await tester.pump(const Duration(milliseconds: 10));
      }
      await tester.pump();
      // The backup is gone, the list shown still has it.
      expect(engine.listHeld, isTrue);
      expect(key('backup-1'), findsOneWidget);
      await tester.tap(key('delete-backups-cancel'));
      await tester.tap(key('delete-backups-confirm'));
      await tester.pump();
      expect(key('delete-backups-dialog'), findsOneWidget);
      gate.complete();
      await tester.pumpAndSettle();
      expect(key('delete-backups-dialog'), findsNothing);
      expect(key('free-up-space'), findsOneWidget);
      expect(key('clean-error'), findsNothing);
      expect(
        engine.calls.where((c) => c.startsWith('clean --path')),
        hasLength(1),
      );
    });

    testWidgets('Cancel deletes nothing', (tester) async {
      final engine = await toDone(tester);
      await tap(tester, key('delete-backups'));
      await tap(tester, key('backup-0'));
      await tap(tester, key('delete-backups-cancel'));
      expect(engine.calls.where((c) => c.startsWith('clean --path')), isEmpty);
    });

    test(
      'deleteBackups ignores anything that isn\'t a listed backup',
      () async {
        final engine = FakeEngine(step: Duration.zero);
        final s = AppState(engine, onAndroid: false, workspace: '/ws');
        await s.loadCleanItems();
        expect(s.backupItems, hasLength(2));
        expect(
          await s.deleteBackups(['/ws/jobs/anbernic-rg-cube-medium/work']),
          isFalse,
        );
        expect(
          engine.calls.where((c) => c.startsWith('clean --path')),
          isEmpty,
        );
        // The kind-based Done choice can't include backups either.
        s.setCleanChoice('backup', true);
        expect(s.cleanChoice.containsKey('backup'), isFalse);
      },
    );
  });

  group('C-9 the Review partitions row', () {
    testWidgets('switching mode changes the row', (tester) async {
      await start(tester, FakeEngine(step: Duration.zero));
      await toReview(tester, journey: 'returning');
      expect(
        rowText(tester),
        'super, vendor_boot_a, vendor_boot_b, logo\n'
        '${en.partitionsErases('userdata, metadata')}',
      );
      await tap(tester, key('mode-update'));
      expect(rowText(tester), 'super, logo');
      await tap(tester, key('mode-full'));
      expect(rowText(tester), startsWith('super, vendor_boot_a'));
    });

    test('engines without the new fields: the legacy partitions', () {
      final legacy = Plan.fromJson({
        'device': cube,
        'profile': 'medium',
        'partitions': ['super', 'logo'],
      });
      expect(legacy.partitionsFull, isNull);
      expect(partitionsText(en, legacy, FlashMode.full), 'super, logo');
      expect(partitionsText(en, legacy, FlashMode.update), 'super, logo');
    });
  });

  group('C-11 Copy details', () {
    testWidgets('copies the engine log and the run log', (tester) async {
      final engine = _CrashingBuild();
      engine.stderrLog.addAll(['thimsy-installer: panicked at job.rs:42']);
      String? copied;
      tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
        SystemChannels.platform,
        (call) async {
          if (call.method == 'Clipboard.setData') {
            copied = (call.arguments as Map)['text'] as String?;
          }
          return null;
        },
      );
      addTearDown(
        () => tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
          SystemChannels.platform,
          null,
        ),
      );
      await start(tester, engine);
      await toBuildStep(tester);
      await tap(tester, key('start-build'));
      // The hint points at the button that's there.
      expect(find.text(en.errEngineCrashedHint), findsOneWidget);
      expect(en.errEngineCrashedHint, contains(en.copyDetails));
      await tap(
        tester,
        find.descendant(of: key('run-error'), matching: key('copy-details')),
      );
      // What a report is no use without.
      expect(copied, contains('device: $cube  profile: medium'));
      expect(copied, contains('host: linux  language: en'));
      expect(copied, contains('panicked at job.rs:42'));
      expect(copied, contains('— Downloading'));
      expect(find.text(en.detailsCopied), findsOneWidget);
    });
  });
}

/// The list of what can be removed takes until [listGate] completes.
class _HeldListEngine extends FakeEngine {
  _HeldListEngine() : super(step: Duration.zero);

  Completer<void>? listGate;

  /// A list is waiting for [listGate].
  bool listHeld = false;

  /// When set, listing fails with this error.
  ErrorEvent? listFailure;

  @override
  Future<ResultEvent> clean({
    required String workspace,
    bool dryRun = false,
    bool downloads = false,
    bool image = false,
    bool scratch = false,
    bool backup = false,
    List<String> paths = const [],
  }) async {
    final gate = listGate;
    final failure = listFailure;
    if (dryRun && gate != null) {
      listHeld = true;
      await gate.future;
    }
    if (dryRun && failure != null) throw EngineException(failure);
    return super.clean(
      workspace: workspace,
      dryRun: dryRun,
      downloads: downloads,
      image: image,
      scratch: scratch,
      backup: backup,
      paths: paths,
    );
  }
}

/// The engine process dies during the build.
class _CrashingBuild extends FakeEngine {
  _CrashingBuild() : super(step: Duration.zero);

  @override
  EngineRun build({
    required String device,
    required String profile,
    required String workspace,
    List<String> imports = const [],
    bool deleteDownloads = false,
    PackageChoice package = PackageChoice.ask,
  }) => _ListRun([
    const StageEvent('fetch', 'Downloading'),
    const ErrorEvent(
      code: 'engine_crashed',
      message: 'exit code 101',
      local: true,
      args: {'exit': '101'},
    ),
    ResultEvent(false, {'type': 'result', 'ok': false}),
  ]);
}

class _ListRun implements EngineRun {
  final List<EngineEvent> list;
  _ListRun(this.list);
  @override
  Stream<EngineEvent> get events => Stream.fromIterable(list);
  @override
  Future<void> cancel() async {}
}
