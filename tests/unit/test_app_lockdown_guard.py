"""init's guard over an ordinary app's property writes (OWNER_DECISIONS_45 lockdown58-1).

The decision (system/core/init/app_order_guard.cpp) is compiled with g++ from the patch and run against
its own AOSP test. The policy that answers it is read from the sepolicy sources of an AOSP tree: the
domains the guard knows are the ones seapp_contexts gives to an app, every write of our own apps is allowed
by a rule, and no order is allowed to any app's domain. A policy build is not needed for that, and is not
claimed: set_prop rules and property_contexts are evaluated here, by the longest matching name.
"""
import os
import pathlib
import re
import shutil
import subprocess
import unittest

from tests import util
from tests.unit import test_padmerge56 as pad
from tests.unit import test_screen_arrangement as arrangement

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCH = ROOT / "patches/thimsy/0001-thimsy.patch"
INIT = "system/core/init"
POLICY = "system/sepolicy/private"
POLICY_DIRS = (POLICY, "system/sepolicy/public", "device/lineage/sepolicy/common/private",
               "device/phh/treble/sepolicy")
# seapp_contexts users that are apps, and the two Android starts itself outside the app range.
APP_USERS = ("_app", "_isolated", "_sdksandbox", "shared_relro", "webview_zygote")


def patch_text():
    return PATCH.read_bytes().decode("utf-8", "surrogateescape")


def extract(patch, rel, folder):
    text = arrangement.new_file(patch, rel)
    assert text is not None, f"the patch does not create {rel}"
    path = os.path.join(folder, os.path.basename(rel))
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)
    return text


def run_gtest(case, sources, includes, name, std="c++17", libs=()):
    """Builds SOURCES with the stand-in gtest and runs them; returns the output."""
    gxx = shutil.which("g++")
    if not gxx:
        case.skipTest("g++ is not installed")
    out = os.path.join(case.tmp, name)
    cmd = [gxx, "-std=" + std, "-O1", "-Wall", "-Wextra", "-Werror", "-pthread",
           "-I", str(ROOT / "tests/fixtures/nano_gtest")]
    for i in includes:
        cmd += ["-I", str(i)]
    built = subprocess.run(cmd + [str(s) for s in sources] + ["-o", out, *libs], capture_output=True, text=True)
    case.assertEqual(built.returncode, 0, built.stderr[-6000:])
    ran = subprocess.run([out], capture_output=True, text=True, timeout=120)
    case.assertEqual(ran.returncode, 0, (ran.stdout + ran.stderr)[-6000:])
    case.assertNotIn("SKIPPED", ran.stdout)
    return ran.stdout


def cpp_table(text, name):
    """The initialiser of the array NAME in the C++ TEXT, each row's string literals."""
    body = re.search(r"%s\[\] = \{(.*?)\n\};" % re.escape(name), text, re.S).group(1)
    return [tuple(re.findall(r'"([^"]*)"', row)) for row in body.splitlines() if '"' in row]


