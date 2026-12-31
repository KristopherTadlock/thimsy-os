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
  /// Events in order. Always ends with a [ResultEvent] (except `detect
  /// --watch`, which runs until [cancel]).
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

  /// `unlock`: fastboot devices confirm on the device; the Unisoc
  /// T820 (spd-t820) unlock needs [consentErase] for [identity] (USB
  /// serial when known, else the device name shown), [lockState]
  /// ('locked' from the first-time journey) and the install
  /// [workspace]. Its tool is bundled with the installer, pinned in
  /// the catalog — no folder is asked for. [consentDriverFix] confirms
  /// removing an incompatible WinUSB driver package for download mode
  /// and installing Unisoc's driver if one is found.
  EngineRun unlock({
    required String device,
    String? workspace,
    bool consentErase = false,
    String? identity,
    String lockState = 'unknown',
    bool consentDriverFix = false,
  });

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
  /// rule on Linux (`status` `ok`, `missing` or `conflict`);
  /// `not_required` on macOS. With [install] and [fixWinusb] (Windows),
  /// an incompatible WinUSB package scoped to download mode is disabled (backed up, re-enabled afterwards)
  /// and Unisoc's driver installed — the user's click is the consent.
  /// Returns the `result` event; throws [EngineException] when the engine
  /// reports a failure (a declined or failed install).
  Future<ResultEvent> drivers({
    required String device,
    bool install = false,
    bool fixWinusb = false,
  });
}
