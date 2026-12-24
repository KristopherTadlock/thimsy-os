"""tools/dolphin (Dolphin's Android app from source in Docker) against the build mods/added-apps.txt installs.

Thimsy ships tools/dolphin's release build (THIMSY_BUILD), signed with the project's key. These check the
pins and the patch series (text-level, and applied to the pinned source when THIMSY_DOLPHIN_SRC names a
Dolphin clone), that added-apps.txt installs that build, what the default build installs as (Dolphin's
debug build type, beside the installed Dolphin), and run tools/dolphin's helpers and source steps on
fixtures."""
import hashlib
import importlib.util
import json
import os
import re
import shutil
import sys
import unittest
from unittest import mock

from tests import util

DOLPHIN = os.path.join(util.ROOT, "tools", "dolphin")
PATCHES = os.path.join(DOLPHIN, "patches")


def find_bash():
    """bash by its path, or None. On Windows only Git's own: the bare name, and the first bash on PATH outside
    Git Bash (System32's), start WSL. bin/bash.exe puts Git's grep, cp and the rest on PATH itself."""
    if os.name != "nt":
        return shutil.which("bash")
    for path in (r"C:\Program Files\Git\bin\bash.exe", r"C:\Program Files\Git\usr\bin\bash.exe"):
        if os.path.isfile(path):
            return path
    return None


BASH = find_bash()
needs_bash = unittest.skipUnless(BASH, "needs bash (on Windows, Git's)")


def build_sh():
    return util.slurp(os.path.join(DOLPHIN, "build.sh"), text=True)


def var(name):
    return re.search(rf"^{name}=(\S+)$", build_sh(), re.M).group(1)


def commit():
    return re.search(r"^DOLPHIN_COMMIT=([0-9a-f]{40})$", build_sh(), re.M).group(1)


def patch(name):
    return util.slurp(os.path.join(PATCHES, name), text=True)


def touched(text):
    """The files a patch changes."""
    return re.findall(r"^\+\+\+ b/(\S+)$", text, re.M)


def added_entry():
    """(file, fields) of Dolphin's line in mods/added-apps.txt, split the way 40-added-apps.sh does."""
    found = []
    for line in util.slurp(f"{util.MODS}/added-apps.txt", text=True).splitlines():
        if line.startswith("apk ") and "package=org.dolphinemu.dolphinemu " in line + " ":
            _kind, file, *pairs = re.split(r" {2,}", line)
            found.append((file, dict(p.split("=", 1) for p in pairs)))
    assert len(found) == 1, found
    return found[0]


def series():
    """[(patch file, source)] from tools/dolphin/patches/series."""
    out = []
    for line in util.slurp(os.path.join(PATCHES, "series"), text=True).splitlines():
        if line.strip() and not line.startswith("#"):
            name, source = line.split(None, 1)
            out.append((name, source))
    return out


def load(name):
    """tools/dolphin/NAME.py as a module, leaving no __pycache__ beside it (the source tarball packs tools/dolphin)."""
    spec = importlib.util.spec_from_file_location("dolphin_" + name, os.path.join(DOLPHIN, name + ".py"))
    module = importlib.util.module_from_spec(spec)
    dont_write, sys.dont_write_bytecode = sys.dont_write_bytecode, True
    try:
        spec.loader.exec_module(module)
    finally:
        sys.dont_write_bytecode = dont_write
    return module


class FindBash(util.TestCase):
    def find(self, system, *files):
        """find_bash() on SYSTEM (os.name) with FILES there, and WSL's bash the first on PATH."""
        with mock.patch.object(os, "name", system), \
                mock.patch.object(os.path, "isfile", lambda path: path in files), \
                mock.patch.object(shutil, "which", lambda name: r"C:\Windows\system32\bash.EXE"):
            return find_bash()

    def test_windows_never_takes_wsls(self):
        """PowerShell's PATH has System32's bash.exe, not Git's: running it would start WSL."""
        git = r"C:\Program Files\Git\bin\bash.exe"
        self.assertEqual(self.find("nt", git, r"C:\Windows\system32\bash.EXE"), git)
        self.assertIsNone(self.find("nt", r"C:\Windows\system32\bash.EXE"))


