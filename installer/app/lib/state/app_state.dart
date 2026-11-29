import 'dart:async';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart' show Locale;

import '../engine/engine.dart';
import '../l10n/languages.dart';

/// Where the chosen language is remembered (shared_preferences in the app).
abstract class LanguageStore {
  String? load();
  Future<void> save(String? code);
}

/// The walkthrough steps, in order. Each flow skips the steps of the
/// other: Android firmware uses device to connect, review, install, first
/// boot and done; a Linux microSD card uses device, card, contents, review,
/// write and done.
enum WizardStep {
  device,
  profile,
  journey,
  build,
  backup,
  unlock,
  connect,
  card,
  contents,
  review,
  install,
  write,
  firstBoot,
  done,
}

/// What the Device step installs.
enum InstallTarget {
  /// Thimsy's Android firmware, flashed over USB.
  android,

  /// Thimsy Linux, written to a microSD card the device starts from.
  linux,
}

/// Progress of one streaming engine command (build, unlock, flash).
class RunState {
  bool running = false;
  String? stage;
  String? stageTitle;
  double? fraction;
  String? label;

  /// The last progress line's counts (bytes, files…), 0 when unknown.
  int progressDone = 0, progressTotal = 0;
  PromptEvent? prompt;
  ErrorEvent? error;
  ResultEvent? result;
  final List<String> log = [];

  /// The engine's log file for this run (`log_file`), when it wrote one.
  String? logPath;

  /// Bumped by [reset]: events from a run started before the reset (one
  /// that was replaced or abandoned) are ignored.
  int generation = 0;

  /// The stages this run has been through, in order (one entry per stage
  /// id; a repeated stage updates its title).
  final List<StageEvent> stages = [];

  bool get ok => result?.ok == true;
  bool get failed => result != null && !result!.ok;

  void reset() {
    generation++;
    running = false;
    stage = stageTitle = label = null;
    fraction = null;
    progressDone = progressTotal = 0;
    prompt = null;
    error = null;
    result = null;
    logPath = null;
    log.clear();
    stages.clear();
  }

  /// Folds one event into the state.
  void apply(EngineEvent e) {
    switch (e) {
      case StageEvent():
        stage = e.stage;
        stageTitle = e.title;
        fraction = null;
        label = null;
        progressDone = progressTotal = 0;
        prompt = null;
        log.add('— ${e.title}');
        if (stages.isNotEmpty && stages.last.stage == e.stage) {
          stages[stages.length - 1] = e;
        } else {
          stages.add(e);
        }
      case ProgressEvent():
        fraction = e.fraction;
        label = e.label;
        progressDone = e.done;
        progressTotal = e.total;
      case LogEvent():
        log.add(e.message);
      case PromptEvent():
        prompt = e;
      case ErrorEvent():
        error = e;
        log.add('error ${e.code}: ${e.message}');
      case ResultEvent():
        result = e;
        running = false;
        prompt = null;
      case LogFileEvent():
        logPath = e.path;
      default:
        break;
    }
  }
}

/// A games drive that a card write in keep mode left out of the card's
/// partition table: the write failed or was stopped after it wiped the
/// table. Remembered by the card's path, serial and size, which stay the
/// same when the fingerprint changes (see [AppState.wipedLibrary]).
class _WipedLibrary {
  final String path;
  final String serial;
  final int bytes;
  final CardLibrary library;
  const _WipedLibrary(this.path, this.serial, this.bytes, this.library);

  bool matches(DriveInfo d) =>
      d.path == path && d.serial == serial && d.bytes == bytes;
}

/// Where a not-enough-space problem came from: the build check, a flash, or
/// a Linux card's kept copy (its plan's check or the write).
enum SpaceProblemKind { build, flash, card }

class SpaceProblem {
  final SpaceProblemKind kind;

  /// Bytes needed / available (build check), when known.
  final int need;
  final int free;

  /// What to tell the user (flash): the engine's hint (translated), else
  /// its message.
  final String? message;

  /// The engine's own (English) message, shown under "Details".
  final String? details;

  /// The space check's `reason` (`not_enough_space`, `fat32`,
  /// `probe_failed`), when it gave one.
  final String? reason;

  /// The log of the run that failed (flash or build), when it has one.
  final String? logPath;
  const SpaceProblem(
    this.kind, {
    this.need = 0,
    this.free = 0,
    this.message,
    this.details,
    this.reason,
    this.logPath,
  });
}

/// The drive part of [path] for messages: `C:` on Windows, else the path.
String driveOf(String path) {
  final m = RegExp(r'^([A-Za-z]:)').firstMatch(path);
  return m != null ? m.group(1)!.toUpperCase() : path;
}

/// Where the build gets the Thimsy package.
enum ImageSource {
  /// The engine downloads it (the default).
  download,

  /// Files the user already downloaded: one `.tar`, or its numbered parts.
  files,
}

/// What the device step's Next did.
enum DeviceNext { proceeded, needsWindows, nothingSelected }

/// What the user confirmed on Review: the only flash "Run again" (or the
/// space dialog's "Check again") may repeat.
class FlashConfirmation {
  final String job;
  final FlashMode mode;
  final bool dry;
  const FlashConfirmation(this.job, this.mode, this.dry);
}

class AppState extends ChangeNotifier {
  final Engine engine;

  /// True when running on Android, where the engine isn't bundled yet.
  final bool onAndroid;

  final LanguageStore? languageStore;

  /// [workspace] is the starting workspace folder (see
  /// `findDefaultWorkspace`); the user can change it on the build step.
  AppState(
    this.engine, {
    bool? onAndroid,
    this.languageStore,
    this.workspace = '',
  }) : onAndroid = onAndroid ?? (!kIsWeb && Platform.isAndroid) {
    languageCode = languageByCode(languageStore?.load())?.code;
  }

  // -------------------------------------------------------------- language
  /// Chosen Thimsy language code, or null to follow the system.
  String? languageCode;

  /// The locale MaterialApp should use (null = system).
  Locale? get locale => languageByCode(languageCode)?.locale;

  void setLanguage(String? code) {
    languageCode = languageByCode(code)?.code;
    languageStore?.save(languageCode);
    notifyListeners();
  }

  /// Called with the locale MaterialApp actually resolved. Passes it to the
  /// engine as `--lang` and re-fetches engine text in the new language.
  void useEffectiveLocale(Locale l) {
    final code = languageForLocale(l).code;
    if (engine.language == code) return;
    engine.language = code;
    if (catalog != null || linuxCatalog != null) {
      scheduleMicrotask(_reloadTranslated);
    }
  }

  /// A translated reload is running; another language change meanwhile
  /// queues one more pass (so the last language always wins).
  bool _reloading = false, _reloadQueued = false;

  /// Fetches the catalog and the plans again in the engine's language. The
  /// plans shown stay until the new ones are all in ([loadPlans] swaps
  /// them), so the profile step never empties mid-flow.
  Future<void> _reloadTranslated() async {
    if (_reloading) {
      _reloadQueued = true;
      return;
    }
    _reloading = true;
    try {
      do {
        _reloadQueued = false;
        await loadCatalog();
        if (plans.isNotEmpty || plansLoading) await loadPlans();
        if (linuxCatalog != null) await loadLinuxCatalog();
        if (cardPlan != null || cardPlanLoading) await loadCardPlan();
      } while (_reloadQueued && !_shutDown);
    } finally {
      _reloading = false;
    }
  }

  // ------------------------------------------------------------ navigation
  WizardStep step = WizardStep.device;
  WizardStep furthest = WizardStep.device;

  // --------------------------------------------------------------- catalog
  Catalog? catalog;

