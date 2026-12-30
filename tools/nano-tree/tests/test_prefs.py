"""The settings schema inventory (portable_settings_plan.md §3.3 and §7.1 phase 0): every setting key
nano/ reads or writes has a row in tools/nano-tree/prefs.json, classified as the plan says. OA-47 keeps it
as the inventory of settings that are now local only; its "card" field marks the theme keys that OA-51
keeps on the card in Thimsy/theme.json.
Fork-only: it never gates an Android build. Run with

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_prefs.py

`python3 tools/nano-tree/tests/test_prefs.py --list` prints every scanned key with its class, its
portable ini name, the defaults the code passes and where it is first used.
`python3 tools/nano-tree/tests/test_prefs.py --update-globs` rewrites prefs-globs.txt after a key
under a persist.* glob row was added or dropped and its class was checked.
"""
from __future__ import annotations

import os
import re
import sys
import tempfile
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
sys.path.insert(0, TOOL_DIR)

from nanotree.config import Upstream  # noqa: E402
from nanotree.prefs import (_WORTH, KEY_FILES, Context, Found, Use, check_table, covering_row,  # noqa: E402
                            expand_runtime, glob_lines, linux_only, load_table, report, scan, scan_linux_script,
                            scan_props_file, scan_script, scan_text)
from nanotree.ratchets import read_list, write_list  # noqa: E402

NANO = os.path.join(ROOT, "nano")
TABLE = os.path.join(TOOL_DIR, "prefs.json")
GLOBS = os.path.join(TOOL_DIR, "prefs-globs.txt")
LIBRARY_FORMAT = os.path.join(ROOT, "LIBRARY-FORMAT.md")
GLOBS_HEADER = """The keys each persist.* glob row in prefs.json covers ("<glob> <key>"; tools/nano-tree/nanotree/prefs.py).
A glob takes in any new key under it, so test_prefs.py fails when this set changes: check the new key's
class (give it its own row if the glob's class is wrong for it), then
  python3 tools/nano-tree/tests/test_prefs.py --update-globs"""
# Keys with class "?" (the owner has not decided). The list in prefs.json may only shrink: classify a
# key, drop it from "unclassified" and lower this number. 9 at first; 14 once the scan listed the
# global button-action rules (persist.gammaos.gamepad.act*); 0 since OA-41 made those and the A/B swap D.
UNCLASSIFIED_BUDGET = 0


