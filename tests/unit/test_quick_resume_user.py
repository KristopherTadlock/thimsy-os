"""Quick Resume under an ordinary user (OWNER_DECISIONS_45 lockdown58-7 to -12).

The preview's libretro core is a copy of a file an app can write, so root's Nano no longer opens it: the
service gammaos-nano-player does, as user 6100. Everything of it but the two programs' own files is plain
C++: it is built here with g++ from the patch, and run with its own AOSP tests, and with a fake core as a
process of its own (a game that works, cores that crash, hang, or try what they may not). What only a device
can show is in TODO.md. The rest here reads the service, the policy and the build files the patch leaves, and
that nothing in Nano opens a core, and that the unused drastic-nano is gone.
"""
import os
import pathlib
import re
import shutil
import subprocess
import unittest

from tests import util
from tests.unit import test_app_lockdown_guard as guard
from tests.unit import test_app_lockdown_host_headers as host
from tests.unit import test_padmerge56 as pad
from tests.unit import test_screen_arrangement as arrangement

NANO = "frameworks/base/cmds/gammaos-nano"
PLAYER = f"{NANO}/player"
POLICIES = ("system/sepolicy/private", "system/sepolicy/prebuilts/api/34.0/private",
            "system/sepolicy/prebuilts/api/202404/private")
HEADERS = ("LibretroCore.h", "NanoPlayerProtocol.h", "PlayerFiles.h", "PlayerFolder.h", "PlayerLog.h",
           "PlayerLoop.h", "PlayerSandbox.h", "PlayerSession.h", "PlayerSocket.h", "QuickResumeTimes.h",
           "SharedMemory.h")
BOTH_ENDS = ("PlayerFiles.cpp", "PlayerLog.cpp", "PlayerSession.cpp", "PlayerSocket.cpp", "SharedMemory.cpp")
PLAYERS_END = ("LibretroCore.cpp", "PlayerFolder.cpp", "PlayerLoop.cpp", "PlayerSandbox.cpp")


def post(case, rel):
    """A file as the patch leaves it: from the patch when it creates it, else from an AOSP tree."""
    text = arrangement.new_file(guard.patch_text(), rel)
    if text is None:
        path = os.path.join(util.AOSP, rel)
        if not os.path.isfile(path):
            pad.missing_prerequisite(case, f"the shipped {rel}")
        text = util.slurp(path, text=True)
    return text


def module(bp, name):
    """The body of the module NAME in the Android.bp text BP."""
    at = bp.index(f'    name: "{name}",')
    return bp[bp.rindex("\n", 0, bp.rindex(" {\n", 0, at)) + 1:bp.index("\n}\n", at)]


def strings(body, prop):
    m = re.search(r"\n    %s: \[(.*?)\]" % re.escape(prop), body, re.S)
    return re.findall(r'"([^"]*)"', re.sub(r"//[^\n]*", "", m.group(1))) if m else []


