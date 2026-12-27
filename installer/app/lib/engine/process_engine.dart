import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:path/path.dart' as p;

import 'engine.dart';

/// Runs the bundled `thimsy-installer` engine and reads its JSON Lines.
///
/// The binary is found at `THIMSY_ENGINE` if set, else next to the app:
/// `<dir of the app executable>/engine/thimsy-installer[.exe]`.
class ProcessEngine extends Engine {
  final String executable;

  /// Lines the engine printed on stderr, kept for "Copy details".
  @override
  final List<String> stderrLog = [];

  ProcessEngine([String? executable])
    : executable = executable ?? locateEngine();

  static String locateEngine() {
    final env = Platform.environment['THIMSY_ENGINE'];
    if (env != null && env.isNotEmpty) return env;
    final dir = p.dirname(Platform.resolvedExecutable);
    final name = Platform.isWindows
        ? 'thimsy-installer.exe'
        : 'thimsy-installer';
    return p.join(dir, 'engine', name);
  }

  /// Starts a command and returns its events. When the process ends without
  /// a `result` line, an error and a failed result are added.
  _ProcessRun _start(List<String> args) => _ProcessRun.start(executable, [
    ...args,
    '--lang',
    language,
    '--json',
  ], onStderr: stderrLog.add);

  /// Runs a one-shot command; returns the first event of type [T]. A
  /// failed `result` (`ok` not true) is never returned: it throws, with the
  /// engine's error when it sent one and the run's log file when it wrote
  /// one.
  Future<T> _one<T extends EngineEvent>(List<String> args) async {
    final run = _start(args);
    T? found;
    ErrorEvent? error;
    String? logPath;
    await for (final e in run.events) {
      if (e is T && found == null) found = e;
      if (e is ErrorEvent) error ??= e;
      if (e is LogFileEvent) logPath ??= e.path;
    }
    if (found != null && !(found is ResultEvent && !found.ok)) return found;
    if (found is ResultEvent) {
      throw EngineException(
        error ??
            ErrorEvent(
              code: 'internal',
              message: '${args.first} failed without an error',
            ),
        logPath: logPath,
      );
    }
    throw EngineException(
      error ??
          ErrorEvent(
            code: 'no_answer',
            message: 'no answer for ${args.first}',
            local: true,
          ),
      logPath: logPath,
    );
  }

  static List<String> _sets(Map<String, String> overrides) => [
    for (final e in overrides.entries) ...['--set', '${e.key}=${e.value}'],
  ];

  @override
  Future<Catalog> catalog() async =>
      (await _one<CatalogEvent>(['catalog'])).catalog;

  @override
  Future<Plan> resolve({
    required String device,
    required String profile,
    Map<String, String> overrides = const {},
  }) async => (await _one<PlanEvent>([
    'resolve',
    '--device',
    device,
    '--profile',
    profile,
    ..._sets(overrides),
  ])).plan;

  @override
  Future<SpaceInfo> space({
    required String device,
    required String profile,
    required String workspace,
    List<String> imports = const [],
    bool deleteDownloads = false,
  }) async => (await _one<SpaceEvent>([
    'space',
    '--device',
    device,
    '--profile',
    profile,
    '--workspace',
    workspace,
    for (final path in imports)
      if (path.isNotEmpty) ...['--import', path],
    if (deleteDownloads) '--delete-downloads',
  ])).space;

  @override
  Future<ResultEvent> clean({
    required String workspace,
    bool dryRun = false,
    bool downloads = false,
    bool image = false,
    bool scratch = false,
    bool backup = false,
    List<String> paths = const [],
  }) => _one<ResultEvent>([
    'clean',
    '--workspace',
    workspace,
    if (dryRun) '--dry-run',
    if (downloads) '--downloads',
    if (image) '--image',
    if (scratch) '--scratch',
    if (backup) '--backup',
    for (final path in paths)
      if (path.isNotEmpty) ...['--path', path],
  ]);

  @override
  EngineRun build({
    required String device,
    required String profile,
    required String workspace,
    List<String> imports = const [],
    bool deleteDownloads = false,
    PackageChoice package = PackageChoice.ask,
  }) => _start([
    'build',
    '--device',
    device,
    '--profile',
    profile,
    '--workspace',
    workspace,
    for (final path in imports)
      if (path.isNotEmpty) ...['--import', path],
    if (deleteDownloads) '--delete-downloads',
    if (package != PackageChoice.ask) ...['--package', package.name],
  ]);