  /// Why the catalog failed to load (an [EngineException] or other error).
  Object? catalogError;
  bool worksHereOnly = false;
  String? deviceId;

  String get host => catalog?.host ?? 'linux';

  DeviceInfo? get device =>
      catalog?.devices.where((d) => d.id == deviceId).firstOrNull;

  List<DeviceInfo> get visibleDevices => [
    for (final d in catalog?.devices ?? const <DeviceInfo>[])
      if (!worksHereOnly || d.worksOn(host)) d,
  ];

  /// Build and export only (this computer can't flash the device).
  bool exportOnly = false;

  // -------------------------------------------------------------- profiles
  final Map<String, Plan> plans = {};
  Object? planError;
  bool plansLoading = false;

  /// Bumped by each [loadPlans] and device change: only the latest load
  /// writes [plans].
  int _plansGen = 0;
  String? profileId;
  Plan? get plan => profileId == null ? null : plans[profileId];

  // --------------------------------------------------------------- journey
  /// `first_time` or `returning` (see [Journey]).
  String? journeyId;
  Journey? get journey => journeyId == null ? null : plan?.journeys[journeyId];

  /// The mode Review starts with: a full install whenever the journey
  /// allows one. An update only works on a device that already runs a
  /// matching base, which the app can't see, so it's never the default.
  FlashMode get defaultMode => allowedModes.contains(FlashMode.full)
      ? FlashMode.full
      : allowedModes.first;

  /// Modes Review offers for the chosen journey, in the journey's order.
  List<FlashMode> get allowedModes {
    final modes = journey?.modes ?? const ['full'];
    final out = [
      for (final m in modes)
        if (m == 'update')
          FlashMode.update
        else if (m == 'full')
          FlashMode.full,
    ];
    return out.isEmpty ? const [FlashMode.full] : out;
  }

  // ----------------------------------------------------------------- build
  String workspace;
  ImageSource imageSource = ImageSource.download;

  /// The package files chosen for [ImageSource.files], sorted so
  /// numbered parts are in order.
  List<String> importFiles = const [];

  /// What the build is given as `--import`: nothing when downloading.
  List<String> get imports =>
      imageSource == ImageSource.files ? importFiles : const [];

  /// False while "Use a file I already downloaded" has no file yet.
  bool get imageSourceReady =>
      imageSource == ImageSource.download || importFiles.isNotEmpty;
  bool deleteDownloads = false;
  SpaceInfo? space;
  bool spaceChecking = false;
  Object? spaceError;
  Timer? _spaceDebounce;

  /// Set when there isn't enough room; the shell shows the dialog.
  SpaceProblem? spaceProblem;

  final RunState buildRun = RunState();
  EngineRun? _buildHandle;

  /// The device and profile the current [buildRun] was started for.
  String? _builtDevice, _builtProfile;

  /// Bumped whenever the device or profile changes, so work started for
  /// the old selection (a space check before a build) doesn't carry on.
  int _selection = 0;

  /// The build finished and is for the device and profile chosen now.
  bool get buildCurrent =>
      buildRun.ok && _builtDevice == deviceId && _builtProfile == profileId;
  String? get job => buildCurrent ? buildRun.result?.str('job') : null;
  String? get image => buildCurrent ? buildRun.result?.str('image') : null;

  // ---------------------------------------------------------------- backup
  bool backedUp = false;

  // ---------------------------------------------------------------- unlock
  bool unlockConfirmed = false;
  final RunState unlockRun = RunState();
  EngineRun? _unlockHandle;
  String get unlockRoute => plan?.guides.unlockRoute ?? 'none';

  // --------------------------------------------------------------- connect
  List<DetectedDevice> detected = const [];
  EngineRun? _detectHandle;
  StreamSubscription<EngineEvent>? _detectSub;

  /// Why the device watch ended by itself (an engine error, or a local
  /// `detect_stopped` when it just ended). Cleared by [restartDetect].
  ErrorEvent? detectError;
  String? driverStatus;
  String? driverDetail;
  bool driverBusy = false;

  /// Why the last driver (or Linux device rule) install failed; the notice
  /// stays up with its hint. Cleared by the next check.
  ErrorEvent? driverError;

  /// The failed install's log file, when the engine wrote one.
  String? driverLogPath;

  /// Whether this computer needs a USB driver (Windows) or device rule
  /// (Linux) check; macOS never does.
  bool get checksDriver => host == 'windows' || host == 'linux';

  /// Bumped by each [checkDriver] and device change: only the latest check
  /// for the device chosen now writes the driver status.
  int _driverGen = 0;

  DetectedDevice? get matchedDevice =>
      detected.where((d) => d.device == deviceId).firstOrNull;

  // --------------------------------------------------------------- install
  bool dryRun = false;

  /// The mode the current or last flash run used. Fixed when it starts, so
  /// the install screen never reports a dry run as a real install (or the
  /// reverse), and "Run again" repeats the same mode.
  bool flashRunDry = false;
  FlashMode flashMode = FlashMode.full;
  final RunState flashRun = RunState();
  EngineRun? _flashHandle;

  /// Set by [install]; cleared when the build, journey or mode changes.
  FlashConfirmation? _confirmed;

  // --------------------------------------------------------------- prepare
  /// Getting the build ready to install (`prepare`: the image checked, the
  /// partitions unpacked), started in the background as soon as the build
  /// finishes. Review's Install waits for it; the install then goes
  /// straight to asking for the device.
  final RunState prepareRun = RunState();
  EngineRun? _prepareHandle;

  /// The build [prepareRun] is for.
  String? _preparedJob;

  /// [prepareRun] is for the current build.
  bool get preparingCurrent => _preparedJob != null && _preparedJob == job;

  /// The current build is still being got ready: a real install can't
  /// start until that ends (whether or not it worked: the install does any
  /// preparation still needed itself, and reports any problem).
  bool get imagePreparing => preparingCurrent && prepareRun.running;

  /// A build, unlock, install or card write is running (or waiting to
  /// start): the selection and the step rail are locked until it ends.
  bool get busy =>
      buildRun.running ||
      flashRun.running ||
      unlockRun.running ||
      cardRun.running;

  /// Set by [shutdown]: the app is closing, nothing new starts.
  bool _shutDown = false;

  /// A real install is past its checks and writing (or about to write) the
  /// device: stopping now needs a confirmation.
  bool get stopNeedsConfirmation =>
      (flashRun.running &&
          !flashRunDry &&
          _writingStages.contains(flashRun.stage)) ||
      (cardRun.running &&
          !cardRunDry &&
          _cardWritingStages.contains(cardRun.stage));

  /// Stages where the device is connected and being installed. Before them
  /// (checks, preparing, waiting for the device) nothing has been written,
  /// so stopping needs no confirmation.
  static const _writingStages = {'flash', 'backup', 'reboot'};

  // ----------------------------------------------------------------- clean
  /// What `clean --dry-run` listed for the workspace.
  List<CleanItem>? cleanItems;

  /// Kinds Done's "Free up space" removes (backups are never among them:
  /// they're deleted one by one after their own confirmation).
  final Map<String, bool> cleanChoice = {
    'scratch': true,
    'downloads': true,
    'image': false,
  };
  bool cleanBusy = false;

  /// Bytes the last clean freed; null until one worked.
  int? freedBytes;

  /// Why the last clean failed; null when it worked.
  ErrorEvent? cleanError;

  /// The last clean (not a dry run): its log file, for the error notice.
  final RunState cleanRun = RunState();

  /// The job folder name a build for the current selection uses.
  String? get _selectedJobName =>
      deviceId == null || profileId == null ? null : '$deviceId-$profileId';

