"""Thimsy's own name, not GammaOS's, in every text a user can read (OWNER_DECISIONS_45 brand-1..).

Scans the string sources Thimsy ships: the lines the patch adds (Nano's C++ string literals, resource
strings, i18n files, product models) and the installer's catalog, app strings and engine messages.
Where the text names the upstream project on purpose (what a device runs now, whose guide to follow,
a credit) it is on an explicit allowlist, so a new "GammaOS" in a menu, dialog or prompt fails here.
Identifiers (property names, packages, classes, file names, log tags) are not text a user reads and
are not scanned: only quoted string literals, XML text and i18n values and keys are.
"""

import glob
import json
import os
import re

from tests import util

PATCH = os.path.join(util.ROOT, "patches", "thimsy", "0001-thimsy.patch")
INSTALLER = os.path.join(util.ROOT, "installer")
NANO = "frameworks/base/cmds/gammaos-nano/"

# The OS name in any spelling: GammaOS, Gamma OS, GAMMA OS, GammaOS Next. Not Gamma-EQ, GammaRGB,
# GammaShares (feature names) and not the one-word identifier GammaOSNano (a surface/log tag, never
# shown; its i18n key was removed).
NAME = re.compile(r"gamma\s?os(?!nano)", re.I)

# Quoted C++/Java string literals in the patch's added lines that are NOT shown to a user. Whole
# literals only, never a substring: a new toast that merely contains one of these words must fail.
# 1. Old names kept so old settings still match, and layer/tag names that only dumpsys shows.
INTERNAL_EXACT = {
    "/GammaOS Toolbox",                  # old hidden-item ids Nano maps to the new rows (kRenamedRows)
    "/Saved Data Utility (GammaOS)",
}
INTERNAL_PATTERNS = (
    r"GammaOS Virtual[ A-Za-z0-9_.-]*",  # input device name to match (GamepadSettings, DisplayContent)
    r"GammaOS black backdrop",           # SurfaceFlinger layer name, dumpsys only
    r"GammaOS Nano",                     # MediaSession tag, dumpsys only
    # Identifiers and command text: the lower-case word joined to a dot, dash, slash or underscore
    # (properties, package names, paths, the gammaos-net command) and nothing like a sentence.
    r"(?:[^ ]+ )*[^ ]*(?:[./_-]gammaos|gammaos[./_-])[^ ]*(?: [^ ]+)* ?",
)


LOG_CALL = re.compile(r"\s*ALOG[VDIWE]\(")


def is_internal(lit, line=""):
    if lit == "gammaos" and line.strip().startswith('b.beginCategory("gammaos",'):
        return True                                     # the settings category id, not its title
    if LOG_CALL.match(line):
        return True       # logcat only, never shown (linux-next moved these Boot/Network lines: W39-SYNC035B)
    return lit in INTERNAL_EXACT or any(re.fullmatch(p, lit) for p in INTERNAL_PATTERNS)


# Installer text that names the upstream project on purpose: the firmware a device runs now, whose
# guide or unlock steps to follow, where a download came from. Reword here only by owner decision
# (OWNER_DECISIONS_45 brand-2).
UPSTREAM = re.compile(
    r"(official GammaOS Next|GammaOS Next 1\.2|GammaOS Next's installation guide|GammaOS's own"
    r"|GammaOS's guide|GammaOS's GitHub|GammaOS's UnisocTools|GammaOS or Thimsy|Thimsy or GammaOS"
    r"|runs GammaOS|GammaOS documents|as GammaOS publishes|GammaOS_Next)", re.I)
# Installer arb keys whose English text is such a reference (its translations keep the name).
UPSTREAM_ARB_KEYS = ("journeyUpdateNote", "unlockGuidedSubtitle")


def added_lines():
    """[(file in the patch, added line without the '+')] for every line the patch adds."""
    out, cur = [], None
    for line in util.slurp(PATCH, text=True).split("\n"):
        if line.startswith("diff --git "):
            cur = line.split(" b/", 1)[1]
        elif line.startswith("+") and not line.startswith("+++"):
            out.append((cur, line[1:]))
    return out


def removed_lines():
    out, cur = [], None
    for line in util.slurp(PATCH, text=True).split("\n"):
        if line.startswith("diff --git "):
            cur = line.split(" b/", 1)[1]
        elif line.startswith("-") and not line.startswith("---"):
            out.append((cur, line[1:]))
    return out


def string_literals(line):
    return re.findall(r'"((?:[^"\\]|\\.)*)"', line)


