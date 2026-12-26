// Contract test: real engine output (installer/docs/protocol-samples/*.jsonl,
// written by the engine) goes through the app's own decoder and models, and
// the fields the app relies on are there and parsed. When the engine
// changes a field, this fails here instead of in a user's install.
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;
import 'package:thimsy_installer/engine/engine.dart';
import 'package:thimsy_installer/engine/fake_engine.dart';
import 'package:thimsy_installer/engine/process_engine.dart';
import 'package:thimsy_installer/l10n/app_localizations.dart';
import 'package:thimsy_installer/state/app_state.dart';
import 'package:thimsy_installer/widgets/common.dart';

/// Relative to installer/app (where `flutter test` runs).
const samplesDir = '../docs/protocol-samples';

/// The samples the engine side provides; each must exist.
const expected = [
  'build.jsonl',
  'catalog.jsonl',
  'resolve-rg-cube-heavy.jsonl',
  'space.jsonl',
  'space-fat32.jsonl',
  'clean-dry-run.jsonl',
  'flash-dry-run.jsonl',
  'prepare.jsonl',
  'flash-full.jsonl',
  'detect.jsonl',
  'error-wrong-device.jsonl',
  'error-device-not-found.jsonl',
  'error-full-install-needed.jsonl',
  'error-newer-package.jsonl',
  'error-busy.jsonl',
  'drivers-failed.jsonl',
  'storage-dry-run.jsonl',
  'preseed.jsonl',
  'error-drive-protected.jsonl',
];

class Sample {
  final String name;
  final List<Map<String, dynamic>> raw;
  final List<EngineEvent> events;
  Sample(this.name, this.raw, this.events);

  Iterable<T> of<T extends EngineEvent>() => events.whereType<T>();

  /// The raw JSON of the first line of [type].
  Map<String, dynamic> rawOf(String type) => raw.firstWhere(
    (j) => j['type'] == type,
    orElse: () => fail('$name has no "$type" line'),
  );
}

Sample load(File f) {
  final name = p.basename(f.path);
  final raw = <Map<String, dynamic>>[];
  final events = <EngineEvent>[];
  final lines = f
      .readAsLinesSync()
      .map((l) => l.trim())
      .where((l) => l.isNotEmpty)
      .toList();
  if (lines.isEmpty) fail('$name is empty');
  for (final (i, line) in lines.indexed) {
    final Object? json;
    try {
      json = jsonDecode(line);
    } on FormatException catch (e) {
      fail('$name line ${i + 1} is not JSON: $e');
    }
    if (json is! Map<String, dynamic>) {
      fail('$name line ${i + 1} is not a JSON object');
    }
    raw.add(json);
    // The app's real decoder.
    final e = JsonLinesDecoder.decodeLine(line);
    if (e is LogEvent && (e.level == 'raw' || e.level == 'debug')) {
      fail(
        '$name line ${i + 1} (type ${json['type']}) is not an event the app '
        'knows: ${e.message}',
      );
    }
    events.add(e);
  }
  return Sample(name, raw, events);
}