  /// What "Free up space…" may offer: scratch, downloads and images, never
  /// backups. With [keepCurrentImage] (freeing room to build or flash),
  /// the image of the current selection is kept: only other jobs' images.
  List<CleanItem> freeableItems({bool keepCurrentImage = true}) => [
    for (final i in cleanItems ?? const <CleanItem>[])
      if (i.kind == 'scratch' ||
          i.kind == 'downloads' ||
          (i.kind == 'image' &&
              !(keepCurrentImage && i.jobName == _selectedJobName)))
        i,
  ];

  /// The workspace's backup run folders (from the dry run).
  List<CleanItem> get backupItems => [
    for (final i in cleanItems ?? const <CleanItem>[])
      if (i.kind == 'backup') i,
  ];

  // ------------------------------------------------------------ first boot
  final Set<int> firstBootChecks = {};

  // ------------------------------------------------------ Linux microSD card
  /// What the Device step installs: Android firmware over USB, or Thimsy
  /// Linux on a microSD card.
  InstallTarget target = InstallTarget.android;
  bool get linux => target == InstallTarget.linux;

  LinuxCatalog? linuxCatalog;

  /// Why the Linux catalog failed to load.
  Object? linuxCatalogError;

  /// Bumped by each [loadLinuxCatalog]: only the latest load writes.
  int _linuxCatalogGen = 0;

  /// Also lists the products that can't get a card yet (disabled, with
  /// the reason).
  bool linuxShowAll = false;
  String? linuxProductId;

  /// The chosen product's variant questions answered so far.
  final Map<String, String> variantAnswers = {};

  LinuxProduct? get linuxProduct => linuxCatalog?.products
      .where((p) => p.id == linuxProductId)
      .firstOrNull;

  /// The exact device the product and answers pick; null while a question
  /// is unanswered.
  LinuxDevice? get linuxDevice => linuxProduct?.deviceFor(variantAnswers);

  /// Untested devices the user chose to go on with (asked once each).
  final Set<String> _untestedAccepted = {};

  /// Next on the Device step asks first: this device was never reported
  /// working with Thimsy Linux.
  bool get needsUntestedConfirmation {
    final d = linuxDevice;
    return d != null &&
        d.installable &&
        d.untested &&
        !_untestedAccepted.contains(d.id);
  }

  /// The cards and USB drives listed now (`drives --watch`, on the card,
  /// contents, review and write steps).
  List<DriveInfo> drives = const [];

  /// Also lists external drives on other buses (each needs the typed
  /// confirmation).
  bool drivesShowAll = false;
  EngineRun? _drivesHandle;
  StreamSubscription<EngineEvent>? _drivesSub;

  /// Why the drive watch ended by itself. Cleared by [restartDrives].
  ErrorEvent? drivesError;

  /// The drive the user picked, as it was listed then (or as rebound after
  /// the engine's own wipe).
  DriveInfo? pickedDrive;

  /// The picked card went away or changed: the card step says so.
  bool driveLost = false;

  /// The games drive a failed or stopped write in keep mode wiped from the
  /// table (see [wipedLibrary]). Kept across a Stop, a new pick of the same
  /// card and a change of device; forgotten once that card is written.
  _WipedLibrary? _wipedLibrary;

  /// The picked drive as listed now (same id and fingerprint); null when
  /// it's gone or changed.
  DriveInfo? get drive {
    final picked = pickedDrive;
    if (picked == null) return null;
    return drives
        .where((d) => d.id == picked.id && d.fingerprint == picked.fingerprint)
        .firstOrNull;
  }

  /// The Thimsy games drive on the picked card, as the current listing
  /// shows it (the engine checks it for the chosen device's layout).
  CardLibrary? get cardLibrary => drive?.library;

  /// The games drive the picked card had before a write in keep mode
  /// failed or was stopped after wiping the card's partition table. Its
  /// files are still on the card, but the engine keeps only a games drive
  /// it finds in the table, so the next write erases it: Review says so.
  /// Null when the listing shows a games drive again, or for another card.
  CardLibrary? get wipedLibrary {
    final w = _wipedLibrary, d = drive;
    if (w == null || d == null || d.library != null || !w.matches(d)) {
      return null;
    }
    return w.library;
  }

  /// Keep the card's games drive (the default) or erase it too.
  bool keepLibrary = true;

  CardPlan? cardPlan;
  Object? cardPlanError;
  bool cardPlanLoading = false;

  /// Bumped by each [loadCardPlan] and device change: only the latest load
  /// writes [cardPlan].
  int _cardPlanGen = 0;

  /// The packs asked for besides the defaults (`--pack`; the engine adds
  /// the default packs itself).
  final Set<String> _packs = {};
  Set<String> get packs => Set.unmodifiable(_packs);

  /// Keep a copy of the downloads in the workspace (`--keep-in`).
  bool keepCopy = false;

  /// Read the card back after writing (`--no-verify` when off).
  bool verifyCard = true;
  bool cardDryRun = false;

  final RunState cardRun = RunState();
  EngineRun? _cardHandle;

  /// What the current or last card write was started with.
  bool cardRunDry = false;
  bool? cardRunKeep;
  String? cardRunKeepIn;

  /// The drive the current or last card write was started on, as listed
  /// then.
  DriveInfo? _cardRunDrive;

  /// The drive as the engine saw it after its own wipe, from the last
  /// card write's error or result.
  DriveAfter? get driveAfter =>
      cardRun.error?.driveAfter ?? cardRun.result?.driveAfter;

  /// The Done step's texts: the write's own (they know whether the card
  /// was ejected and the games drive kept), else the plan's.
  CardGuides get cardGuides {
    final g = cardRun.result?.data['guides'];
    if (cardGuidesFromWrite && g is Map) {
      return CardGuides.fromJson(g.map((k, v) => MapEntry('$k', v)));
    }
    return cardPlan?.guides ?? const CardGuides();
  }

  /// The finished write sent its own Done texts. When it didn't, the
  /// plan's know nothing about how the write ended (Done adds the eject
  /// step itself when the card wasn't ejected).
  bool get cardGuidesFromWrite {
    final r = cardRun.result;
    return r != null && r.ok && r.data['guides'] is Map;
  }

  /// False when the write finished but couldn't eject the card.
  bool get cardEjected => cardRun.result?.data['ejected'] != false;

  /// The last write kept a copy of the downloads on this computer.
  bool get cardCopyKept => cardRun.ok && cardRunKeepIn != null;

  /// Steps that watch the drives: the write step too, so a failed write's
  /// card can be found again after the engine's wipe.
  static const _driveSteps = {
    WizardStep.card,
    WizardStep.contents,
    WizardStep.review,
    WizardStep.write,
  };

  /// Stages where the card is being written. Before them nothing on the
  /// card has changed, so stopping needs no confirmation.
  static const _cardWritingStages = {
    'probe',
    'write',
    'verify',
    'firmware',
    'finish',
  };

  /// Set when the engine says this computer can't install the device; the
  /// shell shows the needs-Windows dialog and clears it.
  ErrorEvent? hostError;

  // ============================================================== actions

  Future<void> loadCatalog() async {
    catalogError = null;
    notifyListeners();
    try {
      catalog = await engine.catalog();
    } catch (e) {
      catalogError = e;
    }
    notifyListeners();
  }

  void setWorksHereOnly(bool v) {
    worksHereOnly = v;
    notifyListeners();
  }

  Future<void> selectDevice(String id) async {
    if (busy || deviceId == id) return;
    deviceId = id;
    plans.clear();
    _plansGen++;
    plansLoading = false;
    planError = null;
    profileId = null;
    exportOnly = false;
    detected = const [];
    driverStatus = driverDetail = null;
    driverError = null;
    driverLogPath = null;
    driverBusy = false;
    _driverGen++;
    final done = _resetFrom(WizardStep.profile);
    notifyListeners();
    await done;
  }

