import 'dart:async';
import 'dart:math';

import 'engine.dart';

/// Canned engine for widget tests and `--dart-define=FAKE_ENGINE=true`.
/// Answers in the same shapes as the real engine, after [step] per event;
/// test/protocol_samples_test.dart holds it to the engine's own samples.
///
/// The catalog is a small stand-in, not a copy: the RG Cube and the Linux
/// boot-card devices are as the real one lists them, the others are there
/// for the screens (some can be built here that can't be in reality).
class FakeEngine extends Engine {
  final Duration step;
  final String host;

  /// Device id the fake `detect` reports as plugged in (download mode).
  final String detectDevice;

  /// Calls made, for assertions in tests.
  final List<String> calls = [];

  /// The `--import` paths of the last build.
  List<String> lastImports = const [];

  /// The `newer_package` question a downloading `build` ends with until it's
  /// told which package to use; null: the server has no newer one.
  ErrorEvent? newerPackage;

  /// Free bytes the fake `space` reports (tests change it to "free up").
  int freeBytes;

  /// How many times a real `flash` fails with `not_enough_space` before
  /// working.
  int flashSpaceFailures;

  /// Errors the next real flashes fail with, in order and in the stage
  /// the engine finds them in ([_failsIn]); e.g. `full_install_needed` or
  /// `device_not_found`. A dry run unpacks nothing and looks for no device,
  /// so it uses up neither.
  final List<ErrorEvent> flashErrors = [];

  /// What a real flash that works says of its end (docs/engine-protocol.md):
  /// the device restarted by itself, and what was written read back right.
  bool flashRestarts = true;
  bool flashVerified = true;

  /// The backed-up partitions that were blank on the device.
  List<String> flashBlankBackups = const [];

  /// When set, `space` answers `ok: false` with this `reason` (`fat32`,
  /// `probe_failed`).
  String? spaceReason;

  /// When set, `clean` (not a dry run) fails with this error.
  ErrorEvent? cleanFailure;

  /// When set, `clean` can't remove this item (a path in [cleanable]): the
  /// others still go, and the run ends in an error, as the engine's does.
  String? cleanStuck;

  /// When set, `drivers --install` fails with this error.
  ErrorEvent? driversFailure;

  /// Linux: whether the udev rule is missing (`drivers` says `missing`).
  bool linuxRuleMissing;

  /// When set, the next Linux card/storage/preseed call fails with this
  /// error (e.g. `drive_protected`, `drive_changed`); cleared once used.
  ErrorEvent? cardFailure;
  ErrorEvent? storageFailure;
  ErrorEvent? preseedFailure;

  /// The identity the fake drive reports (`drive_serial`); tests
  /// change it between check and write to stand in for a swapped
  /// same-size card. Null: the host reports none.
  String? cardSerial = 'FAKE-CARD-0001';

  /// The disk's sequence number (`drive_seq`): another one for every card
  /// put in, also in a reader that reports one serial for all of them.
  /// Null: a kernel without it.
  String? cardSeq = '23';

  /// The image hash the fake check reports (`image_sha256`); tests
  /// change it between check and write for a swapped image file. The
  /// real check always reports the hash of the image it checked.
  String? cardImageSha =
      '0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef';

  /// What the fake check and write say otherwise in their result (e.g.
  /// `games_adopted` for a card with a library on it).
  Map<String, Object> cardResult = const {};

  /// The identity token the fake storage root reports (`root_id`);
  /// tests change it between preview and Prepare for a swapped card.
  String? storageRootId = 'fake-root-1';

  /// The files the fake storage job could not copy (`failed`).
  List<String> storageFailed = const [];

  /// Windows: whether Unisoc's USB driver is installed (after `drivers --install`).
  bool _driverInstalled = false;

  /// Stand-in stderr log.
  @override
  final List<String> stderrLog = [];

  /// What `clean` could remove, relative to the workspace: `kind`, `path`,
  /// `bytes` (and for backups the run's device and time).
  final List<Map<String, Object>> cleanable = <Map<String, Object>>[
    {
      'kind': 'downloads',
      'path': 'cache/RG_Cube_GammaOS_Next_Full_v1.2.7z.001',
      'bytes': 2680000000,
    },
    {
      'kind': 'image',
      'path': 'jobs/anbernic-rg-cube-medium/out',
      'bytes': 7722216910,
    },
    {
      'kind': 'image',
      'path': 'jobs/anbernic-rg406h-medium/out',
      'bytes': 6100000000,
    },
    {
      'kind': 'backup',
      'path': 'jobs/anbernic-rg-cube-medium/backup/run-20261110-081500',
      'bytes': 68157440,
    },
    {
      'kind': 'backup',
      'path': 'jobs/anbernic-rg406h-medium/backup/run-20261001-193000',
      'bytes': 68157440,
      // The run folder's device.json, as the engine passes it on.
      'info': {
        'device': 'anbernic-rg406h',
        'device_name': 'Anbernic RG406H',
        'time': '2026-10-01T19:30:00Z',
        'mode': 'full',
      },
    },
    {
      'kind': 'scratch',
      'path': 'jobs/anbernic-rg-cube-medium/work',
      'bytes': 5900000000,
    },
  ];