@unittest.skipUnless(os.path.isdir(NANO) and os.path.isfile(TABLE), "no nano/ or prefs.json here")
class Prefs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.table = load_table(TABLE)
        cls.rows = cls.table["rows"]
        cls.found = scan(NANO, linux_root=ROOT)

    def cls_of(self, key):
        r = covering_row(key, self.rows)
        self.assertIsNotNone(r, "no row for %s" % key)
        return r["class"]

    def row(self, key):
        for r in self.rows:
            if r["match"] == key:
                return r
        self.fail("no exact row for %s" % key)

    def test_every_key_has_a_row(self):
        problems = check_table(self.table, self.found)
        self.assertFalse(problems, "tools/nano-tree/prefs.json:\n  " + "\n  ".join(problems[:60]))

    def test_unclassified_only_shrinks(self):
        uncl = self.table["unclassified"]
        self.assertEqual(len(uncl), len(set(uncl)))
        self.assertLessEqual(len(uncl), UNCLASSIFIED_BUDGET,
                             "new unclassified keys: classify them (they may not be parked in the list)")
        self.assertEqual(sorted(uncl), sorted(r["match"] for r in self.rows if r["class"] == "?"))

    def test_scan_finds_the_known_shapes(self):
        f = self.found
        self.assertGreater(len(f), 900)
        self.assertIn("60000", f["system:screen_off_timeout"].defaults)          # a kSystem row
        self.assertIn("row", f["persist.gammaos.nano.iptv"].ops)                 # a kProp row
        self.assertIn("persist.gammaos.nano.screencal.", f)                       # a key prefix
        self.assertIn("persist.gammaos.gamepad.pa%d_pkg", f)                      # a printf template
        self.assertIn("persist.thimsy.wifi.enabled", f)                           # Linux-only code
        self.assertIn("en-US", f["persist.sys.locale"].defaults)
        self.assertNotIn("sys.x", f)                                              # tests are left out
        self.assertIn("gammaos-nano.rc", f["persist.gammaos.nano.overlay"].files)  # an init script
        self.assertIn("persist.thimsy.dexopt_done", f)                            # a shell script
        # The shader choosers' keys (NanoMenuPS3Menu.cpp, QA_SHADER_OPT_MENU): their option lists are the
        # shared model's (nano/shade/GlobalShaderModel.h), joined into the spec at run time.
        self.assertIn("persist.gammaos.shader.custom.scanline_density", f)
        self.assertIn("persist.gammaos.shader.custom.res_scale", f)
        self.assertIn("persist.gammaos.shader.blurfill.orientation", f)
        # A chooser spec packed into one literal, "key|options|title", is still read as one.
        packed = {}
        scan_text('x = "persist.gammaos.test.k|a:A,b:B|Title";', "t.cpp", packed)
        self.assertEqual(packed["persist.gammaos.test.k"].ops, {"spec"})
        self.assertIn("b", packed["persist.gammaos.test.k"].options[0])

    def test_linux_components_outside_nano(self):
        f = self.found
        for key, owner, where in (("persist.thimsy.audio.volume", "thimsy-session", "rust/crates/thimsy-session/"),):
            self.assertTrue(all(x.startswith(where) for x in f[key].files), key)
            self.assertIn(owner, self.row(key)["owner"])
            self.assertEqual(self.row(key)["class"], "D")
        # D50ssh keeps the SSH switch; since parity-14 it is also Wireless Debugging, which Nano's
        # row (settings.d/usb.inc) and the session's Debug module name too.
        ssh = "persist.thimsy.ssh.enabled"
        self.assertTrue(any(x.startswith("linux/board/") for x in f[ssh].files), ssh)
        self.assertIn("D50ssh", self.row(ssh)["owner"])
        self.assertEqual(self.row(ssh)["class"], "D")
        # D40time keeps network time; since SEAM-SYS Nano's Automatic Date & Time row names it too
        # (settings.d/sys.inc), so it keeps its owner but is no longer outside nano/ alone.
        ntp = "persist.thimsy.time.ntp"
        self.assertTrue(any(x.startswith("linux/board/") for x in f[ntp].files), ntp)
        self.assertIn("D40time", self.row(ntp)["owner"])
        self.assertEqual(self.row(ntp)["class"], "D")
        self.assertIn("1", f[ntp].defaults)
        self.assertIn("linux/board/common/rootfs-overlay/etc/init.d/deferred/D30net",
                      f["persist.thimsy.wifi.enabled"].files)                     # Nano and init both
        self.assertFalse([x for u in f.values() for x in u.files if "/tests/" in x])  # tests are left out

    def test_image_defaults(self):
        # The image's default settings: thimsy-prop boot --defaults stores them (S02props passes
        # thimsy-data's copy of mods/nano-theme.props, OA-35), and the scan reads KEY_FILES for them.
        self.assertEqual(KEY_FILES, ("mods/nano-theme.props",))
        u = self.found["persist.gammaos.nano.minima.bg"]
        self.assertIn("mods/nano-theme.props", u.files)
        self.assertIn("set", u.ops)
        self.assertIn("1a1a2e", u.defaults)
        self.assertIn("colorful-simplified-es-de", self.found["persist.gammaos.nano.esde.themeset"].defaults)
        s01 = os.path.join(ROOT, "linux", "board", "common", "rootfs-overlay", "etc", "init.d", "S02props")
        with open(s01, encoding="utf-8") as f:
            self.assertIn('--defaults "$R/usr/share/thimsy/persist-defaults.props"', f.read())

    def test_runtime_families(self):
        f = self.found
        self.assertEqual(f.problems, [])
        built = {k for k, u in f.items() if "built" in u.ops}
        for k in ("persist.gammaos.shader.blurfill.blur_scale", "persist.gammaos.shader.blurfill.luma_threshold",
                  "persist.gammaos.shader.crt-simple.curv",                       # GS_PARAM rows (shade/)
                  "persist.gammaos.hotkeys.save",                                 # kHot
                  "persist.gammaos.scraper.media.manual",                         # kExtraMedia
                  "persist.vendor.hue.aux",                                       # kField x main/aux
                  "persist.gammaos.gamepad.act_count", "persist.gammaos.gamepad.act%d_code",
                  "persist.gammaos.gamepad.pa%d_act%d_l",                         # "%sact..." x prefixes
                  "persist.gammaos.nano.pinned_pkgs_%d", "persist.gammaos.qs.blacklist_%d"):  # "%s_%d" x bases
            self.assertIn(k, built)
        self.assertEqual(f["persist.gammaos.hotkeys.save"].defaults, {"BUTTON_R1"})
        self.assertEqual(self.row("persist.gammaos.shader.blurfill.blur_scale")["class"], "M")  # OA-70
        self.assertEqual(self.cls_of("persist.gammaos.gamepad.act_count"), "D")

    def test_glob_keys_match_baseline(self):
        have = glob_lines(self.found, self.rows)
        want = read_list(GLOBS)
        msg = ["new: " + x for x in sorted(set(have) - set(want))] + ["gone: " + x for x in sorted(set(want) - set(have))]
        self.assertFalse(msg, "keys under persist.* glob rows differ from tools/nano-tree/prefs-globs.txt; check each "
                         "new key's class, then run tools/nano-tree/tests/test_prefs.py --update-globs:\n  "
                         + "\n  ".join(msg[:40]))

    def test_device_only_rules(self):
        # The ES-DE theme is on the card and mirrored to ES-DE (OA-51); the aspect ratio stays local (OA-51).
        for k, es in (("themeset", "ThemeSet"), ("variant", "ThemeVariant"), ("colorscheme", "ThemeColorScheme"),
                      ("fontsize", "ThemeFontSize")):
            r = self.row("persist.gammaos.nano.esde." + k)
            self.assertEqual((r["class"], r.get("es_de"), r.get("card")), ("P", es, "theme"))
            self.assertTrue(r["ini"].startswith("esde_theme."))
        aspect = self.row("persist.gammaos.nano.esde.aspectratio")
        self.assertEqual(aspect["class"], "M")
        self.assertNotIn("card", aspect)
        self.assertNotIn("es_de", aspect)
        # Hotkey buttons, RGB light settings and slide actions: device only (Q5).
        for k in ("save", "load", "fastforward", "rewind", "quit", "buttonmap", "screen"):
            self.assertEqual(self.cls_of("persist.gammaos.hotkeys." + k), "D")
        for k in ("persist.gammaos.rgb.effect", "persist.gammaos.rgb.enable", "persist.gammaos.primary.rgb_hex_custom",
                  "persist.gammargb.control", "persist.gammaos.rotate.down_action", "persist.gammaos.rotate.up_action",
                  "persist.gammaos.rotate.launch_target"):
            self.assertEqual(self.cls_of(k), "D", k)
        # Scraper account and API keys: never on the card (OA-32 Q6, kept by OA-47).
        for k in ("ssuser", "sspass", "tgdbkey"):
            self.assertEqual(self.cls_of("persist.gammaos.scraper." + k), "S")
        # The ScreenScraper developer credentials are no setting at all (OA-64 A21): only the
        # obfuscated copy compiled into Nano (OA-59).
        keys = {r["match"] for r in self.rows}
        for k in ("ssdevid", "ssdevpw"):
            self.assertNotIn("persist.gammaos.scraper." + k, keys)
        # Language is local like every Thimsy setting (OA-47); time zone and automatic time stay too.
        self.assertNotIn("card", self.row("persist.sys.locale"))
        for k in ("persist.sys.timezone", "persist.gammaos.nano.tz_olson", "global:auto_time", "global:auto_time_zone"):
            self.assertEqual(self.cls_of(k), "D", k)
        # Kiosk Mode and the system name stay on the device (Q13).
        self.assertEqual(self.cls_of("persist.gammaos.nano.kiosk"), "D")
        self.assertEqual(self.cls_of("persist.gammaos.nano.system_name"), "D")
        # [device.<model>] holds only screen-dependent keys.
        for r in self.rows:
            if r["class"] == "M":
                self.assertTrue(r["ini"].startswith("device.*."), r["match"])

    def test_search_engines_are_one_list(self):
        """The Internet Search row's choices and the schema's values are NanoSearchEngines.h's engines, in
        its order: an engine only one of them knows would be offered and then search Google."""
        def text(name):
            with open(os.path.join(NANO, name), encoding="utf-8", newline="") as f:
                return f.read()
        table = text("NanoSearchEngines.h").split("kEngines[] = {", 1)[1].split("};", 1)[0]
        engines = re.findall(r'\{\s*"([^"]*)",\s*"([^"]*)"', table)
        self.assertEqual(len(engines), 6)
        key = "persist.gammaos.nano.search_engine"
        row = re.search(r'\{"Internet Search", SettingSource::kProp, "%s", "([^"]*)",\s*"([^"]*)"\}' % re.escape(key),
                        text("NanoMenuPS3Menu.cpp"))
        self.assertIsNotNone(row)
        self.assertEqual(row.group(1), engines[0][0])
        self.assertEqual([tuple(c.split(":", 1)) for c in row.group(2).split(",")], engines)
        pref = self.row(key)
        self.assertEqual((pref["default"], pref["values"]), (engines[0][0], [k for k, _ in engines]))

    def test_oa41_rules(self):
        # The button-action rules (global and per-app) and the A/B swap are device only: they never travel,
        # not even to a unit of the same model.
        keys = ["persist.gammaos.gamepad.abxy_swap", "persist.gammaos.gamepad.pa", "persist.gammaos.gamepad.pa_count",
                "persist.gammaos.gamepad.pa%d_pkg", "persist.gammaos.gamepad.pa%d_act_count",
                "persist.gammaos.gamepad.act_count"]
        for field in ("code", "hold", "s", "l"):
            keys += ["persist.gammaos.gamepad.act%d_" + field, "persist.gammaos.gamepad.pa%d_act%d_" + field]
        for k in keys:
            self.assertIn(k, self.found, k)
            self.assertEqual(self.cls_of(k), "D", k)
            self.assertIn("OA-41", covering_row(k, self.rows)["note"], k)

    def test_theme_keys_are_the_only_card_keys(self):
        """OA-47 and OA-51: only the theme switches and each theme's settings are on the card, in theme.json."""
        theme = sorted(r["ini"] for r in self.rows if r.get("card") == "theme")
        self.assertEqual(len(theme), 30)
        self.assertEqual([r["match"] for r in self.rows if r.get("card") not in (None, "theme")], [])
        for r in self.rows:
            if r.get("card"):
                self.assertEqual(r["class"], "P", r["match"])
        if os.path.isfile(LIBRARY_FORMAT):
            # LIBRARY-FORMAT.md 4.26 lists the same keys.
            with open(LIBRARY_FORMAT, encoding="utf-8") as f:
                text = f.read()
            part = text[text.index("- **The theme keys (30)**"):text.index("- **Never in it, kept local:**")]
            listed = sorted(set(re.findall(r"`([a-z0-9_]+(?:\.[a-z0-9_]+)+)`", part)))
            self.assertEqual(theme, listed)

    def test_linux_only_keys_are_not_android_section(self):
        cfg = Upstream.load(ROOT)
        for key, u in self.found.items():
            if linux_only(u, cfg):
                self.assertNotEqual(self.cls_of(key), "A", "%s is named only by Linux code" % key)

    def test_scraper_keys_es_de_owns_stay_in_es_settings(self):
        for r in self.rows:
            if r["match"].startswith("persist.gammaos.scraper.") and r["class"] == "E" and not r["match"].endswith("."):
                self.assertTrue(r.get("es_de"), r["match"])

    def store_words(self):
        """The parts of a key's name for which Linux's settings store hides the value (is_secret_key)."""
        with open(os.path.join(ROOT, "rust", "crates", "thimsy-base", "src", "config.rs"), encoding="utf-8") as f:
            words = re.findall(r'"([^"]+)"', f.read().split("const SECRET_WORDS", 1)[1].split("];", 1)[0])
        self.assertIn("pass", words)
        return words

    def test_no_secret_key_is_portable(self):
        # Belt and braces for plan §7.2's safety tests: a key that looks like a credential is S.
        # Any part of the name counts (password_hash), at its start or end (doubletapwake is no "pw").
        words = tuple(self.store_words())
        for key in self.found:
            parts = re.split(r"[._:]", key.lower())
            if any(p.startswith(words) or p.endswith(words) for p in parts) \
                    or re.search(r"(user|key|devid)\Z", parts[-1]):
                c = self.cls_of(key)
                self.assertIn(c, ("S", "D", "R"), "%s looks like a credential but is class %s" % (key, c))

    def test_a_stored_sign_in_is_secret_and_hidden(self):
        """A masked settings row, and a playlist address (an IPTV provider's is
        get.php?username=...&password=...), is class S, and `thimsy-prop list` does not print it."""
        urls = {"persist.gammaos.nano.iptv.url", "persist.gammaos.nano.radio.url"}
        masked = {k for k, u in self.found.items() if "@password" in u.options}
        self.assertIn("persist.gammaos.scraper.sspass", masked)
        words = self.store_words()
        for key in sorted(masked | urls):
            self.assertIn(key, self.found)
            self.assertEqual(self.cls_of(key), "S", key)
            self.assertTrue(any(w in key.lower() for w in words), "%s: add it to SECRET_WORDS "
                            "(rust/crates/thimsy-base/src/config.rs)" % key)