  /// Next on the device step. Returns [DeviceNext.needsWindows] when this
  /// computer can't install the device; the UI then offers export.
  DeviceNext deviceNext() {
    if (linux) {
      if (!(linuxDevice?.installable ?? false)) {
        return DeviceNext.nothingSelected;
      }
      _advanceTo(WizardStep.card);
      return DeviceNext.proceeded;
    }
    final d = device;
    if (d == null) return DeviceNext.nothingSelected;
    if (!d.installableOn(host)) return DeviceNext.needsWindows;
    exportOnly = false;
    _advanceTo(WizardStep.profile);
    return DeviceNext.proceeded;
  }

  /// "Build and export anyway" from the needs-Windows dialog.
  void continueExportOnly() {
    if (device?.buildVerified != true) return;
    exportOnly = true;
    _advanceTo(WizardStep.profile);
  }

  /// "Build and export anyway" from an engine `unsupported_host` error:
  /// with an image already built, go straight to Done; otherwise continue
  /// to the build in export-only mode.
  void exportAnyway() {
    if (device?.buildVerified != true) return;
    exportOnly = true;
    if (buildCurrent) {
      _advanceTo(WizardStep.done);
    } else if (step.index < WizardStep.build.index) {
      _advanceTo(WizardStep.profile);
    } else {
      _advanceTo(WizardStep.build);
    }
  }

  Future<void> loadPlans() async {
    final d = deviceId;
    final cat = catalog;
    if (d == null || cat == null) return;
    final gen = ++_plansGen;
    plansLoading = true;
    planError = null;
    notifyListeners();
    // Collected apart and kept only if nothing changed meanwhile (another
    // device, or a newer load): plans never mix two devices.
    final loaded = <String, Plan>{};
    Object? error;
    try {
      for (final p in cat.profiles) {
        loaded[p.id] = await engine.resolve(device: d, profile: p.id);
        if (gen != _plansGen) return;
      }
    } catch (e) {
      error = e;
    }
    if (gen != _plansGen || deviceId != d) return;
    plans
      ..clear()
      ..addAll(loaded);
    planError = error;
    if (error == null) {
      profileId ??= cat.profiles
          .where((p) => p.available && (plans[p.id]?.available ?? false))
          .map((p) => p.id)
          .firstOrNull;
    }
    plansLoading = false;
    notifyListeners();
  }

  Future<void> selectProfile(String id) async {
    if (busy || !(plans[id]?.available ?? false) || profileId == id) return;
    profileId = id;
    final done = _resetFrom(WizardStep.build);
    notifyListeners();
    await done;
  }

  void selectJourney(String id) {
    if (busy || plan?.journeys[id] == null) return;
    if (journeyId != id) {
      journeyId = id;
      flashMode = defaultMode;
      unlockConfirmed = false;
      // The unlock step may now be needed, and the confirmed install no
      // longer matches: go through the steps after the journey again.
      _invalidateFlash(WizardStep.journey);
    }
    notifyListeners();
  }

  void setWorkspace(String v) {
    workspace = v;
    space = null;
    // A kept copy's space is checked again before going on.
    if (linux && keepCopy) _backTo(WizardStep.contents);
    notifyListeners();
    _spaceDebounce?.cancel();
    if (v.trim().isEmpty) return;
    // A Linux card checks the space for its kept copy with its plan.
    _spaceDebounce = Timer(const Duration(milliseconds: 400), () {
      if (!linux) {
        checkSpace();
      } else if (keepCopy) {
        loadCardPlan();
      }
    });
  }

  void setDeleteDownloads(bool v) {
    deleteDownloads = v;
    notifyListeners();
    if (workspace.trim().isNotEmpty) checkSpace();
  }

  /// Runs `space` for the current workspace. Returns null on failure.
  Future<SpaceInfo?> checkSpace() async {
    final d = deviceId, p = profileId, w = workspace.trim();
    if (d == null || p == null || w.isEmpty) return null;
    spaceChecking = true;
    spaceError = null;
    notifyListeners();
    try {
      final picked = imports;
      final info = await engine.space(
        device: d,
        profile: p,
        workspace: w,
        imports: picked,
        deleteDownloads: deleteDownloads,
      );
      if (workspace.trim() == w &&
          deviceId == d &&
          profileId == p &&
          identical(imports, picked)) {
        space = info;
      }
      return info;
    } catch (e) {
      spaceError = e;
      return null;
    } finally {
      spaceChecking = false;
      notifyListeners();
    }
  }

  void clearSpaceProblem() {
    spaceProblem = null;
    notifyListeners();
  }

  /// The dialog's "Check again": re-runs the check and carries on (build or
  /// flash) when there's room now; otherwise the problem comes back.
  Future<void> recheckSpace() async {
    final problem = spaceProblem;
    spaceProblem = null;
    notifyListeners();
    if (problem?.kind == SpaceProblemKind.card) {
      await loadCardPlan();
      if (step == WizardStep.contents) next();
      return;
    }
    if (problem?.kind == SpaceProblemKind.flash) {
      // Only the install the user confirmed, in its mode (dry or real).
      if (canRunAgain) {
        _startConfirmed();
      } else {
        goTo(WizardStep.review);
      }
    } else {
      await startBuild();
    }
  }

  /// Switches back to downloading. (Choosing files goes through
  /// [setImportFiles].)
  void useDownload() {
    if (imageSource == ImageSource.download) return;
    imageSource = ImageSource.download;
    notifyListeners();
    _recheckSpaceSoon();
  }

  /// The picked files changed what the build downloads: check again.
  void _recheckSpaceSoon() {
    if (workspace.trim().isEmpty || deviceId == null || profileId == null) {
      return;
    }
    space = null;
    checkSpace();
  }

  /// Uses [files] (one `.tar`, or its numbered parts) instead of
  /// downloading. An empty list keeps the current choice.
  void setImportFiles(List<String> files) {
    if (files.isEmpty) return;
    importFiles = List.unmodifiable([...files]..sort());
    imageSource = ImageSource.files;
    notifyListeners();
    _recheckSpaceSoon();
  }

  /// Checks free space first; never starts the build without room.
  Future<void> startBuild() async {
    if (busy || _shutDown || deviceId == null || profileId == null) return;
    if (workspace.trim().isEmpty || !imageSourceReady) return;
    final d = deviceId!, p = profileId!, sel = _selection;
    _spaceDebounce?.cancel();
    final info = await checkSpace();
    // The device or profile changed (or a build started) while checking.
    if (sel != _selection || deviceId != d || profileId != p || busy) return;
    if (_shutDown) return;
    if (info == null) return;
    if (!info.ok) {
      spaceProblem = SpaceProblem(
        SpaceProblemKind.build,
        need: info.need,
        free: info.free,
        reason: info.reason,
      );
      notifyListeners();
      return;
    }
    _invalidateFlash();
    // A new build replaces the image being prepared (and both need the
    // workspace).
    await _cancelPrepare();
    if (sel != _selection || busy || _shutDown) return;
    buildRun.reset();
    buildRun.running = true;
    _builtDevice = d;
    _builtProfile = p;
    notifyListeners();
    final run = engine.build(
      device: d,
      profile: p,
      workspace: workspace.trim(),
      imports: imports,
      deleteDownloads: deleteDownloads,
    );
    _buildHandle = run;
    _follow(
      run,
      buildRun,
      onDone: () {
        if (!identical(_buildHandle, run)) return;
        _buildHandle = null;
        if (buildCurrent) _startPrepare();
      },
    );
  }