void main() {
  final dir = Directory(samplesDir);
  final l = lookupAppLocalizations(const Locale('en'));

  test('the engine\'s protocol samples are there', () {
    expect(
      dir.existsSync(),
      isTrue,
      reason:
          'No protocol samples: expected real engine output in '
          '${p.normalize(p.join(Directory.current.path, samplesDir))} '
          '(${expected.join(', ')}). The engine side writes them; until '
          'then this contract test fails on purpose.',
    );
    final present = dir
        .listSync()
        .whereType<File>()
        .map((f) => p.basename(f.path))
        .toSet();
    expect(present, containsAll(expected), reason: 'missing samples');
  });

  if (!dir.existsSync()) return;
  final samples = {
    for (final f in dir.listSync().whereType<File>())
      if (f.path.endsWith('.jsonl')) p.basename(f.path): f,
  };
  Sample sample(String name) {
    final f = samples[name];
    if (f == null) fail('$samplesDir/$name is missing');
    return load(f);
  }

  group('every sample', () {
    for (final name in samples.keys.toList()..sort()) {
      test('$name: every line decodes; errors have titles and end in a '
          'failed result', () {
        final s = sample(name);
        for (final e in s.of<ErrorEvent>()) {
          expect(e.code, isNotEmpty, reason: '$name: error without a code');
          expect(
            errorTitleFor(l, e.code),
            isNotNull,
            reason: '$name: no translated title for error code ${e.code}',
          );
        }
        final results = s.of<ResultEvent>();
        if (s.of<ErrorEvent>().isNotEmpty) {
          expect(results, isNotEmpty, reason: '$name: error but no result');
        }
        if (results.isNotEmpty) {
          expect(s.events.last, isA<ResultEvent>(), reason: 'result is last');
          if (s.of<ErrorEvent>().isNotEmpty) {
            expect(results.last.ok, isFalse, reason: name);
          }
        }
      });
    }
  });

  test('catalog: devices and profiles', () {
    final s = sample('catalog.jsonl');
    final cat = s.of<CatalogEvent>().single.catalog;
    final raw = s.rawOf('catalog');
    expect(cat.devices, isNotEmpty);
    expect(cat.devices, hasLength((raw['devices'] as List).length));
    expect(cat.profiles, isNotEmpty);
    // A field that is missing would be read as its default: compared raw.
    expect(cat.host, raw['host']);
    expect(cat.profiles.map((p) => p.available), [
      for (final p in raw['profiles'] as List) (p as Map)['available'],
    ]);
    for (final (i, d) in cat.devices.indexed) {
      final rd = (raw['devices'] as List)[i] as Map;
      expect(d.id, rd['id']);
      expect(d.id, isNotEmpty);
      expect(d.name, isNotEmpty, reason: d.id);
      expect(d.buildable, rd['buildable'], reason: d.id);
      expect(d.install, (rd['support'] as Map)['install'], reason: d.id);
      expect(d.install, isNotEmpty, reason: '${d.id}: support.install');
      for (final v in d.install.values) {
        expect(['automated', 'guided', 'untested', 'none'], contains(v));
      }
    }
    expect(cat.devices.map((d) => d.id), contains('anbernic-rg-cube'));
  });

  test('resolve: connect_first, per-mode partitions, journeys, guides', () {
    final s = sample('resolve-rg-cube-heavy.jsonl');
    final plan = s.of<PlanEvent>().single.plan;
    final raw = s.rawOf('plan');
    expect(plan.device, 'anbernic-rg-cube');
    expect(plan.profile, 'heavy');

    expect(raw, contains('connect_first'));
    expect(raw['connect_first'], isA<bool>());
    expect(plan.connectFirst, raw['connect_first']);

    for (final field in ['partitions_full', 'partitions_update']) {
      expect(raw, contains(field));
      expect(raw[field], isA<List>(), reason: field);
    }
    expect(raw, contains('erases_full'));
    List<String> names(Object? v) => [
      for (final x in v as List) x is Map ? '${x['name']}' : '$x',
    ];
    expect(plan.partitionsFull, names(raw['partitions_full']));
    expect(plan.partitionsUpdate, names(raw['partitions_update']));
    expect(plan.erasesFull, names(raw['erases_full']));
    expect(plan.partitionsFull, isNotEmpty);
    expect(plan.partitionsUpdate, isNotEmpty);
    expect(plan.writtenByFull, plan.partitionsFull);
    expect(plan.writtenByUpdate, plan.partitionsUpdate);

    expect(plan.available, raw['available']);
    expect(plan.wipesData, raw['wipes_data']);
    expect(plan.downloadBytes, raw['download_bytes']);
    expect(raw['disk_bytes'], isA<num>());
    expect(plan.diskBytes, (raw['disk_bytes'] as num).toInt());
    expect(plan.journeys.keys, ['first_time', 'returning']);
    expect(plan.journeys.keys, (raw['journeys'] as Map).keys);
    expect(plan.journeys['first_time']!.modes, ['full']);
    expect(plan.journeys['returning']!.modes, contains('full'));
    expect(plan.guides.downloadMode, isNotEmpty);
    expect(plan.guides.downloadMode.first.title, isNotEmpty);
    expect(['automated', 'guided', 'none'], contains(plan.guides.unlockRoute));
  });

  test('space: need, free, ok and the other sizes', () {
    final s = sample('space.jsonl');
    final info = s.of<SpaceEvent>().single.space;
    final raw = s.rawOf('space');
    for (final f in [
      'need',
      'free',
      'ok',
      'build_need',
      'flash_need',
      'downloads',
      'imported',
    ]) {
      expect(raw, contains(f), reason: f);
    }
    expect(info.need, (raw['need'] as num).toInt());
    expect(info.free, (raw['free'] as num).toInt());
    expect(info.ok, raw['ok']);
    expect(info.buildNeed, (raw['build_need'] as num).toInt());
    expect(info.flashNeed, (raw['flash_need'] as num).toInt());
    expect(info.downloads, (raw['downloads'] as num).toInt());
    expect(info.imported, (raw['imported'] as num).toInt());
    expect(info.reason, raw['reason']);
    if (raw['reason'] != null) {
      expect([
        'fat32',
        'probe_failed',
        'not_enough_space',
      ], contains(info.reason));
    }
  });

  test('space on a FAT32 drive: refused, and why', () {
    final info = sample('space-fat32.jsonl').of<SpaceEvent>().single.space;
    expect(info.ok, isFalse);
    expect(info.reason, 'fat32');
  });

  test('clean --dry-run: kinds, sizes, jobs and backups', () {
    final s = sample('clean-dry-run.jsonl');
    final items = CleanItem.listFrom(s.of<ResultEvent>().single);
    expect(items.map((i) => i.kind).toSet(), {
      'downloads',
      'scratch',
      'image',
      'backup',
    });
    for (final i in items) {
      expect(i.path, isNotEmpty, reason: i.kind);
      expect(i.bytes, greaterThan(0), reason: i.path);
      // The image of the current selection is kept by this name.
      expect(
        i.jobName,
        i.kind == 'downloads' ? isNull : 'testdev-heavy',
        reason: i.path,
      );
    }
    for (final b in items.where((i) => i.kind == 'backup')) {
      expect(b.device, 'Test Device');
      expect(b.time, isNotNull);
    }
  });

  test('flash --dry-run: stages, then a successful result', () {
    final s = sample('flash-dry-run.jsonl');
    expect(s.of<StageEvent>(), isNotEmpty);
    for (final st in s.of<StageEvent>()) {
      expect(st.title, isNotEmpty, reason: st.stage);
    }
    expect(s.of<ErrorEvent>(), isEmpty);
    expect(s.events.last, isA<ResultEvent>());
    expect((s.events.last as ResultEvent).ok, isTrue);
  });

  test('prepare: check, then prepare, then a successful result', () {
    final s = sample('prepare.jsonl');
    expect(s.of<StageEvent>().map((e) => e.stage), ['check', 'prepare']);
    expect(s.of<ErrorEvent>(), isEmpty);
    // Nothing that would ask for the device.
    expect(s.of<PromptEvent>(), isEmpty);
    expect((s.events.last as ResultEvent).ok, isTrue);
  });

  test('flash after prepare: the device prompt comes before installing', () {
    final s = sample('flash-full.jsonl');
    final stages = s.of<StageEvent>().map((e) => e.stage).toList();
    expect(stages, containsAllInOrder(['wait_device', 'flash']));
    expect(s.of<PromptEvent>().single.id, 'enter_download_mode');
    // The image was checked by prepare: not read again.
    expect(
      s.of<ProgressEvent>().where((p) => p.label == 'Checking the image'),
      isEmpty,
    );
    expect((s.events.last as ResultEvent).ok, isTrue);
  });

  // The app's tests run on the fake engine, so what it plays is held to the
  // real one's: by the stages, for example, the app decides whether Stop
  // asks first.
  group('the fake engine does as the real one', () {
    const cube = 'anbernic-rg-cube';
    const job = '/ws/jobs/$cube-medium';
    final fake = FakeEngine(step: Duration.zero);

    void same(List<EngineEvent> events, Sample s) {
      expect(
        events.whereType<StageEvent>().map((e) => e.stage),
        s.of<StageEvent>().map((e) => e.stage),
      );
      expect(
        events.whereType<PromptEvent>().map((e) => e.id),
        s.of<PromptEvent>().map((e) => e.id),
      );
      expect(
        events.whereType<ErrorEvent>().map((e) => e.code),
        s.of<ErrorEvent>().map((e) => e.code),
      );
      final result = events.last as ResultEvent;
      final real = s.events.last as ResultEvent;
      expect(result.ok, real.ok);
      expect(result.data.keys.toSet(), real.data.keys.toSet());
    }

    final runs = <String, EngineRun Function()>{
      'build.jsonl': () =>
          fake.build(device: cube, profile: 'medium', workspace: '/ws'),
      'prepare.jsonl': () => fake.prepare(job: job),
      'flash-dry-run.jsonl': () => fake.flash(job: job, dryRun: true),
      'flash-full.jsonl': () => fake.flash(job: job),
      'storage-dry-run.jsonl': () =>
          fake.storage(root: '/media/card', dryRun: true),
    };
    for (final MapEntry(key: name, value: run) in runs.entries) {
      test(name, () async {
        same(await run().events.toList(), sample(name));
      });
    }

    for (final name in [
      'error-device-not-found.jsonl',
      'error-wrong-device.jsonl',
      'error-full-install-needed.jsonl',
    ]) {
      test(name, () async {
        final s = sample(name);
        fake.flashErrors.add(s.of<ErrorEvent>().single);
        same(await fake.flash(job: job).events.toList(), s);
      });
    }

    test('error-newer-package.jsonl', () async {
      final s = sample('error-newer-package.jsonl');
      final engine = FakeEngine(step: Duration.zero)
        ..newerPackage = s.of<ErrorEvent>().single;
      final run = engine.build(
        device: cube,
        profile: 'medium',
        workspace: '/ws',
      );
      same(await run.events.toList(), s);
    });

    test('space.jsonl', () async {
      final real = sample('space.jsonl').of<SpaceEvent>().single.space;
      final info = await fake.space(
        device: cube,
        profile: 'medium',
        workspace: '/ws',
      );
      expect(info.buildNeed, real.buildNeed);
      expect(info.flashNeed, real.flashNeed);
      expect(info.need, real.need);
      expect(info.downloads, real.downloads);
      expect(info.imported, real.imported);
    });

    test('a dry run goes on where this computer can\'t install', () async {
      final mac = FakeEngine(step: Duration.zero, host: 'macos');
      const other = '/ws/jobs/anbernic-rg557-medium';
      final dry = await mac.flash(job: other, dryRun: true).events.toList();
      expect((dry.last as ResultEvent).ok, isTrue);
      final events = await mac.flash(job: other).events.toList();
      expect(events.whereType<ErrorEvent>().single.code, 'unsupported_host');
      expect(events.whereType<StageEvent>().single.stage, 'check');
    });

    test('a job of no known device is refused', () {
      expect(() => fake.flash(job: '/ws/jobs/other'), throwsArgumentError);
    });

    test('a device that can\'t be built has no profile to choose', () async {
      final plan = await fake.resolve(
        device: 'anbernic-rg405m',
        profile: 'medium',
      );
      expect(plan.available, isFalse);
    });

    test('clean removes nothing when a path isn\'t on its list', () async {
      final engine = FakeEngine(step: Duration.zero);
      final before = engine.cleanable.length;
      await expectLater(
        engine.clean(
          workspace: '/ws',
          paths: ['/ws/jobs/$cube-medium/work', '/ws/photos'],
        ),
        throwsA(
          isA<EngineException>().having(
            (e) => e.event.code,
            'code',
            'bad_input',
          ),
        ),
      );
      expect(engine.cleanable, hasLength(before));
    });
  });

  test('detect: device lists', () {
    final s = sample('detect.jsonl');
    final lists = s.of<DevicesEvent>();
    expect(lists, isNotEmpty);
    for (final (i, d) in lists.indexed) {
      final raw = s.raw.where((j) => j['type'] == 'devices').elementAt(i);
      expect(d.devices.map((dev) => dev.mode), [
        for (final r in raw['devices'] as List) (r as Map)['mode'],
      ]);
      for (final dev in d.devices) {
        expect(dev.vidpid, matches(RegExp(r'^[0-9a-fA-F]{4}:[0-9a-fA-F]{4}$')));
        expect(dev.mode, isNotEmpty);
      }
    }
  });

  for (final (name, code) in [
    ('error-wrong-device.jsonl', 'wrong_device'),
    ('error-device-not-found.jsonl', 'device_not_found'),
    ('error-newer-package.jsonl', 'newer_package'),
    ('error-busy.jsonl', 'busy'),
    ('drivers-failed.jsonl', 'tool_failed'),
  ]) {
    test('$name: $code, with a hint, then a failed result', () {
      final s = sample(name);
      final e = s.of<ErrorEvent>().single;
      expect(e.code, code);
      expect(e.message, isNotEmpty);
      expect(e.hint, isNotNull, reason: 'the hint is the notice\'s body');
      expect(errorTitleFor(l, e.code), isNotNull);
      expect((s.events.last as ResultEvent).ok, isFalse);
    });
  }

  // Logged runs (build, prepare, flash, drivers --install, preseed,
  // sdcard-write/storage without --dry-run) first say where their log
  // is; the rest never do. The drive-protected sample is a dry-run
  // probe refusal, so it has no log.
  group('log_file', () {
    for (final name in samples.keys.toList()..sort()) {
      final logged =
          name.startsWith('build') ||
          name.startsWith('prepare') ||
          name.startsWith('flash') ||
          name.startsWith('preseed') ||
          (name.startsWith('error-') &&
              name != 'error-drive-protected.jsonl') ||
          name == 'drivers-failed.jsonl';
      test('$name: ${logged ? 'first' : 'no'} log_file', () {
        final s = sample(name);
        final logs = s.of<LogFileEvent>().toList();
        if (!logged) {
          expect(logs, isEmpty, reason: name);
          return;
        }
        expect(s.events.first, isA<LogFileEvent>(), reason: name);
        expect(logs, hasLength(1), reason: name);
        expect(logs.single.path, s.rawOf('log_file')['path']);
        expect(logs.single.path, endsWith('.log'));
        final run = RunState();
        for (final e in s.events) {
          run.apply(e);
        }
        expect(run.logPath, logs.single.path);
      });
    }
  });

  // The samples through ProcessEngine itself (a stand-in engine that prints
  // them): one-shot answers parse, and a failed driver install throws.
  group('through ProcessEngine', () {
    late Directory tmp;
    setUp(() => tmp = Directory.systemTemp.createTempSync('thimsy-samples'));
    tearDown(() => tmp.deleteSync(recursive: true));

    ProcessEngine replaying(String name) {
      final script = File(p.join(tmp.path, 'thimsy-installer'))
        ..writeAsStringSync(
          '#!/bin/sh\ncat "${File(p.join(samplesDir, name)).absolute.path}"\n',
        );
      Process.runSync('chmod', ['+x', script.path]);
      return ProcessEngine(script.path);
    }

    test('catalog, resolve and space parse', () async {
      expect((await replaying('catalog.jsonl').catalog()).devices, isNotEmpty);
      final plan = await replaying('resolve-rg-cube-heavy.jsonl')
          .resolve(device: 'anbernic-rg-cube', profile: 'heavy');
      expect(plan.partitionsFull, isNotNull);
      final space = await replaying('space.jsonl')
          .space(device: 'anbernic-rg-cube', profile: 'heavy', workspace: '/w');
      expect(
        space.need,
        sample('space.jsonl').of<SpaceEvent>().single.space.need,
      );
    });

    test('a failed driver install throws with the engine\'s error', () async {
      await expectLater(
        replaying('drivers-failed.jsonl')
            .drivers(device: 'anbernic-rg-cube', install: true),
        throwsA(isA<EngineException>()),
      );
    });
  }, skip: Platform.isWindows ? 'the stand-in engine is a shell script' : null);

  test('linux card: storage report, preseed, drive refusal', () {
    final storage = sample('storage-dry-run.jsonl');
    final result = storage.of<ResultEvent>().single;
    expect(result.ok, isTrue);
    expect(result.data['dry_run'], isTrue);
    // The preview's root identity, repeated by the real run.
    expect(result.str('root_id'), '<root-id>');
    expect(result.data['copied'], contains('ROMs/gb/game.gb'));
    expect(result.data['unplaced'], contains('mystery.zip'));
    expect(result.data['kept_changed'], isA<List>());
    expect(result.data['failed'], isEmpty);
    final preseed = sample('preseed.jsonl');
    expect(preseed.of<ResultEvent>().single.str('profile'), 'medium');
    final refused = sample('error-drive-protected.jsonl');
    expect(refused.of<ErrorEvent>().single.code, 'drive_protected');
    expect(errorTitleFor(l, 'drive_protected'), isNotNull);
    // The catalog sample's Linux devices parse with their profiles.
    final cat = sample('catalog.jsonl').of<CatalogEvent>().single.catalog;
    final arc = cat.devices.firstWhere((d) => d.id == 'anbernic-rg-arc-d');
    expect(arc.linux, isTrue);
    expect(arc.linuxProfiles, ['small', 'medium']);
  });
}
