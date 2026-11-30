import 'dart:async';

import 'engine.dart';

/// An error the next fake `card-write` fails with, right after [after]
/// (a stage id such as `check`, `write` or `verify`). With [driveAfter],
/// the error carries the drive's wiped fingerprint
/// ([FakeEngine.wipedFingerprint]), as the real engine does for errors
/// after it zeroed the old tables.
class FakeCardError {
  final String after;
  final String code;
  final String message;
  final String? hint;
  final bool driveAfter;
  const FakeCardError(
    this.after,
    this.code, {
    this.message = '',
    this.hint,
    this.driveAfter = false,
  });
}

/// Canned engine for widget tests and `--dart-define=FAKE_ENGINE=true`.
/// Answers in the same shapes as the real engine, after [step] per event.
class FakeEngine extends Engine {
  final Duration step;
  final String host;

  /// Device id the fake `detect` reports as plugged in (download mode).
  final String detectDevice;

  /// Calls made, for assertions in tests.
  final List<String> calls = [];

  /// The `--import` paths of the last build.
  List<String> lastImports = const [];

  /// Free bytes the fake `space` reports (tests change it to "free up").
  int freeBytes;

  /// The firmware packs `card-plan` lists, as the engine has them (`id`,
  /// `name`, `summary`, `note`, `default`, `fits`, `bytes`); `on` is added
  /// from `--pack`. None by default.
  List<Map<String, dynamic>> cardPacks = [];

  /// How many times `flash` fails with `not_enough_space` before working.
  int flashSpaceFailures;

  /// Errors the next flashes fail with (after their check stage), in order;
  /// e.g. `full_install_needed` or `device_not_found`.
  final List<ErrorEvent> flashErrors = [];

  /// When set, `space` answers `ok: false` with this `reason` (`fat32`,
  /// `probe_failed`).
  String? spaceReason;

  /// When set, `clean` (not a dry run) fails with this error.
  ErrorEvent? cleanFailure;

  /// When set, `drivers --install` fails with this error.
  ErrorEvent? driversFailure;

  /// Linux: whether the udev rule is missing (`drivers` says `missing`).
  bool linuxRuleMissing;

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