class PlayerPrograms(util.TestCase):
    """The player's code, built and run."""

    def setUp(self):
        super().setUp()
        patch = guard.patch_text()
        for name in HEADERS + BOTH_ENDS + PLAYERS_END:
            guard.extract(patch, f"{PLAYER}/{name}", self.tmp)
        for name in ("fake_core.cpp", "fake_core.h", "player_e2e_test.cpp", "LibretroCore_test.cpp",
                     "NanoPlayerProtocol_test.cpp", "PlayerFiles_test.cpp", "PlayerSession_test.cpp",
                     "PlayerSocket_test.cpp"):
            guard.extract(patch, f"{PLAYER}/test/{name}", self.tmp)
        for name in ("NanoSlots.h", "libretro.h"):
            pathlib.Path(self.path(name)).write_text(post(self, f"{NANO}/{name}"), encoding="utf-8", newline="")

    def run_test(self, name, sources=BOTH_ENDS, libs=(), **kw):
        out = guard.run_gtest(self, [self.path(f"{name}.cpp"), *map(self.path, sources)], [self.tmp], name,
                              libs=libs, **kw)
        self.assertGreater(out.count("[       OK ]"), 0)
        return out

    def test_messages(self):
        self.run_test("NanoPlayerProtocol_test")

    def test_session(self):
        out = self.run_test("PlayerSession_test")
        for case in ("ThePlayerEndsWhileLoading", "ThePlayerEndsBeforeReady", "ThePlayerEndsInTheFirstPicture",
                     "ThePlayerEndsInPicture100", "ThePlayerEndsWithNothingAskedOfIt", "ALatePictureIsNotAskedForTwice",
                     "APictureOfAnotherNumberEndsIt", "AGameThatHangsEndsAfterThreeSeconds",
                     "BackWhileLoadingAndInAHang", "ASaveLargerThanItsMemoryEndsIt", "ThePlayerEndsWhileItSaves"):
            self.assertIn(f"[       OK ] PlayerSession.{case}\n", out)

    def test_files(self):
        self.run_test("PlayerFiles_test", BOTH_ENDS + ("PlayerFolder.cpp",))

    def test_socket(self):
        self.run_test("PlayerSocket_test")

    def test_save_states(self):
        self.run_test("LibretroCore_test", BOTH_ENDS + ("LibretroCore.cpp",), libs=("-lz", "-ldl"))

    def test_the_whole_player_with_a_fake_core(self):
        if not shutil.which("g++"):
            self.skipTest("g++ is not installed")
        core = self.path("fake.so")
        built = subprocess.run(["g++", "-std=c++17", "-O1", "-shared", "-fPIC", "-I", self.tmp,
                                self.path("fake_core.cpp"), "-o", core], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stderr[-4000:])
        os.environ["NANO_FAKE_CORE"] = core
        self.addCleanup(os.environ.pop, "NANO_FAKE_CORE", None)
        out = self.run_test("player_e2e_test", BOTH_ENDS + PLAYERS_END, libs=("-lz", "-ldl"))
        for case in ("AGameFromItsSavesToTheHandoff", "ACoreThatTriesWhatItMayNot", "ACoreThatCrashesAtLoad",
                     "ACoreThatCrashesInTheGame", "ACoreThatHangs", "BackInAHang"):
            self.assertIn(f"[       OK ] Player.{case}\n", out)

    def test_the_shared_code_has_no_android_in_it(self):
        # The Linux build can take it as it is.
        for name in HEADERS + BOTH_ENDS + PLAYERS_END:
            text = pathlib.Path(self.path(name)).read_text(encoding="utf-8")
            for banned in ("cutils/", "android-base/", "utils/", "log/log.h", "GLES", "property_"):
                self.assertNotIn(banned, text, name)