  /// Starts [prepareRun] for the current build, unless this computer only
  /// builds (export only, or it can't install this device).
  void _startPrepare() {
    final j = job;
    if (j == null || _shutDown || exportOnly || onAndroid) return;
    if (!(device?.worksOn(host) ?? false)) return;
    if (prepareRun.running && _preparedJob == j) return;
    prepareRun.reset();
    prepareRun.running = true;
    _preparedJob = j;
    notifyListeners();
    final run = engine.prepare(job: j, mode: flashMode);
    _prepareHandle = run;
    _follow(
      run,
      prepareRun,
      onDone: () {
        if (!identical(_prepareHandle, run)) return;
        _prepareHandle = null;
      },
    );
  }

  /// Stops [prepareRun] (waiting for its engine to exit, so the workspace
  /// is free).
  Future<void> _cancelPrepare() async {
    final h = _prepareHandle;
    _prepareHandle = null;
    _preparedJob = null;
    prepareRun.reset();
    await h?.cancel();
  }

  Future<void> cancelBuild() async {
    await _buildHandle?.cancel();
  }

  void setBackedUp(bool v) {
    backedUp = v;
    notifyListeners();
  }

  void setUnlockConfirmed(bool v) {
    unlockConfirmed = v;
    notifyListeners();
  }

  void startUnlock() {
    if (busy || _shutDown || deviceId == null) return;
    unlockRun.reset();
    unlockRun.running = true;
    notifyListeners();
    final run = engine.unlock(device: deviceId!);
    _unlockHandle = run;
    _follow(
      run,
      unlockRun,
      onDone: () {
        if (identical(_unlockHandle, run)) _unlockHandle = null;
      },
    );
  }

  void cancelUnlock() {
    _unlockHandle?.cancel();
  }

  void startDetect() {
    if (_detectHandle != null || _shutDown) return;
    detectError = null;
    final run = engine.detect();
    _detectHandle = run;
    // The watch ended by itself (the engine reported an error, exited or
    // crashed): what it saw is no longer known, so forget it and say so.
    // Nothing happens for a watch that was stopped or replaced meanwhile.
    void ended(ErrorEvent error) {
      if (!identical(_detectHandle, run)) return;
      final sub = _detectSub;
      _detectHandle = null;
      _detectSub = null;
      detected = const [];
      detectError = error;
      notifyListeners();
      run.cancel();
      sub?.cancel();
    }

    _detectSub = run.events.listen(
      (e) {
        if (!identical(_detectHandle, run)) return;
        if (e is DevicesEvent) {
          detected = e.devices;
          notifyListeners();
        } else if (e is ErrorEvent) {
          ended(e);
        }
      },
      onDone: () => ended(
        const ErrorEvent(code: 'detect_stopped', message: '', local: true),
      ),
    );
    if (checksDriver && deviceId != null) checkDriver();
  }

  /// "Try again" after the watch ended by itself.
  void restartDetect() {
    if (_detectHandle != null) return;
    startDetect();
    notifyListeners();
  }

  /// Stops the watch and forgets what it saw, so no later step relies on
  /// an old snapshot.
  Future<void> stopDetect() async {
    final h = _detectHandle, sub = _detectSub;
    _detectHandle = null;
    _detectSub = null;
    detected = const [];
    detectError = null;
    await h?.cancel();
    await sub?.cancel();
  }

  Future<void> checkDriver({bool install = false}) async {
    final d = deviceId;
    if (d == null) return;
    // The answer is for this device: dropped if another is chosen (or a
    // newer check starts) before it comes.
    final gen = ++_driverGen;
    bool current() => gen == _driverGen && deviceId == d;
    driverBusy = true;
    driverError = null;
    driverLogPath = null;
    notifyListeners();
    String? status, detail, logPath;
    ErrorEvent? error;
    try {
      final r = await engine.drivers(device: d, install: install);
      status = r.str('status');
      detail = r.str('detail');
    } on EngineException catch (e) {
      // A failed check or install (declined UAC or password, no pkexec):
      // the notice stays, with the engine's hint.
      status = 'missing';
      detail = e.event.hint ?? e.event.message;
      error = e.event;
      logPath = e.logPath;
    } finally {
      if (current()) {
        driverStatus = status;
        driverDetail = detail;
        driverError = error;
        driverLogPath = logPath;
        driverBusy = false;
        notifyListeners();
      }
    }
  }

  /// Dry run on Review. A change from what was confirmed means the
  /// confirmed install (and its result) no longer applies: a real install
  /// can't be reported, or repeated, as a dry run and the reverse.
  void setDryRun(bool v) {
    if (busy || dryRun == v) return;
    dryRun = v;
    final c = _confirmed;
    if (c != null && c.dry != v) _invalidateFlash();
    notifyListeners();
  }

  void setFlashMode(FlashMode m) {
    if (busy || !allowedModes.contains(m) || flashMode == m) return;
    flashMode = m;
    _invalidateFlash();
    notifyListeners();
  }

  /// Whether Review may start a real install: the image is ready (not
  /// still being got ready), and devices that must already be connected
  /// (not Unisoc, whose tool waits) have been detected.
  bool get canInstallForReal =>
      !imagePreparing && (plan?.connectFirst == false || matchedDevice != null);

  /// Whether "Run again" may repeat the install confirmed on Review: the
  /// same build, mode and dry/real choice.
  bool get canRunAgain {
    final c = _confirmed;
    return c != null && c.job == job && !busy && (c.dry || !imagePreparing);
  }

  /// Repeats exactly what was confirmed on Review (never switches a dry run
  /// to a real install, or one mode or build for another). When that no
  /// longer applies, goes back to Review instead.
  void runAgain() {
    if (busy) return;
    if (!canRunAgain) {
      goTo(WizardStep.review);
      return;
    }
    _startConfirmed();
  }

  /// Review's Install button (after the confirmation dialog): records what
  /// was confirmed, then starts it.
  void install() {
    final j = job;
    if (busy || j == null || (!dryRun && !canInstallForReal)) return;
    _confirmed = FlashConfirmation(j, flashMode, dryRun);
    _advanceTo(WizardStep.install);
    _startConfirmed();
  }

  /// Starts the confirmed install. A real one never starts while the image
  /// is still being got ready (a dry run needs none of it).
  void _startConfirmed() {
    final c = _confirmed;
    if (busy || _shutDown || c == null || c.job != job) return;
    if (!c.dry && imagePreparing) return;
    flashRun.reset();
    flashRun.running = true;
    flashRunDry = c.dry;
    notifyListeners();
    final run = engine.flash(job: c.job, dryRun: c.dry, mode: c.mode);
    _flashHandle = run;
    _follow(
      run,
      flashRun,
      onDone: () {
        if (identical(_flashHandle, run)) _flashHandle = null;
      },
    );
  }

  /// "Switch to full install" after the engine refused an update
  /// (`full_install_needed`): Review again, in full mode, with a new
  /// confirmation. Nothing is started here.
  void switchToFullInstall() {
    if (busy || !allowedModes.contains(FlashMode.full)) return;
    flashMode = FlashMode.full;
    _invalidateFlash();
    goTo(WizardStep.review);
    notifyListeners();
  }

  /// The build, journey or mode changed: the confirmed install and its
  /// result no longer apply, and Review must be passed again.
  void _invalidateFlash([WizardStep back = WizardStep.review]) {
    _confirmed = null;
    if (!flashRun.running) flashRun.reset();
    if (furthest.index > back.index) furthest = back;
  }

  /// Stop on the install screen: stops the install.
  Future<void> cancelFlash() async {
    await _flashHandle?.cancel();
  }