  /// The RG Cube's sizes: the image, everything a build downloads, and the
  /// Thimsy package's part of that.
  static const imageBytes = 7722216910;
  static const downloadsBytes = 4630279714;
  static const packageBytes = 2072038912;

  FakeEngine({
    this.step = const Duration(milliseconds: 250),
    this.host = 'linux',
    this.detectDevice = 'anbernic-rg-cube',
    this.freeBytes = 120000000000,
    this.flashSpaceFailures = 0,
    this.connectFirst = true,
    this.linuxRuleMissing = false,
  });

  /// Whether plans say the device must be connected before installing
  /// (false = like Unisoc, whose flash tool waits for it).
  final bool connectFirst;

  static const _rgCube = {
    'id': 'anbernic-rg-cube',
    'name': 'Anbernic RG Cube',
    'maker': 'Anbernic',
    'soc': 'Unisoc T820',
    'display': '720×720',
    'status': 'testing',
    'support': {
      'build': 'verified',
      'boot': 'qualified',
      'install': {
        'windows': 'automated',
        'linux': 'automated',
        'macos': 'untested',
        'android': 'none',
      },
    },
    'notes': ['Thimsy is built for this device first.'],
    'blocks': <String>[],
    'host_message': null,
  };

  /// Linux boot-card devices (candidate, untested), as the real catalog
  /// lists the RG ARC-D/S: `linux: true` with their preseed profiles.
  static const _arcD = {
    'id': 'anbernic-rg-arc-d',
    'name': 'Anbernic RG ARC-D',
    'maker': 'Anbernic',
    'soc': 'Rockchip RK3566',
    'display': '480×640',
    'status': 'candidate',
    'linux': true,
    'buildable': false,
    'linux_profiles': ['small', 'medium'],
    'linux_bl31_swap': true,
    'linux_min_card_bytes': 4294967296,
    'support': {
      'build': 'candidate',
      'boot': 'candidate',
      'install': {
        'windows': 'none',
        'linux': 'untested',
        'macos': 'none',
        'android': 'none',
      },
    },
    'notes': <String>[],
    'blocks': <String>[],
  };

  static const _arcS = {
    'id': 'anbernic-rg-arc-s',
    'name': 'Anbernic RG ARC-S',
    'maker': 'Anbernic',
    'soc': 'Rockchip RK3566',
    'display': '480×640',
    'status': 'candidate',
    'linux': true,
    'buildable': false,
    'linux_profiles': ['small'],
    'linux_bl31_swap': true,
    'linux_min_card_bytes': 4294967296,
    'support': {
      'build': 'candidate',
      'boot': 'candidate',
      'install': {
        'windows': 'none',
        'linux': 'untested',
        'macos': 'none',
        'android': 'none',
      },
    },
    'notes': <String>[],
    'blocks': <String>[],
  };

  /// Stands in for a device that installs over fastboot: connected before
  /// installing, and unlocked by the engine.
  static const _rp4 = {
    'id': 'retroid-pocket-4-pro',
    'name': 'Retroid Pocket 4 Pro',
    'maker': 'Retroid',
    'soc': 'MediaTek Dimensity 1100',
    'display': '1334×750',
    'status': 'candidate',
    'support': {
      'build': 'none',
      'boot': 'none',
      'install': {
        'windows': 'automated',
        'linux': 'automated',
        'macos': 'automated',
        'android': 'none',
      },
    },
    'notes': <String>[],
    'blocks': <String>[],
  };

  static const _rg557 = {
    'id': 'anbernic-rg557',
    'name': 'Anbernic RG557',
    'maker': 'Anbernic',
    'soc': 'MediaTek Dimensity 8300',
    'display': '1920×1080',
    'status': 'testing',
    'support': {
      'build': 'verified',
      'boot': 'none',
      'install': {
        'windows': 'automated',
        'linux': 'automated',
        'macos': 'none',
        'android': 'none',
      },
    },
    'notes': ['Don\'t install if the stock firmware is v1.26.'],
    'blocks': <String>[],
    'host_message':
        'The RG557 is flashed with SP Flash Tool, which runs on Windows and '
        'Linux only. Run Thimsy Installer on a Windows PC to continue.',
  };

  static const _e6 = {
    'id': 'gamemt-e6-max',
    'name': 'GameMT E6 MAX',
    'maker': 'GameMT',
    'soc': 'Allwinner A527',
    'display': '1280×720',
    'status': 'candidate',
    'buildable': false,
    'support': {
      'build': 'none',
      'boot': 'none',
      'install': {
        'windows': 'guided',
        'linux': 'none',
        'macos': 'none',
        'android': 'none',
      },
    },
    'notes': <String>[],
    'blocks': <String>[],
  };