class Service(util.TestCase):
    def setUp(self):
        super().setUp()
        rc = arrangement.new_file(guard.patch_text(), f"{PLAYER}/gammaos-nano-player.rc")
        lines = [line for line in rc.split("\n") if line.strip() and not line.strip().startswith("#")]
        self.options, self.actions = {}, []
        for line in lines[1:lines.index("on post-fs-data")]:
            word, *rest = line.split()
            self.options.setdefault(word, []).append(" ".join(rest))
        self.actions = [line.strip() for line in lines[lines.index("on post-fs-data") + 1:]]
        self.first = lines[0]

    def test_an_ordinary_user_with_nothing_more(self):
        o = self.options
        self.assertEqual(self.first, "service gammaos-nano-player /system/bin/gammaos-nano-player")
        self.assertEqual(o["user"], ["6100"])
        self.assertEqual(o["group"], ["6100"])   # no other group
        self.assertNotIn("capabilities", o)
        self.assertEqual(o["socket"], ["nano_player seqpacket+listen 0600 root root"])
        self.assertIn("disabled", o)
        self.assertIn("oneshot", o)
        self.assertNotIn("class", o)
        self.assertEqual(o["seclabel"], ["u:r:gammaos_player:s0"])
        self.assertIn("core 0 0", o["rlimit"])
        self.assertIn("nofile 256 256", o["rlimit"])
        # Its save folder, and nothing else, is made for it.
        self.assertEqual(self.actions, ["mkdir /data/system/nano_player 0700 6100 6100"])

    def test_init_can_give_it_its_priority(self):
        # init sets the nice value after it has become the user (service_utils.cpp SetProcessAttributes):
        # below 0 that needs the nice limit, or the service never starts. 20 - nice, at most 40.
        nice = int(self.options["priority"][0])
        limit = [r.split()[1:] for r in self.options["rlimit"] if r.startswith("nice ")]
        self.assertLess(nice, 0)
        self.assertEqual(limit, [["40", "40"]])
        self.assertGreaterEqual(int(limit[0][0]), 20 - nice)
        main = arrangement.new_file(guard.patch_text(), f"{PLAYER}/main.cpp")
        fifo = re.search(r"sp\.sched_priority = (\d+);", main).group(1)
        self.assertIn(f"rtprio {fifo} {fifo}", self.options["rlimit"])
        # Never before Nano's own drawing thread.
        nano = post(self, f"{NANO}/main.cpp") + post(self, f"{NANO}/NanoMenu.cpp")
        self.assertIn("sched_priority = 80", nano)
        self.assertLess(int(fifo), 80)

    def test_nanos_priority_class(self):
        nano = post(self, f"{NANO}/gammaos-nano.rc")
        nano = nano[nano.index("service gammaos-nano "):]
        nano = nano[:nano.index("\n\n")]
        for word in ("task_profiles", "ioprio"):
            self.assertIn(f"    {word} {self.options[word][0]}", nano)
        # Nano gives its drawing thread the nice value itself.
        self.assertIn(f"setpriority(PRIO_PROCESS, selfTid, {self.options['priority'][0]});",
                      post(self, f"{NANO}/NanoMenu.cpp"))

    def test_the_guard_knows_the_user(self):
        header = arrangement.new_file(guard.patch_text(), "system/core/init/app_order_guard.h")
        self.assertEqual(re.search(r"kPlayerUid = (\d+)", header).group(1), self.options["user"][0])

    def test_the_program_serves_root_alone_from_the_cache(self):
        main = arrangement.new_file(guard.patch_text(), f"{PLAYER}/main.cpp")
        self.assertIn('android_get_control_socket("nano_player")', main)
        self.assertIn('playerProcess(sock, {nanoplayer::kCacheDir, "/data/system/nano_player"}, 0);', main)
        files = arrangement.new_file(guard.patch_text(), f"{PLAYER}/PlayerFiles.h")
        self.assertIn('kCacheDir[] = "/data/system/nano_cache";', files)


class PolicyFiles(util.TestCase):
    def test_the_domain_and_its_files(self):
        patch = guard.patch_text()
        texts = [arrangement.new_file(patch, f"{d}/gammaos_player.te") for d in POLICIES]
        self.assertIsNotNone(texts[0])
        self.assertEqual(texts[0], texts[1])
        self.assertEqual(texts[0], texts[2])
        rules = "\n".join(line.split("#", 1)[0] for line in texts[0].split("\n"))
        # Nothing it must not have, and not a permissive domain: it is ready for an enforcing device.
        for banned in ("permissive", "binder", "set_prop", "net_domain", "input_device", "gpu_device", "graphics",
                       "capability", "app_data_file", "media_rw_data_file", "property"):
            self.assertNotIn(banned, rules)
        for write in re.findall(r"allow gammaos_player (\w+):(?:dir|file) (?:create_\w+|\{[^}]*(?:write|create)[^}]*\})", rules):
            self.assertIn(write, ("gammaos_player_data_file", "tmpfs"))

    def test_the_labels(self):
        for d in POLICIES:
            contexts = post(self, f"{d}/file_contexts")
            for line in (r"/system/bin/gammaos-nano-player\s+u:object_r:gammaos_player_exec:s0",
                         r"/dev/socket/nano_player\s+u:object_r:gammaos_player_socket:s0",
                         r"/data/system/nano_player\(/\.\*\)\?\s+u:object_r:gammaos_player_data_file:s0"):
                self.assertRegex(contexts, r"(?m)^%s$" % line, d)

    def test_nano_may_start_it(self):
        contexts = post(self, "system/sepolicy/private/property_contexts")
        self.assertRegex(contexts, r"(?m)^ctl\.gammaos-nano\s+u:object_r:ctl_bootanim_prop:s0")   # a prefix