class DolphinPins(util.TestCase):
    def test_commit(self):
        sha = commit()
        self.assertIn(f"to dolphin-emu/dolphin {sha}", util.slurp(os.path.join(PATCHES, "series"), text=True))
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertIn(f"`{sha[:9]}`", readme)
        self.assertIn("docker compose run --rm dolphin", readme)

    def test_version_is_pinned(self):
        """build.sh pins the version git gives the commit (2609-382 for a33da0457) and stops on another."""
        self.assertRegex(var("DOLPHIN_VERSION"), r"^\d{4}-\d+$")
        self.assertEqual((commit(), var("DOLPHIN_VERSION"), var("THIMSY_BUILD")),
                         ("a33da0457293a4eafff6f7f2aabd86c739f4b58c", "2609-382", "3"))
        self.assertIn('[[ "$version" == "$DOLPHIN_VERSION" ]]', build_sh())
        # The file names carry the commit's first 9 characters, as added-apps.txt's line does.
        self.assertIn('name="dolphin-$version-${DOLPHIN_COMMIT:0:9}-thimsy$THIMSY_BUILD"', build_sh())

    def test_a_new_build_is_never_older_than_a_shipped_one(self):
        """The APK's versionCode is the commit's place on Dolphin's master, and Android refuses to install a
        lower one over an installed Dolphin (dolphin-replace.hook then leaves it as it is): going back to an
        older commit would reach nobody who has the newer build. Add each shipped version at the end; the same
        version with a higher THIMSY_BUILD installs over the last."""
        shipped = ["2609-197", "2609-382"]
        order = [tuple(map(int, v.split("-"))) for v in shipped]
        self.assertEqual(order, sorted(set(order)))
        self.assertEqual(var("DOLPHIN_VERSION"), shipped[-1])

    def test_the_patches_are_those_of_the_shipped_build(self):
        """What build 3, the APK added-apps.txt installs, was built with. A patch changed under the same
        THIMSY_BUILD would never reach a player: the image goes on installing the APK without it. So a changed
        patch set gets a new THIMSY_BUILD (test_added_apps_entry_is_this_build then waits for its APK) and its
        digest here. The owner decided that Dolphin gets no further patches (2026-12-20)."""
        digest = hashlib.sha256(b"".join(util.slurp(os.path.join(PATCHES, name)) for name, _ in series())).hexdigest()
        self.assertEqual((var("THIMSY_BUILD"), digest),
                         ("3", "54ad761bfe2cd2aa596284237c0369055868c8137eb3b39e22e27b66bf7a4512"))

    def test_added_apps_entry_is_this_build(self):
        """Thimsy ships this build: Dolphin's line in mods/added-apps.txt is build.sh's release APK
        (dolphin-<version>-<commit>-thimsy<N>.apk) from this repo's mirror release, with its source
        tarball beside it. Fails while the line still has TO-FILL-AFTER-BUILD (the mirror release and
        sha256, filled once the owner's signed build is mirrored)."""
        file, fields = added_entry()
        self.assertEqual(file, f"dolphin-{var('DOLPHIN_VERSION')}-{commit()[:9]}-thimsy{var('THIMSY_BUILD')}.apk")
        self.assertEqual((fields["name"], fields["package"]), ("Dolphin GameCube and Wii emulator",
                                                               "org.dolphinemu.dolphinemu"))
        line = " ".join(f"{k}={v}" for k, v in fields.items())
        self.assertNotIn("TO-FILL-AFTER-BUILD", line,
                         "Dolphin's line in mods/added-apps.txt: fill in the mirror release and sha256 of the "
                         "signed build (README: Dolphin from source)")
        self.assertRegex(fields["url"], r"^https://github\.com/KristopherTadlock/thimsy-os/releases/download/app-mirror-\d+/")
        self.assertTrue(fields["url"].endswith("/" + file), fields["url"])
        self.assertRegex(fields["sha256"], r"^[0-9a-f]{64}$")
        self.assertEqual(fields["source"], fields["url"][:-len(".apk")] + "-source.tar.xz")

    @needs_bash
    def test_placeholder_stops_the_image_build(self):
        """40-added-apps.sh refuses a line still TO FILL AFTER BUILD before it downloads anything."""
        mod = util.slurp(f"{util.MODS}/40-added-apps.sh", text=True)
        guard = mod.index('if [[ "$line" == *TO-FILL-AFTER-BUILD* ]]; then')
        self.assertLess(guard, mod.index('curl -fsSL'))
        step = mod[guard:mod.index("fi\n", guard) + 3]
        proc = util.run([BASH, "-c", 'line="$1"; file=x.apk\n' + step + "echo passed", "-",
                         "apk  x.apk  sha256=TO-FILL-AFTER-BUILD"])
        self.assertEqual(proc.returncode, 1)
        self.assertIn("x.apk still has values TO FILL AFTER BUILD", proc.stderr)
        proc = util.run([BASH, "-c", 'line="$1"; file=x.apk\n' + step + "echo passed", "-", "apk  x.apk  sha256=" + "a" * 64])
        self.assertEqual(proc.stdout, "passed\n")

    def test_signed_with_the_project_key_by_the_owner(self):
        """The release build signs with KEY_PROPERTIES, which the owner runs; build.sh never names a key
        file itself, and the testkey copy is only for trying on a Cube."""
        text = build_sh()
        code = re.sub(r"^\s*#.*$", "", text, flags=re.M)
        self.assertNotIn("keys/", code)
        self.assertIn('apk="$OUT/$name.apk"', code)
        self.assertIn('"$OUT/$name-testkey.apk"', code)
        self.assertIn("the owner (or the lead, with the owner's key) runs the release build with", text)

    def test_side_by_side_by_default(self):
        """The default build is Dolphin's debug build type (org.dolphinemu.dolphinemu.debug); build.sh
        checks the APK's versionName has the debug suffix and arm64-v8a alone."""
        text = build_sh()
        self.assertIn('\nVARIANT="${VARIANT:-debug}"\n', text)
        self.assertIn('want_version="$version-debug"', text)
        self.assertIn("grep -qx \"native-code: 'arm64-v8a'\"", text)
        init = util.slurp(os.path.join(DOLPHIN, "thimsy.init.gradle"), text=True)
        self.assertIn('abiFilters.retainAll(["arm64-v8a"])', init)
        self.assertIn('-I "$HERE/thimsy.init.gradle"', text)

    def test_skips_only_windows_submodules(self):
        skipped = re.search(r"^SKIP_SUBMODULES=\((.*)\)$", build_sh(), re.M).group(1).split()
        self.assertEqual(skipped, ["Externals/Qt", "Externals/FFmpeg-bin", "Externals/wil"])

    def test_image_has_what_build_sh_needs(self):
        """Every ANDROID_* variable build.sh stops without is set in the image."""
        dockerfile = util.slurp(os.path.join(DOLPHIN, "Dockerfile"), text=True)
        needed = re.findall(r'^: "\$\{(ANDROID_\w+):\?', build_sh(), re.M)
        self.assertEqual(needed, ["ANDROID_NDK", "ANDROID_CMAKE", "ANDROID_BUILD_TOOLS"])
        for name in needed:
            self.assertRegex(dockerfile, rf"(?m)^ENV {name}=\$ANDROID_HOME/\S+$", name)
        for arg in ("NDK_VERSION", "CMAKE_VERSION", "BUILD_TOOLS"):
            self.assertRegex(dockerfile, rf"(?m)^ARG {arg}=\d+(\.\d+)+$", arg)


