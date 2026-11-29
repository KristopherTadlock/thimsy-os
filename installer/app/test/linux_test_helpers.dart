// Shared by the Linux microSD card tests (linux_*_test.dart, card_*_test.dart).
import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:thimsy_installer/engine/engine.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';
import 'package:thimsy_installer/main.dart';
import 'package:thimsy_installer/state/app_state.dart';

Finder key(String k) => find.byKey(ValueKey(k));

const arcD = 'anbernic-rg-arc-d';
const arcS = 'anbernic-rg-arc-s';
const workspace = '/tmp/thimsy-ws';

Future<AppState> startApp(
  WidgetTester tester,
  FakeEngine engine, {
  bool? guardWindowClose,
}) async {
  tester.view.physicalSize = const Size(1600, 1400);
  tester.view.devicePixelRatio = 1;
  addTearDown(tester.view.reset);
  final state = AppState(engine, onAndroid: false, workspace: workspace);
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

/// A few frames, for screens that animate while a run is held (an
/// indeterminate progress bar never settles).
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

bool nextEnabled(WidgetTester tester) =>
    tester.widget<FilledButton>(key('next')).onPressed != null;

/// Device step: Linux, then [product]; Next (going on past the untested
/// question when it's asked). Ends on the card step.
Future<void> toCard(WidgetTester tester, {String product = arcS}) async {
  await tap(tester, key('target-linux'));
  await tap(tester, key('linux-device-$product'));
  await next(tester);
  if (key('untested-dialog').evaluate().isNotEmpty) {
    await tap(tester, key('untested-continue'));
  }
  expect(find.text('Choose the microSD card'), findsOneWidget);
}

/// Device → card ([drive]) → Downloads → Review.
Future<void> toReview(
  WidgetTester tester, {
  String product = arcS,
  String drive = 'card-32',
}) async {
  await toCard(tester, product: product);
  await tap(tester, key('drive-$drive'));
  await next(tester);
  expect(find.text('What will be downloaded'), findsOneWidget);
  await next(tester);
  expect(key('write-button'), findsOneWidget);
}

/// Review's Write and its confirmation ([typed]: the size to type first).
Future<void> confirmWrite(WidgetTester tester, {String? typed}) async {
  await tap(tester, key('write-button'));
  expect(key('confirm-write'), findsOneWidget);
  if (typed != null) {
    await tester.enterText(key('typed-size'), typed);
    await tester.pumpAndSettle();
  }
  await tap(tester, key('confirm-write-yes'));
}

/// [confirmWrite] for a write that stays running (held by the test): the
/// write screen's progress bar never settles.
Future<void> confirmWriteHeld(WidgetTester tester) async {
  await tap(tester, key('write-button'));
  expect(key('confirm-write'), findsOneWidget);
  await tapRunning(tester, key('confirm-write-yes'));
}

/// A drive as the fake lists it after the engine wiped its partition
/// table: no volumes, and the fingerprint [FakeCardError.driveAfter]
/// reports.
Map<String, dynamic> wiped(String id) => {
  ...FakeEngine.fakeDrive(id),
  'labels': <String>[],
  'filesystems': <String>[],
  'mounted': <String>[],
  'library': null,
  'fingerprint': FakeEngine.wipedFingerprint(id),
};

/// The fake's default drives with [id] replaced by [drive] (or left out).
List<Map<String, dynamic>> drivesWith(
  String id, [
  Map<String, dynamic>? drive,
]) => [
  for (final d in FakeEngine.fakeDrives.values)
    if (d['id'] != id)
      d
    else if (drive != null)
      drive,
];

/// A run whose events the test pushes. [cancel] only records the request:
/// like a real process, it can still emit a few lines before it's gone.
class HeldRun implements EngineRun {
  final StreamController<EngineEvent> ctl = StreamController();
  bool cancelled = false;

  void add(EngineEvent e) => ctl.add(e);
  Future<void> finish([EngineEvent? last]) async {
    if (last != null) ctl.add(last);
    await ctl.close();
  }

  @override
  Stream<EngineEvent> get events => ctl.stream;

  @override
  Future<void> cancel() async => cancelled = true;
}

/// The fake engine, with card writes the test drives by hand.
class HeldCardEngine extends FakeEngine {
  HeldCardEngine() : super(step: Duration.zero);

  final List<HeldRun> writes = [];

  @override
  EngineRun cardWrite({
    required String device,
    required String drive,
    required String fingerprint,
    required bool? keepLibrary,
    List<String> packs = const [],
    String? keepIn,
    bool verify = true,
    bool dryRun = false,
  }) {
    calls.add('card-write $device $drive');
    final run = HeldRun();
    writes.add(run);
    return run;
  }
}

ResultEvent failed() => ResultEvent(false, {'type': 'result', 'ok': false});