class NoCoreInNano(util.TestCase):
    """No source that is linked into gammaos-nano opens a library, but for the DraStic code."""

    def setUp(self):
        super().setUp()
        self.bp = post(self, f"{NANO}/Android.bp")
        self.player = arrangement.new_file(guard.patch_text(), f"{PLAYER}/Android.bp")
        self.nano = module(self.bp, "gammaos-nano")

    def test_what_nano_links(self):
        sources = strings(self.nano, "srcs")
        self.assertGreater(len(sources), 50)
        self.assertIn("NanoPlayerClient.cpp", sources)
        opens = set()
        for name in sources:
            if not name.endswith(".cpp"):
                continue
            if re.search(r"\b(?:android_)?dlopen(?:_ext)?\(", pad_code(post(self, f"{NANO}/{name}"))):
                opens.add(name)
        self.assertLessEqual(opens, {"DrasticRunner.cpp", "main.cpp"})
        # main.cpp warms DraStic's own libraries; no core.
        main = pad_code(post(self, f"{NANO}/main.cpp"))
        self.assertEqual(re.findall(r"dlopen\(([^,]*),", main), ["name"])
        self.assertNotIn("nano_cache/cores", main)

    def test_the_libraries_it_links(self):
        libs = strings(self.nano, "static_libs")
        self.assertIn("libnanoplayer", libs)
        self.assertNotIn("libnanoplayer_core", libs)
        self.assertEqual(sorted(strings(module(self.player, "libnanoplayer"), "srcs")), sorted(BOTH_ENDS))
        for name in BOTH_ENDS + ("PlayerSession.h", "PlayerFiles.h", "PlayerSocket.h", "SharedMemory.h"):
            text = arrangement.new_file(guard.patch_text(), f"{PLAYER}/{name}")
            self.assertNotIn("dlopen", text, name)
            self.assertNotIn("LibretroCore.h", text, name)

    def test_the_players_program(self):
        self.assertEqual(sorted(strings(module(self.player, "libnanoplayer_core"), "srcs")), sorted(PLAYERS_END))
        program = module(self.player, "gammaos-nano-player")
        self.assertEqual(strings(program, "srcs"), ["main.cpp"])
        # No library of binder, graphics or sound.
        self.assertEqual(sorted(strings(program, "shared_libs")), ["libcutils", "liblog", "libz"])
        self.assertEqual(strings(program, "init_rc"), ["gammaos-nano-player.rc"])
        self.assertIn("gammaos-nano-player", strings(self.nano, "required"))

    def test_nano_starts_and_ends_it(self):
        client = arrangement.new_file(guard.patch_text(), f"{NANO}/NanoPlayerClient.cpp")
        self.assertIn('kService[] = "gammaos-nano-player";', client)
        self.assertEqual(client.count('property_set("ctl.start", kService);'), 1)
        menu = post(self, f"{NANO}/NanoMenu.cpp")
        self.assertNotIn("LibretroRunner", menu)
        # Back held: the player is stopped, Quick Resume put away. The end before the handoff: the app path.
        back = menu.index('ALOGI("Quick Resume: cancelled by BACK hold, "')
        self.assertLess(back, menu.index("runner.stop();", back))
        self.assertIn('property_set("persist.gammaos.nano.qr_prepared", "0");', menu[back:back + 400])
        self.assertIn("runner.stop();\n                                nativeLaunch = false;", menu)
        # The handoff's order: the launch, then the saves, and the player's end when RetroArch has drawn.
        at = menu.index('ALOGI("Quick Resume: handoff to RetroArch, "')
        for step in ("retroarchConfigFile();", "nanohotkeys::arcadeRemap(qrCore, qrRom);",
                     'property_set("sys.gammaos.nano.app_drawn", "0");',
                     'property_set("sys.gammaos.nano.handoff_fired", "1");',
                     'property_set("sys.gammaos.nano.pending_exit", "0");',
                     'property_set("sys.gammaos.nano.xmb_return_sys", buf);',
                     'property_set("sys.gammaos.nano.return_recent", "0");',
                     'property_set("sys.gammaos.nano.drop_input", "1");', "emuSettingsSyncLaunch(",
                     'property_set("sys.gammaos.nano.do_launch", "1");', "nanoDropReclaimableCaches();",
                     'property_set("service.bootanim.nano_retroarch", "1");', "runner.save(", "handoffFired = true;",
                     "runner.quit();"):
            at = menu.index(step, at) + 1
        # While it loads, the watchdog's heartbeat goes on and the pads are read.
        loading = menu[menu.index("                                if (!loaded) {\n"):]
        self.assertIn("mRenderHeartbeat.fetch_add(1", loading[:300])