class DolphinPatches(util.TestCase):
    def test_series_lists_every_patch_once(self):
        names = [name for name, _ in series()]
        # padmerge56 phase 8: no Dolphin patch (owner 2026-12-20, Q5
        # superseded) - 0004 is gone, config-only, build 3 stands.
        self.assertEqual(names, sorted(f for f in os.listdir(PATCHES)
                                       if f.endswith(".patch")))
        self.assertFalse(any(n.startswith("0004-") for n in names))
        self.assertEqual(len(names), len(set(names)))
        for i, name in enumerate(names, 1):
            self.assertTrue(name.startswith(f"{i:04d}-"), name)

    def test_build_sh_accepts_every_series_name(self):
        # build.sh refuses a series entry that is not NNNN-<slug>.patch before
        # applying anything; every name the real series lists must pass that
        # check (a slug may hold "_": 0002-memory-ww_check-... does), while
        # a path out of the folder still may not.
        self.assertIn("*[!a-z0-9_-]*", build_sh())
        self.assertNotIn("*[!a-z0-9-]*", build_sh())
        for name, _ in series():
            self.assertRegex(name, r"^\d{4}-[a-z0-9][a-z0-9_-]*\.patch$", name)

    def test_each_patch_names_its_source(self):
        for name, source in series():
            first = util.slurp(os.path.join(PATCHES, name), text=True).split("\n", 1)[0]
            m = re.match(r"From ([0-9a-f]{40}) ", first)
            self.assertTrue(m, f"{name}: not a git format-patch file")
            if not source.startswith("thimsy: "):
                self.assertIn(m.group(1), source, name)
                self.assertRegex(source, r"^https://github\.com/", name)
        own = [source.startswith("thimsy: ") for _name, source in series()]
        self.assertEqual(own, sorted(own))

    def test_own_patches_name_no_person(self):
        for name, source in series():
            if not source.startswith("thimsy: "):
                continue
            head = util.slurp(os.path.join(PATCHES, name), text=True).split("\n---\n", 1)[0]
            self.assertTrue(head.startswith("From " + "0" * 40 + " "), name)
            self.assertIn("\nFrom: Thimsy OS\n", head, name)
            self.assertNotRegex(head, r"[\w.+-]+@[\w-]+\.[\w.]+", name)

    def test_build_fix_touches_only_the_build(self):
        """0001 changes Dolphin's CMake only (still needed at a33da0457: Externals/implot passes
        "-include <path>" in a generator expression)."""
        text = patch("0001-build-under-a-w-path.patch")
        self.assertEqual(touched(text), ["CMake/DolphinDisableWarnings.cmake"])
        self.assertIn('+    if (NOT flag MATCHES "^[-/][Ww][^/]*$")\n', text)

    def test_no_state_save_before_the_game_starts(self):
        """0002 (crash 2: EmulationActivity.onSaveInstanceState -> NativeLibrary.SaveStateAs -> null pointer in
        libmain.so when the screen went off while a game was booting): the activity saves temp.sav only for a
        running or paused game, and the JNI SaveState and SaveStateAs return before State::Save* otherwise.
        LoadState is left as it is."""
        text = patch("0002-android-no-state-save-before-the-game-starts.patch")
        self.assertEqual(touched(text), [
            "Source/Android/app/src/main/java/org/dolphinemu/dolphinemu/activities/EmulationActivity.kt",
            "Source/Android/jni/MainAndroid.cpp"])
        self.assertIn("-        if (!isChangingConfigurations) {\n"
                      "+        // Only a game that has started (running or paused) has a state to save: while it is still\n", text)
        self.assertIn("+        if (!isChangingConfigurations && NativeLibrary.IsRunning()) {\n", text)
        # Core::IsRunning: s_state Running (a paused game too: pausing steps the CPU, the state stays Running).
        self.assertEqual(text.count("+  if (Core::IsRunning(system))\n"), 2)
        self.assertIn("+    State::Save(system, slot);\n", text)
        self.assertIn("+    State::SaveAs(system, GetJString(env, path));\n", text)
        self.assertNotIn("LoadState", "".join(l for l in text.splitlines(True) if l.startswith(("+", "-"))))

    def test_vsync_stays_on_while_the_speed_limit_is_off(self):
        """0003: fast forward (throttler off, or a speed other than 100%) no longer flips bVSyncActive, so the
        Vulkan swap chain is never recreated by it (CONFIG_CHANGE_BIT_VSYNC -> SwapChain::SetVSync); with VSync
        on and the speed limit off, Present leaves out frames closer together than the game's frame plus 5%
        (17.5 ms to 50 ms; UnthrottledPresent.h, tested by UnthrottledPresentLogic) instead. With VSync off or
        the speed limit on, the only per-frame work added is one flag test, computed where IsVSyncActive
        already was. No backend file changes."""
        text = patch("0003-vsync-stays-on-while-the-speed-limit-is-off.patch")
        self.assertEqual(touched(text), ["Source/Core/VideoCommon/CMakeLists.txt",
                                         "Source/Core/VideoCommon/Present.cpp", "Source/Core/VideoCommon/Present.h",
                                         "Source/Core/VideoCommon/UnthrottledPresent.h",
                                         "Source/Core/VideoCommon/VideoConfig.cpp",
                                         "Source/Core/VideoCommon/VideoConfig.h"])
        self.assertIn("-  g_ActiveConfig.bVSyncActive = IsVSyncActive(g_ActiveConfig.bVSync);\n", text)
        self.assertIn("+  g_ActiveConfig.bVSyncActive = g_ActiveConfig.bVSync;\n", text)
        self.assertIn("+  g_ActiveConfig.bVSyncSkipPresents = g_ActiveConfig.bVSyncActive && IsSpeedLimitOff();\n", text)
        self.assertIn("+  return Core::GetIsThrottlerTempDisabled() || Config::Get(Config::MAIN_EMULATION_SPEED) != 1.0;\n",
                      text)
        # Only presents with a frame (not the UI redraws of Present(nullptr)), only in that mode.
        self.assertIn("+  if (present_info != nullptr && g_ActiveConfig.bVSyncSkipPresents &&\n"
                      "+      SkipUnthrottledPresent(*present_info))\n", text)
        # A frame left out still goes to the GPU, and reports a present time (perf metrics, frame step).
        self.assertIn("+    g_vertex_manager->Flush();\n+    g_gfx->Flush();\n"
                      "+    present_info->actual_present_time = Clock::now();\n+    return;\n", text)
        # The choice is the pure UnthrottledPresent::Skip (UnthrottledPresentLogic runs it), on the host clock.
        self.assertIn("+  return UnthrottledPresent::Skip(\n"
                      "+      &m_unthrottled_present, present_info.emulated_timestamp,\n"
                      "+      Core::System::GetInstance().GetSystemTimers().GetTicksPerSecond(), Clock::now());\n", text)
        self.assertIn("+  UnthrottledPresent.h\n", text)
        self.assertIn("+  bool bVSyncSkipPresents = false;\n", text)
        added = "".join(l for l in text.splitlines(True) if l.startswith("+"))
        self.assertNotIn("SetVSync", added)

    def test_no_emulation_menu_hotkey(self):
        """Owner decision 2026-12-16: Dolphin's Emulation Menu hotkey is not added (Thimsy does not support it)."""
        for name, _source in series():
            changed = "".join(l for l in patch(name).splitlines(True) if l.startswith(("+", "-")))
            self.assertNotRegex(changed, r"(?i)emulation[ _]?menu", name)


