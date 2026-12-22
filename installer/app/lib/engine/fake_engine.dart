import 'dart:async';

import 'engine.dart';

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

  /// When set, the next Linux card/storage/preseed call fails with this
  /// error (e.g. `drive_protected`, `drive_changed`); cleared once used.
  ErrorEvent? cardFailure;
  ErrorEvent? storageFailure;
  ErrorEvent? preseedFailure;

  /// The identity the fake drive reports (`drive_serial`); tests
  /// change it between check and write to stand in for a swapped
  /// same-size card. Null: the host reports none.
  String? cardSerial = 'FAKE-CARD-0001';

  /// The image hash the fake check reports (`image_sha256`); tests
  /// change it between check and write for a swapped image file. The
  /// real check always reports the hash of the image it checked.
  String? cardImageSha =
      '0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef';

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
  EngineRun sdcardWrite({
    required String device,
    required String image,
    required String drive,
    required int confirmSize,
    bool dryRun = false,
    String? confirmSerial,
    String? expectSha256,
  }) {
    calls.add(
      'sdcard-write $device $image $drive $confirmSize'
      '${confirmSerial == null ? '' : ' confirm-serial=$confirmSerial'}'
      '${expectSha256 == null ? '' : ' expect-sha256=$expectSha256'}'
      '${dryRun ? ' dry-run' : ''}',
    );
    final failure = cardFailure;
    cardFailure = null;
    // The identity binding, as the real engine: the write repeats the
    // check's serial (empty for none), and a different drive at the
    // same path is refused before anything is erased.
    final swapped = confirmSerial != null && confirmSerial != (cardSerial ?? '');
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
            'image_sha256': cardImageSha,
            'games_bytes': confirmSize ~/ 2,
            'games_adopted': false,
            'bl31_swap_required': true,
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
        const StageEvent('storage_layout', 'Preparing storage'),
        const StageEvent('storage_copy', 'Preparing storage'),
        if (failure != null) ...[
          failure,
          ResultEvent(false, {'type': 'result', 'ok': false}),
        ] else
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