def pad_code(text):
    """TEXT without its comments (strings that hold // are rare enough here to lose their end)."""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


CACHE = f"{NANO}/cache"
GETPROP = """#!/bin/bash
case "$1" in
  sys.gammaos.nano.launch_rom) echo "/storage/emulated/0/ROMs/nes/Game [!].nes" ;;
  sys.gammaos.nano.launch_core) echo "@/data/user/0/com.retroarch.aarch64/cores/nes_libretro_android.so" ;;
esac
"""


class CacheCopies(util.TestCase):
    """Root's copies of RetroArch's files: the program that makes them, and nano_cache.sh with it."""

    def build(self, *flags):
        patch = guard.patch_text()
        for name in ("NanoCacheCopy.h", "NanoCacheCopy.cpp", "nano_cache_copy.cpp"):
            guard.extract(patch, f"{CACHE}/{name}", self.tmp)
        if not shutil.which("g++"):
            self.skipTest("g++ is not installed")
        built = subprocess.run(["g++", "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", *flags,
                                self.path("NanoCacheCopy.cpp"), self.path("nano_cache_copy.cpp"),
                                "-o", self.path("tool")], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stderr[-6000:])

    def test_its_own_cases_pass(self):
        patch = guard.patch_text()
        for name in ("NanoCacheCopy.h", "NanoCacheCopy.cpp"):
            guard.extract(patch, f"{CACHE}/{name}", self.tmp)
        text = guard.extract(patch, f"{CACHE}/test/NanoCacheCopy_test.cpp", self.tmp)
        out = guard.run_gtest(self, [self.path("NanoCacheCopy.cpp"), self.path("NanoCacheCopy_test.cpp")],
                              [self.tmp], "copies")
        cases = re.findall(r"^TEST_F\((\w+), (\w+)\)", text, re.M)
        self.assertGreater(len(cases), 12)
        for suite, case in cases:
            self.assertIn(f"[       OK ] {suite}.{case}\n", out)

    def test_the_whole_script_on_a_made_up_device(self):
        if not shutil.which("bash"):
            self.skipTest("bash is not installed")
        root = os.path.realpath(self.tmp) + "/device"
        self.build(f'-DNANO_CACHE_ROOT="{root}"')

        def put(rel, text, mode=0o600):
            path = pathlib.Path(root + rel)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.unlink(missing_ok=True)
            path.write_text(text, encoding="utf-8")
            path.chmod(mode)
            return path

        def link(to, rel):
            path = pathlib.Path(root + rel)
            path.unlink(missing_ok=True)
            path.symlink_to(root + to)

        app, sd = "/data/user/0/com.retroarch.aarch64", "/data/media/0"
        config = "/mnt/user/0/emulated/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg"
        cache = pathlib.Path(root + "/data/system/nano_cache")
        cache.mkdir(parents=True)
        put("/data/system/thimsy_secrets/share.nas", "a password")
        put("/data/system/thimsy_secrets/Game [!].state", "a password")
        put(f"{sd}/ROMs/nes/Game [!].nes", "the game")
        put(f"{sd}/RetroArch/saves/Game [!].srm", "save 1")
        put(f"{app}/cores/nes_libretro_android.so", "the core", 0o700)
        put(f"{app}/shared_prefs/a.xml", "a setting")
        link("/data/system/thimsy_secrets/share.nas", f"{app}/shared_prefs/b.xml")
        put(config, 'savefile_directory = "/storage/emulated/0/RetroArch/saves"\n'
                    f'savestate_directory = "{root}/data/system/thimsy_secrets"\n')

        # The script as it is, but for where the device is; the tool gets the device's paths back.
        script = re.sub(r"(?<![\w}])/(data|mnt)/", lambda m: f"{root}/{m.group(1)}/", post(self, "gammaos/nano_cache.sh"))
        put("/bin/nano_cache.sh", script)
        for name, text in (("getprop", GETPROP.replace("@", root)), ("setprop", f'#!/bin/bash\necho "$@" >> {root}/props\n'),
                           ("log", f'#!/bin/bash\necho "$@" >> {root}/log\n'),
                           ("nano-cache-copy", f'#!/bin/bash\nroot={root}\nexec {self.path("tool")} "${{@//"$root"/}}"\n')):
            put(f"/bin/{name}", text, 0o755)

        def run(op):
            ran = subprocess.run(["bash", f"{root}/bin/nano_cache.sh", op], capture_output=True, text=True, timeout=60,
                                 env=dict(os.environ, PATH=f"{root}/bin:" + os.environ["PATH"]), umask=0o077)
            self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
            files = {str(p.relative_to(cache)): p for p in cache.rglob("*") if not p.is_dir()}
            for rel, p in files.items():
                self.assertFalse(p.is_symlink(), rel)
                self.assertNotIn("a password", p.read_text(encoding="utf-8"), rel)
                if rel != "manifest":
                    self.assertEqual(p.stat().st_mode & 0o777, 0o644, rel)
            return {rel: p.read_text(encoding="utf-8") for rel, p in files.items()}

        files = run("populate")
        self.assertEqual({k: v for k, v in files.items() if k not in ("manifest", "config/retroarch.cfg")},
                         {"rom/Game [!].nes": "the game", "cores/nes_libretro_android.so": "the core",
                          "saves/Game [!].srm": "save 1", "rom/Game [!].srm": "save 1", "shared_prefs/a.xml": "a setting"})
        self.assertIn("sys.gammaos.nano.cache_ready 1\n", pathlib.Path(root + "/props").read_text())
        self.assertGreaterEqual(pathlib.Path(root + "/log").read_text().count("refused"), 2)

        # At shutdown: a new save goes in, links in the places of files that were copied before do not.
        os.utime(put(f"{sd}/RetroArch/saves/Game [!].srm", "save 2"), (2000000000, 2000000000))
        link("/data/system/thimsy_secrets/share.nas", config)
        link("/data/system/thimsy_secrets/share.nas", f"{app}/shared_prefs/a.xml")
        files = run("sync_to_cache")
        self.assertEqual(files["saves/Game [!].srm"], "save 2")
        self.assertEqual(files["shared_prefs/a.xml"], "a setting")
        self.assertIn("savefile_directory", files["config/retroarch.cfg"])

    def test_nothing_else_in_the_script_copies(self):
        script = post(self, "gammaos/nano_cache.sh")
        code = re.sub(r"(?m)^\s*#.*$", "", script)
        self.assertEqual(re.findall(r"\b(?:cp|dd|install|rsync|ln)\s[^\n]*", code),
                         ['cp -p "$f" "$CACHE/rom/"'] * 2)   # from the cache to the cache
        for loop in re.findall(r'for f in ([^\n]*); do\n[^\n]*cp -p', code):
            self.assertTrue(loop.startswith('"$CACHE/'), loop)
        self.assertEqual(code.count("nano-cache-copy"), 1)
        bp = post(self, f"{NANO}/Android.bp")
        self.assertIn("nano-cache-copy", strings(module(bp, "gammaos-nano"), "required"))


