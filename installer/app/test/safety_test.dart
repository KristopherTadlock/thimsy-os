// Guards against using a stale build, repeating an unconfirmed install,
// stopping a real install by accident, and mixing plans or detected devices
// from an earlier selection.
import 'dart:async';
import 'dart:ui' show AppExitResponse;

import 'package:flutter/foundation.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:thimsy_installer/engine/engine.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';
import 'package:thimsy_installer/main.dart';
import 'package:thimsy_installer/screens/home_shell.dart';
import 'package:thimsy_installer/state/app_state.dart';
import 'package:thimsy_installer/widgets/common.dart'
    show pickDirectory, pickPackFiles;

Finder key(String k) => find.byKey(ValueKey(k));

const cube = 'anbernic-rg-cube';
const rp4 = 'retroid-pocket-4-pro';

/// A run whose events the test pushes. [cancel] only records the request:
/// like a real process, it can still emit a few lines before it's gone.
class HeldRun implements EngineRun {
  final StreamController<EngineEvent> ctl = StreamController();
  bool cancelled = false;

  /// When set, [cancel] is done only once this completes, like an engine
  /// that takes a while to exit.
  Completer<void>? cancelGate;

  void add(EngineEvent e) => ctl.add(e);
  Future<void> finish([EngineEvent? last]) async {
    if (last != null) ctl.add(last);
    await ctl.close();
  }

  @override
  Stream<EngineEvent> get events => ctl.stream;

  @override
  Future<void> cancel() async {
    cancelled = true;
    await cancelGate?.future;
  }
}

/// The fake engine, with builds, flashes, space checks and plan resolves the
/// test can hold and release.
class ControlledEngine extends FakeEngine {
  ControlledEngine({super.host, super.connectFirst})
    : super(step: Duration.zero);

  bool holdBuild = false;
  bool holdPrepare = false;
  final List<HeldRun> prepares = [];
  bool holdFlash = false;
  bool holdDetect = false;
  bool holdUnlock = false;
  final List<HeldRun> builds = [];
  final List<HeldRun> flashes = [];
  final List<HeldRun> detects = [];
  final List<HeldRun> unlocks = [];

  /// The job each `prepare` and `flash` was given ([calls] has only the
  /// mode).
  final List<String> prepareJobs = [];
  final List<String> flashJobs = [];

  /// When set, `drivers` waits for it.
  Completer<void>? driverGate;

  /// The engine language each `resolve` was made in.
  final List<String> resolveLanguages = [];

  /// When set, `space` waits for it.
  Completer<void>? spaceGate;

  /// Per device: `resolve` waits for it.
  final Map<String, Completer<void>> resolveGates = {};

  /// `catalog` and `resolve` fail.
  bool broken = false;
  static const _brokenError = EngineException(
    ErrorEvent(code: 'internal', message: 'the engine is broken'),
  );

  /// When set, `preseed` waits for it.
  Completer<void>? preseedGate;

  /// When set, `catalog` waits for it.
  Completer<void>? catalogGate;

  /// The engine language each `catalog` was made in.
  final List<String> catalogLanguages = [];

  @override
  Future<Catalog> catalog() async {
    if (broken) throw _brokenError;
    catalogLanguages.add(language);
    await catalogGate?.future;
    return super.catalog();
  }

  @override
  Future<ResultEvent> preseed({
    required String device,
    required String profile,
    required String root,
    bool force = false,
  }) async {
    await preseedGate?.future;
    return super.preseed(
      device: device,
      profile: profile,
      root: root,
      force: force,
    );
  }

  /// Flashes that fail (after their check stage) instead of working.
  int failFlashes = 0;

  @override
  Future<Plan> resolve({
    required String device,
    required String profile,
    Map<String, String> overrides = const {},
  }) async {
    if (broken) throw _brokenError;
    resolveLanguages.add(language);
    await resolveGates[device]?.future;
    return super.resolve(device: device, profile: profile);
  }

  @override
  EngineRun detect() {
    if (!holdDetect) return super.detect();
    calls.add('detect');
    final run = HeldRun();
    detects.add(run);
    return run;
  }

  @override
  EngineRun prepare({required String job, FlashMode mode = FlashMode.full}) {
    prepareJobs.add(job);
    if (!holdPrepare) return super.prepare(job: job, mode: mode);
    calls.add('prepare ${mode.name}');
    final run = HeldRun();
    prepares.add(run);
    return run;
  }

  @override
  EngineRun unlock({required String device}) {
    if (!holdUnlock) return super.unlock(device: device);
    calls.add('unlock $device');
    final run = HeldRun();
    unlocks.add(run);
    return run;
  }

  @override
  Future<ResultEvent> drivers({
    required String device,
    bool install = false,
  }) async {
    await driverGate?.future;
    return super.drivers(device: device, install: install);
  }

  @override
  Future<SpaceInfo> space({
    required String device,
    required String profile,
    required String workspace,
    List<String> imports = const [],
    bool deleteDownloads = false,
  }) async {
    await spaceGate?.future;
    return super.space(
      device: device,
      profile: profile,
      workspace: workspace,
      imports: imports,
      deleteDownloads: deleteDownloads,
    );
  }

  @override
  EngineRun build({
    required String device,
    required String profile,
    required String workspace,
    List<String> imports = const [],
    bool deleteDownloads = false,
    PackageChoice package = PackageChoice.ask,
  }) {
    if (!holdBuild) {
      return super.build(
        device: device,
        profile: profile,
        workspace: workspace,
        imports: imports,
        deleteDownloads: deleteDownloads,
        package: package,
      );
    }
    calls.add('build $device $profile');
    final run = HeldRun();
    builds.add(run);
    return run;
  }

  @override
  EngineRun flash({
    required String job,
    bool dryRun = false,
    FlashMode mode = FlashMode.full,
  }) {
    flashJobs.add(job);
    if (failFlashes > 0) {
      failFlashes--;
      calls.add('flash ${mode.name}${dryRun ? ' dry' : ''}');
      final run = HeldRun();
      run.add(const StageEvent('check', 'Checking the image'));
      run.add(const StageEvent('flash', 'Writing Thimsy'));
      run.add(const ErrorEvent(code: 'flash_failed', message: 'USB error'));
      run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
      return run;
    }
    if (!holdFlash) return super.flash(job: job, dryRun: dryRun, mode: mode);
    calls.add('flash ${mode.name}${dryRun ? ' dry' : ''}');
    final run = HeldRun();
    flashes.add(run);
    return run;
  }
}

ResultEvent buildOk(String device) => ResultEvent(true, {
  'type': 'result',
  'ok': true,
  'job': '/ws/jobs/$device-medium',
  'image': '/ws/jobs/$device-medium/out/Thimsy.pac',
});

ResultEvent notOk() => ResultEvent(false, {'type': 'result', 'ok': false});

/// What the device watch reports when [ids] are plugged in.
DevicesEvent connected(List<String> ids) => DevicesEvent([
  for (final id in ids)
    DetectedDevice(
      vidpid: '1782:4d00',
      mode: 'download',
      device: id,
      label: 'Unisoc download mode',
    ),
]);

/// Lets the fake engine's zero-length timers and microtasks run.
Future<void> settle() => Future<void>.delayed(const Duration(milliseconds: 20));

/// Waits for [condition], for steps that take several turns; fails when it
/// hasn't come after 10 s.
Future<void> until(bool Function() condition) async {
  for (var i = 0; i < 2000; i++) {
    if (condition()) return;
    await Future<void>.delayed(const Duration(milliseconds: 5));
  }
  fail('waited 10 s in vain');
}

/// Device → Profile → Journey → Build, as state calls.
Future<AppState> toBuild(
  ControlledEngine engine, {
  String device = cube,
}) async {
  final s = AppState(engine, onAndroid: false, workspace: '/ws');
  await s.loadCatalog();
  await s.selectDevice(device);
  expect(s.deviceNext(), DeviceNext.proceeded);
  // The profile's plan resolves in the background; a slow machine can
  // take longer than one settle().
  await until(() => s.canProceed(WizardStep.profile));
  s.next(); // profile → journey
  s.selectJourney('first_time');
  s.next();
  expect(s.step, WizardStep.build);
  await settle();
  return s;
}

/// Build (done) → Backup → Unlock → Connect → Review, as state calls.
Future<void> toReviewState(AppState s) async {
  expect(s.buildCurrent, isTrue);
  s.next(); // backup
  s.setBackedUp(true);
  s.next(); // unlock
  s.setUnlockConfirmed(true);
  s.next(); // connect: the watch starts
  await settle();
  s.next(); // review
  expect(s.step, WizardStep.review);
}

