import 'dart:async';
import 'dart:convert';

/// Typed view of the JSON Lines the engine prints (see
/// installer/docs/engine-protocol.md).
sealed class EngineEvent {
  const EngineEvent();

  /// Turns one decoded JSON object into an event. Unknown `type`s become a
  /// [LogEvent] so a newer engine never breaks an older app.
  static EngineEvent fromJson(Map<String, dynamic> j) {
    switch (j['type']) {
      case 'stage':
        return StageEvent(_s(j['stage']), _s(j['title'], _s(j['stage'])));
      case 'progress':
        return ProgressEvent(
          stage: _s(j['stage']),
          label: _s(j['label']),
          done: _i(j['done']),
          total: _i(j['total']),
        );
      case 'log':
        return LogEvent(_s(j['level'], 'info'), _s(j['message']));
      case 'prompt':
        return PromptEvent(
          id: _s(j['id']),
          title: _s(j['title']),
          body: _s(j['body']),
          image: j['image'] as String?,
        );
      case 'error':
        return ErrorEvent(
          code: _s(j['code'], 'internal'),
          message: _s(j['message']),
          hint: j['hint'] as String?,
          driveAfter: DriveAfter.tryParse(j['drive_after']),
        );
      case 'result':
        return ResultEvent(j['ok'] == true, j);
      case 'catalog':
        return CatalogEvent(Catalog.fromJson(j));
      case 'plan':
        return PlanEvent(Plan.fromJson(j));
      case 'space':
        return SpaceEvent(SpaceInfo.fromJson(j));
      case 'log_file':
        return LogFileEvent(_s(j['path']));
      case 'devices':
        return DevicesEvent([
          for (final d in _l(j['devices'])) DetectedDevice.fromJson(_m(d)),
        ]);
      case 'linux_catalog':
        return LinuxCatalogEvent(LinuxCatalog.fromJson(j));
      case 'drives':
        return DrivesEvent([
          for (final d in _l(j['drives'])) DriveInfo.fromJson(_m(d)),
        ]);
      case 'card_plan':
        return CardPlanEvent(CardPlan.fromJson(j));
      default:
        return LogEvent('debug', 'unknown engine event: ${jsonEncode(j)}');
    }
  }
}

class StageEvent extends EngineEvent {
  final String stage;
  final String title;
  const StageEvent(this.stage, this.title);
}

class ProgressEvent extends EngineEvent {
  final String stage;
  final String label;
  final int done;
  final int total;
  const ProgressEvent({
    required this.stage,
    required this.label,
    required this.done,
    required this.total,
  });

  /// 0..1, or null when the total is unknown.
  double? get fraction =>
      total > 0 ? (done / total).clamp(0.0, 1.0).toDouble() : null;
}

class LogEvent extends EngineEvent {
  final String level;
  final String message;
  const LogEvent(this.level, this.message);
}

/// Where the engine writes this run's log (the first event of a build,
/// clean, prepare, flash, unlock or driver install).
class LogFileEvent extends EngineEvent {
  final String path;
  const LogFileEvent(this.path);
}

class PromptEvent extends EngineEvent {
  final String id;
  final String title;
  final String body;
  final String? image;
  const PromptEvent({
    required this.id,
    required this.title,
    required this.body,
    this.image,
  });
}

class ErrorEvent extends EngineEvent {
  final String code;
  final String message;
  final String? hint;

  /// True for errors the app itself raises about the engine process
  /// (`engine_crashed`, `engine_missing`, `no_answer`, `cancelled`,
  /// `detect_stopped`); the UI shows its own translation for those, using
  /// [args].
  final bool local;
  final Map<String, String> args;

  /// `card-write` errors after the card's old partition table was wiped:
  /// the drive as the engine sees it now, so the app can keep the pick
  /// (see [DriveAfter]).
  final DriveAfter? driveAfter;
  const ErrorEvent({
    required this.code,
    required this.message,
    this.hint,
    this.local = false,
    this.args = const {},
    this.driveAfter,
  });
}

class ResultEvent extends EngineEvent {
  final bool ok;
  final Map<String, dynamic> data;
  const ResultEvent(this.ok, this.data);
  String? str(String key) => data[key] as String?;

  /// `card-write`: the drive after the engine's own wipe, when it sent it.
  DriveAfter? get driveAfter => DriveAfter.tryParse(data['drive_after']);
}

class CatalogEvent extends EngineEvent {
  final Catalog catalog;
  const CatalogEvent(this.catalog);
}

class PlanEvent extends EngineEvent {
  final Plan plan;
  const PlanEvent(this.plan);
}

class SpaceEvent extends EngineEvent {
  final SpaceInfo space;
  const SpaceEvent(this.space);
}