class HostHeaders(util.TestCase):
    """The host modules compile against the C library AOSP builds host code with (test_app_lockdown_host_headers)."""

    def sources(self, folder, names):
        patch = guard.patch_text()
        for name in names:
            guard.extract(patch, f"{folder}/{name}", self.tmp)
        return [self.path(os.path.basename(n)) for n in names if n.endswith(".cpp")]

    def test_the_player(self):
        for name in ("NanoSlots.h", "libretro.h"):
            pathlib.Path(self.path(name)).write_text(post(self, f"{NANO}/{name}"), encoding="utf-8", newline="")
        # Its zlib comes from the tree's own module; this computer's headers stand in.
        for name in ("zlib.h", "zconf.h"):
            found = [d for d in ("/usr/include", "/usr/include/x86_64-linux-gnu") if os.path.isfile(f"{d}/{name}")]
            if not found:
                self.skipTest("zlib's headers are not installed")
            shutil.copy(f"{found[0]}/{name}", self.path(name))
        bp = arrangement.new_file(guard.patch_text(), f"{PLAYER}/Android.bp")
        tests = strings(module(bp, "nano_player_test"), "srcs")
        self.assertGreater(len(tests), 4)
        host.compile_with_aosp_headers(self, self.sources(PLAYER, list(HEADERS + BOTH_ENDS + PLAYERS_END) + tests),
                                       [self.tmp])

    def test_the_copies(self):
        names = ["NanoCacheCopy.h", "NanoCacheCopy.cpp", "nano_cache_copy.cpp", "test/NanoCacheCopy_test.cpp"]
        host.compile_with_aosp_headers(self, self.sources(CACHE, names), [self.tmp])


