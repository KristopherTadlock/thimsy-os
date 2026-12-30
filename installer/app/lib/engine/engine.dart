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

/// Which Thimsy package `build` uses when the server has a newer one than
/// an earlier build downloaded.
enum PackageChoice {
  /// Stop with `newer_package`, to ask the user.
  ask,

  /// The one downloaded earlier.
  cached,

  /// The newer one.
  newest,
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
    PackageChoice package = PackageChoice.ask,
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

  /// `drivers --replace` (Windows): the user's yes to replacing another
  /// maker's driver (the error code `other_driver`) with Unisoc's. Prompts
  /// for the device once Windows' permission prompt was accepted.
  EngineRun replaceDriver({required String device});

  /// `sdcard-write`: writes a Thimsy Linux boot card onto the whole
  /// drive [drive] (never a partition). [confirmSize] is the exact drive
  /// size in bytes the user confirmed; the engine refuses any other size
  /// (`drive_changed`), system/fixed/mounted drives (`drive_protected`)
  /// and cards too small for the image plus a games drive. With
  /// [dryRun] every pre-write check runs and nothing is written. The
  /// result carries `drive_serial` (the checked drive's identity, or
  /// null where the host reports none), `games_bytes`,
  /// `games_adopted`, `programs` (`missing` when a kept library has no
  /// emulators) and `bl31_swap_required` (dry run too, so all three
  /// can be warned about before anything is erased). The write
  /// repeats the check's serial as [confirmSerial] (empty when the
  /// check reported none; null only when not binding, i.e. the check
  /// itself), so a same-size card swapped in at the same path since
  /// the check is refused (`drive_changed`) before anything is erased.
  /// [confirmSeq] repeats the check's `drive_seq` the same way: it is new
  /// whenever a card is put in, so it also tells two cards apart in a USB
  /// reader, which reports its own serial or none.
  /// Likewise the check always hashes the image it checked and
  /// reports that hash as `image_sha256`, pinned or not, and the
  /// write repeats it as [expectSha256], so an image file swapped
  /// since the check is `hash_mismatch` before anything is erased.
  EngineRun sdcardWrite({
    required String device,
    required String image,
    required String drive,
    required int confirmSize,
    bool dryRun = false,
    String? confirmSerial,
    String? confirmSeq,
    String? expectSha256,
  });

  /// `storage`: Prepare storage on the mounted card root [root]. Never
  /// formats and never deletes the user's files; the result lists
  /// `root_id` (the mounted root's identity token, or null),
  /// `folders_made`, `copied`, `kept_identical`, `kept_changed` (the
  /// user's files, kept), `failed` (not copied: unreadable, or the card
  /// is full or faulty; `ok` stays true, so it must be read) and
  /// `unplaced` (not guessed). [dryRun] previews the same report
  /// and writes nothing. The real run repeats the preview's token as
  /// [confirmRootId] (empty when the preview reported none), so a
  /// different card mounted at the same path is refused.
  EngineRun storage({
    required String root,
    String? packins,
    String? roms,
    String? bios,
    bool dryRun = false,
    String? confirmRootId,
  });

  /// `preseed`: writes `thimsy/install.json` on the mounted data root
  /// [root], saving [profile] (one of the device's `linux_profiles`) for
  /// the first-boot wizard to preselect (it does not read it yet:
  /// TODO.md, D9b). An existing different file is kept unless [force]
  /// (`preseed_exists`, the only refusal it overrides). Throws [EngineException] on failure.
  Future<ResultEvent> preseed({
    required String device,
    required String profile,
    required String root,
    bool force = false,
  });
}