  /// A not-yet-supported device that installs everywhere (fake catalog
  /// filler for search, grouping and the dropdown).
  static Map<String, dynamic> _candidate(
    String id,
    String name,
    String maker,
    String soc,
    String display, {
    List<String> notes = const ['Not buildable yet.'],
    List<String> blocks = const [],
  }) => {
    'id': id,
    'name': name,
    'maker': maker,
    'soc': soc,
    'display': display,
    'status': 'candidate',
    'buildable': false,
    'support': {
      'build': 'none',
      'boot': 'none',
      'install': {
        'windows': 'automated',
        'linux': 'automated',
        'macos': 'untested',
        'android': 'none',
      },
    },
    'notes': notes,
    'blocks': blocks,
  };

  static const _rg406h = {
    'id': 'anbernic-rg406h',
    'name': 'Anbernic RG406H',
    'maker': 'Anbernic',
    'soc': 'Unisoc T820',
    'display': '960×720',
    'status': 'testing',
    'support': {
      'build': 'verified',
      'boot': 'none',
      'install': {
        'windows': 'automated',
        'linux': 'automated',
        'macos': 'untested',
        'android': 'none',
      },
    },
    'notes': <String>[],
    'blocks': <String>[],
  };

  /// Windows-only, with its own host message.
  static const _rg405m = {
    'id': 'anbernic-rg405m',
    'name': 'Anbernic RG405M',
    'maker': 'Anbernic',
    'soc': 'Unisoc T618',
    'display': '640×480',
    'status': 'candidate',
    'buildable': false,
    'support': {
      'build': 'none',
      'boot': 'none',
      'install': {
        'windows': 'automated',
        'linux': 'none',
        'macos': 'none',
        'android': 'none',
      },
    },
    'notes': ['Not buildable yet.'],
    'blocks': <String>[],
    'host_message':
        'The RG405M is flashed with a Windows-only tool. Run Thimsy '
        'Installer on a Windows PC to continue.',
  };

  static final _more = [
    _candidate(
      'anbernic-rg505',
      'Anbernic RG505',
      'Anbernic',
      'Unisoc T618',
      '960×544',
    ),
    _candidate(
      'retroid-pocket-5',
      'Retroid Pocket 5',
      'Retroid',
      'Qualcomm Snapdragon 865',
      '1920×1080',
    ),
    _candidate(
      'retroid-pocket-mini',
      'Retroid Pocket Mini',
      'Retroid',
      'Qualcomm Snapdragon 865',
      '1280×960',
    ),
    _candidate(
      'retroid-pocket-classic',
      'Retroid Pocket Classic',
      'Retroid',
      'Qualcomm Snapdragon G1 Gen 2',
      '1240×1080',
      blocks: ['Firmware 1.0.0.5 cannot be unlocked yet.'],
    ),
    _candidate(
      'ayaneo-pocket-micro',
      'AYANEO Pocket Micro',
      'AYANEO',
      'MediaTek Helio G99',
      '960×640',
    ),
    _candidate(
      'mangmi-air-x',
      'MANGMI Air X',
      'MANGMI',
      'Qualcomm Snapdragon 865',
      '1920×1080',
      notes: const [],
    ),
  ];

  Map<String, dynamic> get _catalogJson => {
    'type': 'catalog',
    'version': '0.1.0-fake',
    'host': host,
    'devices': [_rgCube, _arcD, _arcS, _rp4, _rg557, _e6, _rg406h, _rg405m, ..._more],
    'profiles': [
      {
        'id': 'light',
        'name': 'Light',
        'summary': 'Classic systems up to PlayStation, smallest download.',
        'available': false,
      },
      {
        'id': 'medium',
        'name': 'Medium',
        'summary': 'Balanced: adds PSP, Dreamcast, N64 and DS.',
        'available': true,
      },
      {
        'id': 'heavy',
        'name': 'Heavy',
        'summary': 'Adds GameCube, 3DS, PS2, Vita and Xbox.',
        'available': false,
      },
    ],
  };

  Future<void> _tick() => Future<void>.delayed(step);

  Map<String, dynamic> _device(String id) => (_catalogJson['devices'] as List)
      .cast<Map<String, dynamic>>()
      .firstWhere(
        (d) => d['id'] == id,
        orElse: () => throw ArgumentError.value(id, 'device', 'unknown'),
      );

  @override
  Future<Catalog> catalog() async {
    calls.add('catalog');
    await _tick();
    return Catalog.fromJson(_catalogJson);
  }