class DrasticNanoIsGone(util.TestCase):
    """The unused DS player (its deletion lines in mods/15-update-apps.sh stay)."""

    def test_no_file_of_it_is_left(self):
        patch = guard.patch_text()
        sections = re.findall(r"(?m)^diff --git a/(\S+) b/\S+\n(new file|deleted file|index|old mode)", patch)
        self.assertGreater(len(sections), 1000)
        gone = [(rel, what) for rel, what in sections
                if rel.startswith(("frameworks/base/cmds/drastic-nano/", "packages/apps/DrasticSf/"))]
        self.assertGreater(len(gone), 50)
        self.assertEqual({what for _, what in gone}, {"deleted file"})
        if os.path.isdir(os.path.join(util.AOSP, NANO)):
            self.assertFalse(os.path.exists(os.path.join(util.AOSP, "frameworks/base/cmds/drastic-nano")))

    def test_nothing_starts_or_builds_it(self):
        bp = re.sub(r"//[^\n]*", "", post(self, f"{NANO}/Android.bp"))   # no block comments; its globs hold /*
        for name in ("drastic-nano", "drastic_nano", "librcheevos_nano\","):
            self.assertEqual(bp.count(name), 1 if name.startswith("librc") else 0, name)
        self.assertEqual(bp.count('"DsScreenLayout.cpp"'), 1)   # its layout rule, still tested
        self.assertNotIn("populate_drastic", post(self, "system/core/rootdir/init.rc"))
        self.assertNotIn("drastic", post(self, "gammaos/nano_cache.sh"))
        self.assertNotIn("drastic-nano", post(self, f"{NANO}/gammaos-nano.rc"))
        for d in POLICIES:
            self.assertNotIn("drastic-nano", post(self, f"{d}/file_contexts"))
        self.assertNotIn("drastic-nano", post(self, "system/sepolicy/private/property_contexts"))

    def test_the_general_restart_stays(self):
        self.assertIn("on property:sys.gammaos.nano.restart_after_cancel=1", post(self, "system/core/rootdir/init.rc"))


if __name__ == "__main__":
    unittest.main()