def new_file(text, rel):
    """The contents of the file a patch creates at REL."""
    m = re.search(rf"^\+\+\+ b/{re.escape(rel)}\n@@ [^\n]*\n((?:\+[^\n]*\n)*)", text, re.M)
    assert m, rel
    return "".join(l[1:] + "\n" for l in m.group(1).splitlines())


# Runs UnthrottledPresent.h as 0003 creates it. CommonTypes.h stands in for Dolphin's (the same aliases).
UNTHROTTLED_COMMON_TYPES = """#pragma once
#include <chrono>
#include <cstdint>
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;
using DT = Clock::duration;
"""
UNTHROTTLED_TEST = r"""#include <cstdio>
#include <cstdlib>
#include "VideoCommon/UnthrottledPresent.h"
using namespace std::chrono;
using namespace VideoCommon::UnthrottledPresent;
static int failed = 0;
static void Check(bool ok, const char* what)
{
  std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
  failed += !ok;
}
static bool Near(DT a, DT b) { return a - b < microseconds(2) && b - a < microseconds(2); }
int main()
{
  const u32 tps = 486000000;  // GameCube
  // Interval
  Check(Interval(0, tps) == MIN_INTERVAL, "no emulated time (Immediate XFB): 17.5 ms");
  Check(Interval(tps / 60, tps) == MIN_INTERVAL, "a 60 Hz game frame plus 5%: 17.5 ms");
  Check(Near(Interval(tps / 50, tps), microseconds(21000)), "a 50 Hz game frame plus 5%: 21 ms");
  Check(Near(Interval(tps / 30, tps), microseconds(35000)), "a 30 Hz game frame plus 5%: 35 ms");
  Check(Interval(tps, tps) == MAX_INTERVAL, "a rare swap (loading screen): at most 50 ms");
  Check(Interval(~u64{0}, tps) == MAX_INTERVAL, "a huge gap does not overflow");
  Check(Interval(tps / 60, 0) == MIN_INTERVAL, "an unknown tick rate: 17.5 ms");
  // Skip
  State s;
  const TimePoint t0 = Clock::now();
  const u64 f = tps / 60;
  Check(!Skip(&s, 1000 * f, tps, t0), "the first frame after fast forward starts is shown");
  Check(Skip(&s, 1001 * f, tps, t0 + milliseconds(5)), "a frame 5 ms later is left out");
  Check(Skip(&s, 1002 * f, tps, t0 + milliseconds(17)), "a frame 17 ms after the shown one is left out");
  Check(!Skip(&s, 1003 * f, tps, t0 + microseconds(17500)), "a frame 17.5 ms after the shown one is shown");
  Check(s.last_shown == t0 + microseconds(17500), "a shown frame moves the last shown time");
  Check(Skip(&s, 1004 * f, tps, t0 + milliseconds(20)), "a left-out frame does not move it");
  Check(s.last_shown == t0 + microseconds(17500) && s.last_ticks == 1004 * f, "only the ticks move");
  Check(Skip(&s, 10 * f, tps, t0 + milliseconds(30)), "a state loaded (ticks back): 17.5 ms, 12.5 ms passed");
  Check(!Skip(&s, 11 * f, tps, t0 + milliseconds(36)), "and shown once 17.5 ms passed");
  const u64 pal = tps / 50;
  State p;
  Check(!Skip(&p, pal, tps, t0), "PAL: first shown");
  Check(Skip(&p, 2 * pal, tps, t0 + milliseconds(20)), "PAL: 20 ms is less than 21 ms");
  Check(!Skip(&p, 3 * pal, tps, t0 + milliseconds(22)), "PAL: 22 ms is shown");
  State r;
  Check(!Skip(&r, 1, tps, t0), "loading screen: first shown");
  Check(!Skip(&r, 1 + 10 * u64{tps}, tps, t0 + milliseconds(50)), "loading screen: shown after 50 ms");
  std::printf(failed ? "FAILED\n" : "all passed\n");
  return failed ? 1 : 0;
}
"""