  @override
  Future<Plan> resolve({
    required String device,
    required String profile,
    Map<String, String> overrides = const {},
  }) async {
    calls.add('resolve $device $profile');
    await _tick();
    final d = DeviceInfo.fromJson(_device(device));
    final available = d.buildable && profile == 'medium';
    final automatedUnlock = device == 'retroid-pocket-4-pro';
    return Plan.fromJson({
      'type': 'plan',
      'device': device,
      'profile': profile,
      'available': available,
      'unavailable_reason': available
          ? null
          : d.buildable
          ? 'Not published yet'
          : '${d.name} isn\'t supported by this version of the installer yet.',
      'emulators': [
        {
          'id': 'retroarch',
          'name': 'RetroArch',
          'systems': '8- and 16-bit, PS1',
        },
        {'id': 'ppsspp', 'name': 'PPSSPP', 'systems': 'PSP'},
        {'id': 'flycast', 'name': 'Flycast', 'systems': 'Dreamcast'},
        {'id': 'watermelonds', 'name': 'WatermelonDS', 'systems': 'DS'},
      ],
      'cores': [
        {'id': 'mgba', 'system': 'Game Boy Advance', 'default': true},
        {'id': 'snes9x', 'system': 'SNES', 'default': true},
      ],
      'apps': [
        {'id': 'brave', 'name': 'Brave'},
        {'id': 'aurora', 'name': 'Aurora Store'},
      ],
      'excluded': [
        {'id': 'armsx2', 'name': 'ARMSX2', 'reason': 'Heavy profile only'},
      ],
      'settings': [
        {'key': 'nano.theme', 'value': 'esde', 'source': 'profile'},
      ],
      'download_bytes': downloadsBytes,
      'disk_bytes': _need().need,
      'partitions': ['super', 'vendor_boot_a', 'vendor_boot_b', 'logo'],
      'partitions_full': ['super', 'vendor_boot_a', 'vendor_boot_b', 'logo'],
      'partitions_update': ['super', 'logo'],
      'erases_full': ['userdata', 'metadata'],
      'wipes_data': true,
      'connect_first': connectFirst,
      'journeys': {
        'first_time': {
          'title': 'First time installing custom firmware',
          'body':
              'Your device still runs its original firmware. We\'ll '
              'unlock it first; installing erases it.',
          'unlock': true,
          'modes': ['full'],
        },
        'returning': {
          'title': 'Already unlocked / installing an update',
          'body': 'Your device is unlocked and already runs custom firmware.',
          'unlock': false,
          'modes': ['update', 'full'],
          'update_note':
              'Keeps your data. Only when the device already runs '
              'GammaOS Next 1.2-based firmware or Thimsy.',
        },
      },
      'guides': {
        'backup': [
          {
            'title': 'Copy your saves and games',
            'body':
                'Installing erases internal storage. Copy ROMs, saves and '
                'screenshots to your computer or the microSD card.',
          },
        ],
        'unlock': {
          'route': automatedUnlock ? 'automated' : 'guided',
          'steps': [
            {
              'title': 'Follow the upstream unlock steps',
              'body': 'GammaOS documents how to unlock this device.',
              'link': 'https://github.com/TheGammaSqueeze/GammaOSNext/wiki/GammaOS-Next-Installation',
            },
          ],
        },
        'download_mode': [
          {
            'title': 'Enter download mode',
            'body': 'Power the device off. Hold Vol− and plug in the cable.',
          },
        ],
        'first_boot': [
          {
            'title': 'Nano home appears',
            'body': 'The first boot takes a few minutes.',
          },
          {
            'title': 'Controls and touch work',
            'body': 'Try the D-pad and a tap.',
          },
        ],
      },
    });
  }

  /// Runs [events], one per [step]; a logged command ([log]) first says
  /// where its log file is, like the real engine.
  EngineRun _script(List<EngineEvent> Function() events, {String? log}) =>
      _FakeRun(() async* {
        if (log != null) yield LogFileEvent(log);
        for (final e in events()) {
          await _tick();
          yield e;
        }
      });

  /// The log file the real engine would write for [command]: in the
  /// workspace's `logs` folder ([workspace], or the one holding [job]),
  /// else in the per-user folder.
  String _logPath(
    String command,
    String detail, {
    String? workspace,
    String? job,
  }) {
    final n = DateTime.now().toUtc();
    String two(int v) => v.toString().padLeft(2, '0');
    final name =
        '${n.year}${two(n.month)}${two(n.day)}-'
        '${two(n.hour)}${two(n.minute)}${two(n.second)}Z-$command'
        '${detail.isEmpty ? '' : '-$detail'}.log';
    if (job != null) {
      final parts = job.split(RegExp(r'[\\/]'));
      final inJobs = parts.length >= 2 && parts[parts.length - 2] == 'jobs';
      workspace = inJobs ? parts.sublist(0, parts.length - 2).join('/') : null;
      if (workspace == null) return '$job/logs/$name';
    }
    if (workspace != null) return '$workspace/logs/$name';
    return switch (host) {
      'windows' => r'C:\Users\you\AppData\Local\Thimsy Installer\logs\' + name,
      'macos' => '/Users/you/Library/Logs/Thimsy Installer/$name',
      _ => '/home/you/.local/state/thimsy-installer/logs/$name',
    };
  }

  static String _jobName(String job) => job.split(RegExp(r'[\\/]')).last;