  /// The app is closing: stops the install, build and unlock (waiting for
  /// each engine to be told) and the device watch, and starts nothing new.
  /// Safe to call more than once.
  Future<void> shutdown() async {
    _shutDown = true;
    _spaceDebounce?.cancel();
    final handles = [_flashHandle, _buildHandle, _unlockHandle, _cardHandle];
    await Future.wait([
      for (final h in handles)
        if (h != null) h.cancel(),
      stopDetect(),
      stopDrives(),
      _cancelPrepare(),
    ]);
  }

  /// Lists what can be removed (`clean --dry-run`). Clears the last
  /// clean's result unless [keepResult].
  Future<void> loadCleanItems({bool keepResult = false}) async {
    if (workspace.trim().isEmpty) return;
    if (!keepResult) {
      freedBytes = null;
      cleanError = null;
      cleanRun.reset();
    }
    try {
      final r = await engine.clean(workspace: workspace.trim(), dryRun: true);
      cleanItems = CleanItem.listFrom(r);
    } on EngineException catch (e) {
      cleanItems = const [];
      cleanError ??= e.event;
    }
    notifyListeners();
  }

  void setCleanChoice(String kind, bool v) {
    if (!cleanChoice.containsKey(kind)) return;
    cleanChoice[kind] = v;
    notifyListeners();
  }

  /// Removes exactly [paths] (items from the dry run, `clean --path`), then
  /// lists again. True when the engine removed them; otherwise
  /// [cleanError] says why and [freedBytes] is null.
  Future<bool> cleanPaths(List<String> paths) async {
    if (cleanBusy || workspace.trim().isEmpty || paths.isEmpty) return false;
    cleanBusy = true;
    cleanError = null;
    freedBytes = null;
    cleanRun.reset();
    notifyListeners();
    // Cleaning needs the workspace: a preparation still running stops (the
    // install does any preparation still needed itself).
    if (prepareRun.running) await _cancelPrepare();
    var ok = false;
    try {
      final r = await engine.clean(workspace: workspace.trim(), paths: paths);
      final freed = r.data['freed'];
      freedBytes = freed is num ? freed.toInt() : 0;
      ok = true;
    } on EngineException catch (e) {
      cleanError = e.event;
      cleanRun
        ..error = e.event
        ..logPath = e.logPath;
    } finally {
      cleanBusy = false;
      notifyListeners();
    }
    await loadCleanItems(keepResult: true);
    return ok;
  }

  /// Done's "Free up": the items of the chosen kinds (never backups).
  Future<bool> runClean() => cleanPaths([
    for (final i in freeableItems(keepCurrentImage: false))
      if (cleanChoice[i.kind] ?? false) i.path,
  ]);

  /// Deletes the backup run folders the user picked and confirmed; any
  /// other path is ignored.
  Future<bool> deleteBackups(Iterable<String> paths) {
    final backups = {for (final b in backupItems) b.path};
    return cleanPaths([
      for (final p in paths)
        if (backups.contains(p)) p,
    ]);
  }

  /// "Copy details": the engine's stderr log and [run]'s log.
  String diagnostics([RunState? run]) {
    final b = StringBuffer()
      ..writeln('Thimsy Installer diagnostics')
      ..writeln(
        linux
            ? 'linux card: ${linuxDevice?.id ?? '-'}  '
                  'release: ${linuxCatalog?.release ?? '-'}'
            : 'device: ${deviceId ?? '-'}  profile: ${profileId ?? '-'}',
      )
      ..writeln('host: $host  language: ${engine.language}');
    if (run != null) {
      final logPath = run.logPath;
      if (logPath != null) b.writeln('log file: $logPath');
      b.writeln('\n== run log');
      for (final line in run.log) {
        b.writeln(line);
      }
    }
    b.writeln('\n== engine log (stderr)');
    for (final line in engine.stderrLog) {
      b.writeln(line);
    }
    return b.toString();
  }

  void toggleFirstBoot(int i) {
    firstBootChecks.contains(i)
        ? firstBootChecks.remove(i)
        : firstBootChecks.add(i);
    notifyListeners();
  }

  void clearHostError() {
    hostError = null;
    notifyListeners();
  }

  // =================================================== Linux microSD card

  /// The Device step's choice between Android firmware and a Linux card.
  /// Changing it forgets everything after the Device step.
  Future<void> selectTarget(InstallTarget t) async {
    if (busy || target == t) return;
    target = t;
    final done = _resetFrom(WizardStep.profile);
    _resetCard(drive: false);
    if (t == InstallTarget.linux && linuxCatalog == null) loadLinuxCatalog();
    notifyListeners();
    await done;
  }

  Future<void> loadLinuxCatalog() async {
    final gen = ++_linuxCatalogGen;
    linuxCatalogError = null;
    notifyListeners();
    try {
      final c = await engine.linuxCatalog();
      if (gen != _linuxCatalogGen) return;
      linuxCatalog = c;
    } catch (e) {
      if (gen != _linuxCatalogGen) return;
      linuxCatalogError = e;
    }
    notifyListeners();
  }

  void setLinuxShowAll(bool v) {
    linuxShowAll = v;
    notifyListeners();
  }

  /// Picks a product that can get a card; its variant questions start
  /// unanswered.
  Future<void> selectLinuxProduct(String id) async {
    if (busy || linuxProductId == id) return;
    final product = linuxCatalog?.products.where((p) => p.id == id).firstOrNull;
    if (product == null || !product.installable) return;
    linuxProductId = id;
    variantAnswers.clear();
    await _linuxDeviceChanged();
  }

  /// Answers one of the product's variant questions.
  Future<void> setVariantAnswer(String question, String value) async {
    final product = linuxProduct;
    if (busy || product == null || variantAnswers[question] == value) return;
    final known = product.questions.any(
      (q) => q.id == question && q.answers.any((a) => a.value == value),
    );
    if (!known) return;
    variantAnswers[question] = value;
    await _linuxDeviceChanged();
  }

  /// "Continue" in the untested-device question.
  void acceptUntested() {
    final d = linuxDevice;
    if (d != null) _untestedAccepted.add(d.id);
  }

  Future<void> _linuxDeviceChanged() async {
    final done = _resetFrom(WizardStep.profile);
    _resetCard(drive: false);
    notifyListeners();
    await done;
  }

  /// A new device or target: the plan, the library choice and the card
  /// run no longer apply (and, with [drive], the picked drive).
  void _resetCard({required bool drive}) {
    cardPlan = null;
    cardPlanError = null;
    cardPlanLoading = false;
    _cardPlanGen++;
    _packs.clear();
    if (drive) {
      pickedDrive = null;
      driveLost = false;
    }
    keepLibrary = true;
    final h = _cardHandle;
    _cardHandle = null;
    cardRun.reset();
    h?.cancel();
  }

  /// Steps after [s] must be passed again.
  void _backTo(WizardStep s) {
    if (furthest.index > s.index) furthest = s;
  }

  void startDrives() {
    if (_drivesHandle != null || _shutDown || !linux) return;
    drivesError = null;
    final run = engine.drives(device: linuxDevice?.id, all: drivesShowAll);
    _drivesHandle = run;
    // The watch ended by itself: what it saw is no longer known.
    void ended(ErrorEvent error) {
      if (!identical(_drivesHandle, run)) return;
      final sub = _drivesSub;
      _drivesHandle = null;
      _drivesSub = null;
      drives = const [];
      drivesError = error;
      notifyListeners();
      run.cancel();
      sub?.cancel();
    }

    _drivesSub = run.events.listen(
      (e) {
        if (!identical(_drivesHandle, run)) return;
        if (e is DrivesEvent) {
          _onDrives(e.drives);
        } else if (e is ErrorEvent) {
          ended(e);
        }
      },
      onDone: () => ended(
        const ErrorEvent(code: 'drives_stopped', message: '', local: true),
      ),
    );
  }