class Branding(util.TestCase):
    def test_patch_nano_string_literals_name_thimsy(self):
        """Quoted text in Nano's C++/Java sources the patch adds never says GammaOS to the user."""
        bad = []
        for f, line in added_lines():
            if not f.startswith(NANO) or not f.endswith((".cpp", ".h", ".java", ".hpp")):
                continue
            if f.endswith(("Check.java", "_test.cpp")):
                continue                                      # host test programs, never installed
            if line.lstrip().startswith(("//", "*", "/*")):
                continue
            for lit in string_literals(line):
                if NAME.search(lit) and not is_internal(lit, line):
                    bad.append("%s: %s" % (f, lit))
        self.assertEqual(bad, [])

    def test_patch_resource_strings_name_thimsy(self):
        """Text of resource strings the patch adds (XML element text) never says GammaOS."""
        bad = []
        for f, line in added_lines():
            if "/res/" not in f or not f.endswith(".xml") or line.lstrip().startswith("<!--"):
                continue
            for text in re.findall(r">([^<>]+)<", line):
                if NAME.search(text):
                    bad.append("%s: %s" % (f, text.strip()))
        self.assertEqual(bad, [])

    def test_patch_i18n_values_and_keys_name_thimsy(self):
        """Nano's i18n files (keys are the English text) have no GammaOS in a key or a value."""
        bad = [(f, l.strip()) for f, l in added_lines() if f.startswith(NANO + "ps3xmb/i18n/") and NAME.search(l)]
        self.assertEqual(bad, [])

    def test_orphan_i18n_key_removed_from_all_21_files(self):
        """"GammaOSNano" was a translation key nothing used; the patch removes it from all 21 languages."""
        gone = {os.path.basename(f) for f, l in removed_lines()
                if f.startswith(NANO + "ps3xmb/i18n/") and l.lstrip().startswith('"GammaOSNano":')}
        # Seven languages are whole files the patch adds: there the key is simply not in them.
        new = {os.path.basename(m) for m in re.findall(
            r"^diff --git a/(\S+) b/\S+\nnew file mode", util.slurp(PATCH, text=True), re.M)
            if m.startswith(NANO + "ps3xmb/i18n/")}
        self.assertEqual(len(gone | new), 21, sorted(gone | new))
        self.assertEqual(gone & new, set())
        self.assertFalse([1 for f, l in added_lines() if f.startswith(NANO + "ps3xmb/i18n/") and '"GammaOSNano"' in l])

    def test_product_models_say_thimsy(self):
        """Build.MODEL (what Windows shows for the MTP device, and Settings) is Thimsy in every product."""
        models = {f: l for f, l in added_lines() if l.startswith("PRODUCT_MODEL")}
        for mk in ("lineage_arm64_bgN.mk", "lineage_arm64_bvN.mk", "lineage_tv_arm64_bvN.mk"):
            hit = [l for f, l in models.items() if f.endswith(mk)]
            self.assertEqual(hit, ["PRODUCT_MODEL := Thimsy"], mk)
        self.assertEqual([l for l in models.values() if NAME.search(l)], [])

    def test_removed_i18n_key_was_not_the_last_entry(self):
        """The key's line ends in a comma, so the JSON stays valid after its removal."""
        for f, line in removed_lines():
            if f.startswith(NANO + "ps3xmb/i18n/") and "GammaOSNano" in line:
                self.assertTrue(line.rstrip().endswith(","), f)  # not the last entry: JSON stays valid

    def installer_files(self):
        pats = ["catalog/i18n/*.yaml", "catalog/devices/*.yaml", "catalog/profiles/*.yaml",
                "app/lib/l10n/*.arb", "engine/crates/*/src/*.rs", "app/lib/**/*.dart"]
        for p in pats:
            for f in sorted(glob.glob(os.path.join(INSTALLER, p), recursive=True)):
                yield f

    def test_installer_texts_only_name_upstream_on_purpose(self):
        """Installer yaml/arb/engine texts say GammaOS only where they name the upstream project."""
        bad = []
        for f in self.installer_files():
            rel = os.path.relpath(f, INSTALLER).replace(os.sep, "/")
            text = util.slurp(f, text=True)
            for n, line in enumerate(text.split("\n"), 1):
                if not NAME.search(line):
                    continue
                s = line.strip()
                if s.startswith(("#", "//", "///", "//!", "*")):
                    continue                                      # a comment
                if rel.endswith(".arb"):
                    key = re.match(r'"([^"]+)"', s)
                    if key and key.group(1) in UPSTREAM_ARB_KEYS:
                        continue
                elif rel.startswith("catalog/i18n/"):
                    key = re.match(r'"((?:[^"\\]|\\.)*)"\s*:', s)  # the English text is the key
                    if key and UPSTREAM.search(key.group(1)):
                        continue
                elif UPSTREAM.search(line) or "github.com/TheGammaSqueeze" in line:
                    continue
                if "RG_Cube_GammaOS_Next" in line or s.startswith("id:"):  # upstream file name; an identifier
                    continue
                bad.append("%s:%d: %s" % (rel, n, s[:120]))
        self.assertEqual(bad, [])

    def test_installer_i18n_keys_and_values_agree_on_attribution(self):
        """A translated installer text keeps GammaOS only when the English key does (no stray renames)."""
        en = util.slurp(os.path.join(INSTALLER, "catalog/i18n/en.yaml"), text=True)
        keys = [m for m in re.findall(r'^"((?:[^"\\]|\\.)*)"\s*:', en, re.M) if NAME.search(m)]
        self.assertTrue(keys)
        self.assertTrue(all(UPSTREAM.search(k) for k in keys), keys)
        for f in glob.glob(os.path.join(INSTALLER, "catalog/i18n/*.yaml")):
            for k in re.findall(r'^"((?:[^"\\]|\\.)*)"\s*:', util.slurp(f, text=True), re.M):
                if NAME.search(k):
                    self.assertIn(k, keys, f)

    def test_internal_allowlist_is_not_a_loophole(self):
        """The allowlist matches whole literals: a sentence that merely contains an allowed word is user text."""
        for lit in ("GammaOS Nano is busy", "Open gammaos settings", "GammaOS black backdrop is on",
                    "GammaOS Virtual pad connected, enjoy GammaOS", "Gamma OS Next is busy", "gammaos"):
            self.assertFalse(is_internal(lit), lit)
        for lit in ("persist.gammaos.shader.custom.target", "/system/etc/gammaos/device_keys.json",
                    "gammaos-net usb mtp 2>/dev/null", "com.gammaos.shadercontrol", "GammaOS Nano",
                    "/GammaOS Toolbox", "GammaOS Virtual Gamepad"):
            self.assertTrue(is_internal(lit), lit)

    def test_version_mod_rewrites_gammaos_product_names_and_device_name(self):
        """mods/05-version.sh turns a GammaOS ro.product.*model/name into Thimsy (Build.MODEL is the name
        Windows shows for MTP) and resets a GammaOS device_name from userdata once at first boot."""
        import subprocess
        mod = util.slurp(os.path.join(util.ROOT, "mods", "05-version.sh"), text=True)
        expr = re.search(r'-e "(/\^ro\\.product[^"]*)"', mod)
        self.assertTrue(expr, "no product rewrite in 05-version.sh")
        sample = ("ro.product.model=GammaOS Next Full\nro.product.system.name=Gamma OS\n"
                  "ro.product.odm.model=RGCUBE\nro.product.brand=Anbernic\nro.product.name=gammaos_next\n")
        out = subprocess.run(["sed", "-E", "-e", expr.group(1)], input=sample, capture_output=True,
                             text=True, check=True).stdout
        self.assertEqual(out, "ro.product.model=Thimsy\nro.product.system.name=Thimsy\n"
                              "ro.product.odm.model=RGCUBE\nro.product.brand=Anbernic\nro.product.name=Thimsy\n")
        self.assertIn("settings get global device_name", mod)
        self.assertIn("settings put global device_name Thimsy", mod)
        self.assertIn("grep -qi 'gamma *os'", mod)           # only a GammaOS name; a user's own name stays

    def test_mtp_manufacturer_is_thimsy(self):
        """The MTP DeviceInfo manufacturer is Thimsy (Build.MANUFACTURER is "unknown" and stays so); the model
        is still Build.MODEL."""
        svc = "packages/services/Mtp/src/com/android/mtp/MtpService.java"
        added = "\n".join(l for f, l in added_lines() if f == svc)
        self.assertIn('static final String MTP_MANUFACTURER = "Thimsy";', added)
        self.assertIn("new OnServerTerminated(), MTP_MANUFACTURER,", added)
        self.assertNotIn("new OnServerTerminated(), Build.MANUFACTURER,", added)
        self.assertNotIn("Build.MODEL,", added)         # the model argument line is not touched

    def test_mtp_friendly_name_reports_the_device_name(self):
        """MtpDatabase answers the MTP friendly name (what Windows shows for a device it has cached under an
        old name) with the device name when nothing usable is stored, or the stored name says GammaOS."""
        mtp = "frameworks/base/media/java/android/mtp/MtpDatabase.java"
        added = "\n".join(l for f, l in added_lines() if f == mtp)
        for needle in ("static String chooseFriendlyName(String stored, String deviceName, String model)",
                       "chooseFriendlyName(value, deviceName, Build.MODEL)",
                       "Settings.Global.DEVICE_NAME", "import android.os.Build;",
                       "import android.provider.Settings;", 'return "Thimsy";'):
            self.assertIn(needle, added)
        # the name is chosen only for the friendly-name property; the sync partner is left alone
        self.assertIn("if (property == MtpConstants.DEVICE_PROPERTY_DEVICE_FRIENDLY_NAME) {", added)
        m = re.search(r'matches\("([^"]*)"\)', added)
        self.assertTrue(m, "no GammaOS pattern in usableName")
        pat = re.compile(m.group(1).replace("\\\\", "\\").replace("(?s)", ""), re.S)

        def choose(stored, dev, model):          # python mirror of the Java order of preference
            usable = lambda n: n is not None and n.strip() != "" and not pat.fullmatch(n.lower())
            return next((n for n in (stored, dev, model) if usable(n)), "Thimsy")
        self.assertEqual(choose("", "Thimsy", "x"), "Thimsy")
        self.assertEqual(choose("GammaOS Next", "My Cube", "x"), "My Cube")
        self.assertEqual(choose("Gamma OS", "gammaos", "RGCUBE"), "RGCUBE")
        self.assertEqual(choose(None, None, None), "Thimsy")
        self.assertEqual(choose("Kitchen", "Thimsy", "x"), "Kitchen")