  @override
  EngineRun detect() => _start(['detect', '--watch']);

  @override
  EngineRun prepare({required String job, FlashMode mode = FlashMode.full}) =>
      _start(['prepare', '--job', job, '--mode', mode.name]);

  @override
  EngineRun flash({
    required String job,
    bool dryRun = false,
    FlashMode mode = FlashMode.full,
  }) => _start([
    'flash',
    '--job',
    job,
    '--mode',
    mode.name,
    if (dryRun) '--dry-run',
  ]);

  @override
  EngineRun unlock({required String device}) =>
      _start(['unlock', '--device', device]);

  @override
  Future<ResultEvent> drivers({required String device, bool install = false}) =>
      _one<ResultEvent>([
        'drivers',
        '--device',
        device,
        if (install) '--install',
      ]);

  @override
  EngineRun replaceDriver({required String device}) =>
      _start(['drivers', '--device', device, '--replace']);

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
  }) => _start([
    'sdcard-write',
    '--device',
    device,
    '--image',
    image,
    '--drive',
    drive,
    '--confirm-size',
    '$confirmSize',
    // Empty is a binding too (the check reported no serial), so only
    // null -- the check itself -- leaves the flag out.
    if (confirmSerial != null) ...['--confirm-serial', confirmSerial],
    if (confirmSeq != null) ...['--confirm-seq', confirmSeq],
    if (expectSha256 != null) ...['--expect-sha256', expectSha256],
    if (dryRun) '--dry-run',
  ]);

  @override
  EngineRun storage({
    required String root,
    String? packins,
    String? roms,
    String? bios,
    bool dryRun = false,
    String? confirmRootId,
  }) => _start([
    'storage',
    '--root',
    root,
    if (packins != null && packins.isNotEmpty) ...['--packins', packins],
    if (roms != null && roms.isNotEmpty) ...['--roms', roms],
    if (bios != null && bios.isNotEmpty) ...['--bios', bios],
    if (confirmRootId != null) ...['--confirm-root-id', confirmRootId],
    if (dryRun) '--dry-run',
  ]);

  @override
  Future<ResultEvent> preseed({
    required String device,
    required String profile,
    required String root,
    bool force = false,
  }) => _one<ResultEvent>([
    'preseed',
    '--device',
    device,
    '--profile',
    profile,
    '--root',
    root,
    if (force) '--force',
  ]);
}

class _ProcessRun implements EngineRun {
  final StreamController<EngineEvent> _out = StreamController();
  Process? _process;
  bool _cancelled = false;

  /// Completed by [cancel].
  final Completer<void> _cancelRequested = Completer<void>();

  /// Completed when the run has ended and its events are closed.
  final Completer<void> _ended = Completer<void>();

  /// How long output is still read after the engine has exited (the last
  /// lines of a cancelled run, and whatever is left on stderr) before it is
  /// closed regardless: a tool the engine started may still hold it open.
  static const _drainAfterExit = Duration(milliseconds: 500);

  /// How long [cancel] waits for the engine to exit before killing it
  /// outright.
  static const _exitWait = Duration(seconds: 5);

  _ProcessRun._();

  factory _ProcessRun.start(
    String exe,
    List<String> args, {
    required void Function(String) onStderr,
  }) {
    final run = _ProcessRun._();
    run._run(exe, args, onStderr);
    return run;
  }