class DevicesEvent extends EngineEvent {
  final List<DetectedDevice> devices;
  const DevicesEvent(this.devices);
}

/// `linux-catalog`: the devices Thimsy Linux cards are made for.
class LinuxCatalogEvent extends EngineEvent {
  final LinuxCatalog catalog;
  const LinuxCatalogEvent(this.catalog);
}

/// `drives`: the SD card slots and card readers this computer has now,
/// empty ones too (again on every change with `--watch`).
class DrivesEvent extends EngineEvent {
  final List<DriveInfo> drives;
  const DrivesEvent(this.drives);
}

/// `card-plan`: what a card for one device needs and downloads.
class CardPlanEvent extends EngineEvent {
  final CardPlan plan;
  const CardPlanEvent(this.plan);
}

// ---------------------------------------------------------------- models

class Catalog {
  final String version;
  final String host;
  final List<DeviceInfo> devices;
  final List<ProfileInfo> profiles;
  const Catalog({
    required this.version,
    required this.host,
    required this.devices,
    required this.profiles,
  });

  factory Catalog.fromJson(Map<String, dynamic> j) => Catalog(
    version: _s(j['version']),
    host: _s(j['host'], 'linux'),
    devices: [for (final d in _l(j['devices'])) DeviceInfo.fromJson(_m(d))],
    profiles: [for (final p in _l(j['profiles'])) ProfileInfo.fromJson(_m(p))],
  );
}

class DeviceInfo {
  final String id;
  final String name;
  final String maker;
  final String soc;
  final String display;
  final String status;
  final String build;
  final String boot;
  final Map<String, String> install;
  final List<String> notes;
  final List<String> blocks;
  final String? hostMessage;
  const DeviceInfo({
    required this.id,
    required this.name,
    required this.maker,
    required this.soc,
    required this.display,
    required this.status,
    required this.build,
    required this.boot,
    required this.install,
    this.notes = const [],
    this.blocks = const [],
    this.hostMessage,
  });

  static const defaultHostMessage =
      'This device can only be installed from a Windows PC. '
      'Run Thimsy Installer on Windows to continue.';

  /// What to tell the user when this computer can't install the device.
  String get needsWindowsMessage => hostMessage ?? defaultHostMessage;

  factory DeviceInfo.fromJson(Map<String, dynamic> j) {
    final support = _m(j['support']);
    return DeviceInfo(
      id: _s(j['id']),
      name: _s(j['name']),
      maker: _s(j['maker']),
      soc: _s(j['soc']),
      display: _s(j['display']),
      status: _s(j['status']),
      build: _s(support['build'], 'none'),
      boot: _s(support['boot'], 'none'),
      install: {
        for (final e in _m(support['install']).entries)
          e.key: e.value?.toString() ?? 'none',
      },
      notes: [for (final n in _l(j['notes'])) n.toString()],
      blocks: [for (final b in _l(j['blocks'])) b.toString()],
      hostMessage: j['host_message'] as String?,
    );
  }

  /// `automated`, `guided`, `untested` or `none` for [host].
  String installOn(String host) => install[host] ?? 'none';

  /// False only when the catalog says this computer can't install the
  /// device at all (`none`); `untested` still lets the user try.
  bool installableOn(String host) => installOn(host) != 'none';

  /// True when this computer is a tested route to a flash.
  bool worksOn(String host) {
    final s = installOn(host);
    return s == 'automated' || s == 'guided';
  }

  bool get buildVerified => build == 'verified';
}

class ProfileInfo {
  final String id;
  final String name;
  final String summary;
  final bool available;
  const ProfileInfo({
    required this.id,
    required this.name,
    required this.summary,
    required this.available,
  });
  factory ProfileInfo.fromJson(Map<String, dynamic> j) => ProfileInfo(
    id: _s(j['id']),
    name: _s(j['name']),
    summary: _s(j['summary']),
    available: j['available'] == true,
  );
}

class PlanItem {
  final String id;
  final String name;
  final String? detail;
  final bool included;
  final String? reason;
  const PlanItem({
    required this.id,
    required this.name,
    this.detail,
    this.included = true,
    this.reason,
  });
  factory PlanItem.fromJson(Map<String, dynamic> j) => PlanItem(
    id: _s(j['id']),
    name: _s(j['name'], _s(j['id'])),
    detail: (j['systems'] ?? j['system']) as String?,
    included: j['included'] != false,
    reason: j['reason'] as String?,
  );
}

class Setting {
  final String key;
  final String value;
  final String source;
  final String? reason;
  const Setting(this.key, this.value, this.source, this.reason);
  factory Setting.fromJson(Map<String, dynamic> j) => Setting(
    _s(j['key']),
    j['value']?.toString() ?? '',
    _s(j['source']),
    j['reason'] as String?,
  );
}