/// Everything up to Review: built, got ready, the device connected.
Future<AppState> readyToInstall(ControlledEngine engine) async {
  final s = await toBuild(engine);
  await s.startBuild();
  await until(() => engine.prepareJobs.isNotEmpty && !s.prepareRun.running);
  await toReviewState(s);
  await until(() => s.canInstallForReal);
  return s;
}

// ------------------------------------------------------------ widget helpers

Future<AppState> startApp(
  WidgetTester tester,
  FakeEngine engine, {
  bool? guardWindowClose,
}) async {
  tester.view.physicalSize = const Size(1600, 1400);
  tester.view.devicePixelRatio = 1;
  addTearDown(tester.view.reset);
  final state = AppState(engine, onAndroid: false);
  await tester.pumpWidget(
    ThimsyInstallerApp(state: state, guardWindowClose: guardWindowClose),
  );
  await tester.pumpAndSettle();
  return state;
}

Future<void> tap(WidgetTester tester, Finder f) async {
  await tester.ensureVisible(f);
  await tester.pumpAndSettle();
  await tester.tap(f);
  await tester.pumpAndSettle();
}

/// For screens with a running job: its progress bar never settles.
Future<void> pumpFor(WidgetTester tester) async {
  for (var i = 0; i < 5; i++) {
    await tester.pump(const Duration(milliseconds: 100));
  }
}

Future<void> tapRunning(WidgetTester tester, Finder f) async {
  await tester.ensureVisible(f);
  await pumpFor(tester);
  await tester.tap(f);
  await pumpFor(tester);
}

Future<void> next(WidgetTester tester) => tap(tester, key('next'));

/// Device → … → Review (real install, device connected), for [journey].
Future<void> toReview(
  WidgetTester tester, {
  String journey = 'returning',
  void Function()? beforeReview,
  bool connectStep = true,
}) async {
  await tap(tester, key('device-$cube'));
  await next(tester);
  await next(tester);
  await tap(tester, key('journey-$journey'));
  await next(tester);
  await tester.enterText(key('workspace-field'), '/tmp/thimsy-ws');
  await tester.pumpAndSettle();
  await tap(tester, key('start-build'));
  expect(key('build-complete'), findsOneWidget);
  await next(tester);
  await tap(tester, key('backed-up'));
  await next(tester);
  if (journey == 'first_time') {
    await tap(tester, key('unlock-confirm'));
    await next(tester);
  }
  if (connectStep) expect(key('device-connected'), findsOneWidget);
  beforeReview?.call();
  if (connectStep) await next(tester);
  expect(key('install-button'), findsOneWidget);
}