class UnthrottledPresentLogic(util.TestCase):
    """0003's UnthrottledPresent::Interval and Skip, compiled from the patch with the host's C++ compiler: the
    frames shown during fast forward with VSync on (owner rule: a unit test per case)."""

    def test_skip_and_interval(self):
        cxx = shutil.which("g++") or shutil.which("clang++")
        if not cxx:
            self.skipTest("no C++ compiler on PATH")
        text = patch("0003-vsync-stays-on-while-the-speed-limit-is-off.patch")
        work = self.path("unthrottled")
        files = {"Source/Core/VideoCommon/UnthrottledPresent.h":
                 new_file(text, "Source/Core/VideoCommon/UnthrottledPresent.h"),
                 "Source/Core/Common/CommonTypes.h": UNTHROTTLED_COMMON_TYPES,
                 "test.cpp": UNTHROTTLED_TEST}
        for rel, body in files.items():
            os.makedirs(os.path.dirname(os.path.join(work, rel)), exist_ok=True)
            with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                f.write(body)
        exe = os.path.join(work, "test")
        self.assertOk(util.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I",
                                os.path.join(work, "Source/Core"), "-o", exe, os.path.join(work, "test.cpp")],
                               timeout=300))
        proc = util.run([exe])
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("all passed", proc.stdout)
        self.assertNotIn("FAIL", proc.stdout)


@unittest.skipUnless(os.environ.get("THIMSY_DOLPHIN_SRC") and shutil.which("git"),
                     "set THIMSY_DOLPHIN_SRC to a clone of dolphin-emu/dolphin with the pinned commit")
class DolphinPatchesApply(util.TestCase):
    def test_series_applies_to_the_pinned_commit(self):
        """Each patch in series applies, in order, to the pinned commit, as build.sh applies them (git apply),
        here to a scratch index so the clone's files are not touched."""
        src = os.environ["THIMSY_DOLPHIN_SRC"]
        env = {"GIT_INDEX_FILE": self.path("index")}
        self.assertOk(util.run(["git", "-C", src, "read-tree", commit()], env=env))
        for name, _source in series():
            proc = util.run(["git", "-C", src, "apply", "--cached", os.path.join(PATCHES, name)], env=env)
            self.assertEqual(proc.returncode, 0, f"{name}: {proc.stderr}")


# Dolphin's FetchContent declarations at a33da0457 (Externals/cubeb and, since 8a4bd4bc21, Externals/mGBA),
# with fixture commits.
CUBEB_LIST = ("find_package(Git REQUIRED)\ndolphin_fetchcontent_declare(\n  cubeb\n"
              "  GIT_REPOSITORY https://github.com/mozilla/cubeb.git\n"
              "  # We don't use GIT_SHALLOW here since GIT_TAG refers to a commit that's not a tag,\n"
              "  GIT_TAG " + "f" * 40 + "\n"
              "  PATCH_COMMAND ${GIT_EXECUTABLE} apply ${CMAKE_CURRENT_LIST_DIR}/cubeb.patch\n)\n")
MGBA_LIST = ("dolphin_fetchcontent_declare(\n  mgba\n  GIT_REPOSITORY https://github.com/mgba-emu/mgba.git\n"
             "  # Note: GIT_SHALLOW would fail because this isn't a tag.\n  GIT_TAG " + "e" * 40 + "\n)\n")


class DolphinManifestParsing(util.TestCase):
    BADGING = ("package: name='org.dolphinemu.dolphinemu.debug' versionCode='45679' versionName='2609-332-debug'"
               " platformBuildVersionName='17'\nminSdkVersion:'24'\ntargetSdkVersion:'37'\n"
               "application-label:'Dolphin Debug'\nnative-code: 'arm64-v8a'\n")
    CERTS = ("Signer #1 certificate DN: C=US, O=Android, CN=Android Debug\n"
             "Signer #1 certificate SHA-256 digest: " + "ab" * 32 + "\n"
             "Signer #1 certificate SHA-1 digest: " + "cd" * 20 + "\n")

    def test_badging(self):
        self.assertEqual(load("manifest").badging(self.BADGING), {
            "package": "org.dolphinemu.dolphinemu.debug", "versionCode": 45679, "versionName": "2609-332-debug",
            "label": "Dolphin Debug", "minSdk": 24, "targetSdk": 37, "abis": ["arm64-v8a"]})

    def test_signers(self):
        debug = [{"dn": "C=US, O=Android, CN=Android Debug", "sha256": "ab" * 32}]
        self.assertEqual(load("manifest").signers(self.CERTS), debug)
        # One signing scheme (v2 alone, as Gradle's debug signing gives): apksigner names it.
        v2 = ("V2 Signer: certificate DN: C=US, O=Android, CN=Android Debug\n"
              "V2 Signer: certificate SHA-256 digest: " + "ab" * 32 + "\n")
        self.assertEqual(load("manifest").signers(v2), debug)
        self.assertEqual(load("manifest").signers(""), [])


    def test_submodules(self):
        """Every fetched submodule with its whole commit, the first line too: git() strips what git says, so
        that line can lack the space the others start with, and its commit lost its first digit."""
        lines = (f" {'a' * 40} Externals/SDL/SDL (release-3.2.0)\n"
                 f"-{'b' * 40} Externals/Qt\n"
                 f"+{'c' * 40} Externals/curl/curl (heads/master)\n"
                 f" {'d' * 40} Externals/fmt/fmt\n")
        want = {"Externals/SDL/SDL": "a" * 40, "Externals/curl/curl": "c" * 40, "Externals/fmt/fmt": "d" * 40}
        for text in (lines, lines.strip()):
            self.assertEqual(load("manifest").submodules(text), want)
        self.assertEqual(load("manifest").submodules(""), {})