class GuideStep {
  final String title;
  final String body;
  final String? link;
  const GuideStep(this.title, this.body, [this.link]);
  factory GuideStep.fromJson(Map<String, dynamic> j) =>
      GuideStep(_s(j['title']), _s(j['body']), j['link'] as String?);
}

class Guides {
  final List<GuideStep> backup;
  final String unlockRoute;
  final List<GuideStep> unlock;
  final List<GuideStep> downloadMode;
  final List<GuideStep> firstBoot;
  const Guides({
    this.backup = const [],
    this.unlockRoute = 'none',
    this.unlock = const [],
    this.downloadMode = const [],
    this.firstBoot = const [],
  });

  static List<GuideStep> _steps(Object? v) => [
    for (final s in _l(v)) GuideStep.fromJson(_m(s)),
  ];

  factory Guides.fromJson(Map<String, dynamic> j) {
    final unlock = _m(j['unlock']);
    return Guides(
      backup: _steps(j['backup']),
      unlockRoute: _s(unlock['route'], 'none'),
      unlock: _steps(unlock['steps']),
      downloadMode: _steps(j['download_mode']),
      firstBoot: _steps(j['first_boot']),
    );
  }
}

/// One of the two ways into the installer: first custom-firmware install
/// (unlock, fresh install) or returning (already unlocked; update or
/// reinstall).
class Journey {
  final String id;
  final String title;
  final String body;
  final bool unlock;

  /// Allowed `flash --mode` values, default first.
  final List<String> modes;
  final String? updateNote;
  const Journey({
    required this.id,
    required this.title,
    required this.body,
    required this.unlock,
    required this.modes,
    this.updateNote,
  });

  factory Journey.fromJson(String id, Map<String, dynamic> j) => Journey(
    id: id,
    title: _s(j['title']),
    body: _s(j['body']),
    unlock: j['unlock'] == true,
    modes: [for (final m in _l(j['modes'])) m.toString()],
    updateNote: j['update_note'] as String?,
  );

  /// Used when an engine's plan has no `journeys`. Titles and texts are
  /// empty so the app shows its own translations.
  static const defaults = {
    'first_time': Journey(
      id: 'first_time',
      title: '',
      body: '',
      unlock: true,
      modes: ['full'],
    ),
    'returning': Journey(
      id: 'returning',
      title: '',
      body: '',
      unlock: false,
      modes: ['update', 'full'],
    ),
  };
}

class Plan {
  final String device;
  final String profile;
  final bool available;
  final String? unavailableReason;
  final List<PlanItem> emulators;
  final List<PlanItem> cores;
  final List<PlanItem> apps;
  final List<PlanItem> excluded;
  final List<Setting> settings;
  final int downloadBytes;
  final int diskBytes;

  /// Legacy: the partitions of a full install, from engines that don't
  /// send [partitionsFull] / [partitionsUpdate].
  final List<String> partitions;

  /// Partitions written by `flash --mode full` / `--mode update`, and the
  /// ones a full install erases; null when the engine doesn't send them.
  final List<String>? partitionsFull;
  final List<String>? partitionsUpdate;
  final List<String>? erasesFull;
  final bool wipesData;

  /// False when the flashing tool waits for the device (Unisoc): the user
  /// connects it after installing starts, so the connect step doesn't wait.
  final bool connectFirst;
  final Guides guides;
  final Map<String, Journey> journeys;
  const Plan({
    required this.device,
    required this.profile,
    required this.available,
    this.unavailableReason,
    this.emulators = const [],
    this.cores = const [],
    this.apps = const [],
    this.excluded = const [],
    this.settings = const [],
    this.downloadBytes = 0,
    this.diskBytes = 0,
    this.partitions = const [],
    this.partitionsFull,
    this.partitionsUpdate,
    this.erasesFull,
    this.wipesData = true,
    this.connectFirst = true,
    this.guides = const Guides(),
    this.journeys = Journey.defaults,
  });

  factory Plan.fromJson(Map<String, dynamic> j) {
    List<PlanItem> items(Object? v) => [
      for (final i in _l(v)) PlanItem.fromJson(_m(i)),
    ];
    return Plan(
      device: _s(j['device']),
      profile: _s(j['profile']),
      available: j['available'] != false,
      unavailableReason: j['unavailable_reason'] as String?,
      emulators: items(j['emulators']),
      cores: items(j['cores']),
      apps: items(j['apps']),
      excluded: items(j['excluded']),
      settings: [for (final s in _l(j['settings'])) Setting.fromJson(_m(s))],
      downloadBytes: _i(j['download_bytes']),
      diskBytes: _i(j['disk_bytes']),
      partitions: _names(j['partitions']) ?? const [],
      partitionsFull: _names(j['partitions_full']),
      partitionsUpdate: _names(j['partitions_update']),
      erasesFull: _names(j['erases_full']),
      wipesData: j['wipes_data'] != false,
      connectFirst: j['connect_first'] != false,
      guides: Guides.fromJson(_m(j['guides'])),
      journeys: j['journeys'] is Map && (j['journeys'] as Map).isNotEmpty
          ? {
              for (final e in _m(j['journeys']).entries)
                e.key: Journey.fromJson(e.key, _m(e.value)),
            }
          : Journey.defaults,
    );
  }