  static const buildNeed = 19000000000;
  static const flashNeed = 7722216910;
  static const downloadsBytes = 2680000000;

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
    'notes': ['Not yet supported.'],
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
    'devices': [_rgCube, _rp4, _rg557, _e6, _rg406h, _rg405m, ..._more],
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
      .firstWhere((d) => d['id'] == id, orElse: () => _rgCube);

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
    final available = profile == 'medium';
    final automatedUnlock = device == 'retroid-pocket-4-pro';
    return Plan.fromJson({
      'type': 'plan',
      'device': device,
      'profile': profile,
      'available': available,
      'unavailable_reason': available ? null : 'Not published yet',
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
      'download_bytes': 4800000000,
      'disk_bytes': 19000000000,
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
    // Picked files aren't downloaded, so they aren't counted.
    final downloads = imports.isEmpty ? downloadsBytes : 0;
    final need = buildNeed - (deleteDownloads ? downloads : 0);
    final reason = spaceReason;
    if (reason != null) {
      return SpaceInfo(need: 0, free: 0, ok: false, reason: reason);
    }
    return SpaceInfo(
      need: need,
      free: freeBytes,
      ok: freeBytes >= need,
      buildNeed: need,
      flashNeed: flashNeed,
      downloads: downloads,
      reason: freeBytes >= need ? null : 'not_enough_space',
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
    if (dryRun) {
      return ResultEvent(true, {
        'type': 'result',
        'ok': true,
        'items': [
          for (final i in cleanable) {...i, 'path': full(i)},
        ],
        'freed': 0,
      });
    }
    final failure = cleanFailure;
    if (failure != null) {
      // What ProcessEngine does with an error and `ok: false`.
      throw EngineException(
        failure,
        logPath: _logPath('clean', '', workspace: workspace),
      );
    }
    var freed = 0;
    cleanable.removeWhere((i) {
      final chosen = paths.isNotEmpty
          ? paths.contains(full(i))
          : kinds.contains(i['kind']);
      if (chosen) freed += i['bytes']! as int;
      return chosen;
    });
    freeBytes += freed;
    return ResultEvent(true, {
      'type': 'result',
      'ok': true,
      'items': const [],
      'freed': freed,
    });
  }

  @override
  EngineRun build({
    required String device,
    required String profile,
    required String workspace,
    List<String> imports = const [],
    bool deleteDownloads = false,
  }) {
    calls.add('build $device $profile${deleteDownloads ? ' delete' : ''}');
    lastImports = imports;
    final job = '$workspace/jobs/$device-$profile';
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
          'bytes': 7722216910,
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
        ResultEvent(true, {'type': 'result', 'ok': true, 'files': 60}),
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
    final device = _deviceFromJob(job);
    final log = _logPath('flash', _jobName(job), job: job);
    if (flashSpaceFailures > 0) {
      flashSpaceFailures--;
      return _script(
        () => [
          const StageEvent('check', 'Checking the image'),
          const ErrorEvent(
            code: 'not_enough_space',
            message:
                'Not enough free space to prepare the partitions: needs '
                '7.7 GB, 2.0 GB available.',
            hint: 'Free up space on the workspace drive.',
          ),
          ResultEvent(false, {'type': 'result', 'ok': false}),
        ],
        log: log,
      );
    }
    if (flashErrors.isNotEmpty) {
      final error = flashErrors.removeAt(0);
      return _script(
        () => [
          const StageEvent('check', 'Checking the image'),
          error,
          ResultEvent(false, {'type': 'result', 'ok': false}),
        ],
        log: log,
      );
    }
    final hostErr = _hostError(device);
    if (hostErr != null) {
      return _script(
        () => [
          hostErr,
          ResultEvent(false, {'type': 'result', 'ok': false}),
        ],
        log: log,
      );
    }
    return _script(
      () => [
        const StageEvent('check', 'Checking the image'),
        const StageEvent('driver', 'Checking the USB driver'),
        if (mode == FlashMode.full)
          const StageEvent('backup', 'Backing up calibration'),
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
        const StageEvent('reboot', 'Restarting'),
        ResultEvent(true, {
          'type': 'result',
          'ok': true,
          'backup': '$job/backup',
        }),
      ],
      log: log,
    );
  }

  String _deviceFromJob(String job) {
    final name = job.split(RegExp(r'[\\/]')).last;
    for (final d in (_catalogJson['devices'] as List)) {
      final id = (d as Map)['id'] as String;
      if (name.startsWith(id)) return id;
    }
    return 'anbernic-rg-cube';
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

  // ------------------------------------------------- Linux microSD cards

  static const linuxRelease = '0.1.0-alpha1';
  static const cardMinBytes = 7000000000;
  static const cardRecommendedBytes = 32000000000;

  static Map<String, dynamic> _linuxDevice(
    String id, {
    String level = 'built',
    bool installable = true,
    String status = 'imported',
    String? reason,
    Map<String, String> answers = const {},
  }) => {
    'id': id,
    'answers': answers,
    'status': status,
    'level': level,
    'installable': installable,
    'reason': reason,
    'min_bytes': cardMinBytes,
    'download_bytes': installable ? 655827200 : 0,
  };

  /// The fake cards file: the ARC-D (untested), the ARC-S (tested, starts
  /// with a key held), a product with memory and screen variants, a
  /// catalogued RG353V and a deferred Retroid Pocket 5.
  static final Map<String, dynamic> linuxCatalogJson = {
    'type': 'linux_catalog',
    'release': linuxRelease,
    'manifest_version': 1,
    'source': 'bundled',
    'products': [
      {
        'id': 'anbernic-rg-arc-d',
        'name': 'Anbernic RG ARC-D',
        'maker': 'Anbernic',
        'family': 'rk3566',
        'soc': 'Rockchip RK3566',
        'questions': <Object>[],
        'devices': [_linuxDevice('anbernic-rg-arc-d')],
      },
      {
        'id': 'anbernic-rg-arc-s',
        'name': 'Anbernic RG ARC-S',
        'maker': 'Anbernic',
        'family': 'rk3566',
        'soc': 'Rockchip RK3566',
        'questions': <Object>[],
        'devices': [_linuxDevice('anbernic-rg-arc-s', level: 'works')],
      },
      {
        'id': 'anbernic-rg35xx-plus',
        'name': 'Anbernic RG35XX Plus',
        'maker': 'Anbernic',
        'family': 'h700',
        'soc': 'Allwinner H700',
        'questions': [
          {
            'id': 'memory',
            'text': 'Which memory does your RG35XX Plus have?',
            'answers': [
              {
                'value': 'ddr4',
                'text': 'DDR4',
                'how_to_tell': 'The label under the battery says DDR4.',
                'picture': {'url': 'https://example.invalid/ddr4.png'},
              },
              {
                'value': 'ddr3',
                'text': 'DDR3',
                'how_to_tell': 'The label under the battery says DDR3.',
                'picture': {'url': 'https://example.invalid/ddr3.png'},
              },
            ],
          },
          {
            'id': 'screen',
            'text': 'Which screen does it have?',
            'answers': [
              {
                'value': 'v1',
                'text': 'First screen',
                'how_to_tell': 'Bought before 2025.',
              },
              {
                'value': 'v2',
                'text': 'Revised screen',
                'how_to_tell': 'Bought in 2025 or later.',
              },
            ],
          },
        ],
        'devices': [
          _linuxDevice(
            'anbernic-rg35xx-plus-ddr4-v1',
            level: 'works',
            answers: const {'memory': 'ddr4', 'screen': 'v1'},
          ),
          _linuxDevice(
            'anbernic-rg35xx-plus-ddr4-v2',
            level: 'works',
            answers: const {'memory': 'ddr4', 'screen': 'v2'},
          ),
          _linuxDevice(
            'anbernic-rg35xx-plus-ddr3-v1',
            answers: const {'memory': 'ddr3', 'screen': 'v1'},
          ),
          _linuxDevice(
            'anbernic-rg35xx-plus-ddr3-v2',
            installable: false,
            status: 'catalogued',
            reason: 'Not ready yet: wave 2',
            answers: const {'memory': 'ddr3', 'screen': 'v2'},
          ),
        ],
      },
      {
        'id': 'anbernic-rg353v',
        'name': 'Anbernic RG353V',
        'maker': 'Anbernic',
        'family': 'rk3566',
        'soc': 'Rockchip RK3566',
        'questions': <Object>[],
        'devices': [
          _linuxDevice(
            'anbernic-rg353v',
            installable: false,
            status: 'catalogued',
            reason: 'Not ready yet: wave 1',
          ),
        ],
      },
      {
        'id': 'retroid-pocket-5',
        'name': 'Retroid Pocket 5',
        'maker': 'Retroid',
        'family': 'sm8250',
        'soc': 'Qualcomm Snapdragon 865',
        'questions': <Object>[],
        'devices': [
          _linuxDevice(
            'retroid-pocket-5',
            installable: false,
            status: 'deferred',
            reason: 'Not offered: needs OpenABL written to internal storage',
          ),
        ],
      },
    ],
  };

  /// The fake drives, by id, as the engine's rules list them (OA-61: SD
  /// cards only): a 32 GB card in a USB reader known by its id, a 32 GB
  /// card in the computer's SD slot with a Thimsy games drive, a 4 GB card
  /// (too small), a write-protected card, a 1 TB card (typed: large), a
  /// 64 GB card in a USB device that can't be told from a flash drive
  /// (typed: unsure), the empty second slot of a multi-slot reader, and a
  /// USB device that doesn't answer. USB flash drives and external disks are
  /// never listed, so there are none.
  static final Map<String, Map<String, dynamic>> fakeDrives = {
    'card-32': {
      'id': 'card-32',
      'path': '/dev/sdb',
      'kind': 'sd',
      'reader': 'usb_id',
      'bus': 'usb',
      'vendor': 'Generic',
      'model': 'STORAGE DEVICE',
      'serial': '000000000001',
      'usb_id': '05e3:0751',
      'media': true,
      'probe': 'ok',
      'bytes': 31914983424,
      'sector_bytes': 512,
      'read_only': false,
      'labels': ['NO NAME'],
      'filesystems': ['fat32'],
      'mounted': ['/media/you/NO NAME'],
      'confirm': 'plain',
      'confirm_reason': null,
      'fingerprint': 'fp-card-32',
    },
    'card-lib': {
      'id': 'card-lib',
      'path': '/dev/mmcblk0',
      'kind': 'sd',
      'reader': 'sd_protocol',
      'bus': 'mmc',
      'vendor': 'SanDisk',
      'model': 'SC32G',
      'serial': '000000000002',
      'media': true,
      'probe': 'ok',
      'bytes': 31914983424,
      'sector_bytes': 512,
      'read_only': false,
      'labels': ['THIMSY-INFO', 'THIMSY'],
      'filesystems': ['fat16', 'exfat'],
      'mounted': ['/media/you/THIMSY'],
      'library': {
        'offset': 2799697920,
        'bytes': 29400000000,
        'label': 'THIMSY',
      },
      'confirm': 'plain',
      'confirm_reason': null,
      'fingerprint': 'fp-card-lib',
    },
    'card-4': {
      'id': 'card-4',
      'path': '/dev/sdc',
      'kind': 'sd',
      'reader': 'name',
      'bus': 'usb',
      'vendor': 'Generic',
      'model': 'microSD Reader',
      'serial': '000000000003',
      'usb_id': '1234:5678',
      'media': true,
      'probe': 'ok',
      'bytes': 3965190144,
      'sector_bytes': 512,
      'read_only': false,
      'labels': ['OLD'],
      'filesystems': ['fat32'],
      'mounted': <String>[],
      'confirm': 'plain',
      'confirm_reason': null,
      'fingerprint': 'fp-card-4',
    },
    'card-ro': {
      'id': 'card-ro',
      'path': '/dev/sdd',
      'kind': 'sd',
      'reader': 'name',
      'bus': 'usb',
      'vendor': 'Generic',
      'model': 'SD/MMC',
      'serial': '000000000004',
      'media': true,
      'probe': 'ok',
      'bytes': 15931539456,
      'sector_bytes': 512,
      'read_only': true,
      'labels': ['CAMERA'],
      'filesystems': ['fat32'],
      'mounted': <String>[],
      'confirm': 'plain',
      'confirm_reason': null,
      'fingerprint': 'fp-card-ro',
    },
    'card-1tb': {
      'id': 'card-1tb',
      'path': '/dev/sde',
      'kind': 'sd',
      'reader': 'usb_id',
      'bus': 'usb',
      'vendor': 'Realtek',
      'model': 'RTS5411 Card Reader',
      'serial': '000000000005',
      'usb_id': '0bda:0316',
      'media': true,
      'probe': 'ok',
      'bytes': 1000204886016,
      'sector_bytes': 512,
      'read_only': false,
      'labels': ['SDXC'],
      'filesystems': ['exfat'],
      'mounted': ['/media/you/SDXC'],
      'confirm': 'typed',
      'confirm_reason': 'large',
      'fingerprint': 'fp-card-1tb',
    },
    'maybe-64': {
      'id': 'maybe-64',
      'path': '/dev/sdf',
      'kind': 'maybe',
      'reader': null,
      'bus': 'usb',
      'vendor': 'Generic',
      'model': 'Mass Storage Device',
      'serial': '000000000006',
      'usb_id': '1234:abcd',
      'media': true,
      'probe': 'ok',
      'bytes': 63864569856,
      'sector_bytes': 512,
      'read_only': false,
      'labels': ['UNTITLED'],
      'filesystems': ['exfat'],
      'mounted': <String>[],
      'confirm': 'typed',
      'confirm_reason': 'unsure',
      'fingerprint': 'fp-maybe-64',
    },
    'slot-empty': {
      'id': 'slot-empty',
      'path': '/dev/sdg',
      'kind': 'sd',
      'reader': 'usb_id',
      'bus': 'usb',
      'vendor': 'Generic',
      'model': 'STORAGE DEVICE',
      'serial': '000000000001',
      'usb_id': '05e3:0751',
      'media': false,
      'probe': 'ok',
      'bytes': 0,
      'sector_bytes': 512,
      'read_only': false,
      'labels': <String>[],
      'filesystems': <String>[],
      'mounted': <String>[],
      'confirm': 'plain',
      'confirm_reason': null,
      'fingerprint': 'fp-slot-empty',
    },
    'stuck': {
      'id': 'stuck',
      'path': '/dev/sdh',
      'kind': 'maybe',
      'reader': null,
      'bus': 'usb',
      'vendor': '',
      'model': '',
      'serial': '',
      'media': true,
      'probe': 'timeout',
      'problem': null,
      'bytes': 0,
      'sector_bytes': 512,
      'read_only': false,
      'labels': <String>[],
      'filesystems': <String>[],
      'mounted': <String>[],
      'confirm': 'typed',
      'confirm_reason': 'unsure',
      'fingerprint': 'fp-stuck',
    },
  };

  /// A copy of [fakeDrives]' [id], to change before [pushDrives].
  static Map<String, dynamic> fakeDrive(String id) =>
      Map<String, dynamic>.of(fakeDrives[id]!);

  /// The fingerprint [FakeCardError.driveAfter] reports for [id]: the one
  /// its drive has once the engine wiped its old partition table.
  static String wipedFingerprint(String id) =>
      '${fakeDrives[id]!['fingerprint']}-wiped';

  /// [raw] as `drives` lists it once the engine zeroed its old partition
  /// tables (step 4 of a write): no volumes and the fingerprint
  /// [wipedFingerprint]. A write that keeps the games drive ([keepLibrary])
  /// writes nothing inside it, so `drives` still finds it by its exFAT;
  /// otherwise it is gone.
  static Map<String, dynamic> wipedDrive(
    Map<String, dynamic> raw, {
    bool keepLibrary = false,
  }) => {
    ...raw,
    'labels': <String>[],
    'filesystems': <String>[],
    'mounted': <String>[],
    'library': keepLibrary ? raw['library'] : null,
    'fingerprint': wipedFingerprint(raw['id'] as String),
  };

  /// What the fake `drives` lists now (before `--device` is applied).
  /// Change it with [pushDrives].
  List<Map<String, dynamic>> driveList = [
    for (final id in const [
      'card-32',
      'card-lib',
      'card-4',
      'card-ro',
      'card-1tb',
      'maybe-64',
      'slot-empty',
      'stuck',
    ])
      fakeDrives[id]!,
  ];
  final List<_FakeWatch> _driveWatches = [];

  /// Replaces the drives and sends the new list to every running watch,
  /// like a card being unplugged, swapped or wiped.
  void pushDrives(List<Map<String, dynamic>> drives) {
    driveList = drives;
    for (final w in _driveWatches.toList()) {
      w.add(_drivesEvent(w.device));
    }
  }

  /// How many `drives --watch` are running now.
  int get driveWatches => _driveWatches.length;

  /// Ends every running watch by itself, like an engine that exited.
  Future<void> endDriveWatches() async {
    for (final w in _driveWatches.toList()) {
      await w.cancel();
    }
  }

  /// The write's wipe, as the running watches see it: the drive at [path]
  /// is listed wiped ([wipedDrive], its games drive still there when
  /// [keepLibrary]). Like `drives --watch`, nothing is sent when the
  /// listing doesn't change.
  void _wipe(String path, {required bool keepLibrary}) {
    final i = driveList.indexWhere((d) => d['path'] == path);
    if (i < 0) return;
    final raw = driveList[i];
    final wiped = wipedDrive(raw, keepLibrary: keepLibrary);
    if (raw['fingerprint'] == wiped['fingerprint']) return;
    pushDrives([
      for (final (j, d) in driveList.indexed) j == i ? wiped : d,
    ]);
  }

  /// What the engine's `check` stage refuses (`confirmed_drive` in
  /// cardwrite.rs), from the drive as listed now: one that isn't the
  /// chosen card any more, an empty slot or a device that doesn't answer,
  /// a `typed` drive written without its size typed ([confirmSize], in
  /// whole GB as `whole_gb` rounds; a dry run needs none), and a games
  /// drive flag that doesn't fit it.
  ErrorEvent? _refusal(
    String path,
    String fingerprint,
    bool? keepLibrary, {
    int? confirmSize,
    bool dryRun = false,
  }) {
    final now = driveList.where((d) => d['path'] == path).firstOrNull;
    if (now == null || now['fingerprint'] != fingerprint) {
      return ErrorEvent(
        code: 'drive_changed',
        message: "$path isn't the card that was chosen",
        hint: 'The card was removed or changed. Choose it again.',
      );
    }
    if (now['media'] == false || (now['probe'] ?? 'ok') != 'ok') {
      return ErrorEvent(
        code: 'drive_changed',
        message: now['media'] == false
            ? '$path has no card in it'
            : "$path isn't answering",
        hint: 'The card was removed or changed. Choose it again.',
      );
    }
    if (now['confirm'] == 'typed' && !dryRun) {
      final gb = ((now['bytes'] as int) + 500000000) ~/ 1000000000;
      if (confirmSize != gb) {
        return ErrorEvent(
          code: 'bad_input',
          message:
              '$path needs its size typed to confirm: pass --confirm-size $gb',
        );
      }
    }
    final hasLibrary = now['library'] != null;
    if (hasLibrary && keepLibrary == null) {
      return const ErrorEvent(
        code: 'bad_input',
        message:
            'the card has a games drive: choose --keep-library or '
            '--erase-library',
      );
    }
    if (!hasLibrary && keepLibrary == true) {
      return const ErrorEvent(
        code: 'bad_input',
        message: 'the card has no games drive to keep (--keep-library)',
      );
    }
    return null;
  }

  /// Errors the next card writes fail with, in order.
  final List<FakeCardError> cardErrors = [];

  /// When set, a card write waits at the start of its `write` stage until
  /// it completes (or the run is stopped).
  Completer<void>? cardWriteGate;

  /// When true, the eject at the end of a card write fails
  /// (`ejected: false`).
  bool notEjected = false;

  /// When false, a card write's result has no `guides`, like an engine
  /// that doesn't send them: Done falls back to the plan's.
  bool resultGuides = true;

  /// The listing as the engine refuses its drives: the computer's running
  /// system (a fake drive says so with `'refused': 'system'`), not
  /// answering, no card, write-protected, then (with a device) too small.
  DrivesEvent _drivesEvent(String? device) => DrivesEvent([
    for (final raw in driveList)
      DriveInfo.fromJson({
        ...raw,
        'library': device == null ? null : raw['library'],
        'refused': raw['refused'] == 'system'
            ? 'system'
            : (raw['probe'] ?? 'ok') != 'ok'
            ? 'not_responding'
            : raw['media'] == false
            ? 'no_card'
            : raw['read_only'] == true
            ? 'read_only'
            : device != null && (raw['bytes'] as int) < cardMinBytes
            ? 'too_small'
            : null,
      }),
  ]);

  @override
  Future<LinuxCatalog> linuxCatalog() async {
    calls.add('linux-catalog');
    await _tick();
    return LinuxCatalog.fromJson(linuxCatalogJson);
  }

  @override
  EngineRun drives({String? device}) {
    calls.add('drives${device == null ? '' : ' $device'}');
    final watch = _FakeWatch(device, _driveWatches.remove);
    _driveWatches.add(watch);
    _tick().then((_) => watch.add(_drivesEvent(device)));
    return watch;
  }

  /// The product and name of the exact Linux device [id].
  (Map<String, dynamic>, String) _linuxProductOf(String id) {
    for (final raw in linuxCatalogJson['products'] as List) {
      final p = raw as Map<String, dynamic>;
      for (final d in p['devices'] as List) {
        final dev = d as Map<String, dynamic>;
        if (dev['id'] != id) continue;
        final answers = (dev['answers'] as Map).values.join(', ');
        final name = p['name'] as String;
        return (p, answers.isEmpty ? name : '$name ($answers)');
      }
    }
    return (
      (linuxCatalogJson['products'] as List).first as Map<String, dynamic>,
      'Anbernic RG ARC-D',
    );
  }

  static const _cardParts = [
    ('idbloader', 'Boot loader', 1048576, 180224),
    ('uboot', 'Boot loader (second stage)', 4194304, 1048576),
    ('boot', 'Linux kernel and device tree', 67108864, 29360128),
    ('root', 'System', 812646400, 581009920),
    ('data', 'Settings partition', 16777216, 401152),
  ];
  static const _firmwareBytes = 43827200;

  /// The Done step's guides, as the engine builds them from the boot facts
  /// (the ARC-S starts with Vol- held) and the write's result.
  Map<String, dynamic> _cardGuides(
    String device,
    String name, {
    bool ejected = true,
    bool keep = false,
  }) {
    Map<String, dynamic> step(String text) => {
      'title': text,
      'body': '',
      'link': null,
    };
    return {
      'insert': [
        step(
          ejected
              ? 'Take the card out of this computer.'
              : "Eject the card in your computer's file manager, then take "
                    'it out.',
        ),
        step('Put it in slot 1 (TF1) of your $name.'),
      ],
      'boot': [
        step(
          device == 'anbernic-rg-arc-s'
              ? 'Hold Vol- and turn the $name on. Let go when the screen '
                    'lights up.'
              : 'Turn the $name on. It starts Thimsy from the card.',
        ),
      ],
      'first_boot': [
        step(
          keep
              ? 'The first start finds your games drive and keeps it.'
              : 'The first start takes longer, up to 3 minutes, while Thimsy '
                    "sets up the games drive on the card. Don't turn it off.",
        ),
      ],
      'notes': [
        step(
          'To start Android again, turn the device off and take the card '
          'out. Android and the internal storage are not changed.',
        ),
        step('This card only starts on this model: $name.'),
        step(
          'If Android or a computer offers to format or set up the card, '
          'choose No or Cancel.',
        ),
        step(
          'After the first start the card shows one drive, THIMSY, for your '
          'games.',
        ),
      ],
    };
  }

  @override
  Future<CardPlan> cardPlan({
    required String device,
    List<String> packs = const [],
    String? keepIn,
  }) async {
    calls.add(
      'card-plan $device'
      '${packs.isEmpty ? '' : ' packs ${packs.join(',')}'}'
      '${keepIn == null ? '' : ' keep-in'}',
    );
    await _tick();
    final (product, name) = _linuxProductOf(device);
    final dev = (product['devices'] as List)
        .cast<Map<String, dynamic>>()
        .firstWhere((d) => d['id'] == device);
    bool isOn(Map<String, dynamic> p) =>
        p['default'] == true || packs.contains(p['id']);
    final packBytes = cardPacks
        .where(isOn)
        .fold<int>(0, (n, p) => n + ((p['bytes'] as int?) ?? 0));
    final download =
        _cardParts.fold<int>(0, (n, p) => n + p.$4) +
        _firmwareBytes +
        packBytes;
    return CardPlan.fromJson({
      'type': 'card_plan',
      'device': device,
      'device_name': name,
      'release': linuxRelease,
      'installable': dev['installable'],
      'reason': dev['reason'],
      'level': dev['level'],
      'parts': [
        for (final (n, title, bytes, dl) in _cardParts)
          {'name': n, 'title': title, 'bytes': bytes, 'download_bytes': dl},
      ],
      'image_bytes': 2660237312,
      'firmware': {
        'files': 3,
        'bytes': _firmwareBytes,
        'sources': ['linux-firmware 20260309', 'ROCKNIX 20261101'],
        'list': [
          {
            'path': 'rtw88/rtw8821c_fw.bin',
            'purpose': 'wifi',
            'source': 'linux-firmware 20260309',
            'licence': 'Redistributable, Realtek',
            'bytes': 139472,
          },
          {
            'path': 'rtl_bt/rtl8821c_fw.bin',
            'purpose': 'bluetooth',
            'source': 'linux-firmware 20260309',
            'licence': 'Redistributable, Realtek',
            'bytes': 37216,
          },
          {
            'path': 'regulatory.db',
            'purpose': 'wifi',
            'source': 'ROCKNIX 20261101',
            'licence': 'ISC',
            'bytes': 4896,
          },
        ],
      },
      'packs': [
        for (final p in cardPacks) {...p, 'on': isOn(p)},
      ],
      'download_bytes': download,
      'min_bytes': cardMinBytes,
      'recommended_bytes': cardRecommendedBytes,
      'space': keepIn == null
          ? null
          : {
              'need': download,
              'free': freeBytes,
              'ok': freeBytes >= download,
              'reason': freeBytes >= download ? null : 'not_enough_space',
            },
      'guides': _cardGuides(device, name),
    });
  }

  /// The size typed for the last card write (`--confirm-size`), or null.
  int? lastConfirmSize;

  @override
  EngineRun cardWrite({
    required String device,
    required String drive,
    required String fingerprint,
    required bool? keepLibrary,
    int? confirmSize,
    List<String> packs = const [],
    String? keepIn,
    bool verify = true,
    bool dryRun = false,
  }) {
    lastConfirmSize = confirmSize;
    final mode = switch (keepLibrary) {
      true => 'keep',
      false => 'erase',
      null => 'none',
    };
    calls.add(
      'card-write $device $drive $mode'
      '${dryRun ? ' dry' : ''}${verify ? '' : ' no-verify'}'
      '${keepIn == null ? '' : ' keep-in'}'
      '${packs.isEmpty ? '' : ' packs ${packs.join(',')}'}',
    );
    final failure = cardErrors.isEmpty ? null : cardErrors.removeAt(0);
    final raw = driveList.where((d) => d['path'] == drive).firstOrNull;
    final (_, name) = _linuxProductOf(device);
    Map<String, dynamic> driveAfter() => {
      'path': drive,
      'serial': raw?['serial'] ?? '',
      'bytes': raw?['bytes'] ?? 0,
      'fingerprint': raw == null
          ? '$fingerprint-wiped'
          : wipedFingerprint(raw['id'] as String),
    };
    final planLines = [
      for (final (n, title, bytes, _) in _cardParts)
        '$n: $title, $bytes bytes',
      'info: firmware, $_firmwareBytes bytes',
      keepLibrary == true
          ? 'games drive: kept'
          : 'games drive: made on first start',
    ];
    final library = switch (keepLibrary) {
      true => 'kept',
      false => 'erased',
      null => 'none',
    };
    final log = _logPath('card-write', device, workspace: keepIn);
    final gate = cardWriteGate;
    final ejected = !notEjected;
    final withGuides = resultGuides;
    return _ScriptRun((run) async {
      run.add(LogFileEvent(log));
      const stages = [
        ('check', 'Checking'),
        ('fetch_firmware', 'Downloading the firmware'),
        ('unmount', 'Getting the card ready'),
        ('elevate', 'Asking for permission'),
        ('probe', "Checking the card's real size"),
        ('write', 'Downloading and writing'),
        ('verify', 'Checking the card'),
        ('firmware', 'Adding the firmware'),
        ('finish', 'Finishing the card'),
        ('eject', 'Ejecting the card'),
      ];
      for (final (stage, title) in stages) {
        if (dryRun && stage != 'check' && stage != 'fetch_firmware') continue;
        if (!verify && stage == 'verify') continue;
        if (!await run.tick(_tick())) return;
        if (stage == 'write') {
          if (gate != null && !await run.tick(gate.future)) return;
          for (final (_, partTitle, _, dl) in _cardParts) {
            run.add(StageEvent('write', '$title: $partTitle'));
            if (!await run.tick(_tick())) return;
            run.add(
              ProgressEvent(
                stage: 'write',
                label: partTitle,
                done: dl,
                total: dl,
              ),
            );
          }
        } else {
          run.add(StageEvent(stage, title));
        }
        if (stage == 'check') {
          final refused = _refusal(
            drive,
            fingerprint,
            keepLibrary,
            confirmSize: confirmSize,
            dryRun: dryRun,
          );
          if (refused != null) {
            if (!await run.tick(_tick())) return;
            run.add(refused);
            run.add(ResultEvent(false, {'type': 'result', 'ok': false}));
            return;
          }
        }
        // The old tables are zeroed here; the watches see the wiped card
        // while the write goes on.
        if (stage == 'probe') _wipe(drive, keepLibrary: keepLibrary == true);
        if (stage == 'elevate') {
          run.add(
            const PromptEvent(
              id: 'allow_disk_access',
              title:
                  'Enter your password to let Thimsy Installer write the '
                  'card.',
              body: '',
            ),
          );
        }
        if (stage == 'eject' && !ejected) {
          run.add(const LogEvent('warn', 'eject failed: device busy'));
        }
        if (failure != null && failure.after == stage) {
          if (!await run.tick(_tick())) return;
          run.add(
            ErrorEvent(
              code: failure.code,
              message: failure.message,
              hint: failure.hint,
              driveAfter: failure.driveAfter
                  ? DriveAfter.tryParse(driveAfter())
                  : null,
            ),
          );
          run.add(ResultEvent(false, {'type': 'result', 'ok': false}));
          return;
        }
      }
      if (!await run.tick(_tick())) return;
      run.add(
        ResultEvent(true, {
          'type': 'result',
          'ok': true,
          'device': device,
          'drive': drive,
          'release': linuxRelease,
          'parts': _cardParts.length,
          'firmware_files': 3,
          'firmware_bytes': _firmwareBytes,
          'disk_guid': dryRun ? null : '6f1c0b5e-2d1a-4c5b-9e7f-0a1b2c3d4e5f',
          'library': dryRun ? null : library,
          'verified': !dryRun && verify,
          'ejected': !dryRun && ejected,
          'drive_after': dryRun ? null : driveAfter(),
          'kept': keepIn == null ? null : '$keepIn/cache/linux',
          'plan': planLines,
          if (!dryRun && withGuides)
            'guides': _cardGuides(
              device,
              name,
              ejected: ejected,
              keep: keepLibrary == true,
            ),
        }),
      );
    });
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
}

/// A `--watch` run the fake pushes listings to until it's cancelled.
class _FakeWatch implements EngineRun {
  final String? device;
  final bool Function(_FakeWatch) _onCancel;
  final StreamController<EngineEvent> _out = StreamController();

  _FakeWatch(this.device, this._onCancel);

  void add(EngineEvent e) {
    if (!_out.isClosed) _out.add(e);
  }

  @override
  Stream<EngineEvent> get events => _out.stream;

  @override
  Future<void> cancel() async {
    _onCancel(this);
    if (!_out.isClosed) await _out.close();
  }
}

/// A scripted run that can be stopped while it waits (on [tick]): like
/// the real engine being killed, it then ends with a local `cancelled`
/// error and a failed result.
class _ScriptRun implements EngineRun {
  final StreamController<EngineEvent> _out = StreamController();
  final Completer<void> _cancel = Completer<void>();
  final Completer<void> _ended = Completer<void>();

  _ScriptRun(Future<void> Function(_ScriptRun run) body) {
    _run(body);
  }

  Future<void> _run(Future<void> Function(_ScriptRun run) body) async {
    try {
      await body(this);
      if (_cancel.isCompleted) {
        add(const ErrorEvent(code: 'cancelled', message: '', local: true));
        add(ResultEvent(false, {'type': 'result', 'ok': false}));
      }
    } finally {
      await _out.close();
      _ended.complete();
    }
  }

  void add(EngineEvent e) {
    if (!_out.isClosed) _out.add(e);
  }

  /// Waits for [f]; false when the run was stopped meanwhile (or before).
  Future<bool> tick(Future<void> f) async {
    if (_cancel.isCompleted) return false;
    await Future.any([f, _cancel.future]);
    return !_cancel.isCompleted;
  }

  @override
  Stream<EngineEvent> get events => _out.stream;

  @override
  Future<void> cancel() async {
    if (!_cancel.isCompleted) _cancel.complete();
    await _ended.future;
  }
}

class _FakeRun implements EngineRun {
  final StreamController<EngineEvent> _out = StreamController();
  StreamSubscription<EngineEvent>? _sub;
  bool _closed = false;

  _FakeRun(Stream<EngineEvent> Function() source, {bool keepOpen = false}) {
    _sub = source().listen(
      _out.add,
      onDone: () {
        if (!keepOpen) _close();
      },
    );
  }

  void _close() {
    if (_closed) return;
    _closed = true;
    _out.close();
  }

  @override
  Stream<EngineEvent> get events => _out.stream;

  @override
  Future<void> cancel() async {
    await _sub?.cancel();
    _close();
  }
}