  Future<void> _run(
    String exe,
    List<String> args,
    void Function(String) onStderr,
  ) async {
    var sawResult = false;
    ErrorEvent? lastError;
    String? logPath;
    final sinceStart = Stopwatch()..start();
    // Ends the run with an error and a failed result, unless it already
    // has its result.
    void fail(ErrorEvent e) {
      if (sawResult || _out.isClosed) return;
      _out.add(e);
      _out.add(ResultEvent(false, {'type': 'result', 'ok': false}));
      sawResult = true;
    }

    StreamSubscription<EngineEvent>? out;
    StreamSubscription<String>? err;
    try {
      final proc = await Process.start(exe, args);
      _process = proc;
      // Cancelled while the process was starting: stop it now.
      if (_cancelled) proc.kill();
      final stderrDone = Completer<void>();
      // Malformed UTF-8 (a tool's raw bytes) becomes U+FFFD, never an
      // error that would end the run without a result.
      err = proc.stderr
          .transform(const Utf8Decoder(allowMalformed: true))
          .transform(const LineSplitter())
          .listen(
            onStderr,
            onError: (Object _) {},
            onDone: stderrDone.complete,
          );
      final stdoutDone = Completer<void>();
      out = proc.stdout
          .transform(const Utf8Decoder(allowMalformed: true))
          .transform(const JsonLinesDecoder())
          .listen(
            (e) {
              if (e is ResultEvent) sawResult = true;
              if (e is ErrorEvent) lastError = e;
              if (e is LogFileEvent) logPath ??= e.path;
              _out.add(e);
            },
            onError: (Object e, StackTrace st) {
              if (!stdoutDone.isCompleted) stdoutDone.completeError(e, st);
            },
            onDone: () {
              if (!stdoutDone.isCompleted) stdoutDone.complete();
            },
            cancelOnError: true,
          );
      // Normally the run ends when the engine closes stdout. Once
      // cancelled, it ends when the engine exits: a tool it started may
      // keep stdout open long after.
      final exitedAfterCancel = _cancelRequested.future.then(
        (_) => proc.exitCode,
      );
      await Future.any([stdoutDone.future, exitedAfterCancel]);
      if (!stdoutDone.isCompleted) {
        await stdoutDone.future.timeout(_drainAfterExit, onTimeout: () {});
      }
      await out.cancel();
      out = null;
      final code = await proc.exitCode;
      // What it said last (why it crashed, or couldn't start) may still be
      // on its way.
      await stderrDone.future.timeout(_drainAfterExit, onTimeout: () {});
      await err.cancel();
      err = null;
      if (!sawResult) {
        if (_cancelled) {
          fail(const ErrorEvent(code: 'cancelled', message: '', local: true));
          // Killed before it could end its log: always on Windows; elsewhere
          // it ends the log itself unless a signal killed it outright.
          final log = logPath;
          if (log != null && (Platform.isWindows || code < 0)) {
            await _endLog(log, sinceStart.elapsed);
          }
        } else if (lastError == null) {
          fail(
            ErrorEvent(
              code: 'engine_crashed',
              message: 'exit code $code',
              local: true,
              args: {'exit': '$code'},
            ),
          );
        } else {
          _out.add(ResultEvent(false, {'type': 'result', 'ok': false}));
        }
      }
    } on ProcessException catch (e) {
      fail(
        ErrorEvent(
          code: 'engine_missing',
          message: e.message,
          local: true,
          args: {'path': exe},
        ),
      );
    } catch (e) {
      // Anything else unexpected (unreadable output, a parse failure):
      // still an error and a failed result, never a silent end. Not before
      // the engine has exited: until then it may be writing a device, and
      // Stop must still reach it.
      final proc = _process;
      if (proc != null) {
        proc.kill();
        await proc.exitCode;
      }
      fail(
        ErrorEvent(
          code: 'engine_crashed',
          message: '$e',
          local: true,
          args: {'exit': '?'},
        ),
      );
    } finally {
      await out?.cancel();
      await err?.cancel();
      await _out.close();
      if (!_ended.isCompleted) _ended.complete();
    }
  }

  /// Says in the run's log file [path] that the run was stopped here, so the
  /// log doesn't look as if the engine had crashed.
  static Future<void> _endLog(String path, Duration after) async {
    final seconds = (after.inMilliseconds / 1000).toStringAsFixed(1);
    try {
      await File(path).writeAsString(
        'Finished: stopped from the app after $seconds s\n',
        mode: FileMode.append,
      );
    } on FileSystemException {
      // The log is only a help.
    }
  }

  @override
  Stream<EngineEvent> get events => _out.stream;

  /// Kills the engine and waits (a few seconds at most) for the run to end;
  /// an engine that hasn't exited by then is killed outright.
  @override
  Future<void> cancel() async {
    _cancelled = true;
    if (!_cancelRequested.isCompleted) _cancelRequested.complete();
    _process?.kill();
    await _ended.future.timeout(
      _exitWait,
      onTimeout: () => _process?.kill(ProcessSignal.sigkill),
    );
  }
}