  /// Partitions `flash --mode full` writes (falls back to [partitions]).
  List<String> get writtenByFull => partitionsFull ?? partitions;

  /// Partitions `flash --mode update` writes (falls back to [partitions]).
  List<String> get writtenByUpdate => partitionsUpdate ?? partitions;
}

/// Answer of `space`: how much the build (and flash) needs and how much the
/// workspace drive has.
class SpaceInfo {
  final int need;
  final int free;
  final bool ok;
  final int buildNeed;
  final int flashNeed;
  final int cached;
  final int downloads;

  /// Why [ok] is false: `not_enough_space`, `fat32` (the drive can't hold
  /// the image) or `probe_failed` (free space couldn't be read); null from
  /// engines that don't say.
  final String? reason;
  const SpaceInfo({
    required this.need,
    required this.free,
    required this.ok,
    this.buildNeed = 0,
    this.flashNeed = 0,
    this.cached = 0,
    this.downloads = 0,
    this.reason,
  });
  factory SpaceInfo.fromJson(Map<String, dynamic> j) => SpaceInfo(
    need: _i(j['need']),
    free: _i(j['free']),
    ok: j['ok'] == true,
    buildNeed: _i(j['build_need']),
    flashNeed: _i(j['flash_need']),
    cached: _i(j['cached']),
    downloads: _i(j['downloads']),
    reason: j['reason'] as String?,
  );
}

/// One removable thing in the workspace (from `clean --dry-run`).
class CleanItem {
  /// `downloads`, `image`, `backup` or `scratch`.
  final String kind;
  final String path;
  final int bytes;

  /// For backups: the device and time the engine reports (`info`, the run
  /// folder's `device.json`), when it does.
  final String? device;
  final String? time;
  const CleanItem(this.kind, this.path, this.bytes, {this.device, this.time});
  factory CleanItem.fromJson(Map<String, dynamic> j) {
    final info = _m(j['info']);
    return CleanItem(
      _s(j['kind']),
      _s(j['path']),
      _i(j['bytes']),
      device: _label(info['device_name'] ?? info['device'] ?? j['device']),
      time: _label(info['time'] ?? j['time']),
    );
  }

  /// The path's folders, whichever separator it uses.
  List<String> get _parts =>
      path.split(RegExp(r'[\\/]')).where((p) => p.isNotEmpty).toList();

  /// The job folder this item belongs to (`<workspace>/jobs/<job>`), or
  /// null for items outside the jobs (downloads).
  String? get jobName {
    final parts = _parts;
    final i = parts.lastIndexOf('jobs');
    return i >= 0 && i + 1 < parts.length ? parts[i + 1] : null;
  }

  /// Device of a backup: the engine's, else the job folder's name.
  String? get backupDevice => device ?? jobName;

  /// Time of a backup: the engine's, else read from its `run-YYYYMMDD-HHMMSS`
  /// folder name (UTC).
  String? get backupTime {
    final t = time;
    if (t != null) {
      final d = DateTime.tryParse(t)?.toUtc();
      if (d == null) return t;
      String two(int n) => n.toString().padLeft(2, '0');
      return '${d.year}-${two(d.month)}-${two(d.day)} '
          '${two(d.hour)}:${two(d.minute)}:${two(d.second)} UTC';
    }
    for (final part in _parts.reversed) {
      final m = RegExp(r'^run-(\d{4})(\d{2})(\d{2})-(\d{2})(\d{2})(\d{2})')
          .firstMatch(part);
      if (m != null) {
        return '${m[1]}-${m[2]}-${m[3]} ${m[4]}:${m[5]}:${m[6]} UTC';
      }
    }
    return null;
  }

  static List<CleanItem> listFrom(ResultEvent r) => [
    for (final i in _l(r.data['items'])) CleanItem.fromJson(_m(i)),
  ];
}

class DetectedDevice {
  final String vidpid;
  final String mode;
  final String? device;
  final String label;
  const DetectedDevice({
    required this.vidpid,
    required this.mode,
    this.device,
    required this.label,
  });
  factory DetectedDevice.fromJson(Map<String, dynamic> j) => DetectedDevice(
    vidpid: _s(j['vidpid']),
    mode: _s(j['mode'], 'unknown'),
    device: j['device'] as String?,
    label: _s(j['label'], _s(j['vidpid'])),
  );
}