class Policy:
    """set_prop and property_contexts of a tree, enough to answer "may DOMAIN set NAME"."""

    def __init__(self, tree):
        self.contexts, self.rules, self.attributes = [], [], {}
        self.seapp = []
        for folder in POLICY_DIRS:
            root = os.path.join(tree, folder)
            for name in sorted(os.listdir(root)):
                path = os.path.join(root, name)
                if not os.path.isfile(path):
                    continue
                text = pathlib.Path(path).read_text(encoding="utf-8", errors="replace")
                lines = [line.split("#", 1)[0].strip() for line in text.splitlines()]
                if name == "property_contexts":
                    self._contexts(lines)
                elif name == "seapp_contexts":
                    self.seapp += [dict(p.split("=", 1) for p in line.split())
                                   for line in lines if line.startswith("user=")]
                elif name.endswith(".te"):
                    self._rules("\n".join(lines))

    def _contexts(self, lines):
        for line in lines:
            m = re.match(r"(\S+)\s+u:object_r:(\w+):s0(?:\s+(exact|prefix))?", line)
            if m:
                self.contexts.append((m.group(1), m.group(2), m.group(3) == "exact"))

    def _rules(self, text):
        for m in re.finditer(r"\bset_prop\(\s*(\{[^}]*\}|\w+)\s*,\s*(\{[^}]*\}|\w+)\s*\)", text):
            self.rules.append((m.group(1).strip("{} ").split(), m.group(2).strip("{} ").split()))
        for m in re.finditer(r"\ballow\s+(\{[^}]*\}|\w+)\s+(\{[^}]*\}|\w+):property_service\s+(?:\{[^}]*\bset\b[^}]*\}|set)\s*;",
                             text):
            self.rules.append((m.group(1).strip("{} ").split(), m.group(2).strip("{} ").split()))
        for m in re.finditer(r"\btype(?:attribute)?\s+(\w+)\s*,?\s*([\w\s,]*);", text):
            self.attributes.setdefault(m.group(1), set()).update(re.findall(r"\w+", m.group(2)))
        for m in re.finditer(r"\bapp_domain\((\w+)\)", text):
            self.attributes.setdefault(m.group(1), set()).add("appdomain")
        for m in re.finditer(r"\buntrusted_app_domain\((\w+)\)", text):
            self.attributes.setdefault(m.group(1), set()).add("untrusted_app_all")

    def type_of(self, name):
        exact = [t for n, t, e in self.contexts if e and n == name]
        if exact:
            return exact[-1]
        best = max((c for c in self.contexts if not c[2] and (name.startswith(c[0]) or c[0] == "*")),
                   key=lambda c: 0 if c[0] == "*" else len(c[0]), default=None)
        return best[1] if best else "default_prop"

    def names_of(self, domain):
        names, todo = {domain, "domain"}, [domain]
        while todo:
            for a in self.attributes.get(todo.pop(), ()):
                if a not in names:
                    names.add(a)
                    todo.append(a)
        return names

    def allows(self, domain, name):
        mine, kind = self.names_of(domain), self.type_of(name)
        for domains, types in self.rules:
            if any(d.startswith("-") and d[1:] in mine for d in domains) or kind not in types:
                continue
            if mine & set(domains):
                return True
        return False


class GuardDecision(util.TestCase):
    def test_the_guards_own_cases_pass(self):
        patch = patch_text()
        for name in ("app_order_guard.h", "app_order_guard.cpp", "app_order_guard_test.cpp"):
            extract(patch, f"{INIT}/{name}", self.tmp)
        out = run_gtest(self, [self.path("app_order_guard.cpp"), self.path("app_order_guard_test.cpp")],
                        [self.tmp], "guard")
        cases = re.findall(r"^TEST\((\w+), (\w+)\)", extract(patch, f"{INIT}/app_order_guard_test.cpp", self.tmp), re.M)
        self.assertGreater(len(cases), 20)
        for suite, case in cases:
            self.assertIn(f"[       OK ] {suite}.{case}\n", out)


class GuardWiring(unittest.TestCase):
    """What a host build of init's property service would need Android for: read from the patch."""

    def setUp(self):
        self.code = arrangement.section_post(patch_text(), f"{INIT}/property_service.cpp")

    def test_the_guard_runs_after_the_usual_check_on_both_kinds_of_name(self):
        control = self.code.index("AskControlPolicy(name, value, source_context); }, error)")
        plain = self.code.index("AskPolicy(source_context.c_str(), target_context); }, error)")
        self.assertLess(control, plain)
        self.assertIn("return PROP_ERROR_HANDLE_CONTROL_MESSAGE;", self.code[control:control + 160])
        self.assertIn("return PROP_ERROR_PERMISSION_DENIED;", self.code[plain:plain + 160])
        self.assertIn('*error = "SELinux permission check failed";', self.code[:plain])

    def test_the_uid_is_the_sockets_and_other_uids_ask_nothing(self):
        body = self.code[self.code.index("static bool AppMayWrite("):]
        self.assertIn("if (!GuardApplies(cr.uid, name)) return true;", body[:400])

    def test_the_policy_is_asked_itself_under_the_selinux_lock(self):
        body = self.code[self.code.index("static PolicyAnswer AskPolicy("):self.code.index("static DomainOwner")]
        self.assertIn("std::lock_guard{selinux_check_access_lock}", body)
        self.assertIn("security_compute_av(", body)
        self.assertIn("decision.allowed", body)

    def test_a_refusal_never_ends_init_nor_logs_the_value(self):
        body = self.code[self.code.index("static PolicyAnswer AskPolicy("):self.code.index("void NotifyPropertyChange(")]
        for word in ("FATAL", "abort", "CHECK(", "sleep", "value <<", "<< value"):
            self.assertNotIn(word, body)

    def test_the_test_is_in_inits_own_suite(self):
        bp = arrangement.section_post(patch_text(), f"{INIT}/Android.bp")
        self.assertIn('"app_order_guard.cpp",', bp)
        self.assertIn('"app_order_guard_test.cpp",', bp)