void main() {
  group('a build for another selection is never used', () {
    test('while a build runs, the selection and steps are locked', () async {
      final engine = ControlledEngine()..holdBuild = true;
      final s = await toBuild(engine);
      await s.startBuild();
      expect(s.buildRun.running, isTrue);
      expect(s.busy, isTrue);

      await s.selectDevice(rp4);
      expect(s.deviceId, cube);
      s.selectJourney('returning');
      expect(s.journeyId, 'first_time');
      s.goTo(WizardStep.device);
      expect(s.step, WizardStep.build);
      expect(s.canGoTo(WizardStep.profile), isFalse);

      await engine.builds.single.finish(buildOk(cube));
      await settle();
      expect(s.busy, isFalse);
      expect(s.canProceed(WizardStep.build), isTrue);
      expect(s.canGoTo(WizardStep.profile), isTrue);
    });

    test('a stopped build says so and can be started again', () async {
      final s = await toBuild(ControlledEngine());
      await s.startBuild();
      expect(s.buildRun.running, isTrue);
      await s.cancelBuild();
      await until(() => !s.busy);
      expect(s.buildRun.failed, isTrue);
      expect(s.buildRun.error?.code, 'cancelled');
      expect(s.canProceed(WizardStep.build), isFalse);
      await s.startBuild();
      await until(() => s.buildCurrent);
      expect(s.buildRun.error, isNull);
    });

    test('events from a replaced build are dropped', () async {
      final engine = ControlledEngine()..holdBuild = true;
      final s = await toBuild(engine);
      await s.startBuild();
      final runA = engine.builds.single;
      runA.add(const StageEvent('fetch', 'Downloading'));
      // A's result arrives, but its stream hasn't closed yet.
      runA.add(buildOk(cube));
      await settle();
      expect(s.job, isNotNull);

      // B is chosen: A's build is stopped and its leftovers ignored.
      s.goTo(WizardStep.device);
      await s.selectDevice(rp4);
      expect(runA.cancelled, isTrue);
      runA.add(const LogEvent('info', 'late line'));
      await runA.finish(buildOk(cube));
      await settle();

      expect(s.buildRun.ok, isFalse);
      expect(s.buildRun.log, isEmpty);
      expect(s.job, isNull);
      expect(s.canProceed(WizardStep.build), isFalse);
      expect(s.furthest.index, lessThan(WizardStep.build.index));
    });

    test('a device change during the space check starts no build', () async {
      final engine = ControlledEngine();
      final s = await toBuild(engine);
      engine.spaceGate = Completer<void>();
      final starting = s.startBuild();
      await settle();
      s.goTo(WizardStep.device);
      await s.selectDevice(rp4);
      engine.spaceGate!.complete();
      await starting;
      await settle();
      expect(engine.calls.where((c) => c.startsWith('build')), isEmpty);
      expect(s.buildRun.running, isFalse);
      expect(s.busy, isFalse);
      expect(s.job, isNull);
      // The old check's answer isn't shown for the new device.
      expect(s.space, isNull);
    });

    test('a choice changed during the space check starts no build', () async {
      final engine = ControlledEngine();
      final s = await toBuild(engine);
      for (final change in <void Function()>[
        () => s.setWorkspace('/other'),
        () => s.setImportFiles(['/dl/new.tar']),
        () => s.setDeleteDownloads(true),
      ]) {
        final gate = engine.spaceGate = Completer<void>();
        final starting = s.startBuild();
        await settle();
        change();
        gate.complete();
        await starting;
        await settle();
        expect(engine.calls.where((c) => c.startsWith('build')), isEmpty);
        expect(s.busy, isFalse);
      }
      // Pressed again, it builds what is shown now.
      await s.startBuild();
      await until(() => s.buildRun.ok);
      expect(engine.lastImports, ['/dl/new.tar']);
      expect(engine.calls, contains(startsWith('build')));
    });

    for (final (what, button) in [
      ('folder', 'change-folder'),
      ('package', 'source-files'),
    ]) {
      testWidgets('a $what picked once the build runs changes nothing', (
        tester,
      ) async {
        final savedDir = pickDirectory;
        final savedFiles = pickPackFiles;
        addTearDown(() {
          pickDirectory = savedDir;
          pickPackFiles = savedFiles;
        });
        final folder = Completer<String?>();
        final files = Completer<List<String>>();
        pickDirectory = () => folder.future;
        pickPackFiles = (_) => files.future;
        final engine = ControlledEngine()..holdBuild = true;
        final s = await startApp(tester, engine);
        await tap(tester, key('device-$cube'));
        await next(tester);
        await next(tester);
        await tap(tester, key('journey-first_time'));
        await next(tester);
        await tester.enterText(key('workspace-field'), '/ws');
        await tester.pumpAndSettle();

        // The picker is opened during the space check and still open when
        // the build starts.
        final gate = engine.spaceGate = Completer<void>();
        await tap(tester, key('start-build'));
        expect(key('space-checking'), findsOneWidget);
        await tap(tester, key(button));
        gate.complete();
        await pumpFor(tester);
        expect(engine.builds, hasLength(1));
        folder.complete('/other');
        files.complete(['/dl/other.tar']);
        await pumpFor(tester);
        expect(s.workspace, '/ws');
        expect(
          tester.widget<TextField>(key('workspace-field')).controller!.text,
          '/ws',
        );
        expect(s.imageSource, ImageSource.download);
        expect(s.importFiles, isEmpty);

        await engine.builds.single.finish(buildOk(cube));
        await tester.pumpAndSettle();
        expect(key('build-complete'), findsOneWidget);
        expect(s.canProceed(WizardStep.build), isTrue);
      });
    }

    test('another package chosen after a build needs a new build', () async {
      final engine = ControlledEngine();
      final s = await toBuild(engine);
      await s.startBuild();
      await until(() => s.job != null);
      await toReviewState(s);
      s.goTo(WizardStep.build);
      s.setImportFiles(['/dl/other.tar']);
      expect(s.job, isNull);
      expect(s.canProceed(WizardStep.build), isFalse);
      expect(s.canGoTo(WizardStep.review), isFalse);
      // Back to what was built: that build counts again.
      s.useDownload();
      expect(s.job, isNotNull);
      expect(s.canProceed(WizardStep.build), isTrue);
    });

    test('the newest build is installed, never an older one', () async {
      final engine = ControlledEngine()..failFlashes = 1;
      final s = await readyToInstall(engine);
      s.install();
      await until(() => s.flashRun.failed);
      expect(s.canRunAgain, isTrue);

      // Built again, in another folder.
      s.goTo(WizardStep.build);
      s.setWorkspace('/other');
      await s.startBuild();
      expect(s.canRunAgain, isFalse);
      await until(
        () => engine.prepareJobs.length == 2 && !s.prepareRun.running,
      );
      s.goTo(WizardStep.review);
      await until(() => s.canInstallForReal);
      s.install();
      await until(() => s.flashRun.ok);
      const jobs = ['/ws/jobs/$cube-medium', '/other/jobs/$cube-medium'];
      expect(engine.prepareJobs, jobs);
      expect(engine.flashJobs, jobs);
    });

    test('a failed build leaves nothing to install', () async {
      final engine = ControlledEngine();
      final s = await readyToInstall(engine);
      s.goTo(WizardStep.build);
      engine.holdBuild = true;
      await s.startBuild();
      await engine.builds.single.finish(notOk());
      await settle();
      expect(s.busy, isFalse);
      expect(s.job, isNull);
      expect(s.canProceed(WizardStep.build), isFalse);
      expect(engine.prepareJobs, hasLength(1));

      // The build before it doesn't count either.
      s.goTo(WizardStep.review);
      await until(() => s.matchedDevice != null);
      s.install();
      expect(s.step, WizardStep.review);
      expect(engine.flashJobs, isEmpty);
    });

    testWidgets('the rail and Back are disabled while building', (
      tester,
    ) async {
      final engine = ControlledEngine()..holdBuild = true;
      await startApp(tester, engine);
      await tap(tester, key('device-$cube'));
      await next(tester);
      await next(tester);
      await tap(tester, key('journey-first_time'));
      await next(tester);
      await tester.enterText(key('workspace-field'), '/tmp/thimsy-ws');
      await tester.pumpAndSettle();
      await tapRunning(tester, key('start-build'));
      expect(engine.builds, hasLength(1));

      bool railEnabled(String step) =>
          tester.widget<ListTile>(key('rail-$step')).enabled;
      expect(railEnabled('device'), isFalse);
      expect(railEnabled('profile'), isFalse);
      expect(railEnabled('journey'), isFalse);
      expect(tester.widget<TextButton>(key('back')).onPressed, isNull);
      expect(tester.widget<FilledButton>(key('next')).onPressed, isNull);
      await tester.tap(key('rail-device'), warnIfMissed: false);
      await pumpFor(tester);
      expect(find.text('Download and build'), findsOneWidget);

      await engine.builds.single.finish(buildOk(cube));
      await tester.pumpAndSettle();
      expect(railEnabled('device'), isTrue);
      expect(tester.widget<FilledButton>(key('next')).onPressed, isNotNull);
    });
  });

  group('a run that ends late does not touch the one after it', () {
    test('install', () async {
      final engine = ControlledEngine()..holdFlash = true;
      final s = await readyToInstall(engine);
      s.install();
      // Failed, but its engine hasn't exited yet.
      final first = engine.flashes.single;
      first.add(notOk());
      await until(() => s.flashRun.failed);
      s.runAgain();
      expect(engine.flashes, hasLength(2));
      final second = engine.flashes.last;
      second.add(const StageEvent('flash', 'Writing Thimsy'));
      await until(() => s.stopNeedsConfirmation);

      first.add(const StageEvent('check', 'late stage'));
      first.add(const LogEvent('info', 'late line'));
      first.add(const ErrorEvent(code: 'not_enough_space', message: 'late'));
      await first.finish(ResultEvent(true, {'type': 'result', 'ok': true}));
      await settle();
      expect(s.flashRun.running, isTrue);
      expect(s.flashRun.result, isNull);
      expect(s.flashRun.error, isNull);
      expect(s.flashRun.log, isNot(contains('late line')));
      expect(s.spaceProblem, isNull);
      expect(s.stopNeedsConfirmation, isTrue);
      // Stop still reaches the install that is writing.
      await s.cancelFlash();
      expect(second.cancelled, isTrue);
      expect(first.cancelled, isFalse);
      await second.finish(notOk());
    });

    test('build and unlock', () async {
      final engine = ControlledEngine()
        ..holdBuild = true
        ..holdUnlock = true;
      final s = await toBuild(engine, device: rp4);
      await s.startBuild();
      final build = engine.builds.single..add(notOk());
      await until(() => s.buildRun.failed);
      await s.startBuild();
      expect(engine.builds, hasLength(2));
      await build.finish(buildOk(rp4));
      await settle();
      expect(s.buildRun.running, isTrue);
      expect(s.job, isNull);
      await s.cancelBuild();
      expect(engine.builds.last.cancelled, isTrue);
      await engine.builds.last.finish(notOk());
      await settle();

      s.startUnlock();
      final unlock = engine.unlocks.single..add(notOk());
      await until(() => s.unlockRun.failed);
      expect(s.canProceed(WizardStep.unlock), isFalse);
      s.startUnlock();
      expect(engine.unlocks, hasLength(2));
      await unlock.finish(ResultEvent(true, {'type': 'result', 'ok': true}));
      await settle();
      expect(s.unlockRun.running, isTrue);
      expect(s.canProceed(WizardStep.unlock), isFalse);
      s.cancelUnlock();
      expect(engine.unlocks.last.cancelled, isTrue);
      await engine.unlocks.last.finish(notOk());
    });
  });

  group('Run again repeats only what was confirmed', () {
    testWidgets('after a failed update, a journey change allows no rerun', (
      tester,
    ) async {
      final engine = ControlledEngine()..failFlashes = 2;
      final s = await startApp(tester, engine);
      await toReview(tester);
      await tap(tester, key('mode-update'));
      await tap(tester, key('install-button'));
      await tap(tester, key('confirm-install-yes'));
      // Until then, the same update of the same build.
      await tap(tester, key('run-again'));
      expect(engine.calls.where((c) => c.startsWith('flash')), [
        'flash update',
        'flash update',
      ]);
      expect(engine.flashJobs, [s.job, s.job]);
      expect(key('run-again'), findsOneWidget);

      // Change the journey, then try to open Install from the rail.
      await tap(tester, key('rail-journey'));
      await tap(tester, key('journey-first_time'));
      expect(s.flashRun.result, isNull);
      expect(s.canRunAgain, isFalse);
      expect(tester.widget<ListTile>(key('rail-install')).enabled, isFalse);
      await tester.tap(key('rail-install'), warnIfMissed: false);
      await tester.pumpAndSettle();
      expect(key('run-again'), findsNothing);
      // Even called directly, it starts nothing, and Review stays closed
      // until the steps after the journey were passed again.
      s.runAgain();
      await tester.pumpAndSettle();
      expect(s.step, WizardStep.journey);
      expect(engine.flashJobs, hasLength(2));
    });

    testWidgets('a mode change on Review clears the failed install', (
      tester,
    ) async {
      final engine = ControlledEngine()..failFlashes = 1;
      final s = await startApp(tester, engine);
      await toReview(tester);
      await tap(tester, key('mode-update'));
      await tap(tester, key('install-button'));
      await tap(tester, key('confirm-install-yes'));
      expect(s.canRunAgain, isTrue);
      await tap(tester, key('back-to-review'));
      await tap(tester, key('mode-full'));
      expect(s.canRunAgain, isFalse);
      expect(s.flashRun.result, isNull);
      expect(s.furthest, WizardStep.review);
      // The new mode needs its own confirmation.
      await tap(tester, key('install-button'));
      expect(key('confirm-install'), findsOneWidget);
      await tap(tester, key('confirm-install-yes'));
      expect(engine.calls.where((c) => c.startsWith('flash')), [
        'flash update',
        'flash full',
      ]);
    });

    /// An install that stopped on not enough space (the dialog is up).
    Future<(FakeEngine, AppState)> spaceFailure() async {
      final engine = ControlledEngine()..flashSpaceFailures = 1;
      final s = await readyToInstall(engine);
      s.install();
      // Waits for the error (a fixed wait was too short on slow CI).
      await until(() => s.spaceProblem != null && !s.flashRun.running);
      expect(s.spaceProblem?.kind, SpaceProblemKind.flash);
      return (engine, s);
    }

    test('Check again after a flash space error repeats the install', () async {
      final (engine, s) = await spaceFailure();
      await s.recheckSpace();
      // Waits for the run to end (a fixed wait was too short on slow CI).
      await until(() => !s.flashRun.running && s.flashRun.result != null);
      expect(engine.calls.where((c) => c.startsWith('flash')), [
        'flash full',
        'flash full',
      ]);
      expect(s.flashRun.ok, isTrue);
      expect(s.flashRunDry, isFalse);
    });

    test(
      'Check again after dry run was switched on goes back to Review',
      () async {
        final (engine, s) = await spaceFailure();
        // Switched on afterwards: neither the install nor a dry run (never
        // confirmed) is started; Review asks again.
        s.setDryRun(true);
        expect(s.canRunAgain, isFalse);
        await s.recheckSpace();
        await settle();
        expect(engine.calls.where((c) => c.startsWith('flash')), [
          'flash full',
        ]);
        expect(s.step, WizardStep.review);
        expect(s.flashRun.result, isNull);
      },
    );

    test('a dry run meets no space or device problem', () async {
      final engine = ControlledEngine()
        ..flashSpaceFailures = 1
        ..flashErrors.add(
          const ErrorEvent(code: 'device_not_found', message: 'none'),
        );
      final s = await readyToInstall(engine);
      s.setDryRun(true);
      s.install();
      await until(() => s.flashRun.result != null);
      expect(s.flashRun.ok, isTrue);
      expect(s.spaceProblem, isNull);
      // They are still ahead of the real install.
      expect(engine.flashSpaceFailures, 1);
      expect(engine.flashErrors, hasLength(1));
    });

    test('turning Dry run on clears a confirmed real install', () async {
      final engine = ControlledEngine();
      final s = await toBuild(engine);
      await s.startBuild();
      await settle();
      await toReviewState(s);
      s.install();
      await settle();
      expect(engine.calls, contains('flash full'));
      expect(s.flashRun.ok, isTrue);
      expect(s.canProceed(WizardStep.install), isTrue);
      expect(s.canRunAgain, isTrue);

      s.goTo(WizardStep.review);
      s.setDryRun(true);
      expect(s.flashRun.result, isNull);
      expect(s.canRunAgain, isFalse);
      expect(s.canProceed(WizardStep.install), isFalse);
      expect(s.furthest, WizardStep.review);
      // Setting it to the confirmed value again doesn't bring it back.
      s.setDryRun(false);
      expect(s.canRunAgain, isFalse);
      expect(s.flashRun.result, isNull);
    });
  });

  group('Stop during a real install', () {
    Future<HeldRun> startInstall(
      WidgetTester tester,
      ControlledEngine engine, {
      bool dry = false,
      bool? guardWindowClose,
    }) async {
      await startApp(tester, engine, guardWindowClose: guardWindowClose);
      await toReview(tester);
      if (dry) {
        await tap(tester, find.text('Advanced'));
        await tap(tester, key('dry-run'));
      }
      await tap(tester, key('install-button'));
      await tester.tap(key('confirm-install-yes'));
      await pumpFor(tester);
      return engine.flashes.single;
    }

    testWidgets('during the checks, Stop stops at once', (tester) async {
      final engine = ControlledEngine()..holdFlash = true;
      final run = await startInstall(tester, engine);
      run.add(const StageEvent('check', 'Checking the image'));
      await pumpFor(tester);
      await tapRunning(tester, key('stop-install'));
      expect(key('confirm-stop'), findsNothing);
      expect(run.cancelled, isTrue);
      await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
      await tester.pumpAndSettle();
    });

    testWidgets('once writing, Stop asks first', (tester) async {
      final engine = ControlledEngine()..holdFlash = true;
      final run = await startInstall(tester, engine);
      run.add(const StageEvent('check', 'Checking the image'));
      run.add(const StageEvent('flash', 'Writing Thimsy'));
      await pumpFor(tester);

      await tapRunning(tester, key('stop-install'));
      expect(key('confirm-stop'), findsOneWidget);
      expect(find.textContaining('recovered from download mode'), findsOne);
      await tapRunning(tester, key('confirm-stop-keep'));
      expect(key('confirm-stop'), findsNothing);
      expect(run.cancelled, isFalse);

      await tapRunning(tester, key('stop-install'));
      await tapRunning(tester, key('confirm-stop-yes'));
      expect(run.cancelled, isTrue);
      await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
      await tester.pumpAndSettle();
    });

    testWidgets('until a stopped install is over, it stays one', (
      tester,
    ) async {
      final engine = ControlledEngine()..holdFlash = true;
      final s = await startApp(tester, engine);
      await toReview(tester);
      await tap(tester, key('install-button'));
      await tester.tap(key('confirm-install-yes'));
      await pumpFor(tester);
      final run = engine.flashes.single;
      run.add(const StageEvent('flash', 'Writing Thimsy'));
      await pumpFor(tester);
      await tapRunning(tester, key('stop-install'));
      await tapRunning(tester, key('confirm-stop-yes'));
      expect(run.cancelled, isTrue);
      // The engine hasn't exited: nothing else can start, and Stop stays.
      expect(s.busy, isTrue);
      expect(key('stop-install'), findsOneWidget);
      expect(key('run-again'), findsNothing);
      expect(key('back-to-review'), findsNothing);

      run.add(const ErrorEvent(code: 'cancelled', message: '', local: true));
      await run.finish(notOk());
      await tester.pumpAndSettle();
      expect(s.busy, isFalse);
      expect(key('stop-install'), findsNothing);
      expect(key('install-complete'), findsNothing);
      expect(s.canProceed(WizardStep.install), isFalse);
      expect(key('run-again'), findsOneWidget);
    });

    test('Stop asks in the stages that write, and only there', () async {
      final engine = ControlledEngine()..holdFlash = true;
      final s = await readyToInstall(engine);
      s.install();
      final run = engine.flashes.single;
      expect(s.stopNeedsConfirmation, isFalse);
      for (final (stage, asks) in [
        ('check', false),
        ('driver', false),
        ('prepare', false),
        ('wait_device', false),
        ('flash', true),
        // Reading the device failed: it is waited for once more, with
        // nothing written yet.
        ('wait_device', false),
        ('flash', true),
        ('verify', true),
        ('reboot', true),
      ]) {
        run.add(StageEvent(stage, stage));
        await until(() => s.flashRun.stage == stage);
        expect(s.stopNeedsConfirmation, asks, reason: stage);
      }
      await run.finish(notOk());
    });

    testWidgets('a dry run stops without asking', (tester) async {
      final engine = ControlledEngine()..holdFlash = true;
      final run = await startInstall(tester, engine, dry: true);
      expect(engine.calls, contains('flash full dry'));
      run.add(const StageEvent('check', 'Checking the image'));
      run.add(const StageEvent('flash', 'Writing Thimsy'));
      await pumpFor(tester);
      await tapRunning(tester, key('stop-install'));
      expect(key('confirm-stop'), findsNothing);
      expect(run.cancelled, isTrue);
      await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
      await tester.pumpAndSettle();
    });

    testWidgets('closing the window while writing asks the same', (
      tester,
    ) async {
      final engine = ControlledEngine()..holdFlash = true;
      // Guarded explicitly: tests run as Android, which has no window to
      // close.
      final run = await startInstall(tester, engine, guardWindowClose: true);
      run.add(const StageEvent('check', 'Checking the image'));
      run.add(const StageEvent('flash', 'Writing Thimsy'));
      await pumpFor(tester);

      final keep = tester.binding.handleRequestAppExit();
      await pumpFor(tester);
      expect(key('confirm-stop'), findsOneWidget);
      await tapRunning(tester, key('confirm-stop-keep'));
      expect(await keep, AppExitResponse.cancel);
      expect(run.cancelled, isFalse);

      final stop = tester.binding.handleRequestAppExit();
      await pumpFor(tester);
      await tapRunning(tester, key('confirm-stop-yes'));
      expect(await stop, AppExitResponse.exit);
      expect(run.cancelled, isTrue);
      await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
      await tester.pumpAndSettle();
    });

    testWidgets('the window closes only once the engine is gone', (
      tester,
    ) async {
      final engine = ControlledEngine()..holdFlash = true;
      final run = await startInstall(tester, engine, guardWindowClose: true);
      run.add(const StageEvent('flash', 'Writing Thimsy'));
      await pumpFor(tester);
      final gone = run.cancelGate = Completer<void>();

      AppExitResponse? first, second;
      unawaited(tester.binding.handleRequestAppExit().then((r) => first = r));
      await pumpFor(tester);
      // The close button again: still one question.
      unawaited(tester.binding.handleRequestAppExit().then((r) => second = r));
      await pumpFor(tester);
      expect(key('confirm-stop'), findsOneWidget);
      expect(second, AppExitResponse.cancel);

      await tapRunning(tester, key('confirm-stop-yes'));
      expect(key('confirm-stop'), findsNothing);
      expect(run.cancelled, isTrue);
      expect(first, isNull);
      gone.complete();
      await pumpFor(tester);
      expect(first, AppExitResponse.exit);
      await run.finish(notOk());
      await tester.pumpAndSettle();
    });

    testWidgets('closing the window during the checks stops the install', (
      tester,
    ) async {
      final engine = ControlledEngine()..holdFlash = true;
      final s = await startApp(tester, engine, guardWindowClose: true);
      await toReview(tester);
      await tap(tester, key('install-button'));
      await tester.tap(key('confirm-install-yes'));
      await pumpFor(tester);
      final run = engine.flashes.single;
      run.add(const StageEvent('check', 'Checking the image'));
      await pumpFor(tester);
      expect(s.stopNeedsConfirmation, isFalse);

      final exit = tester.binding.handleRequestAppExit();
      await pumpFor(tester);
      expect(key('confirm-stop'), findsNothing);
      expect(await exit, AppExitResponse.exit);
      // Not left running behind the closed window, able to start writing.
      expect(run.cancelled, isTrue);
      await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
      await tester.pumpAndSettle();
    });

    testWidgets('closing the window stops a running build', (tester) async {
      final engine = ControlledEngine()..holdBuild = true;
      await startApp(tester, engine, guardWindowClose: true);
      await tap(tester, key('device-$cube'));
      await next(tester);
      await next(tester);
      await tap(tester, key('journey-first_time'));
      await next(tester);
      await tester.enterText(key('workspace-field'), '/tmp/thimsy-ws');
      await tester.pumpAndSettle();
      await tapRunning(tester, key('start-build'));
      final run = engine.builds.single;

      expect(await tester.binding.handleRequestAppExit(), AppExitResponse.exit);
      expect(run.cancelled, isTrue);
      await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
      await tester.pumpAndSettle();
    });

    testWidgets(
      'macOS default: closing while writing asks too',
      (tester) async {
        final engine = ControlledEngine()..holdFlash = true;
        // No guardWindowClose: the platform default.
        final run = await startInstall(tester, engine);
        run.add(const StageEvent('check', 'Checking the image'));
        run.add(const StageEvent('flash', 'Writing Thimsy'));
        await pumpFor(tester);

        final keep = tester.binding.handleRequestAppExit();
        await pumpFor(tester);
        expect(key('confirm-stop'), findsOneWidget);
        await tapRunning(tester, key('confirm-stop-keep'));
        expect(await keep, AppExitResponse.cancel);
        expect(run.cancelled, isFalse);
        await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
        await tester.pumpAndSettle();
      },
      variant: TargetPlatformVariant.only(TargetPlatform.macOS),
    );

    test('the window close is guarded by default on every desktop', () {
      try {
        for (final (platform, guarded) in [
          (TargetPlatform.windows, true),
          (TargetPlatform.linux, true),
          (TargetPlatform.macOS, true),
          (TargetPlatform.android, false),
        ]) {
          debugDefaultTargetPlatformOverride = platform;
          expect(
            HomeShell.defaultGuardWindowClose,
            guarded,
            reason: '$platform',
          );
        }
      } finally {
        debugDefaultTargetPlatformOverride = null;
      }
    });

    testWidgets('the engines are stopped when the window goes away', (
      tester,
    ) async {
      // However the app ends: the shell's dispose still stops them.
      final engine = ControlledEngine()..holdFlash = true;
      final run = await startInstall(tester, engine);
      run.add(const StageEvent('check', 'Checking the image'));
      run.add(const StageEvent('flash', 'Writing Thimsy'));
      await pumpFor(tester);
      await tester.pumpWidget(const SizedBox());
      expect(run.cancelled, isTrue);
      await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
    });
  });

  group('closing the app', () {
    test('a build that finishes meanwhile is not got ready', () async {
      final engine = ControlledEngine()
        ..holdBuild = true
        ..holdPrepare = true;
      final s = await toBuild(engine);
      await s.startBuild();
      final run = engine.builds.single;
      final gone = run.cancelGate = Completer<void>();
      final closing = s.shutdown();
      expect(run.cancelled, isTrue);
      await run.finish(buildOk(cube));
      gone.complete();
      await closing;
      await settle();
      expect(engine.prepares, isEmpty);
    });

    test('a build waiting for the space check never starts', () async {
      final engine = ControlledEngine();
      final s = await toBuild(engine);
      final gate = engine.spaceGate = Completer<void>();
      final starting = s.startBuild();
      await settle();
      await s.shutdown();
      gate.complete();
      await starting;
      expect(engine.calls.where((c) => c.startsWith('build')), isEmpty);
    });

    test('a running unlock is stopped', () async {
      final engine = ControlledEngine()..holdUnlock = true;
      final s = await toBuild(engine, device: rp4);
      s.startUnlock();
      await s.shutdown();
      expect(engine.unlocks.single.cancelled, isTrue);
    });
  });

  group('a dry run is never reported as installed', () {
    testWidgets('after a dry run, Next stays off on Install', (tester) async {
      final engine = ControlledEngine();
      final s = await startApp(tester, engine);
      await toReview(tester);
      await tap(tester, find.text('Advanced'));
      await tap(tester, key('dry-run'));
      await tap(tester, key('install-button'));
      await tap(tester, key('confirm-install-yes'));
      expect(engine.calls, contains('flash full dry'));
      expect(s.flashRun.ok, isTrue);
      expect(s.canProceed(WizardStep.install), isFalse);
      expect(tester.widget<FilledButton>(key('next')).onPressed, isNull);
      s.next();
      expect(s.step, WizardStep.install);
      expect(find.text('Thimsy is installed'), findsNothing);
    });
  });

  group('the device watch', () {
    Future<(ControlledEngine, AppState)> watching() async {
      final engine = ControlledEngine()..holdDetect = true;
      final s = await toBuild(engine);
      await s.startBuild();
      await settle();
      s.next(); // backup
      s.setBackedUp(true);
      s.next(); // unlock
      s.setUnlockConfirmed(true);
      s.next(); // connect: the watch starts
      expect(s.step, WizardStep.connect);
      engine.detects.single.add(
        const DevicesEvent([
          DetectedDevice(
            vidpid: '1782:4d00',
            mode: 'download',
            device: cube,
            label: 'Unisoc download mode',
          ),
        ]),
      );
      await settle();
      expect(s.matchedDevice, isNotNull);
      return (engine, s);
    }

    test(
      'a watch that ends forgets its devices and can be restarted',
      () async {
        final (engine, s) = await watching();
        await engine.detects.single.finish();
        await settle();
        expect(s.detected, isEmpty);
        expect(s.matchedDevice, isNull);
        expect(s.detectError?.code, 'detect_stopped');
        expect(s.canProceed(WizardStep.connect), isFalse);

        s.restartDetect();
        expect(engine.detects, hasLength(2));
        expect(s.detectError, isNull);
        engine.detects.last.add(const DevicesEvent([]));
        await settle();
        expect(s.matchedDevice, isNull);
      },
    );

    test('a watch that reports an error is stopped and shows it', () async {
      final (engine, s) = await watching();
      final first = engine.detects.single;
      first.add(
        const ErrorEvent(code: 'usb_error', message: 'USB access denied'),
      );
      await settle();
      expect(first.cancelled, isTrue);
      expect(s.detected, isEmpty);
      expect(s.detectError?.message, 'USB access denied');
      // Its late lines change nothing.
      first.add(
        const DevicesEvent([
          DetectedDevice(
            vidpid: '1782:4d00',
            mode: 'download',
            device: cube,
            label: 'late',
          ),
        ]),
      );
      await first.finish();
      await settle();
      expect(s.detected, isEmpty);
      expect(s.detectError?.message, 'USB access denied');
      // Try again starts a new watch.
      s.restartDetect();
      expect(engine.detects, hasLength(2));
    });

    test('Install needs the chosen device to be connected now', () async {
      final (engine, s) = await watching();
      s.next(); // review: still watching
      await until(() => s.canInstallForReal);
      final watch = engine.detects.single;
      void refused(String why) {
        expect(s.canInstallForReal, isFalse, reason: why);
        s.install();
        expect(s.step, WizardStep.review, reason: why);
        expect(engine.flashJobs, isEmpty, reason: why);
      }

      watch.add(connected([rp4]));
      await settle();
      refused('another device');
      watch.add(connected([]));
      await settle();
      refused('unplugged');
      watch.add(connected([cube]));
      await settle();
      expect(s.canInstallForReal, isTrue);
      watch.add(const ErrorEvent(code: 'usb_error', message: 'denied'));
      await settle();
      expect(s.detectError?.code, 'usb_error');
      refused('the watch failed');

      s.restartDetect();
      engine.detects.last.add(connected([cube]));
      await until(() => s.canInstallForReal);
      s.install();
      expect(engine.flashJobs, ['/ws/jobs/$cube-medium']);
      await until(() => s.flashRun.ok);
    });

    test('closing the app ends it, and nothing starts after that', () async {
      final (engine, s) = await watching();
      s.next(); // review: still watching
      await until(() => s.canInstallForReal);
      await s.shutdown();
      expect(engine.detects.single.cancelled, isTrue);
      final calls = [...engine.calls];
      s.startDetect();
      s.setDryRun(true); // needs no device
      s.install();
      s.runAgain();
      s.startUnlock();
      await s.startBuild();
      await settle();
      expect(engine.calls, calls);
      expect(s.busy, isFalse);
    });

    for (final (what, change)
        in <(String, void Function(ControlledEngine, AppState))>[
          ('unplugged', (e, s) => e.detects.single.add(connected([]))),
          ('another package chosen', (e, s) => s.setImportFiles(['/dl/b.tar'])),
        ]) {
      testWidgets('$what while Install asks: a yes starts nothing', (
        tester,
      ) async {
        final engine = ControlledEngine();
        final s = await startApp(tester, engine);
        await toReview(tester);
        // From here on, the test says what is connected.
        engine.holdDetect = true;
        s.goTo(WizardStep.backup);
        s.goTo(WizardStep.review);
        engine.detects.single.add(connected([cube]));
        await tester.pumpAndSettle();
        await tap(tester, key('install-button'));
        expect(key('confirm-install'), findsOneWidget);
        change(engine, s);
        await tester.pumpAndSettle();
        await tap(tester, key('confirm-install-yes'));
        expect(engine.flashJobs, isEmpty);
        expect(s.step, WizardStep.review);
        expect(
          tester.widget<FilledButton>(key('install-button')).onPressed,
          isNull,
        );
      });
    }

    testWidgets('Connect shows the stopped watch with Try again', (
      tester,
    ) async {
      final engine = ControlledEngine()..holdDetect = true;
      await startApp(tester, engine);
      await tap(tester, key('device-$cube'));
      await next(tester);
      await next(tester);
      await tap(tester, key('journey-returning'));
      await next(tester);
      await tester.enterText(key('workspace-field'), '/tmp/thimsy-ws');
      await tester.pumpAndSettle();
      await tap(tester, key('start-build'));
      await next(tester);
      await tap(tester, key('backed-up'));
      await next(tester);
      expect(engine.detects, hasLength(1));
      await engine.detects.single.finish();
      await tester.pumpAndSettle();
      expect(key('detect-error'), findsOneWidget);
      expect(find.text('Stopped looking for the device.'), findsOneWidget);
      await tap(tester, key('detect-retry'));
      expect(engine.detects, hasLength(2));
      expect(key('detect-error'), findsNothing);
    });
  });

  group('an unlock run locks the wizard', () {
    test('no selection or step change while unlocking', () async {
      final engine = ControlledEngine()..holdUnlock = true;
      final s = await toBuild(engine, device: rp4);
      expect(s.unlockRoute, 'automated');
      s.startUnlock();
      expect(s.busy, isTrue);
      await s.selectDevice(cube);
      expect(s.deviceId, rp4);
      s.goTo(WizardStep.device);
      expect(s.step, WizardStep.build);
      expect(s.canGoTo(WizardStep.profile), isFalse);

      final run = engine.unlocks.single;
      s.cancelUnlock();
      expect(run.cancelled, isTrue);
      await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
      await settle();
      expect(s.busy, isFalse);
      expect(s.canGoTo(WizardStep.profile), isTrue);
    });
  });

  test('a language change keeps the plans until the new ones are in', () async {
    final engine = ControlledEngine();
    final s = AppState(engine, onAndroid: false, workspace: '/ws');
    await s.loadCatalog();
    await s.selectDevice(cube);
    s.deviceNext();
    await until(() => s.plans.length == 3);
    expect(s.plans, hasLength(3));
    expect(s.profileId, 'medium');

    final gate = engine.resolveGates[cube] = Completer<void>();
    engine.resolveLanguages.clear();
    s.useEffectiveLocale(const Locale('de'));
    await until(() => s.plansLoading);
    expect(s.plansLoading, isTrue);
    // Still all there while the German ones load.
    expect(s.plans, hasLength(3));
    expect(s.plan, isNotNull);
    // Another change meanwhile: queued, not mixed in.
    s.useEffectiveLocale(const Locale('fr'));
    await settle();
    expect(s.plans, hasLength(3));
    gate.complete();
    await until(() => engine.resolveLanguages.length == 6 && !s.plansLoading);
    expect(s.plansLoading, isFalse);
    expect(s.plans, hasLength(3));
    expect(s.plan, isNotNull);
    // The last pass was made in the last language.
    expect(engine.resolveLanguages, hasLength(6));
    expect(engine.resolveLanguages.last, 'fr');
    expect(engine.calls.where((c) => c == 'catalog'), hasLength(3));
  });

  test('a failed language change keeps the list and the plans', () async {
    final engine = ControlledEngine();
    final s = await toBuild(engine);
    engine.broken = true;
    s.useEffectiveLocale(const Locale('de'));
    await until(() => s.planError != null);
    expect(s.planError, isNotNull);
    expect(s.catalog, isNotNull);
    expect(s.catalogError, isNull);
    // The profile chosen earlier still has its plan.
    expect(s.plans, hasLength(3));
    expect(s.plan, isNotNull);
    expect(s.canProceed(WizardStep.profile), isTrue);
  });

  test('a language chosen while the first list loads is used for it', () async {
    final engine = ControlledEngine();
    final s = AppState(engine, onAndroid: false);
    final gate = engine.catalogGate = Completer<void>();
    final loading = s.loadCatalog();
    s.useEffectiveLocale(const Locale('de'));
    gate.complete();
    await loading;
    expect(engine.catalogLanguages, ['en', 'de']);
    expect(s.catalog, isNotNull);
  });

  test('an older space check never replaces a newer one', () async {
    final engine = ControlledEngine();
    final s = await toBuild(engine);
    final gate = engine.spaceGate = Completer<void>();
    final older = s.checkSpace();
    engine.spaceGate = null;
    s.setDeleteDownloads(true);
    // An install's need without the downloads.
    const need = 2 * FakeEngine.imageBytes + FakeEngine.imageBytes ~/ 20;
    await until(() => s.space?.need == need);
    expect(s.spaceChecking, isFalse);
    gate.complete();
    await older;
    expect(s.space?.need, need);
  });

  test('while space is freed, nothing else starts', () async {
    final engine = ControlledEngine();
    final s = await toBuild(engine);
    await s.loadCleanItems();
    expect(s.cleanItems, isNotEmpty);
    const path = '/ws/jobs/$cube-medium/work';
    final cleaning = s.cleanPaths([path]);
    expect(s.busy, isTrue);
    expect(s.canGoTo(WizardStep.device), isFalse);
    await s.startBuild();
    expect(engine.calls.where((c) => c.startsWith('build')), isEmpty);
    expect(await cleaning, isTrue);
    expect(s.busy, isFalse);

    // The list is one folder's: another folder starts without one.
    final listing = s.loadCleanItems();
    s.setWorkspace('/other');
    await listing;
    expect(s.cleanItems, isNull);
    await s.shutdown();
  });

  test('a build whose image was removed can no longer be installed', () async {
    final engine = ControlledEngine();
    final s = await readyToInstall(engine);
    await s.loadCleanItems();
    // Its temporary files and other jobs' images don't matter.
    expect(
      await s.cleanPaths([
        '/ws/jobs/$cube-medium/work',
        '/ws/jobs/anbernic-rg406h-medium/out',
      ]),
      isTrue,
    );
    expect(s.job, isNotNull);

    // An image that couldn't be removed is still there to install.
    const image = '/ws/jobs/$cube-medium/out';
    engine.cleanFailure = const ErrorEvent(code: 'internal', message: 'x');
    expect(await s.cleanPaths([image]), isFalse);
    expect(s.job, isNotNull);

    engine.cleanFailure = null;
    expect(await s.cleanPaths([image]), isTrue);
    expect(s.job, isNull);
    expect(s.canProceed(WizardStep.build), isFalse);
    s.install();
    await settle();
    expect(engine.flashJobs, isEmpty);
    // Built again, it can be installed.
    s.goTo(WizardStep.build);
    await s.startBuild();
    await until(() => s.buildCurrent);
    expect(s.job, '/ws/jobs/$cube-medium');
  });

  test('a clean that fails after the image went drops the build', () async {
    final engine = ControlledEngine();
    final s = await readyToInstall(engine);
    await s.loadCleanItems();
    const image = '/ws/jobs/$cube-medium/out';
    const work = 'jobs/$cube-medium/work';
    engine.cleanStuck = work;
    expect(await s.cleanPaths(['/ws/$work', image]), isFalse);
    expect(s.cleanError, isNotNull);
    expect(s.cleanItems!.map((i) => i.path), contains('/ws/$work'));
    expect(s.cleanItems!.map((i) => i.path), isNot(contains(image)));
    expect(s.job, isNull);
    expect(s.canProceed(WizardStep.build), isFalse);
  });

  testWidgets('closing does not wait for ever for a stuck preseed', (
    tester,
  ) async {
    final engine = ControlledEngine()..preseedGate = Completer<void>();
    final s = AppState(engine, onAndroid: false);
    final loading = s.loadCatalog();
    await tester.pump(const Duration(milliseconds: 1));
    await loading;
    await s.selectDevice('anbernic-rg-arc-d');
    s.setPreseedRoot('/media/data');
    unawaited(s.runPreseed());
    expect(s.preseedBusy, isTrue);
    var closed = false;
    unawaited(s.shutdown().then((_) => closed = true));
    await tester.pump(const Duration(seconds: 1));
    expect(closed, isFalse);
    await tester.pump(AppState.preseedCloseWait);
    expect(closed, isTrue);
  });

  test('a driver check answer for another device is dropped', () async {
    final engine = ControlledEngine(host: 'windows');
    final s = AppState(engine, onAndroid: false, workspace: '/ws');
    await s.loadCatalog();
    await s.selectDevice(cube);
    engine.driverGate = Completer<void>();
    final checking = s.checkDriver();
    expect(s.driverBusy, isTrue);
    await s.selectDevice(rp4);
    expect(s.driverBusy, isFalse);
    engine.driverGate!.complete();
    await checking;
    expect(s.driverStatus, isNull);
    expect(s.driverDetail, isNull);
    expect(s.driverBusy, isFalse);
    // A check for the device chosen now still lands.
    await s.checkDriver();
    expect(s.driverStatus, 'missing');
  });

  test('coming back to Connect leaves a driver install alone', () async {
    final engine = ControlledEngine(host: 'windows');
    final s = AppState(engine, onAndroid: false, workspace: '/ws');
    await s.loadCatalog();
    await s.selectDevice(cube);
    engine.driverGate = Completer<void>();
    final installing = s.checkDriver(install: true);
    s.startDetect();
    expect(s.driverBusy, isTrue);
    engine.driverGate!.complete();
    await installing;
    await settle();
    expect(s.driverStatus, 'ok');
    expect(engine.calls.where((c) => c.startsWith('drivers')), [
      'drivers $cube install',
    ]);
    await s.stopDetect();
  });

  test('plans resolved for an earlier device are dropped', () async {
    final engine = ControlledEngine();
    final s = AppState(engine, onAndroid: false, workspace: '/ws');
    await s.loadCatalog();
    final gateA = engine.resolveGates[cube] = Completer<void>();
    final gateB = engine.resolveGates[rp4] = Completer<void>();
    await s.selectDevice(cube);
    s.deviceNext(); // enters Profile: resolves for A start (held)
    await settle();
    s.goTo(WizardStep.device);
    await s.selectDevice(rp4);
    s.deviceNext(); // resolves for B
    await settle();
    gateB.complete();
    await settle();
    gateA.complete(); // A's answers come in last
    await settle();
    expect(s.plansLoading, isFalse);
    expect(s.plans, hasLength(3));
    expect(s.plans.values.map((p) => p.device).toSet(), {rp4});
    expect(s.plan?.device, rp4);
  });

  test('Review never relies on an old detected-device list', () async {
    final engine = ControlledEngine();
    final s = await toBuild(engine);
    await s.startBuild();
    await settle();
    s.next(); // backup
    s.setBackedUp(true);
    s.next(); // unlock
    s.setUnlockConfirmed(true);
    s.next(); // connect: the watch starts
    expect(s.step, WizardStep.connect);
    await settle();
    expect(s.matchedDevice, isNotNull);
    s.next(); // review: still watching
    expect(s.step, WizardStep.review);
    expect(engine.calls.where((c) => c == 'detect'), hasLength(1));
    expect(s.matchedDevice, isNotNull);

    // Leaving for an earlier step stops the watch and forgets the list.
    s.goTo(WizardStep.backup);
    expect(s.detected, isEmpty);
    expect(s.matchedDevice, isNull);
    s.goTo(WizardStep.review); // watching again
    await settle();
    expect(s.matchedDevice, isNotNull);
    expect(engine.calls.where((c) => c == 'detect'), hasLength(2));

    s.goTo(WizardStep.device);
    await s.selectDevice(rp4);
    expect(s.detected, isEmpty);
  });

  group('getting the build ready in the background', () {
    ResultEvent prepared() =>
        ResultEvent(true, {'type': 'result', 'ok': true, 'files': 60});
    List<String> flashCalls(ControlledEngine e) =>
        e.calls.where((c) => c.startsWith('flash')).toList();

    Future<AppState> built(ControlledEngine engine) async {
      final s = await toBuild(engine);
      await s.startBuild();
      await until(() => engine.prepares.isNotEmpty);
      return s;
    }

    test('starts when the build finishes, without locking the steps', () async {
      final engine = ControlledEngine()..holdPrepare = true;
      final s = await built(engine);
      expect(engine.calls, contains('prepare full'));
      expect(s.prepareRun.running, isTrue);
      expect(s.preparingCurrent, isTrue);
      expect(s.busy, isFalse);
      expect(s.canProceed(WizardStep.build), isTrue);
    });

    test('Install waits until the image is ready', () async {
      final engine = ControlledEngine()
        ..holdPrepare = true
        ..holdFlash = true;
      final s = await built(engine);
      await toReviewState(s);
      expect(s.imagePreparing, isTrue);
      expect(s.canInstallForReal, isFalse);
      s.install();
      expect(s.step, WizardStep.review);
      expect(s.busy, isFalse);
      expect(flashCalls(engine), isEmpty);

      await engine.prepares.single.finish(prepared());
      await settle();
      expect(s.imagePreparing, isFalse);
      expect(s.canInstallForReal, isTrue);
      s.install();
      expect(s.step, WizardStep.install);
      await until(() => engine.flashes.isNotEmpty);
      expect(flashCalls(engine), ['flash full']);
      expect(s.flashRun.running, isTrue);
    });

    test(
      'a failed preparation still allows the install, which reports it',
      () async {
        final engine = ControlledEngine()
          ..holdPrepare = true
          ..holdFlash = true;
        final s = await built(engine);
        await toReviewState(s);
        final run = engine.prepares.single;
        run.add(
          const ErrorEvent(code: 'not_enough_space', message: 'needs 7 GB'),
        );
        await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
        await settle();
        // The background run never raised the space dialog itself.
        expect(s.spaceProblem, isNull);
        expect(s.canInstallForReal, isTrue);
        s.install();
        await until(() => engine.flashes.isNotEmpty);
        expect(flashCalls(engine), ['flash full']);
      },
    );

    test('a dry run never waits for it', () async {
      final engine = ControlledEngine()
        ..holdPrepare = true
        ..holdFlash = true;
      final s = await built(engine);
      await toReviewState(s);
      s.setDryRun(true);
      s.install();
      expect(s.imagePreparing, isTrue);
      expect(flashCalls(engine), ['flash full dry']);
    });

    test('does not start beside an install', () async {
      final engine = ControlledEngine()
        ..holdBuild = true
        ..holdPrepare = true
        ..holdFlash = true;
      final s = await toBuild(engine);
      await s.startBuild();
      // The build's result is in, but its engine hasn't exited yet.
      engine.builds.single.add(buildOk(cube));
      await until(() => s.job != null);
      await toReviewState(s);
      s.install();
      await until(() => engine.flashes.isNotEmpty);
      expect(flashCalls(engine), ['flash full']);
      await engine.builds.single.finish();
      await settle();
      expect(engine.prepares, isEmpty);
    });

    test('a new build or another device stops it', () async {
      final engine = ControlledEngine()..holdPrepare = true;
      final s = await built(engine);
      final first = engine.prepares.single;
      await s.startBuild();
      expect(first.cancelled, isTrue);
      await until(() => engine.prepares.length == 2);
      expect(s.prepareRun.running, isTrue);

      s.goTo(WizardStep.device);
      await s.selectDevice(rp4);
      expect(engine.prepares.last.cancelled, isTrue);
      expect(s.prepareRun.running, isFalse);
      expect(s.preparingCurrent, isFalse);
    });

    test('a new build starts only once the old one is gone', () async {
      final engine = ControlledEngine()..holdPrepare = true;
      final s = await built(engine);
      final first = engine.prepares.single;
      final gone = first.cancelGate = Completer<void>();
      final starting = s.startBuild();
      await until(() => first.cancelled);
      await settle();
      List<String> builds() =>
          engine.calls.where((c) => c.startsWith('build')).toList();
      expect(builds(), hasLength(1));
      gone.complete();
      await starting;
      expect(builds(), hasLength(2));
      await until(() => engine.prepares.length == 2);
      // The old one's end doesn't hide the new one from closing.
      await first.finish(notOk());
      expect(s.prepareRun.running, isTrue);
      await s.shutdown();
      expect(engine.prepares.last.cancelled, isTrue);
    });

    test('a choice changed while it is stopped starts no build', () async {
      for (final change in <void Function(AppState)>[
        (s) => s.setWorkspace('/other'),
        (s) => s.setImportFiles(['/dl/new.tar']),
        (s) => s.setDeleteDownloads(true),
      ]) {
        final engine = ControlledEngine()..holdPrepare = true;
        final s = await built(engine);
        final first = engine.prepares.single;
        final gone = first.cancelGate = Completer<void>();
        final starting = s.startBuild();
        await until(() => first.cancelled);
        change(s);
        gone.complete();
        await starting;
        await settle();
        List<String> builds() =>
            engine.calls.where((c) => c.startsWith('build')).toList();
        expect(builds(), hasLength(1));
        // Nothing is left waiting for the stopped preparation.
        expect(s.busy, isFalse);
        expect(s.imagePreparing, isFalse);

        // Pressed again, it builds what is shown now.
        await s.startBuild();
        expect(builds(), hasLength(2));
        await until(() => engine.prepares.length == 2);
        expect(s.buildCurrent, isTrue);
        await s.shutdown();
      }
    });

    test('Start build pressed again meanwhile waits for it too', () async {
      final engine = ControlledEngine()..holdPrepare = true;
      final s = await built(engine);
      final first = engine.prepares.single;
      final gone = first.cancelGate = Completer<void>();
      final starting = s.startBuild();
      await until(() => first.cancelled);
      s.setImportFiles(['/dl/new.tar']);
      final again = s.startBuild();
      await settle();
      List<String> builds() =>
          engine.calls.where((c) => c.startsWith('build')).toList();
      expect(builds(), hasLength(1));
      gone.complete();
      await starting;
      await again;
      expect(builds(), hasLength(2));
      expect(engine.lastImports, ['/dl/new.tar']);
      await until(() => engine.prepares.length == 2);
      await s.shutdown();
    });

    test('closing the app stops it', () async {
      final engine = ControlledEngine()..holdPrepare = true;
      final s = await built(engine);
      await s.shutdown();
      expect(engine.prepares.single.cancelled, isTrue);
    });

    testWidgets('the install page says what is happening', (tester) async {
      final engine = ControlledEngine()..holdFlash = true;
      await startApp(tester, engine);
      await toReview(tester);
      expect(key('image-ready'), findsOneWidget);
      await tap(tester, key('install-button'));
      await tester.tap(key('confirm-install-yes'));
      await pumpFor(tester);
      final run = engine.flashes.single;

      run.add(const StageEvent('check', 'Checking the build'));
      await pumpFor(tester);
      expect(find.text('Getting ready'), findsOneWidget);
      expect(find.textContaining("Don't plug in your device yet"), findsOne);

      run.add(
        const StageEvent('wait_device', 'Connect the device in download mode'),
      );
      run.add(
        const PromptEvent(
          id: 'enter_download_mode',
          title: 'Hold Back and plug in the cable',
          body: 'Keep holding until installation starts.',
        ),
      );
      await pumpFor(tester);
      expect(find.text('Connect your Anbernic RG Cube now'), findsOneWidget);
      expect(find.textContaining('Nothing has been written yet'), findsOne);
      expect(key('prompt'), findsOneWidget);

      run.add(const StageEvent('flash', 'Installing Thimsy'));
      await pumpFor(tester);
      expect(find.text('Installing'), findsOneWidget);
      expect(find.textContaining("Don't unplug the cable"), findsOne);
      await run.finish(ResultEvent(true, {'type': 'result', 'ok': true}));
      await tester.pumpAndSettle();
    });

    testWidgets('Unisoc on a Mac: says to allow the accessory once it is '
        'plugged in', (tester) async {
      final engine = ControlledEngine(host: 'macos', connectFirst: false)
        ..holdFlash = true;
      await startApp(tester, engine);
      await toReview(tester, connectStep: false);
      expect(key('mac-accessory'), findsNothing);
      await tap(tester, key('install-button'));
      await tester.tap(key('confirm-install-yes'));
      await pumpFor(tester);
      final run = engine.flashes.single;
      run.add(const StageEvent('check', 'Checking the build'));
      await pumpFor(tester);
      expect(key('mac-accessory'), findsNothing);
      run.add(
        const StageEvent('wait_device', 'Connect the device in download mode'),
      );
      await pumpFor(tester);
      expect(key('mac-accessory'), findsOneWidget);
      expect(
        find.textContaining('macOS may ask “Allow accessory to connect?”'),
        findsOneWidget,
      );
      run.add(const StageEvent('flash', 'Installing Thimsy'));
      await pumpFor(tester);
      expect(key('mac-accessory'), findsNothing);
      await run.finish(ResultEvent(true, {'type': 'result', 'ok': true}));
      await tester.pumpAndSettle();
    });

    testWidgets('while waiting for the device, Stop stops at once', (
      tester,
    ) async {
      final engine = ControlledEngine()..holdFlash = true;
      await startApp(tester, engine);
      await toReview(tester);
      await tap(tester, key('install-button'));
      await tester.tap(key('confirm-install-yes'));
      await pumpFor(tester);
      final run = engine.flashes.single;
      run.add(const StageEvent('prepare', 'Preparing the partitions'));
      run.add(
        const StageEvent('wait_device', 'Connect the device in download mode'),
      );
      await pumpFor(tester);
      await tapRunning(tester, key('stop-install'));
      expect(key('confirm-stop'), findsNothing);
      expect(run.cancelled, isTrue);
      await run.finish(ResultEvent(false, {'type': 'result', 'ok': false}));
      await tester.pumpAndSettle();
    });

    testWidgets('Install is off on Review until the image is ready', (
      tester,
    ) async {
      final engine = ControlledEngine()
        ..holdPrepare = true
        ..holdFlash = true;
      await startApp(tester, engine);
      // A known fraction, so Review's progress bar can settle.
      await toReview(
        tester,
        beforeReview: () {
          final prep = engine.prepares.single;
          prep.add(const StageEvent('prepare', 'Preparing the partitions'));
          prep.add(
            const ProgressEvent(
              stage: 'prepare',
              label: 'Preparing partitions',
              done: 1,
              total: 4,
            ),
          );
        },
      );
      final prep = engine.prepares.single;
      await pumpFor(tester);
      expect(key('preparing-image'), findsOneWidget);
      expect(find.textContaining('25%'), findsOne);
      FilledButton install() =>
          tester.widget<FilledButton>(key('install-button'));
      expect(install().onPressed, isNull);

      await prep.finish(
        ResultEvent(true, {'type': 'result', 'ok': true, 'files': 60}),
      );
      await pumpFor(tester);
      expect(key('image-ready'), findsOneWidget);
      expect(install().onPressed, isNotNull);

      await tapRunning(tester, key('install-button'));
      await tapRunning(tester, key('confirm-install-yes'));
      await pumpFor(tester);
      expect(engine.flashes, hasLength(1));
      await engine.flashes.single.finish(
        ResultEvent(true, {'type': 'result', 'ok': true}),
      );
      await tester.pumpAndSettle();
    });
  });
}