  /// "Try again" after the drive watch ended by itself.
  void restartDrives() {
    if (_drivesHandle != null) return;
    startDrives();
    notifyListeners();
  }

  Future<void> stopDrives() async {
    final h = _drivesHandle, sub = _drivesSub;
    _drivesHandle = null;
    _drivesSub = null;
    drives = const [];
    drivesError = null;
    await h?.cancel();
    await sub?.cancel();
  }

  Future<void> setDrivesShowAll(bool v) async {
    if (busy || drivesShowAll == v) return;
    drivesShowAll = v;
    // Hiding the other drives drops a pick among them; it wasn't removed.
    if (!v && pickedDrive?.kind == 'other') {
      pickedDrive = null;
      _backTo(WizardStep.card);
    }
    notifyListeners();
    if (_drivesHandle != null || drivesError != null) {
      await stopDrives();
      startDrives();
      notifyListeners();
    }
  }

  /// A new listing. The pick stays only while the same drive is listed
  /// with the same fingerprint; after a failed write that wiped the card,
  /// the drive the engine described ([driveAfter]) is the same card.
  void _onDrives(List<DriveInfo> list) {
    drives = list;
    final picked = pickedDrive;
    if (picked != null &&
        !list.any(
          (d) => d.id == picked.id && d.fingerprint == picked.fingerprint,
        )) {
      final after = cardRun.failed ? driveAfter : null;
      final rebound = after == null
          ? null
          : list.where(after.matches).firstOrNull;
      if (rebound != null) {
        // The wiped card lists no games drive: a kept one is in
        // [wipedLibrary].
        pickedDrive = rebound;
      } else if (!cardRun.running) {
        // While the engine writes the card the listing sees it unmounted
        // or wiped; the run itself says how that went.
        pickedDrive = null;
        keepLibrary = true;
        // A finished card was simply ejected: nothing to choose again.
        if (!cardRun.ok) {
          driveLost = true;
          _backTo(WizardStep.card);
        }
      }
    }
    notifyListeners();
  }

  /// Picks a listed drive the engine doesn't refuse. A games drive wiped
  /// from this card's table is still remembered ([wipedLibrary]).
  void selectDrive(String id) {
    if (busy) return;
    final d = drives.where((x) => x.id == id).firstOrNull;
    if (d == null || d.refused != null) return;
    final picked = pickedDrive;
    if (picked != null &&
        picked.id == d.id &&
        picked.fingerprint == d.fingerprint) {
      return;
    }
    pickedDrive = d;
    driveLost = false;
    keepLibrary = true;
    final h = _cardHandle;
    _cardHandle = null;
    cardRun.reset();
    h?.cancel();
    _backTo(WizardStep.card);
    notifyListeners();
  }

  /// The kept copy's folder (`--keep-in`), when one is kept.
  String? get _keepIn =>
      keepCopy && workspace.trim().isNotEmpty ? workspace.trim() : null;

  /// `card-plan` for the chosen device, packs and kept copy.
  Future<void> loadCardPlan() async {
    final dev = linuxDevice;
    if (dev == null) return;
    final gen = ++_cardPlanGen;
    cardPlanLoading = true;
    cardPlanError = null;
    notifyListeners();
    try {
      final p = await engine.cardPlan(
        device: dev.id,
        packs: _packs.toList()..sort(),
        keepIn: _keepIn,
      );
      if (gen != _cardPlanGen || linuxDevice?.id != dev.id) return;
      cardPlan = p;
    } catch (e) {
      if (gen != _cardPlanGen) return;
      cardPlanError = e;
    }
    cardPlanLoading = false;
    notifyListeners();
  }

  /// Asks for a pack, or not. A default pack is always on the card.
  void setPack(String id, bool on) {
    final pack = cardPlan?.packs.where((p) => p.id == id).firstOrNull;
    if (busy || pack == null || pack.defaultOn) return;
    if (on ? !_packs.add(id) : !_packs.remove(id)) return;
    _backTo(WizardStep.contents);
    loadCardPlan();
  }

  void setKeepCopy(bool v) {
    if (busy || keepCopy == v) return;
    keepCopy = v;
    _backTo(WizardStep.contents);
    loadCardPlan();
  }

  void setKeepLibrary(bool v) {
    if (busy || keepLibrary == v) return;
    keepLibrary = v;
    notifyListeners();
  }

  void setVerifyCard(bool v) {
    if (busy || verifyCard == v) return;
    verifyCard = v;
    notifyListeners();
  }

  void setCardDryRun(bool v) {
    if (busy || cardDryRun == v) return;
    cardDryRun = v;
    notifyListeners();
  }

  /// Whether Review's Write may start: the picked card is still listed as
  /// it was, and the plan is for a device that can get a card.
  bool get canWriteCard {
    final d = drive;
    return !busy &&
        d != null &&
        d.refused == null &&
        linuxDevice != null &&
        (cardPlan?.installable ?? false);
  }

  /// Review's Write (after its confirmation): writes the card, or with
  /// [cardDryRun] only checks and shows the plan.
  void writeCard() {
    final dev = linuxDevice, d = drive;
    if (_shutDown || !canWriteCard || dev == null || d == null) return;
    final keep = cardLibrary == null ? null : keepLibrary;
    final keepIn = _keepIn;
    cardRun.reset();
    cardRun.running = true;
    cardRunDry = cardDryRun;
    cardRunKeep = keep;
    cardRunKeepIn = keepIn;
    _cardRunDrive = d;
    _advanceTo(WizardStep.write);
    final run = engine.cardWrite(
      device: dev.id,
      drive: d.path,
      fingerprint: d.fingerprint,
      keepLibrary: keep,
      packs: packs.toList()..sort(),
      keepIn: keepIn,
      verify: verifyCard,
      dryRun: cardRunDry,
    );
    _cardHandle = run;
    _follow(
      run,
      cardRun,
      onDone: () {
        if (!identical(_cardHandle, run)) return;
        _cardHandle = null;
        _cardRunEnded();
      },
    );
  }

  /// A card write ended: it worked, failed or was stopped.
  void _cardRunEnded() {
    final written = _cardRunDrive;
    final library = written?.library;
    if (written != null && !cardRunDry) {
      if (cardRun.ok) {
        // The card is written again: no wiped games drive to warn about.
        if (_wipedLibrary?.matches(written) ?? false) _wipedLibrary = null;
      } else if (cardRunKeep == true &&
          library != null &&
          cardRun.stages.any((st) => _cardWritingStages.contains(st.stage))) {
        // From the `probe` stage the card has no partition table: the
        // games drive is still on it, but the next write can't keep it.
        _wipedLibrary = _WipedLibrary(
          written.path,
          written.serial,
          written.bytes,
          library,
        );
      }
    }
    // `drives --watch` prints a listing only when it changes: the one with
    // the wiped card came while the write ran, when the pick couldn't be
    // rebound yet. Check the pick against it now. A watch that ended
    // meanwhile starts again, and its first listing does the check.
    if (_drivesHandle != null) {
      _onDrives(drives);
    } else if (drivesError != null &&
        cardRun.failed &&
        _driveSteps.contains(step)) {
      restartDrives();
    }
  }

  /// Stop on the write step.
  Future<void> cancelCardWrite() async {
    await _cardHandle?.cancel();
  }

  /// Done's "Write another card": the card step again, with the same
  /// device and options.
  void writeAnother() {
    if (busy) return;
    pickedDrive = null;
    driveLost = false;
    keepLibrary = true;
    _cardHandle = null;
    cardRun.reset();
    furthest = WizardStep.card;
    _enter(WizardStep.card);
  }