class PolicyAnswers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tree = util.AOSP
        cls.patch = patch_text()
        cls.test = arrangement.new_file(cls.patch, f"{INIT}/app_order_guard_test.cpp")
        cls.guard = arrangement.new_file(cls.patch, f"{INIT}/app_order_guard.cpp")
        cls.policy = None
        if all(os.path.isdir(os.path.join(cls.tree, d)) for d in POLICY_DIRS):
            cls.policy = Policy(cls.tree)

    def setUp(self):
        if self.policy is None:
            pad.missing_prerequisite(self, "the guard's policy check needs the sepolicy sources")

    def domains(self):
        return re.findall(r'^\s+\{"(\w+)", "(\w*)", (true|false)\},', self.guard, re.M)

    def test_the_guard_knows_every_app_domain_and_no_other(self):
        known = {name for name, _seinfo, _untrusted in self.domains()}
        given = {e["domain"] for e in self.policy.seapp if e["user"] in APP_USERS and "domain" in e}
        self.assertEqual(known, given)

    def test_a_domain_of_ours_names_the_seinfo_it_is_given_for(self):
        for name, seinfo, untrusted in self.domains():
            entries = [e for e in self.policy.seapp if e.get("domain") == name]
            if untrusted == "true":
                self.assertEqual(seinfo, "", name)
                continue
            for e in entries:
                ok = e.get("seinfo") == seinfo or (seinfo == "privapp" and e.get("isPrivApp") == "true")
                self.assertTrue(ok, f"{name}: {e} does not name {seinfo}")

    def test_the_policy_allows_every_write_our_apps_make(self):
        rows = cpp_table(self.test, "kWriters")
        self.assertGreater(len(rows), 55)
        for domain, app, name in rows:
            self.assertTrue(self.policy.allows(domain, name), f"{app} ({domain}) may not set {name}, "
                            f"a {self.policy.type_of(name)}")

    def test_the_policy_allows_no_app_an_order(self):
        rows = cpp_table(self.test, "kOrders")
        self.assertGreater(len(rows), 15)
        for (name,) in rows:
            for domain, _seinfo, _untrusted in self.domains():
                self.assertFalse(self.policy.allows(domain, name), f"{domain} may set {name}, "
                                 f"a {self.policy.type_of(name)}")

    def test_the_orders_keep_their_senders(self):
        for name in ("app_uninstall", "app_action", "cache_op", "nav", "restart", "do_launch", "net_cmd"):
            self.assertEqual(self.policy.type_of("sys.gammaos.nano." + name), "thimsy_order_prop")
            for domain in ("bootanim", "system_server", "system_app"):
                self.assertTrue(self.policy.allows(domain, "sys.gammaos.nano." + name), f"{domain} {name}")
        for domain in ("gammaossetupwizard", "system_app", "bootanim"):
            self.assertTrue(self.policy.allows(domain, "persist.gammaos.setupwizard_run"), domain)
        self.assertTrue(self.policy.allows("gammaoscustomization", "sys.gammaos.nano.cache_op"))

    def test_the_switch_has_no_writer_but_root(self):
        self.assertEqual(self.policy.type_of("persist.thimsy.app_orders"), "thimsy_guard_prop")
        for domain in ("bootanim", "system_server", "system_app", "platform_app", "shell", "untrusted_app"):
            self.assertFalse(self.policy.allows(domain, "persist.thimsy.app_orders"), domain)


if __name__ == "__main__":
    unittest.main()