@unittest.skipUnless(shutil.which("git"), "needs git")
class DolphinManifest(util.TestCase):
    def test_manifest(self):
        src, out, here = self.path("src"), self.path("out"), self.path("dolphin")
        app = "src/Source/Android"
        self.write(f"{app}/app/build.gradle.kts", 'compileSdk = 37\nndkVersion = "30.0.15729638"\n')
        self.write(f"{app}/gradle/wrapper/gradle-wrapper.properties",
                   "distributionUrl=https\\://services.gradle.org/distributions/gradle-9.6.1-bin.zip\n")
        self.write(f"{app}/gradle/libs.versions.toml", '[versions]\nagp = "9.2.1"\nkotlin = "2.4.0"\n')
        self.write("src/Externals/cubeb/CMakeLists.txt", CUBEB_LIST)
        self.write("src/Externals/mGBA/CMakeLists.txt", MGBA_LIST)
        self.write("src/Externals/fmt/CMakeLists.txt", "add_library(fmt)\n")
        env = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
               "GIT_COMMITTER_DATE": "2026-11-29T20:57:34+01:00"}
        for cmd in (["git", "init", "-q"], ["git", "add", "-A"], ["git", "commit", "-q", "-m", "d"]):
            self.assertOk(util.run(cmd, cwd=src, env=env))
        sha = util.run(["git", "rev-parse", "HEAD"], cwd=src).stdout.strip()
        self.write("dolphin/patches/series", "# none\n")
        self.write("out/dolphin-a-debug.apk", b"apk")
        self.write("out/dolphin-a-source.tar.xz", b"src")
        self.write("out/notes.txt", "not an output")
        badging = self.write("badging.txt", DolphinManifestParsing.BADGING)
        certs = self.write("certs.txt", DolphinManifestParsing.CERTS)
        dest = self.path("out/dolphin-a-build-manifest.json")
        self.assertOk(util.run([sys.executable, "-I", os.path.join(DOLPHIN, "manifest.py"), dest, src, here, out,
                                "https://github.com/dolphin-emu/dolphin.git", sha, "1", "debug", badging, certs,
                                "Externals/Qt", "Externals/wil"], env={"DOLPHIN_NAME": "dolphin-a"}))
        m = json.loads(util.slurp(dest, text=True))
        d = m["dolphin"]
        self.assertEqual((d["commit"], d["commit_date"], d["variant"], d["thimsy_build"]),
                         (sha, "2026-11-29T20:57:34+01:00", "debug", 1))
        self.assertEqual((d["package"], d["versionName"], d["versionCode"], d["abis"]),
                         ("org.dolphinemu.dolphinemu.debug", "2609-332-debug", 45679, ["arm64-v8a"]))
        self.assertEqual(d["signers"][0]["sha256"], "ab" * 32)
        self.assertEqual(m["patches"], [])
        self.assertEqual(m["submodules"], {})
        self.assertEqual(m["submodules_skipped"], ["Externals/Qt", "Externals/wil"])
        self.assertEqual(m["fetched"], {
            "cubeb": {"repository": "https://github.com/mozilla/cubeb.git", "commit": "f" * 40,
                      "patched": "Externals/cubeb/cubeb.patch"},
            "mgba": {"repository": "https://github.com/mgba-emu/mgba.git", "commit": "e" * 40, "patched": None}})
        t = m["toolchain"]
        self.assertEqual((t["compileSdk"], t["ndk"], t["agp"], t["kotlin"], t["gradle"]),
                         (37, "30.0.15729638", "9.2.1", "2.4.0", "9.6.1"))
        self.assertEqual(m["outputs"], {"dolphin-a-debug.apk": hashlib.sha256(b"apk").hexdigest(),
                                        "dolphin-a-source.tar.xz": hashlib.sha256(b"src").hexdigest()})