class Unit(unittest.TestCase):
    def scan(self, text):
        out = {}
        scan_text(text, "x.cpp", out)
        return out

    def test_property_calls(self):
        f = self.scan('''
            char b[92]; property_get("persist.gammaos.nano.a", b, "7");   // "persist.gammaos.nano.c"
            bool x = property_get_bool("persist.gammaos.nano.b", true);
            int y = android::base::GetIntProperty("persist.gammaos.nano.d", -1);
            property_set("persist.gammaos.nano.e", "1");
            /* property_set("persist.gammaos.nano.f", "1"); */
            const char* k = "persist.gammaos.nano." "g";
        ''')
        self.assertEqual(f["persist.gammaos.nano.a"].defaults, {"7"})
        self.assertEqual(f["persist.gammaos.nano.b"].defaults, {"true"})
        self.assertEqual(f["persist.gammaos.nano.d"].defaults, {"-1"})
        self.assertEqual(f["persist.gammaos.nano.e"].ops, {"set"})
        self.assertNotIn("persist.gammaos.nano.c", f)
        self.assertNotIn("persist.gammaos.nano.f", f)
        self.assertIn("persist.gammaos.nano.g", f)
        self.assertEqual(f["persist.gammaos.nano.a"].ops, {"get"})

    def test_settings_rows_and_shell(self):
        f = self.scan('''
            {"Screen Timeout", SettingSource::kSystem, "screen_off_timeout", "60000", "15000:15 s,-1:Never"},
            {"IPTV", SettingSource::kProp, "persist.gammaos.nano.iptv", "true", "false:Off,true:On"},
            b.toggle("air", "Airplane", SettingSource::kGlobal, "airplane_mode_on", "0");
            system("setprop persist.sys.locale en-US; settings put secure ui_night_mode 2");
            snprintf(k, sizeof k, "persist.gammaos.gamepad.pa%d_pkg", i);
        ''')
        self.assertEqual(f["system:screen_off_timeout"].options, ["15000:15 s,-1:Never"])
        self.assertEqual(f["persist.gammaos.nano.iptv"].ops, {"row"})
        self.assertEqual(f["persist.gammaos.nano.iptv"].defaults, {"true"})
        self.assertEqual(f["global:airplane_mode_on"].defaults, {"0"})
        self.assertEqual(f["persist.sys.locale"].ops, {"set"})
        self.assertEqual(f["secure:ui_night_mode"].ops, {"set"})
        self.assertIn("persist.gammaos.gamepad.pa%d_pkg", f)

    def test_a_written_value_is_no_default(self):
        f = self.scan('''
            writeSettingValue(SettingSource::kProp, "persist.gammaos.nano.a", "0");
            if (saveSetting(SettingSource::kGlobal, "wifi_on", "1")) {}
            v = readSettingValue(SettingSource::kProp, "persist.gammaos.nano.b", "2");
            {SettingSource::kSystem, "font_scale", "persist.gammaos.nano.fontscale"},
        ''')
        self.assertEqual((f["persist.gammaos.nano.a"].ops, f["persist.gammaos.nano.a"].defaults), ({"set"}, set()))
        self.assertEqual((f["global:wifi_on"].ops, f["global:wifi_on"].defaults), ({"set"}, set()))
        self.assertEqual(f["persist.gammaos.nano.b"].defaults, {"2"})
        self.assertEqual(f["system:font_scale"].defaults, set())
        self.assertIn("persist.gammaos.nano.fontscale", f)

    def test_a_row_and_its_reader_share_a_default(self):
        """The EQ rows showed 0.5 where the sound used 4.0, under a glob row nothing compared."""
        f = self.scan('''
            {"Amount", SettingSource::kProp, "persist.sys.spk.amount", "0.5", "slider:0:4:0.1:1"},
            {"Mix", SettingSource::kProp, "persist.sys.spk.mix", "0.95", "slider:0:1:0.05:2"},
            {"On", SettingSource::kProp, "persist.sys.spk.on", "1", "0:Off,1:On"},
            {"Mode", SettingSource::kProp, "persist.sys.spk.mode", "auto", "auto:Auto,max:Max"},
            {"Level", SettingSource::kProp, "persist.sys.spk.level", "128", "slider:0:255:1:0"},
            c.amount.store(rf("persist.sys.spk.amount", 4.0f)); c.mix.store(rf("persist.sys.spk.mix", 0.950f));
            property_get_bool("persist.sys.spk.on", true); property_get("persist.sys.spk.mode", b, "");
            property_get_int32("persist.sys.spk.level", -1);
            property_get_int32("persist.sys.spk.rowless", 1); property_get_int32("persist.sys.spk.rowless", 2);
        ''')
        rows = [{"match": "persist.sys.spk.*", "class": "D", "note": "n"},
                {"match": "persist.sys.spk.level", "class": "D", "note": "n", "default_note": "-1 is unset"}]
        problems = check_table({"rows": rows, "unclassified": []}, f)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("persist.sys.spk.amount: its settings row and its readers use different defaults (0.5, 4.0f",
                      problems[0])

    def test_packed_spec(self):
        out = Found()
        scan_text('''
            act("Scanline Density", QA_SHADER_OPT_MENU,
                std::string("persist.gammaos.shader.custom.scanline_density|auto:Auto,fine:Fine,off:Off|Density"), 22);
            it.value = "@type|crt-simple:CRT|Type";
            LOGI("ro.gammaos.device is not set");
            ask("persist.gammaos.nano.packed=1,other");
        ''', "x.cpp", out)
        u = out["persist.gammaos.shader.custom.scanline_density"]
        self.assertEqual(u.ops, {"spec"})
        self.assertEqual(u.options, ["auto:Auto,fine:Fine,off:Off"])
        self.assertNotIn("@type", out)
        self.assertNotIn("ro.gammaos.device", out)
        text = "\n".join(out.problems)
        self.assertIn("packs key persist.gammaos.nano.packed into", text)
        self.assertEqual(len(out.problems), 1)
        # The ratchet: a spec key with no row fails, and so does an enum row missing a value the spec offers.
        rows = [{"match": "persist.gammaos.shader.custom.scanline_density", "class": "A",
                 "ini": "android.shader.custom.scanline_density", "type": "enum", "default": "auto",
                 "values": ["auto", "fine"], "note": "n"}]
        found = Found({"persist.gammaos.shader.custom.scanline_density": u})
        text = "\n".join(check_table({"rows": [], "unclassified": []}, found))
        self.assertIn("no row for persist.gammaos.shader.custom.scanline_density", text)
        text = "\n".join(check_table({"rows": rows, "unclassified": []}, found))
        self.assertIn("persist.gammaos.shader.custom.scanline_density: the code offers off (a settings row or a chooser "
                      "spec), which \"values\" lacks", text)

    def test_template_in_a_file_with_no_key(self):
        # A helper that builds keys from a prefix another file passes names no key itself, so _WORTH alone
        # would skip it; the template check reads it anyway, joined literals included.
        for body in ('snprintf(k, sizeof k, "%s_%d", base, i);', 'snprintf(k, sizeof k, "%s" "_%d", base, i);',
                     'snprintf(k, sizeof k, R"(%s_%d)", base, i);'):
            text = "void chunk(const char* base, int i) { char k[92]; %s }" % body
            self.assertIsNone(_WORTH.search(text))
            ctx, out = Context(), Found()
            scan_text(text, "helper.cpp", out, ctx)
            expand_runtime(out, ctx, ())
            self.assertIn("helper.cpp:1 builds keys from '%s_%d'", "\n".join(out.problems), body)
        ctx, out = Context(), Found()
        scan_text('void f(const char* base) { char k[92]; snprintf(k, sizeof k, "%s.top", base); }', "dot.cpp",
                  out, ctx)
        expand_runtime(out, ctx, ())
        self.assertIn("dot.cpp:1 builds keys from '%s.top'", "\n".join(out.problems))
        ctx, out = Context(), Found()
        scan_text('void f() { printf("%s: %d", a, b); printf("%s. Select to show", c); }', "log.cpp", out, ctx)
        expand_runtime(out, ctx, ())
        self.assertEqual(out.problems, [])

    def test_runtime_shapes_without_a_family(self):
        # "%s.suffix" templates and a key literal joined with + fail unless a family claims them.
        ctx, out = Context(), Found()
        scan_text('''
            void f(const char* base, const char* leaf, const char* p, int i) { char k[92];
                snprintf(k, sizeof k, "%s.top", base);
                snprintf(k, sizeof k, "%s.%s", base, leaf);
                snprintf(k, sizeof k, "%sact%d", p, i);
                std::string a = "persist.gammaos.nano.slot" + std::to_string(i);
                std::string b = std::string("persist.gammaos.nano.row") + "_count";
                std::string c = std::string("persist.q.pa") + std::to_string(i) + "_";
                std::string d = "persist.gammaos.nano.whole";
                int e = property_get_int32("persist.gammaos.nano.n", 0) + 1; }
        ''', "a.cpp", out, ctx)
        expand_runtime(out, ctx, ({"name": "rules", "file": "a.cpp", "templates": "%sact",
                                   "prefixes": ("persist.q.pa%d_",)},))
        self.assertIn("built", out["persist.q.pa%d_act%d"].ops)
        text = "\n".join(out.problems)
        self.assertIn("a.cpp:3 builds keys from '%s.top'", text)
        self.assertIn("a.cpp:4 builds keys from '%s.%s'", text)
        self.assertIn("a.cpp:6 joins key persist.gammaos.nano.slot to a value chosen at run time", text)
        self.assertIn("a.cpp:7 joins key persist.gammaos.nano.row to", text)
        self.assertEqual(len(out.problems), 4, text)                              # persist.q.pa is the family's
        self.assertIn("persist.gammaos.nano.slot", out)                           # still a key

    def test_linux_tree(self):
        # linux_files picks the overlay scripts and linux/src; the same run-time checks apply to linux/src.
        with tempfile.TemporaryDirectory() as root:
            files = {"linux/src/s/S.cpp": 'std::string k = "persist.thimsy.slot" + std::to_string(i);\n'
                                          'snprintf(k, n, "%s.top", base);\n',
                     "linux/src/s/tests/T.cpp": 'property_set("persist.thimsy.test", "1");\n',
                     "rust/crates/p/src/main.rs": "fn a<'a>(x: &'a str) -> &'static str { \"persist.thimsy.rust\" }\n"
                                                  'let k = format!("persist.thimsy.{x}.on");\n'
                                                  'let k = format!("persist.thimsy.{x:?}");\n',
                     "rust/crates/p/src/tests.rs": 'set("persist.thimsy.test", "1");\n',
                     "rust/crates/p/src/testing.rs": 'set("persist.thimsy.test", "1");\n',
                     "rust/crates/nano-rules/src/a.rs": 'const KEY: &str = "persist.thimsy.rule";\n',
                     "rust/crates/library/src/lib.rs": 'set("persist.thimsy.library", "1");\n',
                     "linux/board/common/rootfs-overlay/etc/init.d/S10x": '#!/bin/sh\nthimsy_persist "$K" 0\n'
                                                                          'thimsy_persist "persist.thimsy.q" 1\n',
                     "linux/board/common/post-build.d/20-x.sh": "thimsy_persist persist.thimsy.build 1\n"}
            for rel, body in files.items():
                path = os.path.join(root, *rel.split("/"))
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(body)
            found = scan(root, files=[], linux_root=root)
        self.assertEqual(sorted(found), ["persist.thimsy.%s.on", "persist.thimsy.q", "persist.thimsy.rule", "persist.thimsy.rust",
                                         "persist.thimsy.slot"])
        text = "\n".join(p for p in found.problems if "linux/" in p or "rust/" in p)
        self.assertIn("no row for persist.thimsy.%s.on (in rust/crates/p/src/main.rs:2)",
                      check_table({"rows": [], "unclassified": []}, found))
        self.assertIn("rust/crates/p/src/main.rs:3 builds key persist.thimsy.{x:?} at run time", text)
        self.assertIn("linux/src/s/S.cpp:1 joins key persist.thimsy.slot", text)
        self.assertIn("linux/src/s/S.cpp:2 builds keys from '%s.top'", text)
        self.assertIn('S10x:2: thimsy_persist "$K": the key is a variable', text)

    def test_linux_scripts(self):
        out = {}
        scan_linux_script("#!/bin/sh\n"
                          "# thimsy_persist persist.thimsy.c 1\n"
                          "\tthimsy_persist persist.thimsy.time.ntp 1\n"
                          "\tthimsy_ro ro.thimsy.device.audio.card ''\n"
                          "\tthimsy_build_prop ro.thimsy.build.type release\n"
                          "\tsetprop sys.thimsy.x 1\n", "linux/board/x/D40time", out)
        self.assertEqual(sorted(out), ["persist.thimsy.time.ntp", "ro.thimsy.build.type", "ro.thimsy.device.audio.card",
                                       "sys.thimsy.x"])
        self.assertEqual(out["persist.thimsy.time.ntp"].defaults, {"1"})
        self.assertEqual(out["ro.thimsy.device.audio.card"].defaults, {""})
        self.assertEqual(out["persist.thimsy.time.ntp"].calls, {"thimsy_persist"})

    def test_linux_script_forms(self):
        # Quoted keys are read; a key the scan cannot read is a problem, not a silent miss or a cut key.
        out = Found()
        scan_linux_script("#!/bin/sh\n"
                          'thimsy_persist "persist.thimsy.foo.enabled" 0\n'
                          "thimsy_ro 'ro.thimsy.device.x' 'a b'\n"
                          'thimsy_persist "$KEY" 1\n'
                          "thimsy_ro ${K} 1\n"
                          "thimsy_persist persist.thimsy.bar.$x 1\n"
                          'setprop "persist.thimsy.baz.${n}" 1\n'
                          "v=$(getprop persist.thimsy.get)\n"
                          'grep -q "^persist.thimsy.qux=1" "$THIMSY_CONFIG/persist.props"\n'
                          "sed -i '/^persist\\.thimsy\\.quux=/d' persist.props\n"
                          'while read -r l; do :; done < "$THIMSY_CONFIG/persist.props"\n'
                          "setprop bluetooth.$x 1\n", "linux/board/x/S99x", out)
        self.assertEqual(sorted(out), ["persist.thimsy.foo.enabled", "persist.thimsy.get", "ro.thimsy.device.x"])
        self.assertEqual(out["persist.thimsy.foo.enabled"].defaults, {"0"})
        self.assertEqual(out["ro.thimsy.device.x"].defaults, {"a b"})
        self.assertEqual(out["persist.thimsy.get"].ops, {"get"})
        text = "\n".join(out.problems)
        for want in ('S99x:4: thimsy_persist "$KEY": the key is a variable',
                     "S99x:5: thimsy_ro ${K}: the key is a variable",
                     "S99x:6: thimsy_persist persist.thimsy.bar.$x: the key is built with a $-expansion",
                     'S99x:7: setprop "persist.thimsy.baz.${n}": the key is built with a $-expansion',
                     "S99x:9: persist.thimsy.qux is in a grep, sed or awk line",
                     "S99x:10: persist\\.thimsy\\.quux is in a grep, sed or awk line"):
            self.assertIn(want, text)
        self.assertEqual(len(out.problems), 6, text)

    def test_key_files(self):
        # A key file's persist.* keys are set, with their values as defaults; anything else is a problem.
        with tempfile.TemporaryDirectory() as tmp:
            os.makedirs(os.path.join(tmp, "mods"))
            with open(os.path.join(tmp, "mods", "x.props"), "w", encoding="utf-8") as f:
                f.write("# c\n\npersist.gammaos.nano.a=1\nnot a line\nro.thimsy.x=2\n")
            found = Found()
            scan_props_file(tmp, "mods/x.props", "thimsy-prop boot --defaults", found)
            scan_props_file(tmp, "mods/none.props", "thimsy-prop boot --defaults", found)
        self.assertEqual(sorted(found), ["persist.gammaos.nano.a"])
        self.assertEqual(found["persist.gammaos.nano.a"].defaults, {"1"})
        self.assertEqual(found["persist.gammaos.nano.a"].files, {"mods/x.props"})
        text = "\n".join(found.problems)
        self.assertIn("mods/x.props:4: not a KEY=VALUE line", text)
        self.assertIn("mods/x.props:5: ro.thimsy.x is not a persist.* key, which thimsy-prop boot --defaults ignores",
                      text)
        self.assertIn("thimsy-prop boot --defaults: key file mods/none.props: no such file", text)
        self.assertEqual(len(found.problems), 3, found.problems)

    def test_scan_reads_the_key_files(self):
        # scan() with linux_root reads KEY_FILES itself; a script names no key file, so a variable key
        # in a script is a problem even under the old "# prefs: keys from FILE" comment.
        with tempfile.TemporaryDirectory() as root:
            files = {KEY_FILES[0]: "persist.gammaos.nano.ndstheme=3\n",
                     "linux/board/common/rootfs-overlay/etc/init.d/S01x": "#!/bin/sh\n"
                                                                           "# prefs: keys from mods/nano-theme.props\n"
                                                                           'thimsy_persist "$_key" ""\n'}
            for rel, body in files.items():
                path = os.path.join(root, *rel.split("/"))
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(body)
            found = scan(root, files=[], linux_root=root)
            os.remove(os.path.join(root, *KEY_FILES[0].split("/")))
            missing = scan(root, files=[], linux_root=root)
        self.assertEqual(sorted(found), ["persist.gammaos.nano.ndstheme"])
        self.assertEqual(found["persist.gammaos.nano.ndstheme"].defaults, {"3"})
        self.assertEqual(found["persist.gammaos.nano.ndstheme"].files, {KEY_FILES[0]})
        own = [p for p in found.problems if not p.startswith("runtime family")]  # nano/ is not scanned here
        self.assertEqual(len(own), 1, own)
        self.assertIn('S01x:3: thimsy_persist "$_key": the key is a variable', own[0])
        self.assertIn("thimsy-prop boot --defaults: key file %s: no such file" % KEY_FILES[0],
                      "\n".join(missing.problems))

    def test_owner(self):
        found = Found()
        for k, f in (("persist.thimsy.a", "linux/board/x/D40time"), ("persist.thimsy.b", "linux/src/s/S.cpp"),
                     ("persist.gammaos.c", "NanoMenu.cpp"), ("sys.thimsy.d", "linux/src/s/S.cpp"),
                     ("persist.thimsy.e", "linux/src/s/S.cpp")):
            u = Use()
            u.files.add(f)
            found[k] = u
        rows = [{"match": "persist.thimsy.a", "class": "D", "note": "n"},
                {"match": "persist.thimsy.b", "class": "D", "owner": "thimsy-session", "note": "n"},
                {"match": "persist.gammaos.c", "class": "D", "owner": "init", "note": "n"},
                {"match": "sys.*", "class": "R", "note": "n"},
                {"match": "persist.thimsy.*", "class": "D", "note": "n"}]
        text = "\n".join(check_table({"rows": rows, "unclassified": []}, found))
        self.assertIn("persist.thimsy.a: only linux/board/x/D40time name it", text)
        self.assertNotIn("persist.thimsy.b:", text)
        self.assertIn("persist.gammaos.c: \"owner\" init, but nothing outside nano/ names it", text)
        self.assertNotIn("sys.thimsy.d", text)
        self.assertIn("persist.thimsy.e: only", text)                             # a glob row is not enough

    def test_check_table(self):
        found = {}
        for k, d in (("persist.a.x", "1"), ("persist.a.y", ""), ("sys.z", ""), ("persist.b", "on")):
            u = Use()
            u.ops.add("get")
            if d:
                u.defaults.add(d)
            found[k] = u
        rows = [
            {"match": "persist.a.x", "class": "P", "ini": "home.x", "type": "bool", "default": "0", "encoding": "1/0",
             "note": "n"},
            {"match": "persist.e", "class": "P", "ini": "home.e", "type": "bool", "default": "1", "note": "n",
             "source": "manual"},
            {"match": "system:g", "class": "P", "ini": "home.g", "type": "int", "default": "1", "note": "n",
             "source": "manual"},
            {"match": "persist.f", "class": "P", "ini": "home.f", "type": "bool", "default": "1",
             "encoding": "true/false", "note": "n", "source": "manual"},
            {"match": "persist.a.*", "class": "P", "note": "n"},
            {"match": "persist.b", "class": "M", "ini": "home.b", "type": "string", "default": "on", "note": "n"},
            {"match": "persist.old", "class": "D", "note": "n"},
            {"match": "persist.c", "class": "?", "note": "n", "source": "manual"},
            {"match": "persist.d", "class": "S", "ini": "x.d", "note": "n", "source": "manual"},
            {"match": "persist.g", "class": "D", "type": "enum", "default": "", "values": ["auto"], "note": "n",
             "source": "manual"},
            {"match": "persist.h", "class": "D", "type": "enum", "default": "x", "note": "n", "source": "manual"},
            {"match": "persist.i", "class": "D", "type": "enum", "default": "auto", "values": ["auto"], "note": "n",
             "source": "manual"},
            {"match": "persist.j", "class": "D", "card": "theme", "note": "n", "source": "manual"},
            {"match": "persist.k", "class": "P", "ini": "home.k", "type": "string", "default": "", "card": "settings",
             "note": "n", "source": "manual"},
        ]
        problems = check_table({"rows": rows, "unclassified": []}, found)
        text = "\n".join(problems)
        self.assertIn("persist.a.x: default '0' is not one the code uses", text)
        self.assertIn("persist.a.*: a class P row must name one key", text)
        self.assertIn("persist.b: class M, but its ini key home.b is not in [device.*]", text)
        self.assertIn("no row for sys.z", text)
        self.assertIn("stale row persist.old", text)
        self.assertIn("persist.c: class ?, but not in the unclassified list", text)
        self.assertIn("persist.d: class S never goes on the card", text)
        self.assertIn("persist.e: a bool, but its device-store encoding is None", text)
        self.assertIn("persist.f: default '1' is not in its encoding true/false", text)
        self.assertIn("system:g: a settings-provider key on the card for Linux too, but no \"linux\"", text)
        self.assertIn("persist.g: an enum whose default '' is not one of its values (auto)", text)
        self.assertIn("persist.h: an enum, but no \"values\"", text)
        self.assertNotIn("persist.i", text)
        self.assertIn("persist.j: card theme, but no \"ini\" names it in that file", text)
        self.assertIn("persist.k: card 'settings' is not one of theme", text)
        self.assertNotIn("persist.a.y", text)        # covered by the glob

    def test_scripts(self):
        out = {}
        scan_script("# property:persist.gammaos.nano.c=1\n"
                    "on property:sys.a=1 && property:persist.gammaos.nano.a=\n"
                    "    setprop persist.gammaos.nano.a 1\n"
                    '[ "$(getprop persist.thimsy.b)" = 1 ] && exit 0\n'
                    "    setprop bluetooth.profile.x false\n", "x.rc", out)
        self.assertEqual(sorted(out), ["persist.gammaos.nano.a", "persist.thimsy.b", "sys.a"])
        self.assertEqual(out["persist.gammaos.nano.a"].ops, {"get", "set"})

    def test_runtime_families(self):
        ctx = Context()
        out = Found()
        scan_text('''
            struct Def { const char* suffix; float def; };
            const Def kA[] = { {"one.x", 1.0f}, {"one.y", 2.0f}, };
            static const char* kList = "persist.q.list";
            void f() { std::string k = std::string("persist.q.") + d.suffix; snprintf(k, 9, "%sact%d_code", p);
                       readList(kList); readList("persist.q.other"); readList(base); readList(kNope);
                       snprintf(k, 9, "%s_%d", base, i); snprintf(k, 9, "%sstray", p); }
            std::string pre() { return "persist.q.pa"; }
        ''', "a.cpp", out, ctx)
        fams = (
            {"name": "table", "file": "a.cpp", "prefix": "persist.q.", "array_type": "Def", "field": 0},
            {"name": "templ", "file": "a.cpp", "templates": "%sact", "prefixes": ("persist.q.", "persist.q.pa%d_")},
            {"name": "chunks", "file": "a.cpp", "templates": "%s_%d", "bases_from": ("readList",), "params": ("base",)},
            {"name": "gone", "file": "b.cpp", "templates": "%sz", "prefixes": ("persist.z.",)},
        )
        expand_runtime(out, ctx, fams)
        for k in ("persist.q.one.x", "persist.q.one.y", "persist.q.act%d_code", "persist.q.pa%d_act%d_code",
                  "persist.q.list_%d", "persist.q.other_%d"):
            self.assertIn("built", out[k].ops, k)
        text = "\n".join(out.problems)
        self.assertIn("cannot resolve kNope", text)
        self.assertIn("'%sstray' with a prefix chosen at run time", text)
        self.assertIn("'gone': b.cpp is not scanned", text)
        self.assertNotIn("persist.q.base_%d", out)
        # A key prefix with an exact row needs a family (or a glob).
        rows = [{"match": "persist.q.", "class": "D", "note": "n"}, {"match": "persist.r.", "class": "D", "note": "n"},
                {"match": "persist.s.*", "class": "D", "note": "n"}]
        found = Found()
        for k in ("persist.q.", "persist.r.", "persist.s."):
            found[k] = Use()
        found.family_prefixes.add("persist.q.")
        text = "\n".join(check_table({"rows": rows, "unclassified": []}, found))
        self.assertIn("persist.r. is a key prefix", text)
        self.assertNotIn("persist.q. is a key prefix", text)
        self.assertNotIn("persist.s. is a key prefix", text)

    def test_part_of(self):
        found = {}
        for k in ("persist.l", "persist.l_%d", "persist.m_%d", "persist.n_%d"):
            found[k] = Use()
        rows = [
            {"match": "persist.l", "class": "A", "ini": "android.l", "type": "list", "default": "", "note": "n"},
            {"match": "persist.l_%d", "class": "A", "part_of": "persist.l", "note": "n"},
            {"match": "persist.m_%d", "class": "D", "part_of": "persist.l", "note": "n"},
            {"match": "persist.n_%d", "class": "A", "part_of": "persist.gone", "ini": "android.n", "note": "n"},
        ]
        text = "\n".join(check_table({"rows": rows, "unclassified": []}, found))
        self.assertNotIn("persist.l_%d", text)
        self.assertIn("persist.m_%d: class D, but it is part of persist.l, class A", text)
        self.assertIn("persist.n_%d: part_of persist.gone, which has no row", text)
        self.assertIn("persist.n_%d: part of persist.gone, whose ini key covers it", text)

    def test_part_of_ends_at_a_whole_row(self):
        """A portable row that is part of itself, or of another part, would never need an ini key."""
        rows = [{"match": "persist.a", "class": "P", "part_of": "persist.a", "note": "n"},
                {"match": "persist.b", "class": "P", "ini": "home.b", "type": "string", "default": "", "note": "n"},
                {"match": "persist.b_*", "class": "P", "part_of": "persist.b", "note": "n"}]
        found = {k: Use() for k in ("persist.a", "persist.b", "persist.b_1")}
        problems = check_table({"rows": rows, "unclassified": []}, found)
        self.assertEqual(len(problems), 2, problems)
        self.assertIn("persist.a: part_of persist.a, which is itself part of persist.a", problems[0])
        self.assertIn("persist.b_*: a class P row must name one key, not a glob", problems[1])

    def test_covering_row(self):
        rows = [{"match": "a.*"}, {"match": "a.b.*"}, {"match": "a.b.c"}]
        self.assertIs(covering_row("a.b.c", rows), rows[2])
        self.assertIs(covering_row("a.b.d", rows), rows[1])
        self.assertIs(covering_row("a.x", rows), rows[0])
        self.assertIsNone(covering_row("b.x", rows))


def _list() -> int:
    for line in report(scan(NANO, linux_root=ROOT), load_table(TABLE)["rows"]):
        print(line)
    return 0


def _update_globs() -> int:
    lines = glob_lines(scan(NANO, linux_root=ROOT), load_table(TABLE)["rows"])
    write_list(GLOBS, GLOBS_HEADER, lines)
    print("prefs-globs.txt: %d keys" % len(lines))
    return 0


if __name__ == "__main__":
    if sys.argv[1:] == ["--list"]:
        sys.exit(_list())
    if sys.argv[1:] == ["--update-globs"]:
        sys.exit(_update_globs())
    unittest.main()