// ------------------------------------------------------ Linux card models

/// The release's cards file as `linux-catalog` reports it.
class LinuxCatalog {
  final String release;
  final int manifestVersion;

  /// `bundled`, `fetched` or `cached`.
  final String source;
  final List<LinuxProduct> products;
  const LinuxCatalog({
    required this.release,
    this.manifestVersion = 0,
    this.source = 'bundled',
    required this.products,
  });

  factory LinuxCatalog.fromJson(Map<String, dynamic> j) => LinuxCatalog(
    release: _s(j['release']),
    manifestVersion: _i(j['manifest_version']),
    source: _s(j['source'], 'bundled'),
    products: [
      for (final p in _l(j['products'])) LinuxProduct.fromJson(_m(p)),
    ],
  );
}

/// One product in the Linux catalog. A product whose models can't be told
/// apart by name has [questions]; each set of answers picks one of its
/// [devices].
class LinuxProduct {
  final String id;
  final String name;
  final String maker;
  final String family;
  final String soc;
  final List<VariantQuestion> questions;
  final List<LinuxDevice> devices;
  const LinuxProduct({
    required this.id,
    required this.name,
    this.maker = '',
    this.family = '',
    this.soc = '',
    this.questions = const [],
    required this.devices,
  });

  factory LinuxProduct.fromJson(Map<String, dynamic> j) => LinuxProduct(
    id: _s(j['id']),
    name: _s(j['name'], _s(j['id'])),
    maker: _s(j['maker']),
    family: _s(j['family']),
    soc: _s(j['soc']),
    questions: [
      for (final q in _l(j['questions'])) VariantQuestion.fromJson(_m(q)),
    ],
    devices: [for (final d in _l(j['devices'])) LinuxDevice.fromJson(_m(d))],
  );

  /// True when at least one of its devices can get a card now.
  bool get installable => devices.any((d) => d.installable);

  /// Why none of its devices can get a card (the first reason the engine
  /// gave), or null.
  String? get reason => installable
      ? null
      : devices.map((d) => d.reason).whereType<String>().firstOrNull;

  /// Every question has an answer in [answers].
  bool answeredAll(Map<String, String> answers) =>
      questions.every((q) => answers.containsKey(q.id));

  /// The one device [answers] pick, or null while a question is still
  /// unanswered (or no device has exactly those answers).
  LinuxDevice? deviceFor(Map<String, String> answers) {
    if (!answeredAll(answers)) return null;
    final hits = [
      for (final d in devices)
        if (questions.every((q) => d.answers[q.id] == answers[q.id])) d,
    ];
    return hits.length == 1 ? hits.single : null;
  }
}

class VariantQuestion {
  final String id;
  final String text;
  final List<VariantAnswer> answers;
  const VariantQuestion({
    required this.id,
    required this.text,
    required this.answers,
  });

  factory VariantQuestion.fromJson(Map<String, dynamic> j) => VariantQuestion(
    id: _s(j['id']),
    text: _s(j['text']),
    answers: [
      for (final a in _l(j['answers'])) VariantAnswer.fromJson(_m(a)),
    ],
  );
}

class VariantAnswer {
  final String value;
  final String text;
  final String? howToTell;

  /// The picture's URL and, once the engine has fetched and checked it, a
  /// local copy ([picturePath]).
  final String? pictureUrl;
  final String? picturePath;
  const VariantAnswer({
    required this.value,
    required this.text,
    this.howToTell,
    this.pictureUrl,
    this.picturePath,
  });

  factory VariantAnswer.fromJson(Map<String, dynamic> j) {
    final pic = _m(j['picture']);
    final urls = _l(pic['urls']);
    return VariantAnswer(
      value: _s(j['value']),
      text: _s(j['text'], _s(j['value'])),
      howToTell: _label(j['how_to_tell']),
      pictureUrl: _label(pic['url'] ?? urls.firstOrNull),
      picturePath: _label(pic['path']),
    );
  }
}

/// One exact device a card is made for.
class LinuxDevice {
  final String id;
  final Map<String, String> answers;
  final String status;

  /// How far it has got: `built` means it has never been reported working.
  final String level;
  final bool installable;

  /// Why it isn't installable (translated by the engine).
  final String? reason;
  final int minBytes;
  final int downloadBytes;
  const LinuxDevice({
    required this.id,
    this.answers = const {},
    this.status = '',
    this.level = '',
    required this.installable,
    this.reason,
    this.minBytes = 0,
    this.downloadBytes = 0,
  });

  factory LinuxDevice.fromJson(Map<String, dynamic> j) => LinuxDevice(
    id: _s(j['id']),
    answers: {
      for (final e in _m(j['answers']).entries) e.key: _s(e.value),
    },
    status: _s(j['status']),
    level: _s(j['level']),
    installable: j['installable'] == true,
    reason: _label(j['reason']),
    minBytes: _i(j['min_bytes']),
    downloadBytes: _i(j['download_bytes']),
  );