  ErrorEvent? _hostError(String device) {
    final d = DeviceInfo.fromJson(_device(device));
    if (d.installableOn(host)) return null;
    return ErrorEvent(
      code: 'unsupported_host',
      message: d.needsWindowsMessage,
      hint: 'Use a Windows PC',
    );
  }

  /// What a build and an install need, as the engine works it out: the
  /// build's downloads and image with 5% to spare; the install's image, the
  /// partitions unpacked from it and the downloads that are kept.
  static ({int build, int flash, int need}) _need({
    int imported = 0,
    bool deleteDownloads = false,
  }) {
    final fresh = downloadsBytes - imported;
    final build = fresh + imageBytes;
    final buildNeed = build + build ~/ 20;
    final flashNeed =
        imageBytes +
        imageBytes +
        imageBytes ~/ 20 +
        (deleteDownloads ? 0 : fresh);
    return (
      build: buildNeed,
      flash: flashNeed,
      need: max(buildNeed, flashNeed),
    );
  }

  @override
  Future<SpaceInfo> space({
    required String device,
    required String profile,
    required String workspace,
    List<String> imports = const [],
    bool deleteDownloads = false,
  }) async {
    calls.add(
      'space $workspace${deleteDownloads ? ' delete' : ''}'
      '${imports.isEmpty ? '' : ' import ${imports.join(' ')}'}',
    );
    await _tick();
    // Picked files stand in for the Thimsy package, used where they are.
    final imported = imports.isEmpty ? 0 : packageBytes;
    final n = _need(imported: imported, deleteDownloads: deleteDownloads);
    final reason =
        spaceReason ?? (freeBytes >= n.need ? null : 'not_enough_space');
    return SpaceInfo(
      need: n.need,
      free: reason == 'probe_failed' ? 0 : freeBytes,
      ok: reason == null,
      buildNeed: n.build,
      flashNeed: n.flash,
      downloads: downloadsBytes,
      imported: imported,
      reason: reason,
    );
  }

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
    final kinds = {
      if (downloads) 'downloads',
      if (image) 'image',
      if (scratch) 'scratch',
      if (backup) 'backup',
    };
    String full(Map<String, Object> i) => '$workspace/${i['path']}';
    calls.add(
      paths.isNotEmpty
          ? 'clean${dryRun ? ' dry' : ''} --path ${paths.join(' --path ')}'
          : 'clean${dryRun ? ' dry' : ''} ${(kinds.toList()..sort()).join(',')}'
                .trim(),
    );
    await _tick();
    // What was there before cleaning, whatever was chosen.
    final items = [
      for (final i in cleanable) {...i, 'path': full(i)},
    ];
    ResultEvent result(int freed) => ResultEvent(true, {
      'type': 'result',
      'ok': true,
      'items': items,
      'freed': freed,
    });
    if (dryRun) return result(0);
    final unknown = paths
        .where((p) => !items.any((i) => i['path'] == p))
        .firstOrNull;
    final failure =
        cleanFailure ??
        (unknown == null
            ? null
            : ErrorEvent(
                code: 'bad_input',
                message:
                    '$unknown isn\'t something clean can remove (see clean '
                    '--dry-run); nothing was removed',
              ));
    if (failure != null) {
      // What ProcessEngine does with an error and `ok: false`.
      throw EngineException(
        failure,
        logPath: _logPath('clean', '', workspace: workspace),
      );
    }
    var freed = 0;
    var stuck = false;
    cleanable.removeWhere((i) {
      final chosen = paths.isNotEmpty
          ? paths.contains(full(i))
          : kinds.contains(i['kind']);
      if (chosen && i['path'] == cleanStuck) {
        stuck = true;
        return false;
      }
      if (chosen) freed += i['bytes']! as int;
      return chosen;
    });
    freeBytes += freed;
    if (stuck) {
      throw EngineException(
        ErrorEvent(
          code: 'internal',
          message:
              'couldn\'t remove $workspace/$cleanStuck; $freed B of the '
              'rest was removed',
        ),
        logPath: _logPath('clean', '', workspace: workspace),
      );
    }
    return result(freed);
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
    final asks = package == PackageChoice.ask;
    calls.add(
      'build $device $profile${deleteDownloads ? ' delete' : ''}'
      '${asks ? '' : ' ${package.name}'}',
    );
    lastImports = imports;
    final job = '$workspace/jobs/$device-$profile';
    final question = asks && imports.isEmpty ? newerPackage : null;
    if (question != null) {
      return _script(
        () => [
          const StageEvent('plan', 'Planning'),
          question,
          const ResultEvent(false, {'type': 'result', 'ok': false}),
        ],
        log: _logPath('build', '$device-$profile', workspace: workspace),
      );
    }
    return _script(
      () => [
        const StageEvent('plan', 'Planning'),
        const StageEvent('fetch', 'Downloading'),
        for (var i = 1; i <= 4; i++)
          ProgressEvent(
            stage: 'fetch',
            label: 'RG_Cube_GammaOS_Next_Full_v1.2.7z.00$i',
            done: i * 25,
            total: 100,
          ),
        const StageEvent('extract', 'Extracting'),
        const ProgressEvent(stage: 'extract', label: 'PAC', done: 1, total: 1),
        const StageEvent('assemble', 'Building the Thimsy image'),
        const LogEvent('info', 'lp: replace system_a'),
        const StageEvent('validate', 'Checking the image'),
        const StageEvent('publish', 'Finishing'),
        ResultEvent(true, {
          'type': 'result',
          'ok': true,
          'job': job,
          'image': '$job/out/Thimsy.pac',
          'bytes': imageBytes,
          'sha256': 'ab' * 32,
          'matches_reference': true,
        }),
      ],
      log: _logPath('build', '$device-$profile', workspace: workspace),
    );
  }

  @override
  EngineRun detect() {
    calls.add('detect');
    return _FakeRun(() async* {
      await _tick();
      yield const DevicesEvent([]);
      await _tick();
      yield DevicesEvent([
        DetectedDevice(
          vidpid: '1782:4d00',
          mode: 'download',
          device: detectDevice,
          label: 'Unisoc download mode',
        ),
      ]);
      // Keeps watching until cancelled, like the real `detect --watch`.
    }, keepOpen: true);
  }

  @override
  EngineRun prepare({required String job, FlashMode mode = FlashMode.full}) {
    calls.add('prepare ${mode.name}');
    return _script(
      () => [
        const StageEvent('check', 'Checking the build'),
        const StageEvent('prepare', 'Preparing the partitions'),
        for (var i = 1; i <= 4; i++)
          ProgressEvent(
            stage: 'prepare',
            label: 'Preparing partitions',
            done: i,
            total: 4,
          ),
        const ResultEvent(true, {
          'type': 'result',
          'ok': true,
          'files': 60,
          'bytes': imageBytes,
        }),
      ],
      log: _logPath('prepare', _jobName(job), job: job),
    );
  }

  @override
  EngineRun flash({
    required String job,
    bool dryRun = false,
    FlashMode mode = FlashMode.full,
  }) {
    calls.add('flash ${mode.name}${dryRun ? ' dry' : ''}');
    final hostError = _hostError(_deviceFromJob(job));
    final log = _logPath('flash', _jobName(job), job: job);
    if (dryRun) {
      return _script(
        () => [
          const StageEvent('check', 'Checking the build'),
          if (hostError != null)
            LogEvent('warn', '${hostError.message} (dry run continues)'),
          const LogEvent('info', 'Dry run: $_flashCommand'),
          const ResultEvent(true, {
            'type': 'result',
            'ok': true,
            'backup': null,
            'blank_backups': <String>[],
            'commands': [_flashCommand],
            'restarted': null,
            'verified': null,
          }),
        ],
        log: log,
      );
    }
    final events = <EngineEvent>[
      const StageEvent('check', 'Checking the build'),
      const StageEvent('driver', 'Checking the USB driver'),
      const StageEvent('prepare', 'Preparing the partitions'),
      const StageEvent('wait_device', 'Connect the device in download mode'),
      const PromptEvent(
        id: 'enter_download_mode',
        title: 'Hold Back and plug in the cable',
        body: 'Keep holding until installation starts.',
      ),
      const StageEvent('flash', 'Installing Thimsy'),
      for (var i = 1; i <= 4; i++)
        ProgressEvent(stage: 'flash', label: 'super', done: i, total: 4),
      const StageEvent('verify', 'Checking the installation'),
      const ProgressEvent(
        stage: 'verify',
        label: 'Checking boot_a',
        done: 1,
        total: 1,
      ),
      const StageEvent('reboot', 'Restarting'),
    ];
    final error = hostError ?? _nextFlashError();
    if (error != null) {
      final stage = _failsIn[error.code] ?? 'check';
      final at = events.indexWhere((e) => e is StageEvent && e.stage == stage);
      return _script(
        () => [
          // The prompt too, when it's the device that never came.
          ...events.take(stage == 'wait_device' ? at + 2 : at + 1),
          error,
          const ResultEvent(false, {'type': 'result', 'ok': false}),
        ],
        log: log,
      );
    }
    return _script(
      () => [
        ...events,
        ResultEvent(true, {
          'type': 'result',
          'ok': true,
          'backup': '$job/backup/run-20261110-081500',
          'blank_backups': flashBlankBackups,
          'commands': const [_flashCommand],
          'restarted': flashRestarts,
          'verified': flashVerified,
        }),
      ],
      log: log,
    );
  }

  static const _flashCommand = 'spd_dump --wait 300 write_part super super.img';

  /// The stage a real flash is in when it finds each of these (see
  /// docs/protocol-samples/error-*.jsonl); anything else, in its check.
  static const _failsIn = {
    'not_enough_space': 'prepare',
    'device_not_found': 'wait_device',
    'wrong_device': 'flash',
    'full_install_needed': 'flash',
    'tool_failed': 'flash',
    'other_driver': 'wait_device',
    'install_not_verified': 'verify',
  };

  ErrorEvent? _nextFlashError() {
    if (flashSpaceFailures > 0) {
      flashSpaceFailures--;
      return const ErrorEvent(
        code: 'not_enough_space',
        message:
            'Not enough free space to prepare the partitions: needs '
            '7.7 GB, 2.0 GB available.',
        hint: 'Free up space on the workspace drive.',
      );
    }
    return flashErrors.isEmpty ? null : flashErrors.removeAt(0);
  }

  /// The device of a job folder (`<device>-<profile>`).
  String _deviceFromJob(String job) {
    final name = _jobName(job);
    for (final d in (_catalogJson['devices'] as List)) {
      final id = (d as Map)['id'] as String;
      if (name.startsWith('$id-')) return id;
    }
    throw ArgumentError.value(job, 'job', 'not one of the fake devices');
  }

  @override
  EngineRun unlock({required String device}) {
    calls.add('unlock $device');
    return _script(
      () => [
        const StageEvent('unlock', 'Unlocking'),
        const PromptEvent(
          id: 'confirm_unlock',
          title: 'Press Volume Up on the handheld',
          body: 'This confirms the unlock on the device.',
        ),
        ResultEvent(true, {'type': 'result', 'ok': true}),
      ],
      log: _logPath('unlock', device),
    );
  }

  @override
  Future<ResultEvent> drivers({
    required String device,
    bool install = false,
  }) async {
    calls.add('drivers $device${install ? ' install' : ''}');
    await _tick();
    if (install && host != 'macos') {
      final failure = driversFailure;
      // What ProcessEngine does with an error and `ok: false`.
      if (failure != null) {
        throw EngineException(failure, logPath: _logPath('drivers', device));
      }
      if (host == 'windows') _driverInstalled = true;
      if (host == 'linux') linuxRuleMissing = false;
    }
    final status = switch (host) {
      'windows' => _driverInstalled ? 'ok' : 'missing',
      'linux' => linuxRuleMissing ? 'missing' : 'ok',
      _ => 'not_required',
    };
    return ResultEvent(true, {
      'type': 'result',
      'ok': true,
      'status': status,
      'detail': status != 'missing'
          ? ''
          : host == 'windows'
          ? "Unisoc's USB driver will be installed for 1782:4d00 the first time you flash"
          : 'No udev rule gives access to 1782:4d00',
    });
  }

  @override
  EngineRun replaceDriver({required String device}) {
    calls.add('drivers $device replace');
    final failure = driversFailure;
    return _script(
      () => [
        const StageEvent('driver', 'Replacing the USB driver'),
        if (failure == null)
          const PromptEvent(
            id: 'enter_download_mode',
            title: 'Hold Back and plug in the cable',
            body: 'Keep holding until installation starts.',
          ),
        ?failure,
        ResultEvent(failure == null, {
          'type': 'result',
          'ok': failure == null,
          'status': failure == null ? 'ok' : 'missing',
          'detail': '',
        }),
      ],
      log: _logPath('drivers', device),
    );
  }

  @override
  EngineRun sdcardWrite({
    required String device,
    required String image,
    required String drive,
    required int confirmSize,
    bool dryRun = false,
    String? confirmSerial,
    String? confirmSeq,
    String? expectSha256,
  }) {
    calls.add(
      'sdcard-write $device $image $drive $confirmSize'
      '${confirmSerial == null ? '' : ' confirm-serial=$confirmSerial'}'
      '${confirmSeq == null ? '' : ' confirm-seq=$confirmSeq'}'
      '${expectSha256 == null ? '' : ' expect-sha256=$expectSha256'}'
      '${dryRun ? ' dry-run' : ''}',
    );
    final failure = cardFailure;
    cardFailure = null;
    // The identity binding, as the real engine: the write repeats the
    // check's serial and sequence number (empty for none), and a
    // different drive at the same path is refused before anything is
    // erased.
    final swapped =
        (confirmSerial != null && confirmSerial != (cardSerial ?? '')) ||
        (confirmSeq != null && confirmSeq != (cardSeq ?? ''));
    final imageSwapped = expectSha256 != null && expectSha256 != cardImageSha;
    // Real-card writing is a Linux-host job for now.
    final error =
        failure ??
        (imageSwapped
            ? const ErrorEvent(
                code: 'hash_mismatch',
                message: 'the Linux image has a different sha256',
              )
            : swapped
            ? const ErrorEvent(
                code: 'drive_changed',
                message: 'that is not the drive that was checked',
              )
            : host != 'linux'
            ? const ErrorEvent(
                code: 'unsupported_host',
                message: 'Writing a boot card needs a Linux computer for now.',
              )
            : null);
    return _script(
      () => [
        if (error != null) ...[
          error,
          ResultEvent(false, {'type': 'result', 'ok': false}),
        ] else if (dryRun)
          ResultEvent(true, {
            'type': 'result',
            'ok': true,
            'dry_run': true,
            'drive_serial': cardSerial,
            'drive_seq': cardSeq,
            'image_sha256': cardImageSha,
            'games_bytes': confirmSize ~/ 2,
            'games_adopted': false,
            'bl31_swap_required': true,
            ...cardResult,
          })
        else ...[
          const StageEvent('write_card', 'Writing the boot card'),
          const ProgressEvent(
            stage: 'write_card',
            label: 'Writing',
            done: 1,
            total: 2,
          ),
          const StageEvent('verify_card', 'Checking the card'),
          ResultEvent(true, {
            'type': 'result',
            'ok': true,
            'image_bytes': 2147483648,
            'image_sha256': cardImageSha ?? 'fake',
            'drive_serial': cardSerial,
            'games_bytes': confirmSize ~/ 2,
            'games_adopted': false,
            'bl31_swap_required': true,
            ...cardResult,
          }),
        ],
      ],
      // A dry run writes no log file, like the real engine.
      log: dryRun ? null : _logPath('sdcard-write', device),
    );
  }

  @override
  EngineRun storage({
    required String root,
    String? packins,
    String? roms,
    String? bios,
    bool dryRun = false,
    String? confirmRootId,
  }) {
    calls.add(
      'storage $root'
      '${packins == null ? '' : ' packins=$packins'}'
      '${roms == null ? '' : ' roms=$roms'}'
      '${bios == null ? '' : ' bios=$bios'}'
      '${confirmRootId == null ? '' : ' confirm-root-id=$confirmRootId'}'
      '${dryRun ? ' dry-run' : ''}',
    );
    // The preview binding, as the real engine.
    final swapped =
        confirmRootId != null && confirmRootId != (storageRootId ?? '');
    final failure =
        storageFailure ??
        (swapped
            ? const ErrorEvent(
                code: 'drive_changed',
                message: 'that is not the card that was previewed',
              )
            : null);
    storageFailure = null;
    return _script(
      () => [
        // Refused before anything on the card changes.
        if (failure != null) ...[
          failure,
          ResultEvent(false, {'type': 'result', 'ok': false}),
        ] else ...[
          const StageEvent('storage_layout', 'Preparing storage'),
          const StageEvent('storage_copy', 'Preparing storage'),
          ResultEvent(true, {
            'type': 'result',
            'ok': true,
            'dry_run': dryRun,
            'root_id': storageRootId,
            'folders_made': ['ES-DE', 'ROMs/gb', 'bios'],
            'copied': ['ROMs/gb/game.gb', 'bios/scph1001.bin'],
            'kept_identical': ['ES-DE/gamelists/gb/gamelist.xml'],
            'kept_changed': ['ROMs/gb/notes.txt'],
            'failed': storageFailed,
            'unplaced': ['mystery.zip'],
          }),
        ],
      ],
      log: dryRun ? null : _logPath('storage', ''),
    );
  }

  @override
  Future<ResultEvent> preseed({
    required String device,
    required String profile,
    required String root,
    bool force = false,
  }) async {
    calls.add('preseed $device $profile $root${force ? ' force' : ''}');
    await _tick();
    final failure = preseedFailure;
    preseedFailure = null;
    if (failure != null) {
      throw EngineException(failure, logPath: _logPath('preseed', device));
    }
    final profiles = DeviceInfo.fromJson(_device(device)).linuxProfiles;
    if (!profiles.contains(profile)) {
      throw EngineException(
        ErrorEvent(
          code: 'profile_unavailable',
          message: '$profile is not offered for $device',
        ),
        logPath: _logPath('preseed', device),
      );
    }
    return ResultEvent(true, {
      'type': 'result',
      'ok': true,
      'path': '$root/thimsy/install.json',
      'profile': profile,
    });
  }
}

/// Ends like a real run: one that is cancelled before its result says so
/// and fails.
class _FakeRun implements EngineRun {
  final StreamController<EngineEvent> _out = StreamController();
  late final StreamSubscription<EngineEvent> _sub;
  bool _sawResult = false;

  _FakeRun(Stream<EngineEvent> Function() source, {bool keepOpen = false}) {
    _sub = source().listen(
      (e) {
        if (e is ResultEvent) _sawResult = true;
        _out.add(e);
      },
      onDone: () {
        if (!keepOpen) _close();
      },
    );
  }

  void _close() {
    if (!_out.isClosed) _out.close();
  }

  @override
  Stream<EngineEvent> get events => _out.stream;

  @override
  Future<void> cancel() async {
    await _sub.cancel();
    if (!_sawResult && !_out.isClosed) {
      _out.add(const ErrorEvent(code: 'cancelled', message: '', local: true));
      _out.add(const ResultEvent(false, {'type': 'result', 'ok': false}));
    }
    _close();
  }
}
