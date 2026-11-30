import 'dart:async';

import 'events.dart';

export 'events.dart';

/// Thrown by one-shot engine calls when the engine reports an error.
class EngineException implements Exception {
  final ErrorEvent event;

  /// The run's log file, when the engine wrote one (`log_file`).
  final String? logPath;
  const EngineException(this.event, {this.logPath});

  String get code => event.code;

  @override
  String toString() => event.hint == null
      ? '${event.code}: ${event.message}'
      : '${event.code}: ${event.message}\n${event.hint}';
}

/// A running streaming command (`build`, `flash`, `unlock`, `detect --watch`).
abstract class EngineRun {
  /// Events in order. Always ends with a [ResultEvent] (except the
  /// `--watch` commands, `detect` and `drives`, which run until [cancel]).
  Stream<EngineEvent> get events;

  /// Stops the command (kills the engine process).
  Future<void> cancel();
}

/// How `flash` writes the device.
enum FlashMode {
  /// Fresh install: every partition in the plan, erases user data.
  full,

  /// Update: only partitions that changed, keeps user data.
  update,
}

/// What the app needs from the installer engine. [ProcessEngine] runs the
/// bundled `thimsy-installer` binary; [FakeEngine] is for tests and demos.
abstract class Engine {
  /// Thimsy language code passed as `--lang` on every command, so the
  /// engine's stage titles, errors and guides come back translated.
  String language = 'en';

  /// What the engine printed on stderr (free-form log), for "Copy details".
  List<String> get stderrLog => const [];

  Future<Catalog> catalog();

  Future<Plan> resolve({
    required String device,
    required String profile,
    Map<String, String> overrides = const {},
  });

  /// `space`: free space check for a build in [workspace]. [imports] are
  /// the files the user picked (`--import`), so they aren't counted as
  /// downloads still to come.
  Future<SpaceInfo> space({
    required String device,
    required String profile,
    required String workspace,
    List<String> imports = const [],
    bool deleteDownloads = false,
  });

  /// Builds the image with the profile's settings as they are: custom
  /// settings (`--set`) aren't built into the image yet, and the engine
  /// refuses them, so there is no way to pass any here. [resolve] still
  /// takes overrides to preview them.
  EngineRun build({
    required String device,
    required String profile,
    required String workspace,
    List<String> imports = const [],
    bool deleteDownloads = false,
  });

  /// `detect --watch`: emits [DevicesEvent]s until cancelled.
  EngineRun detect();

  /// `prepare`: checks a finished build and unpacks (and checks) the
  /// partitions [mode] writes, with no device. A flash soon after skips
  /// that work and goes straight to asking for the device.
  EngineRun prepare({required String job, FlashMode mode = FlashMode.full});

  EngineRun flash({
    required String job,
    bool dryRun = false,
    FlashMode mode = FlashMode.full,
  });

  EngineRun unlock({required String device});

  /// `clean`: with [dryRun], lists what can be removed (`items`); otherwise
  /// removes the chosen kinds, or only the listed [paths] (`--path`, items
  /// from a dry run), and reports `freed` bytes. Throws [EngineException]
  /// when the engine reports a failure.
  Future<ResultEvent> clean({
    required String workspace,
    bool dryRun = false,
    bool downloads = false,
    bool image = false,
    bool scratch = false,
    bool backup = false,
    List<String> paths = const [],
  });

  /// USB access check (or install): Unisoc's USB driver on Windows, the udev
  /// rule on Linux (`status` `ok` or `missing`); `not_required` on macOS.
  /// Returns the `result` event; throws [EngineException] when the engine
  /// reports a failure (a declined or failed install).
  Future<ResultEvent> drivers({required String device, bool install = false});

  // ---------------------------------------------------- Linux microSD cards

  /// `linux-catalog`: the products and exact devices Thimsy Linux cards are
  /// made for (installable or not, with the reason).
  Future<LinuxCatalog> linuxCatalog();

  /// `drives --watch`: emits [DrivesEvent]s until cancelled: the SD card
  /// slots and USB card readers, empty ones too. With [device], cards too
  /// small for it are marked and a Thimsy games drive at its games start is
  /// reported.
  EngineRun drives({String? device});

  /// `card-plan`: the parts, firmware and packs a card for [device] needs,
  /// their sizes and the Done step's guides. With [keepIn], the space
  /// check for keeping a copy in that folder.
  Future<CardPlan> cardPlan({
    required String device,
    List<String> packs = const [],
    String? keepIn,
  });

  /// `card-write`: assembles a card for [device] on [drive], which must
  /// still have [fingerprint]. [keepLibrary] is null when the drive has no
  /// Thimsy games drive; otherwise true keeps it (`--keep-library`) and
  /// false erases it (`--erase-library`). [confirmSize] is the size in
  /// whole GB the user typed for a drive the engine marks `typed`
  /// (`--confirm-size`): the engine writes such a drive only with it.
  /// [keepIn] keeps a copy of the downloads there.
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
  });
}