  /// Never reported working: the app asks once before going on.
  bool get untested => level == 'built';
}

/// A Thimsy games drive already on a card (exFAT at the device's games
/// start).
class CardLibrary {
  final int offset;
  final int bytes;
  final String label;
  const CardLibrary({
    required this.offset,
    required this.bytes,
    required this.label,
  });

  static CardLibrary? tryParse(Object? v) {
    if (v is! Map) return null;
    final j = _m(v);
    return CardLibrary(
      offset: _i(j['offset']),
      bytes: _i(j['bytes']),
      label: _s(j['label']),
    );
  }
}

/// One SD card slot from `drives`: a built-in slot or a USB card reader,
/// with or without a card in it. The engine never lists the computer's own
/// disks, USB flash drives or external disks.
class DriveInfo {
  final String id;
  final String path;

  /// `sd`, or `maybe`: a USB device the engine can't tell is a card reader
  /// (listed with a note; its Write needs the size typed).
  final String kind;

  /// What showed the engine an `sd` drive is a card (`sd_slot`, `usb_id`,
  /// …), or null.
  final String? reader;
  final String bus;
  final String vendor;
  final String model;
  final String serial;

  /// `vid:pid` of the USB device it sits behind, or null.
  final String? usbId;

  /// A card is in it (false for an empty slot).
  final bool media;

  /// `ok`, `timeout` or `error`: whether the device answered.
  final String probe;

  /// Why it didn't answer, in the host's own words (maybe in another
  /// language), or null. Not shown: the tile words it from [probe].
  final String? problem;
  final int bytes;
  final int sectorBytes;
  final bool readOnly;
  final List<String> labels;
  final List<String> filesystems;
  final List<String> mounted;
  final CardLibrary? library;

  /// `plain`, or `typed` (the user types the size to confirm), and why.
  final String confirm;
  final String? confirmReason;

  /// `system` (it holds this computer's running system), `not_responding`,
  /// `no_card`, `read_only`, `too_small`, or null when it can be picked.
  final String? refused;
  final String fingerprint;
  const DriveInfo({
    required this.id,
    required this.path,
    required this.kind,
    this.reader,
    this.bus = '',
    this.vendor = '',
    this.model = '',
    this.serial = '',
    this.usbId,
    this.media = true,
    this.probe = 'ok',
    this.problem,
    required this.bytes,
    this.sectorBytes = 512,
    this.readOnly = false,
    this.labels = const [],
    this.filesystems = const [],
    this.mounted = const [],
    this.library,
    this.confirm = 'plain',
    this.confirmReason,
    this.refused,
    required this.fingerprint,
  });

  factory DriveInfo.fromJson(Map<String, dynamic> j) => DriveInfo(
    id: _s(j['id']),
    path: _s(j['path']),
    // A kind this app doesn't know is shown with the unsure drives' note.
    kind: _s(j['kind'], 'maybe'),
    reader: _label(j['reader']),
    bus: _s(j['bus']),
    vendor: _s(j['vendor']),
    model: _s(j['model']),
    serial: _s(j['serial']),
    usbId: _label(j['usb_id']),
    media: j['media'] != false,
    probe: _s(j['probe'], 'ok'),
    problem: _label(j['problem']),
    bytes: _i(j['bytes']),
    // 512 when the engine leaves it out (or sends 0).
    sectorBytes: _i(j['sector_bytes']) > 0 ? _i(j['sector_bytes']) : 512,
    readOnly: j['read_only'] == true,
    labels: [for (final x in _l(j['labels'])) x.toString()],
    filesystems: [for (final x in _l(j['filesystems'])) x.toString()],
    mounted: [for (final x in _l(j['mounted'])) x.toString()],
    library: CardLibrary.tryParse(j['library']),
    confirm: _s(j['confirm'], 'plain'),
    confirmReason: _label(j['confirm_reason']),
    refused: _label(j['refused']),
    fingerprint: _s(j['fingerprint']),
  );

  /// The user must type the size to confirm the write.
  bool get typed => confirm == 'typed';

  /// The engine can't tell whether it is a card reader.
  bool get unsure => kind != 'sd';

  /// A slot with no card in it.
  bool get empty => refused == 'no_card';

  /// The size in whole GB (10^9 bytes, halves rounded up), as typed to
  /// confirm and sent as `--confirm-size`: the engine's `whole_gb`.
  int get sizeGb => (bytes + 500000000) ~/ 1000000000;

  /// [sizeGb] as the user types it ("1000").
  String get wholeGb => '$sizeGb';

