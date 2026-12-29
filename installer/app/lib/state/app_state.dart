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

/// The walkthrough steps, in order.
enum WizardStep {
  device,

  /// Thimsy Linux boot-card job (only for `linux: true` devices; the
  /// flashing steps below are skipped for them, and this step is skipped
  /// for every other device).
  linuxCard,
  profile,
  journey,
  build,
  backup,
  unlock,
  connect,
  review,
  install,
  firstBoot,
  done,
}

/// Progress of one streaming engine command (build, unlock, flash).
class RunState {
  bool running = false;
  String? stage;
  String? stageTitle;
  double? fraction;
  String? label;
  PromptEvent? prompt;
  ErrorEvent? error;
  ResultEvent? result;
  final List<String> log = [];

  /// The engine's log file for this run (`log_file`), when it wrote one.
  String? logPath;

  /// Bumped by [reset]: events from a run started before the reset (one
  /// that was replaced or abandoned) are ignored.
  int generation = 0;

  bool get ok => result?.ok == true;
  bool get failed => result != null && !result!.ok;

  void reset() {
    generation++;
    running = false;
    stage = stageTitle = label = null;
    fraction = null;
    prompt = null;
    error = null;
    result = null;
    logPath = null;
    log.clear();
  }

  /// Folds one event into the state.
  void apply(EngineEvent e) {
    switch (e) {
      case StageEvent():
        stage = e.stage;
        stageTitle = e.title;
        fraction = null;
        label = null;
        prompt = null;
        log.add('— ${e.title}');
      case ProgressEvent():
        fraction = e.fraction;
        label = e.label;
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

/// Where a not-enough-space problem came from.
enum SpaceProblemKind { build, flash }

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

  /// Called with the locale the window is shown in. Passes it to the
  /// engine as `--lang` and re-fetches engine text in the new language.
  void useEffectiveLocale(Locale l) {
    final code = languageForLocale(l).code;
    if (engine.language == code) return;
    engine.language = code;
    if (catalog != null) scheduleMicrotask(_reloadTranslated);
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
      if (!worksHereOnly || (d.supported && d.worksOn(host))) d,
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

  /// Bumped by each [checkSpace], and when the device, profile or workspace
  /// changes: only the latest check writes the three below.
  int _spaceGen = 0;
  bool spaceChecking = false;
  Object? spaceError;
  Timer? _spaceDebounce;

  /// Set when there isn't enough room; the shell shows the dialog.
  SpaceProblem? spaceProblem;

  final RunState buildRun = RunState();
  EngineRun? _buildHandle;

  /// The device and profile the current [buildRun] was started for, and
  /// the package files it was given.
  String? _builtDevice, _builtProfile;
  List<String> _builtImports = const [];

  /// The answer the last [startBuild] was given, for [recheckSpace].
  PackageChoice _package = PackageChoice.ask;

  /// The engine's question, when the last build ended with it: the server
  /// has a newer package than the one downloaded earlier. Answered with
  /// [startBuild].
  ErrorEvent? get newerPackage {
    final e = buildRun.error;
    final asked = !buildRun.running && e?.code == 'newer_package';
    return asked ? e : null;
  }

  /// The question was about another workspace's package, or about
  /// downloading one when files are used now.
  void _dropNewerPackage() {
    if (newerPackage != null) buildRun.reset();
  }

  /// Bumped whenever the device or profile changes, so work started for
  /// the old selection (a space check before a build) doesn't carry on.
  int _selection = 0;

  /// The build finished and is for the device, profile and package chosen
  /// now.
  bool get buildCurrent =>
      buildRun.ok &&
      _builtDevice == deviceId &&
      _builtProfile == profileId &&
      listEquals(_builtImports, imports);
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

  /// Replacing another maker's USB driver (`other_driver`), which the user
  /// agreed to on the install screen. Forgotten when an install starts.
  final RunState driverRun = RunState();
  EngineRun? _driverHandle;

  /// Set by [install]; cleared when the build, journey or mode changes.
  FlashConfirmation? _confirmed;

  // --------------------------------------------------------------- prepare
  /// Getting the build ready to install (`prepare`: the image checked, the
  /// partitions unpacked), started in the background as soon as the build
  /// finishes. Review's Install waits for it; the install then goes
  /// straight to asking for the device.
  final RunState prepareRun = RunState();
  EngineRun? _prepareHandle;

  /// The last stop of a preparation, done once its engine has exited.
  Future<void>? _prepareStop;

  /// The build [prepareRun] is for.
  String? _preparedJob;

  /// [prepareRun] is for the current build.
  bool get preparingCurrent => _preparedJob != null && _preparedJob == job;

  /// The current build is still being got ready: a real install can't
  /// start until that ends (whether or not it worked: the install does any
  /// preparation still needed itself, and reports any problem).
  bool get imagePreparing => preparingCurrent && prepareRun.running;

  /// A build, unlock or install is running (or waiting to start), or space
  /// is being freed: the selection and the step rail are locked until it
  /// ends.
  bool get busy =>
      buildRun.running ||
      flashRun.running ||
      driverRun.running ||
      unlockRun.running ||
      cardRun.running ||
      storageRun.running ||
      preseedBusy ||
      cleanBusy;

  /// Set by [shutdown]: the app is closing, nothing new starts.
  bool _shutDown = false;

  /// A real install is past its checks and writing (or about to write) the
  /// device: stopping now needs a confirmation.
  bool get stopNeedsConfirmation =>
      (flashRun.running &&
          !flashRunDry &&
          _writingStages.contains(flashRun.stage)) ||
      (cardRun.running && !cardRunDry);

  /// Stages of the engine's `flash` (docs/engine-protocol.md) where the
  /// device is connected and being installed. Before them
  /// (checks, preparing, waiting for the device) nothing has been written,
  /// so stopping needs no confirmation.
  static const _writingStages = {'flash', 'verify', 'reboot'};

  // ------------------------------------------------------------ linux card
  /// The preseed profile chosen for a Linux device: one of its
  /// `linux_profiles`, never a catalog profile (those are Android plans).
  String? linuxProfileId;

  /// Boot-card inputs. [cardConfirmSize] is the exact drive size in
  /// bytes the user typed/confirmed; the engine refuses any other size.
  /// [cardImage] is built for one device, so another device clears it.
  String cardImage = '';
  String cardDrive = '';
  String cardConfirmSize = '';

  /// The user ticked "erase everything on this drive". Any input change
  /// unticks it and drops the check below.
  bool cardEraseConfirmed = false;
  final RunState cardRun = RunState();
  EngineRun? _cardHandle;

  /// Whether [cardRun] is (or was) the dry-run check, not a real write.
  bool cardRunDry = true;

  /// The exact inputs the last successful dry-run check approved. A real
  /// write may only repeat these; changing any input clears them.
  String? _checkedCardKey;

  /// The drive identity (`drive_serial`) that check reported, or null
  /// when it reported none. The write repeats it (`--confirm-serial`,
  /// empty for none), so the engine refuses a same-size card swapped
  /// in at the same path since the check: the approval binds to the
  /// drive, not only its path and size.
  String? _checkedCardSerial;

  /// The disk's sequence number (`drive_seq`) that check reported, repeated
  /// the same way (`--confirm-seq`): a USB reader has one serial, or none,
  /// for every card, and only this tells that the card was changed.
  String? _checkedCardSeq;

  /// The image hash (`image_sha256`) that check reported: the engine
  /// always hashes the image it checked, pinned or not, so this is
  /// set by every passed check. The write repeats it
  /// (`--expect-sha256`), so an image file swapped since the check is
  /// refused before anything is erased.
  String? _checkedImageSha;

  /// Digits in groups, as GNOME Disks shows a drive's size and people paste
  /// it: `31,914,983,424`, with a point, space or apostrophe in other
  /// languages, and in twos in India.
  static final _groupedDigits = RegExp(
    r"^\d{1,3}(?:[.,'’\s]\d{2,3})*[.,'’\s]\d{3}$",
  );

  /// [cardConfirmSize] as a number; null when it isn't one. A size read
  /// wrongly erases nothing: the engine compares it with the drive's.
  int? get cardConfirmBytes {
    var text = cardConfirmSize.trim();
    if (_groupedDigits.hasMatch(text)) {
      text = text.replaceAll(RegExp(r'\D'), '');
    }
    if (!RegExp(r'^\d+$').hasMatch(text)) return null;
    final v = int.tryParse(text);
    return (v != null && v > 0) ? v : null;
  }

  String get _cardKey =>
      '$deviceId\n${cardImage.trim()}\n${cardDrive.trim()}\n$cardConfirmBytes';

  bool get cardInputsReady =>
      device?.linux == true &&
      cardImage.trim().isNotEmpty &&
      cardDrive.trim().isNotEmpty &&
      cardConfirmBytes != null;

  /// The dry-run check passed for exactly the inputs shown now.
  bool get cardChecked => cardInputsReady && _checkedCardKey == _cardKey;

  /// A real write may start: checked inputs, erase confirmed, not busy.
  bool get canWriteCard => cardChecked && cardEraseConfirmed && !busy;

  /// Whether the check reported a drive serial. Even when it did, the
  /// serial may be the USB reader's rather than the card's (the usual
  /// Linux path), so the screen warns either way not to swap cards
  /// between the check and the write.
  bool get checkedCardSerialReported =>
      _checkedCardSerial != null && _checkedCardSerial!.isNotEmpty;

  /// Prepare storage inputs (mounted folders; the optional three may be
  /// left empty). Changing any of them drops the last report, so a
  /// preview is never read as belonging to other folders.
  String storageRoot = '';
  String storagePackins = '';
  String storageRoms = '';
  String storageBios = '';
  final RunState storageRun = RunState();
  EngineRun? _storageHandle;
  bool storageRunDry = true;

  /// The exact folders the last successful preview reported on. A real
  /// Prepare may only repeat those, so it never writes into a folder
  /// the user hasn't seen the report for.
  String? _previewedStorageKey;

  /// The mounted root's identity (`root_id`) that preview reported, or
  /// null when it reported none. The real run repeats it
  /// (`--confirm-root-id`, empty for none), so a different card
  /// mounted at the same path since the preview is refused.
  String? _previewedStorageRootId;

  String get _storageKey =>
      '$storageRoot\n$storagePackins\n$storageRoms\n$storageBios';

  bool get storagePreviewed =>
      storageRoot.trim().isNotEmpty && _previewedStorageKey == _storageKey;

  bool get canPrepareStorage => storagePreviewed && !busy;

  /// How many files the last real Prepare could not copy: the card is not
  /// complete, though the job ran to its end.
  int get storageNotCopied {
    if (storageRunDry) return 0;
    final failed = storageRun.result?.data['failed'];
    return failed is List ? failed.length : 0;
  }

  /// Whether the last install backed up a partition that was blank on the
  /// device: an older backup may be the only one that holds anything.
  bool get backupBlank {
    final blank = flashRun.result?.data['blank_backups'];
    return blank is List && blank.isNotEmpty;
  }

  /// Whether the preview reported a root identity. When it did not,
  /// preparing binds only to "still no identity", so a different card
  /// mounted at the same path would not be refused; the screen warns
  /// not to swap cards between the preview and preparing.
  bool get previewedStorageRootIdReported =>
      _previewedStorageRootId != null && _previewedStorageRootId!.isNotEmpty;

  /// Preseed inputs: the mounted data root and the replace choice.
  String preseedRoot = '';
  bool preseedForce = false;
  bool preseedBusy = false;
  Future<void>? _preseedFuture;

  /// How long closing the app waits for a preseed (one small file) before it
  /// gives up on a card that no longer answers.
  static const preseedCloseWait = Duration(seconds: 10);
  ResultEvent? preseedResult;
  ErrorEvent? preseedError;
  String? preseedLogPath;

  /// A real (not dry-run) Linux job finished: the card is written, the
  /// storage prepared, or the preseed placed. Next may go to Done.
  bool get linuxJobDone =>
      (cardRun.ok && !cardRunDry) ||
      (storageRun.ok && !storageRunDry) ||
      preseedResult?.ok == true;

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

  /// The workspace is being listed: until then [cleanItems] is an older
  /// list, or none, and nothing is removed by it.
  bool cleanLoading = false;
  int _cleanGen = 0;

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

  /// Set when the engine says this computer can't install the device; the
  /// shell shows the needs-Windows dialog and clears it.
  ErrorEvent? hostError;

  // ============================================================== actions

  Future<void> loadCatalog() async {
    catalogError = null;
    notifyListeners();
    try {
      String language;
      do {
        language = engine.language;
        catalog = await engine.catalog();
        // Another language was chosen meanwhile: this list is in the old one.
      } while (engine.language != language && !_shutDown);
    } catch (e) {
      // A failed reload (for another language) keeps the list on screen.
      if (catalog == null) catalogError = e;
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
    linuxProfileId = device?.linuxProfiles.firstOrNull;
    cardImage = '';
    final done = _resetFrom(WizardStep.linuxCard);
    notifyListeners();
    await done;
  }

  /// Next on the device step. Returns [DeviceNext.needsWindows] when this
  /// computer can't install the device; the UI then offers export.
  DeviceNext deviceNext() {
    final d = device;
    if (d == null) return DeviceNext.nothingSelected;
    // A Linux boot-card device goes to its own step on any host: card
    // writing itself is Linux-host only for now (the step says so), but
    // Prepare storage and the preseed work on mounted folders anywhere.
    if (d.linux) {
      exportOnly = false;
      linuxProfileId ??= d.linuxProfiles.firstOrNull;
      _advanceTo(WizardStep.linuxCard);
      return DeviceNext.proceeded;
    }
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
    // A failed reload keeps this device's plans: steps past Profile need
    // the chosen one.
    if (error == null || plans.isEmpty) {
      plans
        ..clear()
        ..addAll(loaded);
    }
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
    if (v.trim() != workspace.trim()) {
      cleanItems = null;
      cleanLoading = false;
      _cleanGen++;
      _dropNewerPackage();
    }
    workspace = v;
    _dropSpace();
    notifyListeners();
    _spaceDebounce?.cancel();
    if (v.trim().isEmpty) return;
    _spaceDebounce = Timer(
      const Duration(milliseconds: 400),
      () => checkSpace(),
    );
  }

  void setDeleteDownloads(bool v) {
    deleteDownloads = v;
    notifyListeners();
    if (workspace.trim().isNotEmpty) checkSpace();
  }

  /// Forgets the last space check, and ignores one still running.
  void _dropSpace() {
    _spaceGen++;
    space = null;
    spaceChecking = false;
    spaceError = null;
  }

  /// Runs `space` for the current workspace. Returns null on failure.
  Future<SpaceInfo?> checkSpace() async {
    final d = deviceId, p = profileId, w = workspace.trim();
    if (d == null || p == null || w.isEmpty) return null;
    final gen = ++_spaceGen;
    spaceChecking = true;
    spaceError = null;
    notifyListeners();
    try {
      final info = await engine.space(
        device: d,
        profile: p,
        workspace: w,
        imports: imports,
        deleteDownloads: deleteDownloads,
      );
      if (gen == _spaceGen) space = info;
      return info;
    } catch (e) {
      if (gen == _spaceGen) spaceError = e;
      return null;
    } finally {
      if (gen == _spaceGen) {
        spaceChecking = false;
        notifyListeners();
      }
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
    if (problem == null) return;
    spaceProblem = null;
    notifyListeners();
    if (problem.kind == SpaceProblemKind.flash) {
      // Only the install the user confirmed, in its mode (dry or real).
      if (canRunAgain) {
        _startConfirmed();
      } else {
        goTo(WizardStep.review);
      }
    } else {
      await startBuild(package: _package);
    }
  }

  /// Switches back to downloading. (Choosing files goes through
  /// [setImportFiles].)
  void useDownload() {
    if (imageSource == ImageSource.download) return;
    imageSource = ImageSource.download;
    _importsChanged();
  }

  /// The picked files changed what the build downloads: check again. A
  /// finished build from another package is not the one to install.
  void _importsChanged() {
    if (buildRun.ok && !buildCurrent) _invalidateFlash(WizardStep.build);
    _dropNewerPackage();
    notifyListeners();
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
    _importsChanged();
  }

  /// Checks free space first; never starts the build without room. [package]
  /// is the answer to [newerPackage], for this build only.
  Future<void> startBuild({PackageChoice package = PackageChoice.ask}) async {
    if (busy || _shutDown || deviceId == null || profileId == null) return;
    if (workspace.trim().isEmpty || !imageSourceReady) return;
    _package = package;
    final d = deviceId!, p = profileId!, sel = _selection;
    final w = workspace.trim(), files = imports, delete = deleteDownloads;
    // The folder, the package or the delete option changed meanwhile: what
    // is shown now was not asked to be built.
    bool changed() =>
        workspace.trim() != w ||
        !listEquals(imports, files) ||
        deleteDownloads != delete;
    _spaceDebounce?.cancel();
    final info = await checkSpace();
    // The device or profile changed (or a build started) while checking.
    if (sel != _selection || deviceId != d || profileId != p || busy) return;
    if (_shutDown || changed() || info == null) return;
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
    // That can take seconds. A finished build still counts when none starts
    // here: the install does the preparation that was stopped.
    if (sel != _selection || busy || _shutDown || changed()) return;
    buildRun.reset();
    buildRun.running = true;
    _builtDevice = d;
    _builtProfile = p;
    _builtImports = files;
    notifyListeners();
    final run = engine.build(
      device: d,
      profile: p,
      workspace: w,
      imports: files,
      deleteDownloads: delete,
      package: package,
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
  /// builds (export only, or it can't install this device), or something
  /// else already uses the workspace (an install does its own preparing).
  void _startPrepare() {
    final j = job;
    if (j == null || busy || _shutDown || exportOnly || onAndroid) return;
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
  /// is free; also when an earlier call is still stopping it).
  Future<void> _cancelPrepare() async {
    final h = _prepareHandle;
    _prepareHandle = null;
    _preparedJob = null;
    prepareRun.reset();
    if (h != null) _prepareStop = h.cancel();
    await _prepareStop;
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
    // An install still waiting for its password keeps its own answer.
    if (checksDriver && deviceId != null && !driverBusy) checkDriver();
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
    driverRun.reset();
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

  /// The user's yes to replacing another maker's USB driver, after an
  /// install that stopped for it.
  void replaceDriver() {
    final d = deviceId;
    if (busy || _shutDown || d == null) return;
    if (flashRun.error?.code != 'other_driver') return;
    driverRun.reset();
    driverRun.running = true;
    notifyListeners();
    final run = engine.replaceDriver(device: d);
    _driverHandle = run;
    _follow(
      run,
      driverRun,
      onDone: () {
        if (identical(_driverHandle, run)) _driverHandle = null;
      },
    );
  }

  /// The build, journey or mode changed: the confirmed install and its
  /// result no longer apply, and Review must be passed again.
  void _invalidateFlash([WizardStep back = WizardStep.review]) {
    _confirmed = null;
    if (!flashRun.running) flashRun.reset();
    if (!driverRun.running) driverRun.reset();
    if (furthest.index > back.index) furthest = back;
  }

  /// Stop on the install screen: stops the install, or replacing the
  /// driver.
  Future<void> cancelFlash() async {
    await _driverHandle?.cancel();
    await _flashHandle?.cancel();
  }

  // ------------------------------------------------------- linux card jobs

  void selectLinuxProfile(String id) {
    if (busy || !(device?.linuxProfiles.contains(id) ?? false)) return;
    if (linuxProfileId == id) return;
    linuxProfileId = id;
    preseedForce = false;
    preseedResult = null;
    preseedError = null;
    _linuxJobInvalidated();
    notifyListeners();
  }

  /// A boot-card input changed: the check and the erase confirmation no
  /// longer describe what is shown, so both are dropped.
  /// An input change invalidated the last finished job: Done is no
  /// longer reachable from the rail until a job finishes again.
  void _linuxJobInvalidated() {
    if (!linuxJobDone && furthest.index > WizardStep.linuxCard.index) {
      furthest = WizardStep.linuxCard;
    }
  }

  /// The check and the erase tick are spent: writing needs both again.
  void _dropCardApproval() {
    _checkedCardKey = null;
    _checkedCardSerial = null;
    _checkedCardSeq = null;
    _checkedImageSha = null;
    cardEraseConfirmed = false;
  }

  void _cardInputsChanged() {
    _dropCardApproval();
    if (!cardRun.running) cardRun.reset();
    _linuxJobInvalidated();
  }

  void setCardImage(String v) {
    if (busy || cardImage == v) return;
    cardImage = v;
    _cardInputsChanged();
    notifyListeners();
  }

  void setCardDrive(String v) {
    if (busy || cardDrive == v) return;
    cardDrive = v;
    _cardInputsChanged();
    notifyListeners();
  }

  void setCardConfirmSize(String v) {
    if (busy || cardConfirmSize == v) return;
    cardConfirmSize = v;
    _cardInputsChanged();
    notifyListeners();
  }

  /// The erase tick can only be set once the check has passed for the
  /// exact drive and size shown.
  void setCardEraseConfirmed(bool v) {
    if (busy || (v && !cardChecked)) return;
    cardEraseConfirmed = v;
    notifyListeners();
  }

  /// The dry-run check: every pre-write refusal (protected drive, wrong
  /// size, too small, foreign image) without writing anything.
  void checkCard() => _startCard(dryRun: true);

  /// The real write. Only the checked inputs, only after the erase
  /// confirmation; never a repeat of a check as a write by accident.
  void writeCard() {
    if (!canWriteCard) return;
    _startCard(dryRun: false);
  }

  void _startCard({required bool dryRun}) {
    final d = deviceId, size = cardConfirmBytes;
    if (busy || _shutDown || !cardInputsReady || d == null || size == null) {
      return;
    }
    final key = _cardKey;
    // The write repeats the checked drive's serial and sequence number
    // (empty when the check reported none); the check itself binds to
    // nothing.
    final confirmSerial = dryRun ? null : (_checkedCardSerial ?? '');
    final confirmSeq = dryRun ? null : (_checkedCardSeq ?? '');
    // The write is bound to the image the check hashed. A check that
    // reported no hash approves nothing (below), so this is only a
    // guard: never start a write that would omit --expect-sha256 and
    // run unbound.
    if (!dryRun && (_checkedImageSha == null || _checkedImageSha!.isEmpty)) {
      return;
    }
    final expectSha256 = dryRun ? null : _checkedImageSha;
    // Every run spends the approval: a failed/cancelled re-check or a
    // finished write leaves nothing writable until a fresh check passes
    // and the erase is ticked again.
    _dropCardApproval();
    cardRun.reset();
    _linuxJobInvalidated();
    cardRun.running = true;
    cardRunDry = dryRun;
    notifyListeners();
    final run = engine.sdcardWrite(
      device: d,
      image: cardImage.trim(),
      drive: cardDrive.trim(),
      confirmSize: size,
      dryRun: dryRun,
      confirmSerial: confirmSerial,
      confirmSeq: confirmSeq,
      expectSha256: expectSha256,
    );
    _cardHandle = run;
    _follow(
      run,
      cardRun,
      onDone: () {
        if (identical(_cardHandle, run)) _cardHandle = null;
        // Only a check that passed for the inputs still shown approves
        // the erase tick; a failed or stale check approves nothing.
        // The approval carries the checked drive's serial, so the
        // write is bound to that drive, not just its path and size.
        if (dryRun && cardRun.ok && _cardKey == key) {
          final sha = cardRun.result?.str('image_sha256');
          if (sha == null || sha.isEmpty) {
            // The dry run always hashes the image it checked, so a
            // check with no hash is not one this app can bind a write
            // to: it approves nothing, and says why, instead of the
            // write silently omitting --expect-sha256.
            cardRun.error = const ErrorEvent(
              code: 'check_no_hash',
              message: 'the check reported no image_sha256',
              local: true,
            );
          } else {
            _checkedCardKey = key;
            _checkedCardSerial = cardRun.result?.str('drive_serial');
            _checkedCardSeq = cardRun.result?.str('drive_seq');
            _checkedImageSha = sha;
          }
        }
        notifyListeners();
      },
    );
  }

  Future<void> cancelCard() async {
    await _cardHandle?.cancel();
  }

  void _storageInputsChanged() {
    _previewedStorageKey = null;
    _previewedStorageRootId = null;
    if (!storageRun.running) storageRun.reset();
    _linuxJobInvalidated();
  }

  void setStorageRoot(String v) {
    if (busy || storageRoot == v) return;
    storageRoot = v;
    _storageInputsChanged();
    notifyListeners();
  }

  void setStoragePackins(String v) {
    if (busy || storagePackins == v) return;
    storagePackins = v;
    _storageInputsChanged();
    notifyListeners();
  }

  void setStorageRoms(String v) {
    if (busy || storageRoms == v) return;
    storageRoms = v;
    _storageInputsChanged();
    notifyListeners();
  }

  void setStorageBios(String v) {
    if (busy || storageBios == v) return;
    storageBios = v;
    _storageInputsChanged();
    notifyListeners();
  }

  /// Prepare storage, or preview it ([dryRun]: same report, no writes).
  /// A real run only repeats a preview that passed for these folders.
  void startStorage({required bool dryRun}) {
    if (busy || _shutDown || storageRoot.trim().isEmpty) return;
    if (!dryRun && !storagePreviewed) return;
    final key = _storageKey;
    // The real run repeats the previewed root's identity (empty when
    // the preview reported none); the preview itself binds to nothing.
    final confirmRootId = dryRun ? null : (_previewedStorageRootId ?? '');
    // Every run spends the preview, like the card approval: a failed
    // or cancelled re-preview leaves nothing preparable, and preparing
    // again needs a fresh preview of what is there now.
    _previewedStorageKey = null;
    _previewedStorageRootId = null;
    // It may be the same card, which now gets the user's files: an erase
    // ticked before that did not mean them.
    if (!dryRun) _dropCardApproval();
    String? orNull(String v) => v.trim().isEmpty ? null : v.trim();
    storageRun.reset();
    _linuxJobInvalidated();
    storageRun.running = true;
    storageRunDry = dryRun;
    notifyListeners();
    final run = engine.storage(
      root: storageRoot.trim(),
      packins: orNull(storagePackins),
      roms: orNull(storageRoms),
      bios: orNull(storageBios),
      dryRun: dryRun,
      confirmRootId: confirmRootId,
    );
    _storageHandle = run;
    _follow(
      run,
      storageRun,
      onDone: () {
        if (identical(_storageHandle, run)) _storageHandle = null;
        if (dryRun && storageRun.ok && _storageKey == key) {
          _previewedStorageKey = key;
          _previewedStorageRootId = storageRun.result?.str('root_id');
        }
        notifyListeners();
      },
    );
  }

  Future<void> cancelStorage() async {
    await _storageHandle?.cancel();
  }

  void setPreseedRoot(String v) {
    if (busy || preseedRoot == v) return;
    preseedRoot = v;
    preseedForce = false;
    preseedResult = null;
    preseedError = null;
    _linuxJobInvalidated();
    notifyListeners();
  }

  void setPreseedForce(bool v) {
    if (busy || preseedForce == v) return;
    preseedForce = v;
    // The refusal that offered replacing stays shown until the retry.
    preseedResult = null;
    notifyListeners();
  }

  Future<void> runPreseed() async {
    final d = deviceId, profile = linuxProfileId;
    if (busy ||
        _shutDown ||
        d == null ||
        profile == null ||
        preseedRoot.trim().isEmpty) {
      return;
    }
    preseedBusy = true;
    preseedResult = null;
    _linuxJobInvalidated();
    preseedError = null;
    preseedLogPath = null;
    notifyListeners();
    final done = _runPreseed(d, profile);
    _preseedFuture = done;
    await done;
  }

  Future<void> _runPreseed(String d, String profile) async {
    // One tick, one run: a retry that fails for another reason (another
    // card now mounted there) hides the box, and must not leave it ticked
    // for the run after.
    final force = preseedForce;
    preseedForce = false;
    try {
      preseedResult = await engine.preseed(
        device: d,
        profile: profile,
        root: preseedRoot.trim(),
        force: force,
      );
    } on EngineException catch (e) {
      preseedError = e.event;
      preseedLogPath = e.logPath;
    } catch (e) {
      preseedError = ErrorEvent(code: 'internal', message: '$e');
    } finally {
      preseedBusy = false;
      _preseedFuture = null;
      if (!_shutDown) notifyListeners();
    }
  }

  /// The app is closing: stops the install, build and unlock (waiting for
  /// each engine to be told) and the device watch, and starts nothing new.
  /// A preseed is given [preseedCloseWait] to finish. Safe to call more than
  /// once.
  Future<void> shutdown() async {
    _shutDown = true;
    _spaceDebounce?.cancel();
    final handles = [
      _flashHandle,
      _driverHandle,
      _buildHandle,
      _unlockHandle,
      _cardHandle,
      _storageHandle,
    ];
    final preseed = _preseedFuture?.timeout(preseedCloseWait, onTimeout: () {});
    await Future.wait([
      for (final h in handles)
        if (h != null) h.cancel(),
      stopDetect(),
      _cancelPrepare(),
      ?preseed,
    ]);
  }

  /// Lists what can be removed (`clean --dry-run`). Clears the last
  /// clean's result unless [keepResult]. True when [cleanItems] is what the
  /// workspace holds now. Says nothing to the listeners before it is read:
  /// a window calls this while it is built.
  Future<bool> loadCleanItems({bool keepResult = false}) async {
    final w = workspace.trim();
    if (w.isEmpty) return false;
    if (!keepResult) {
      freedBytes = null;
      cleanError = null;
      cleanRun.reset();
    }
    final gen = ++_cleanGen;
    cleanLoading = true;
    var items = const <CleanItem>[];
    ErrorEvent? error;
    try {
      final r = await engine.clean(workspace: w, dryRun: true);
      items = CleanItem.listFrom(r);
    } on EngineException catch (e) {
      error = e.event;
    } finally {
      if (gen == _cleanGen) cleanLoading = false;
    }
    // Another folder was chosen meanwhile, or a newer list asked for: this
    // one is old.
    if (gen != _cleanGen) return false;
    cleanItems = items;
    cleanError ??= error;
    notifyListeners();
    return error == null;
  }

  void setCleanChoice(String kind, bool v) {
    if (!cleanChoice.containsKey(kind)) return;
    cleanChoice[kind] = v;
    notifyListeners();
  }

  /// Removes exactly [paths] (items from the dry run, `clean --path`), then
  /// lists again. True when the engine removed them; otherwise
  /// [cleanError] says why and [freedBytes] is null.
  ///
  /// Without its image a build can't be installed any more (the engine
  /// removes its `job.json` too), so then it has to be built again.
  ///
  /// [cleanBusy] lasts until the new list is read: before that the old one
  /// still offers what is gone.
  Future<bool> cleanPaths(List<String> paths) async {
    if (busy || workspace.trim().isEmpty || paths.isEmpty) return false;
    cleanBusy = true;
    cleanError = null;
    freedBytes = null;
    cleanRun.reset();
    notifyListeners();
    // Cleaning needs the workspace: a preparation still running stops (the
    // install does any preparation still needed itself).
    if (prepareRun.running) await _cancelPrepare();
    final build = buildRun.result;
    final built = build?.str('job');
    // The finished build's image, when it is among them.
    final images = [
      if (built != null)
        for (final i in cleanItems ?? const <CleanItem>[])
          if (i.kind == 'image' &&
              i.path.startsWith(built) &&
              paths.contains(i.path))
            i.path,
    ];
    void dropBuild() {
      buildRun.reset();
      _builtDevice = _builtProfile = null;
    }

    var ok = false;
    try {
      try {
        final r = await engine.clean(workspace: workspace.trim(), paths: paths);
        final freed = r.data['freed'];
        freedBytes = freed is num ? freed.toInt() : 0;
        ok = true;
        if (images.isNotEmpty) dropBuild();
      } on EngineException catch (e) {
        cleanError = e.event;
        cleanRun
          ..error = e.event
          ..logPath = e.logPath;
      }
      // What was said about the drive's free space is old now, also after an
      // error (the rest was removed). Other steps leave it to Build to ask.
      if (step == WizardStep.build) {
        checkSpace();
      } else {
        _dropSpace();
      }
      final listed = await loadCleanItems(keepResult: true);
      // An item that couldn't be removed doesn't stop the others, so after an
      // error the image can be gone all the same.
      if (!ok &&
          listed &&
          images.isNotEmpty &&
          identical(buildRun.result, build) &&
          !cleanItems!.any((i) => images.contains(i.path))) {
        dropBuild();
      }
    } finally {
      cleanBusy = false;
      notifyListeners();
    }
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
      ..writeln('device: ${deviceId ?? '-'}  profile: ${profileId ?? '-'}')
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
        if (e is ErrorEvent &&
            e.code == 'unsupported_host' &&
            !identical(state, cardRun) &&
            !identical(state, storageRun)) {
          hostError = e;
        }
        if (e is ErrorEvent &&
            e.code == 'not_enough_space' &&
            !identical(state, cardRun) &&
            !identical(state, storageRun)) {
          spaceProblem = SpaceProblem(
            identical(state, flashRun)
                ? SpaceProblemKind.flash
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
  /// Steps a Linux boot-card device never takes: it is not built,
  /// unlocked or flashed; its job is the card step, then Done.
  static const _linuxSkipped = {
    WizardStep.profile,
    WizardStep.journey,
    WizardStep.build,
    WizardStep.backup,
    WizardStep.unlock,
    WizardStep.connect,
    WizardStep.review,
    WizardStep.install,
    WizardStep.firstBoot,
  };

  bool get _isLinuxDevice => device?.linux == true;

  bool isSkipped(WizardStep s) =>
      (s == WizardStep.linuxCard && !_isLinuxDevice) ||
      (_isLinuxDevice && _linuxSkipped.contains(s)) ||
      (exportOnly && (_flashSteps.contains(s) || s == WizardStep.journey)) ||
      (s == WizardStep.unlock &&
          ((unlockRoute == 'none' && plan != null) ||
              journey?.unlock == false)) ||
      (s == WizardStep.connect && plan?.connectFirst == false);

  bool canProceed(WizardStep s) {
    switch (s) {
      case WizardStep.device:
        return device != null;
      case WizardStep.linuxCard:
        return linuxJobDone;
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
      case WizardStep.review:
        return false; // Install button instead
      case WizardStep.install:
        // A dry run wrote nothing: there's no installed Thimsy to go on to.
        return flashRun.ok && !flashRunDry;
      case WizardStep.firstBoot:
        return true;
      case WizardStep.done:
        return false;
    }
  }

  /// Generic Next (the device step uses [deviceNext]).
  void next() {
    if (busy || !canProceed(step)) return;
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
    if (_detectSteps.contains(s)) startDetect();
    if (s == WizardStep.profile && plans.isEmpty) loadPlans();
    if (s == WizardStep.build && space == null && workspace.isNotEmpty) {
      checkSpace();
    }
    if (s == WizardStep.done && !_isLinuxDevice) loadCleanItems();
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
      _dropSpace();
    }
    backedUp = false;
    unlockConfirmed = false;
    if (s.index <= WizardStep.linuxCard.index) {
      cardRun.reset();
      storageRun.reset();
      _previewedStorageKey = null;
      _previewedStorageRootId = null;
      _dropCardApproval();
      preseedResult = null;
      preseedError = null;
      preseedLogPath = null;
      preseedForce = false;
    }
    unlockRun.reset();
    flashRun.reset();
    driverRun.reset();
    _confirmed = null;
    firstBootChecks.clear();
    final handles = [
      _buildHandle,
      _flashHandle,
      _driverHandle,
      _unlockHandle,
      _cardHandle,
      _storageHandle,
    ];
    _buildHandle = _flashHandle = _unlockHandle = _driverHandle = null;
    _cardHandle = _storageHandle = null;
    await Future.wait([
      for (final h in handles)
        if (h != null) h.cancel(),
      stopDetect(),
      _cancelPrepare(),
    ]);
  }

  @override
  void dispose() {
    shutdown();
    super.dispose();
  }
}