class DolphinScripts(util.TestCase):
    @needs_bash
    def test_build_script(self):
        self.assertOk(util.run([BASH, "-n", os.path.join(DOLPHIN, "build.sh")]))
        text = build_sh()
        self.assertIn("\nset -euo pipefail\n", text)
        # git in work/dolphin never falls through to Thimsy's own repository.
        self.assertIn('\nexport GIT_CEILING_DIRECTORIES="$WORK"\n', text)
        # The signing passwords reach apksigner through its environment.
        self.assertIn("--ks-pass env:THIMSY_STOREPASS --key-pass env:THIMSY_KEYPASS", text)
        path = os.path.join(DOLPHIN, "manifest.py")
        compile(util.slurp(path, text=True), path, "exec")

    def fetch_step(self):
        text = build_sh()
        start = text.index("# The libraries Dolphin's CMake would clone while it configures\n")
        end = text.index("\n", text.index('[[ -d "$SRC/.FetchContent/cubeb" ]]', start)) + 1
        return text[start:end]

    def run_fetch_step(self, lists):
        src = self.path("src")
        for folder, text in lists.items():
            self.write(f"src/Externals/{folder}/CMakeLists.txt", text)
        log = self.path("git.log")
        # git logs what it is asked; mkdir and the checks run for real.
        stub = f'git() {{ echo "git $*" >>"{log}"; }}\n'
        proc = util.run([BASH, "-c", "set -euo pipefail\n" + stub + self.fetch_step()], env={"SRC": src})
        calls = util.slurp(log, text=True).replace(src, "SRC").splitlines() if os.path.exists(log) else []
        return proc, calls

    @needs_bash
    def test_fetches_each_fetchcontent_library(self):
        """Every library Dolphin's CMake would clone (cubeb, mGBA since 8a4bd4bc21) is fetched into
        .FetchContent/<name> at its pinned commit before the build, so the source tarball has it; a
        PATCH_COMMAND's patch is applied as FetchContent would. Folders with no declaration are left alone."""
        proc, calls = self.run_fetch_step({"cubeb": CUBEB_LIST, "mGBA": MGBA_LIST, "fmt": "add_library(fmt)\n"})
        self.assertOk(proc)
        self.assertEqual(proc.stdout, "fetched cubeb\nfetched mgba\n")
        self.assertEqual(calls, [
            "git -C SRC/.FetchContent/cubeb init -q",
            "git -C SRC/.FetchContent/cubeb remote add origin https://github.com/mozilla/cubeb.git",
            "git -C SRC/.FetchContent/cubeb fetch -q --depth 1 origin " + "f" * 40,
            "git -C SRC/.FetchContent/cubeb checkout -q --detach FETCH_HEAD",
            "git -C SRC/.FetchContent/cubeb apply SRC/Externals/cubeb/cubeb.patch",
            "git -C SRC/.FetchContent/mgba init -q",
            "git -C SRC/.FetchContent/mgba remote add origin https://github.com/mgba-emu/mgba.git",
            "git -C SRC/.FetchContent/mgba fetch -q --depth 1 origin " + "e" * 40,
            "git -C SRC/.FetchContent/mgba checkout -q --detach FETCH_HEAD"])

    @needs_bash
    def test_fetch_step_refuses_what_it_does_not_know(self):
        """A declaration with no full commit, or patched another way, stops the build; so does no cubeb."""
        for lists, message in (
                ({"cubeb": CUBEB_LIST.replace("f" * 40, "main")}, "no name, repository and commit in"),
                ({"cubeb": CUBEB_LIST.replace("${GIT_EXECUTABLE} apply ${CMAKE_CURRENT_LIST_DIR}/cubeb.patch",
                                              "patch -p1 < x")}, "patches cubeb in a way build.sh does not know"),
                ({"mGBA": MGBA_LIST}, "cubeb was not fetched")):
            with self.subTest(message=message):
                util.rmtree(self.path("src"))
                proc, _calls = self.run_fetch_step(lists)
                self.assertNotEqual(proc.returncode, 0)
                self.assertIn(message, proc.stderr)

    @needs_bash
    def test_key_is_checked_before_the_build(self):
        """A key inside tools/dolphin, a file that is not there and a key for the debug build are refused before
        anything is fetched or built."""
        text = build_sh()
        start = text.index('if [[ -n "${KEY_PROPERTIES:-}" ]]; then\n')
        self.assertLess(start, text.index('echo "== source"'))
        step = text[start:text.index("\nfi\n", start) + 4]
        self.write("co/tools/dolphin/key.properties", "x\n")
        self.write("co/keys/key.properties", "x\n")
        for variant, key, message in (("release", "keys/key.properties", None),
                                      ("release", "tools/dolphin/key.properties", "keep the key outside tools/dolphin"),
                                      ("release", "keys/key.propertis", "no file keys/key.propertis"),
                                      ("debug", "keys/key.properties", "add -e VARIANT=release")):
            with self.subTest(variant=variant, key=key):
                proc = util.run([BASH, "-c", 'set -euo pipefail\nHERE="$(realpath tools/dolphin)"\n' + step + "echo passed"],
                                cwd=self.path("co"), env={"VARIANT": variant, "KEY_PROPERTIES": key})
                if message:
                    self.assertFails(proc, message)
                else:
                    self.assertOk(proc)
                self.assertEqual(proc.stdout, "" if message else "passed\n")

    def test_keys_stay_out_of_git(self):
        ignored = util.slurp(os.path.join(util.ROOT, ".gitignore"), text=True).splitlines()
        for pattern in ("key.properties", "*.jks", "*.keystore", "/work/", "/out/"):
            self.assertIn(pattern, ignored)


# Stands in for Gradle: the APK of the build type asked for, with the app's assets.
GRADLEW = r"""#!/usr/bin/env bash
case "${@: -1}" in
  :app:assembleRelease) apk=release/app-release-unsigned.apk ;;
  :app:assembleDebug) apk=debug/app-debug.apk ;;
esac
mkdir -p "app/build/outputs/apk/${apk%/*}"
"$PYTHON" -I "$ZIP_ASSETS" "app/build/outputs/apk/$apk"
"""
ZIP_ASSETS = """import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr("AndroidManifest.xml", "x")
    for folder, _, names in os.walk("app/src/main/assets"):
        for name in names:
            path = os.path.join(folder, name)
            z.write(path, os.path.relpath(path, "app/src/main").replace(os.sep, "/"))
"""
# Copies the APK it is told to sign; "verify" answers as apksigner does for one signing scheme.
APKSIGNER = r"""#!/usr/bin/env bash
if [[ "$1" == verify ]]; then
  printf 'V2 Signer: certificate DN: CN=t\nV2 Signer: certificate SHA-256 digest: %s\n' "$SIGNED_WITH"
  exit
fi
while [[ $# -gt 0 && "$1" != --out ]]; do shift; done
cp "$3" "$2"
"""