  /// Vendor and model, for display.
  String get product =>
      [vendor, model].where((x) => x.trim().isNotEmpty).join(' ');
}

/// The drive as the engine computed it after wiping the card's old
/// partition table (the fingerprint changes then). While a failed write's
/// error carries it, a listed drive with the same path, serial and size and
/// exactly this fingerprint is still the one the user picked.
class DriveAfter {
  final String path;
  final String serial;
  final int bytes;
  final String fingerprint;
  const DriveAfter({
    required this.path,
    required this.serial,
    required this.bytes,
    required this.fingerprint,
  });

  static DriveAfter? tryParse(Object? v) {
    if (v is! Map) return null;
    final j = _m(v);
    final fp = _s(j['fingerprint']);
    if (fp.isEmpty) return null;
    return DriveAfter(
      path: _s(j['path']),
      serial: _s(j['serial']),
      bytes: _i(j['bytes']),
      fingerprint: fp,
    );
  }

  bool matches(DriveInfo d) =>
      d.path == path &&
      d.serial == serial &&
      d.bytes == bytes &&
      d.fingerprint == fingerprint;
}

/// One part the card is assembled from.
class CardPart {
  final String name;
  final String title;
  final int bytes;
  final int downloadBytes;
  const CardPart({
    required this.name,
    required this.title,
    this.bytes = 0,
    this.downloadBytes = 0,
  });

  factory CardPart.fromJson(Map<String, dynamic> j) => CardPart(
    name: _s(j['name']),
    title: _s(j['title'], _s(j['name'])),
    bytes: _i(j['bytes']),
    downloadBytes: _i(j['download_bytes']),
  );
}

/// One firmware file the card gets, with where it comes from and its
/// licence as the catalog records it.
class FirmwareFile {
  final String path;
  final String purpose;
  final String source;
  final String licence;
  final int bytes;
  const FirmwareFile({
    required this.path,
    this.purpose = '',
    this.source = '',
    this.licence = '',
    this.bytes = 0,
  });

  factory FirmwareFile.fromJson(Map<String, dynamic> j) => FirmwareFile(
    path: _s(j['path']),
    purpose: _s(j['purpose']),
    source: _s(j['source']),
    licence: _s(j['licence']),
    bytes: _i(j['bytes']),
  );
}

class CardFirmware {
  final int files;
  final int bytes;
  final List<String> sources;
  final List<FirmwareFile> list;
  const CardFirmware({
    this.files = 0,
    this.bytes = 0,
    this.sources = const [],
    this.list = const [],
  });

  factory CardFirmware.fromJson(Map<String, dynamic> j) {
    final list = [for (final f in _l(j['list'])) FirmwareFile.fromJson(_m(f))];
    return CardFirmware(
      files: j.containsKey('files') ? _i(j['files']) : list.length,
      bytes: _i(j['bytes']),
      sources: [for (final x in _l(j['sources'])) x.toString()],
      list: list,
    );
  }
}

/// A firmware pack for the card (the USB adapter pack, `usb-adapters`). A
/// default pack is always on the card; the others only when asked for
/// (`--pack`), and only when they fit.
class CardPack {
  final String id;
  final String name;

  /// What the pack is, in plain words (translated by the engine).
  final String summary;
  final int downloadBytes;

  /// Always on the card: the engine adds it whatever `--pack` says.
  final bool defaultOn;

  /// On the card this plan is for.
  final bool on;

  /// Whether the card's info partition holds it with the device's own
  /// firmware. One that doesn't is refused, never squeezed in.
  final bool fits;

  /// Why it is always on, or why it can't be added (translated), or null.
  final String? note;
  const CardPack({
    required this.id,
    required this.name,
    this.summary = '',
    this.downloadBytes = 0,
    this.defaultOn = false,
    this.on = false,
    this.fits = true,
    this.note,
  });

  factory CardPack.fromJson(Map<String, dynamic> j) {
    final defaultOn = j['default'] == true;
    return CardPack(
      id: _s(j['id']),
      name: _s(j['name'], _s(j['id'])),
      summary: _s(j['summary']),
      downloadBytes: _i(j['download_bytes'] ?? j['bytes']),
      defaultOn: defaultOn,
      on: j.containsKey('on') ? j['on'] == true : defaultOn,
      fits: j['fits'] != false,
      note: _label(j['note']),
    );
  }

  /// Whether the user can turn it on or off: not a default pack, and one
  /// that is off only when it fits.
  bool get switchable => !defaultOn && (on || fits);
}

/// The Done step's texts for a card, built by the engine from the
/// catalog's boot facts and translated there.
class CardGuides {
  final List<GuideStep> insert;
  final List<GuideStep> boot;
  final List<GuideStep> firstBoot;
  final List<GuideStep> notes;
  const CardGuides({
    this.insert = const [],
    this.boot = const [],
    this.firstBoot = const [],
    this.notes = const [],
  });