  /// Folds [run]'s events into [state] until [state] is reset (the run was
  /// replaced or abandoned); later events are dropped.
  void _follow(EngineRun run, RunState state, {VoidCallback? onDone}) {
    final generation = state.generation;
    bool current() => state.generation == generation;
    run.events.listen(
      (e) {
        if (!current()) return;
        state.apply(e);
        // The background preparation never interrupts with a dialog: the
        // install repeats anything that failed and reports it there.
        if (identical(state, prepareRun)) {
          notifyListeners();
          return;
        }
        // A card write's unsupported_host (a Linux computer without
        // UDisks2) is no Windows question: its error notice says why.
        if (e is ErrorEvent &&
            e.code == 'unsupported_host' &&
            !identical(state, cardRun)) {
          hostError = e;
        }
        if (e is ErrorEvent && e.code == 'not_enough_space') {
          spaceProblem = SpaceProblem(
            identical(state, flashRun)
                ? SpaceProblemKind.flash
                : identical(state, cardRun)
                ? SpaceProblemKind.card
                : SpaceProblemKind.build,
            message: e.hint ?? e.message,
            details: e.message,
            logPath: state.logPath,
          );
        }
        notifyListeners();
      },
      onDone: () {
        if (current()) state.running = false;
        onDone?.call();
        notifyListeners();
      },
    );
  }

  // ----------------------------------------------------------- navigation

  /// Steps skipped when only building and exporting.
  static const _flashSteps = {
    WizardStep.backup,
    WizardStep.unlock,
    WizardStep.connect,
    WizardStep.review,
    WizardStep.install,
    WizardStep.firstBoot,
  };

  /// Unisoc devices have no Connect step: their flash tool must already be
  /// waiting when the device enters download mode (it lasts seconds), so
  /// they're connected after Install starts, where the Install page says
  /// how. The flash installs the Windows driver itself; Review offers the
  /// Linux device rule.
  bool isSkipped(WizardStep s) {
    if (linux) return !_linuxSteps.contains(s);
    if (_cardSteps.contains(s)) return true;
    return (exportOnly &&
            (_flashSteps.contains(s) || s == WizardStep.journey)) ||
        (s == WizardStep.unlock &&
            ((unlockRoute == 'none' && plan != null) ||
                journey?.unlock == false)) ||
        (s == WizardStep.connect && plan?.connectFirst == false);
  }

  /// The steps of the Linux card flow.
  static const _linuxSteps = {
    WizardStep.device,
    WizardStep.card,
    WizardStep.contents,
    WizardStep.review,
    WizardStep.write,
    WizardStep.done,
  };

  /// The steps only the Linux card flow has.
  static const _cardSteps = {
    WizardStep.card,
    WizardStep.contents,
    WizardStep.write,
  };

  bool canProceed(WizardStep s) {
    switch (s) {
      case WizardStep.device:
        return linux ? (linuxDevice?.installable ?? false) : device != null;
      case WizardStep.profile:
        return plan?.available ?? false;
      case WizardStep.journey:
        return journey != null;
      case WizardStep.build:
        return buildCurrent;
      case WizardStep.backup:
        return backedUp;
      case WizardStep.unlock:
        return switch (unlockRoute) {
          'automated' => unlockRun.ok || unlockConfirmed,
          'guided' => unlockConfirmed,
          _ => true,
        };
      case WizardStep.connect:
        return matchedDevice != null || dryRun;
      case WizardStep.card:
        final d = drive;
        return d != null && d.refused == null;
      case WizardStep.contents:
        final p = cardPlan;
        return p != null &&
            p.installable &&
            !cardPlanLoading &&
            (!keepCopy || p.space != null);
      case WizardStep.review:
        return false; // Install button instead
      case WizardStep.install:
        // A dry run wrote nothing: there's no installed Thimsy to go on to.
        return flashRun.ok && !flashRunDry;
      case WizardStep.write:
        // A dry run wrote nothing: there's no card to go on with.
        return cardRun.ok && !cardRunDry;
      case WizardStep.firstBoot:
        return true;
      case WizardStep.done:
        return false;
    }
  }

  /// Generic Next (the device step uses [deviceNext]).
  void next() {
    if (busy || !canProceed(step)) return;
    // A kept copy needs room on this computer: the space dialog, as for a
    // build, before going on.
    if (step == WizardStep.contents && keepCopy) {
      final sp = cardPlan?.space;
      if (sp != null && !sp.ok) {
        spaceProblem = SpaceProblem(
          SpaceProblemKind.card,
          need: sp.need,
          free: sp.free,
          reason: sp.reason,
        );
        notifyListeners();
        return;
      }
    }
    var i = step.index + 1;
    while (i < WizardStep.values.length && isSkipped(WizardStep.values[i])) {
      i++;
    }
    if (i < WizardStep.values.length) _advanceTo(WizardStep.values[i]);
  }

  void back() {
    var i = step.index - 1;
    while (i > 0 && isSkipped(WizardStep.values[i])) {
      i--;
    }
    if (i >= 0) goTo(WizardStep.values[i]);
  }

  /// Steps can't be changed while a build or install runs.
  bool canGoTo(WizardStep s) =>
      !busy && s.index <= furthest.index && !isSkipped(s);

  void goTo(WizardStep s) {
    if (!canGoTo(s)) return;
    _enter(s);
  }

  void _advanceTo(WizardStep s) {
    if (s.index > furthest.index) furthest = s;
    _enter(s);
  }

  /// Steps that watch for the device: Review keeps watching, so what it
  /// shows (and allows) is what's connected now.
  static const _detectSteps = {WizardStep.connect, WizardStep.review};

  void _enter(WizardStep s) {
    final leaving = step;
    step = s;
    if (_detectSteps.contains(leaving) && !_detectSteps.contains(s)) {
      stopDetect();
    }
    if (_detectSteps.contains(s) && !linux) startDetect();
    if (_driveSteps.contains(leaving) && !_driveSteps.contains(s)) {
      stopDrives();
    }
    if (_driveSteps.contains(s) && linux) startDrives();
    if (s == WizardStep.profile && plans.isEmpty) loadPlans();
    if (s == WizardStep.build && space == null && workspace.isNotEmpty) {
      checkSpace();
    }
    if (s == WizardStep.contents && cardPlan == null && !cardPlanLoading) {
      loadCardPlan();
    }
    // A Linux card leaves files on this computer only when a copy was kept.
    if (s == WizardStep.done && (!linux || cardCopyKept)) loadCleanItems();
    notifyListeners();
  }

  /// Forget progress from [s] on (a different device or profile was
  /// picked). Stops and waits for anything still running for the old
  /// selection; their remaining events are ignored.
  Future<void> _resetFrom(WizardStep s) async {
    _selection++;
    if (furthest.index >= s.index) furthest = WizardStep.values[s.index - 1];
    if (s.index <= WizardStep.profile.index) journeyId = null;
    if (s.index <= WizardStep.build.index) {
      buildRun.reset();
      _builtDevice = _builtProfile = null;
      space = null;
    }
    backedUp = false;
    unlockConfirmed = false;
    unlockRun.reset();
    flashRun.reset();
    _confirmed = null;
    firstBootChecks.clear();
    final handles = [_buildHandle, _flashHandle, _unlockHandle];
    _buildHandle = _flashHandle = _unlockHandle = null;
    await Future.wait([
      for (final h in handles)
        if (h != null) h.cancel(),
      stopDetect(),
      stopDrives(),
      _cancelPrepare(),
    ]);
  }

  @override
  void dispose() {
    shutdown();
    super.dispose();
  }
}