@needs_bash
@unittest.skipUnless(shutil.which("unzip"), "needs unzip")
class DolphinAppSteps(util.TestCase):
    """build.sh from "== app" to its checks of the finished APK, run on a small Data/Sys with stand-ins for
    Gradle and the build tools: which APK it takes, and what stops it."""

    def run_steps(self, variant, change=("", ""), **env):
        text = build_sh()
        step = text[text.index('echo "== app ('):text.index('echo "== manifest"\n')]
        self.assertIn(change[0], step)
        if change[0]:
            step = step.replace(*change)
        for folder in ("work", "out"):
            util.rmtree(self.path(folder))
        os.makedirs(self.path("out"))
        for name in ("GC/font_western.bin", "GC/font_japanese.bin", "GC/dsp_rom.bin", "GC/dsp_coef.bin",
                     "GameSettings/G.ini", "Themes/Clean/logo.png"):
            self.write("work/dolphin/Data/Sys/" + name, "x")
        self.write("work/dolphin/Source/Android/gradlew", GRADLEW, 0o755)
        self.write("work/testkey.jks", "x")
        self.write("badging", "package: name='x' versionCode='1' versionName='2609-382%s'\nnative-code: 'arm64-v8a'\n"
                   % ("-debug" if variant == "debug" else ""))
        self.write("bt/aapt2", '#!/usr/bin/env bash\ncat badging\n', 0o755)
        self.write("bt/zipalign", '#!/usr/bin/env bash\ncp "$4" "$5"\n', 0o755)
        self.write("bt/apksigner", APKSIGNER, 0o755)
        proc = util.run([BASH, "-c", "set -euo pipefail\n" + step], cwd=self.tmp, env={
            "VARIANT": variant, "SRC": self.path("work/dolphin"), "WORK": self.path("work"), "OUT": self.path("out"),
            "HERE": DOLPHIN, "ANDROID_HOME": "/sdk", "ANDROID_CMAKE": "/sdk/cmake", "PYTHON": sys.executable,
            "ZIP_ASSETS": self.write("zip_assets.py", ZIP_ASSETS), "ANDROID_BUILD_TOOLS": self.path("bt"),
            "name": "dx", "version": "2609-382", "KEY_PROPERTIES": "", "DOLPHIN_CERT": var("DOLPHIN_CERT"),
            "SIGNED_WITH": "0" * 64, **env})
        return proc, sorted(os.listdir(self.path("out")))

    def test_each_variant_gives_its_own_apk(self):
        for variant, files in (("debug", ["dx-debug.apk"]), ("release", ["dx-testkey.apk", "dx-unsigned.apk"])):
            with self.subTest(variant=variant):
                proc, out = self.run_steps(variant)
                self.assertOk(proc)
                self.assertEqual(out, files)

    def test_a_release_is_never_the_debug_apk(self):
        proc, out = self.run_steps("release", ('task="assemble${VARIANT^}"', "task=assembleDebug"))
        self.assertFails(proc, "app-release-unsigned.apk")
        self.assertEqual(out, [])

    def test_an_apk_without_the_sys_folder_stops_the_build(self):
        """The first test build had none, and its GameCube games no fonts."""
        proc, _out = self.run_steps("debug", ('cp -r "$SRC/Data/Sys" "$assets/"\n', "\n"))
        self.assertFails(proc, "the APK has no assets/Sys/GC/font_western.bin")

    def test_only_thimsys_key_signs_the_shipped_apk(self):
        """An APK signed with another app's key would get the shipped name, and Android would refuse it over an
        installed Dolphin; nothing later looks at the signer."""
        self.assertIn(f"`{var('DOLPHIN_CERT')}`", util.slurp(os.path.join(util.ROOT, "README.md"), text=True))
        self.write("keys/key.properties", "storeFile=d.jks\nstorePassword=t\nkeyAlias=t\nkeyPassword=t\n")
        key = {"KEY_PROPERTIES": "keys/key.properties"}
        proc, out = self.run_steps("release", SIGNED_WITH=var("DOLPHIN_CERT"), **key)
        self.assertOk(proc)
        self.assertEqual(out, ["dx.apk"])
        proc, out = self.run_steps("release", SIGNED_WITH="ab" * 32, **key)
        self.assertFails(proc, "KEY_PROPERTIES names the wrong key", "digest: " + "ab" * 32)
        self.assertEqual(out, [])


@needs_bash
@unittest.skipUnless(shutil.which("git") and shutil.which("xz") and shutil.which("tar"), "needs git, tar and xz")
class DolphinSourceTarball(util.TestCase):
    """build.sh's source tarball step, run on a fixture: what git tracks in tools/dolphin, the patched
    sources and DOLPHIN_VERSION go in; a key, key.properties, .git and bytecode don't."""

    def tarball_step(self):
        text = build_sh()
        start = text.index('echo "== source tarball"\n')
        return text[start:text.index('echo "== app', start)]

    def test_packs_only_what_git_tracks(self):
        root, work, out = self.path("co"), self.path("co/work/dolphin"), self.path("co/out/dolphin")
        env = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
        self.write("co/tools/dolphin/build.sh", "#!/bin/sh\n")
        self.write("co/tools/dolphin/patches/series", "# none\n")
        self.assertOk(util.run(["git", "init", "-q"], cwd=root, env=env))
        self.assertOk(util.run(["git", "add", "tools"], cwd=root, env=env))
        self.assertOk(util.run(["git", "commit", "-q", "-m", "t"], cwd=root, env=env))
        # Left in the folder, not in git: none of it may be published.
        self.write("co/tools/dolphin/key.properties", "storePassword=secret\n")
        self.write("co/tools/dolphin/release.jks", b"key")
        self.write("co/tools/dolphin/__pycache__/m.cpython-312.pyc", b"pyc")
        self.write("co/work/dolphin/dolphin/Readme.md", "Dolphin\n")
        self.write("co/work/dolphin/dolphin/.git/HEAD", "ref\n")
        self.write("co/work/dolphin/dolphin/Externals/fmt/fmt/.git", "gitdir: x\n")
        self.write("co/work/dolphin/dolphin/Externals/fmt/fmt/format.h", "int x;\n")
        self.write("co/out/dolphin/dolphin-old-debug.apk", b"old")
        step = "set -euo pipefail\n" + self.tarball_step()
        proc = util.run([BASH, "-c", step], cwd=root, env={
            "ROOT": root, "WORK": work, "OUT": out, "name": "dx", "describe": "2609-332-gc241bf33a3",
            "count": "22839", "DOLPHIN_COMMIT": "c" * 40})
        self.assertOk(proc)
        self.assertEqual(sorted(os.listdir(out)), ["dx-source.tar.xz"])     # the last build's files go
        listing = util.run(["tar", "-tJf", f"{out}/dx-source.tar.xz"]).stdout.split()
        files = sorted(n for n in listing if not n.endswith("/"))
        self.assertEqual(files, ["dx-source/DOLPHIN_VERSION", "dx-source/dolphin/Externals/fmt/fmt/format.h",
                                 "dx-source/dolphin/Readme.md", "dx-source/tools/dolphin/build.sh",
                                 "dx-source/tools/dolphin/patches/series"])
        version = util.run(["tar", "-xJOf", f"{out}/dx-source.tar.xz", "dx-source/DOLPHIN_VERSION"]).stdout
        self.assertEqual(version, "DESCRIBE=2609-332-gc241bf33a3\nCOMMIT_COUNT=22839\nCOMMIT=" + "c" * 40
                         + "\nBRANCH=master\n")
        self.assertFalse(os.path.exists(f"{work}/source-tools"))