  static List<GuideStep> _steps(Object? v) => [
    for (final s in _l(v))
      s is String ? GuideStep(s, '') : GuideStep.fromJson(_m(s)),
  ];

  factory CardGuides.fromJson(Map<String, dynamic> j) => CardGuides(
    insert: _steps(j['insert']),
    boot: _steps(j['boot']),
    firstBoot: _steps(j['first_boot']),
    notes: _steps(j['notes']),
  );

  /// The numbered steps, in order: take the card out and put it in, start
  /// the device, the first start.
  List<GuideStep> get steps => [...insert, ...boot, ...firstBoot];

  bool get isEmpty => steps.isEmpty && notes.isEmpty;
}

/// `card-plan`: what writing a card for one device takes.
class CardPlan {
  final String device;
  final String deviceName;
  final String release;
  final bool installable;
  final String? reason;
  final String level;
  final List<CardPart> parts;
  final int imageBytes;
  final CardFirmware firmware;
  final List<CardPack> packs;
  final int downloadBytes;
  final int minBytes;
  final int recommendedBytes;

  /// The space check for a kept copy (`--keep-in`), else null.
  final SpaceInfo? space;
  final CardGuides guides;
  const CardPlan({
    required this.device,
    this.deviceName = '',
    this.release = '',
    this.installable = true,
    this.reason,
    this.level = '',
    this.parts = const [],
    this.imageBytes = 0,
    this.firmware = const CardFirmware(),
    this.packs = const [],
    this.downloadBytes = 0,
    this.minBytes = 0,
    this.recommendedBytes = 0,
    this.space,
    this.guides = const CardGuides(),
  });

  factory CardPlan.fromJson(Map<String, dynamic> j) => CardPlan(
    device: _s(j['device']),
    deviceName: _s(j['device_name'], _s(j['device'])),
    release: _s(j['release']),
    installable: j['installable'] != false,
    reason: _label(j['reason']),
    level: _s(j['level']),
    parts: [for (final p in _l(j['parts'])) CardPart.fromJson(_m(p))],
    imageBytes: _i(j['image_bytes']),
    firmware: CardFirmware.fromJson(_m(j['firmware'])),
    packs: [for (final p in _l(j['packs'])) CardPack.fromJson(_m(p))],
    downloadBytes: _i(j['download_bytes']),
    minBytes: _i(j['min_bytes']),
    recommendedBytes: _i(j['recommended_bytes']),
    space: j['space'] is Map ? SpaceInfo.fromJson(_m(j['space'])) : null,
    guides: CardGuides.fromJson(_m(j['guides'])),
  );

  bool get untested => level == 'built';
}

// ---------------------------------------------------------- JSON Lines

/// Splits a byte-decoded text stream into lines and turns each line into an
/// [EngineEvent]. Lines that aren't JSON objects become [LogEvent]s, so a
/// stray print from a tool never kills the run.
class JsonLinesDecoder extends StreamTransformerBase<String, EngineEvent> {
  const JsonLinesDecoder();

  static EngineEvent decodeLine(String line) {
    try {
      final v = jsonDecode(line);
      if (v is Map<String, dynamic>) return EngineEvent.fromJson(v);
    } on FormatException {
      // fall through
    } on TypeError {
      // fall through
    }
    return LogEvent('raw', line);
  }

  /// Plain stream operators, not an `async*` generator: cancelling an
  /// `async*` stream waits until its source sends something more, which a
  /// pipe held open by a leftover tool may never do.
  @override
  Stream<EngineEvent> bind(Stream<String> stream) => stream
      .transform(const LineSplitter())
      .map((line) => line.trim())
      .where((t) => t.isNotEmpty)
      .map(decodeLine);
}

// --------------------------------------------------------------- helpers

/// A list of partition names (strings, or objects with a `name`); null
/// when the field is missing.
List<String>? _names(Object? v) => v is List
    ? [
        for (final p in v)
          p is Map ? _s(p['name'] ?? p['partition']) : p.toString(),
      ]
    : null;

/// A display string from a string or an object with a `name`/`id`.
String? _label(Object? v) => switch (v) {
  null => null,
  String s => s.isEmpty ? null : s,
  Map m => (m['name'] ?? m['id'])?.toString(),
  _ => v.toString(),
};

String _s(Object? v, [String fallback = '']) =>
    v == null ? fallback : v.toString();
int _i(Object? v) => v is num ? v.toInt() : int.tryParse('$v') ?? 0;
List<Object?> _l(Object? v) => v is List ? v : const [];
Map<String, dynamic> _m(Object? v) =>
    v is Map ? v.map((k, val) => MapEntry('$k', val)) : const {};
