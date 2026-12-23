"""The lockdown's host modules compile against the C library AOSP builds host code with.

Soong compiles host modules with clang, libc++ and the headers of glibc 2.17
(prebuilts/gcc/linux-x86/host/x86_64-linux-glibc2.17-4.8), which lack calls that every Linux of today has:
a file that builds with this computer's headers may not build in AOSP. Here clang reads each file with those
headers and the warnings of its Android.bp. Nothing is linked: the other tests run the code.
"""
import glob
import os
import shutil
import subprocess

from tests import util
from tests.unit import test_app_lockdown_guard as guard
from tests.unit import test_padmerge56 as pad

SYSROOT = "prebuilts/gcc/linux-x86/host/x86_64-linux-glibc2.17-4.8/sysroot"
ORDER = "frameworks/base/cmds/gammaos-nano/order"
SHAREFS = "frameworks/base/cmds/gammaos-sharefs"


def compile_with_aosp_headers(case, sources, includes=(), flags=()):
    """Checks SOURCES as a host module of AOSP 14 is compiled, without writing an object."""
    sysroot = os.path.join(util.AOSP, SYSROOT)
    if not os.path.isfile(os.path.join(sysroot, "usr/include/unistd.h")):
        pad.missing_prerequisite(case, f"the headers in {SYSROOT}")
    clang = shutil.which("clang++")
    libcxx = sorted(glob.glob("/usr/lib/llvm-*/include/c++/v1"))
    if not (clang and libcxx):
        case.skipTest("clang++ and libc++ are not installed")
    cmd = [clang, "--target=x86_64-linux-gnu", "--sysroot=" + sysroot, "-nostdinc++", "-isystem", libcxx[-1],
           "-std=gnu++17", "-fsyntax-only", "-Wall", "-Wextra", "-Werror", *flags,
           "-isystem", str(guard.ROOT / "tests/fixtures/nano_gtest")]
    for i in includes:
        cmd += ["-I", str(i)]
    for source in sources:
        built = subprocess.run([*cmd, str(source)], capture_output=True, text=True)
        case.assertEqual(built.returncode, 0, f"{source}\n{built.stderr[-6000:]}")


class HostHeaders(util.TestCase):
    def test_the_headers_are_the_old_ones(self):
        # The check itself: what glibc 2.17 lacks must fail here, or the tests below prove nothing.
        for name, text in (("random.cpp", "#include <sys/random.h>\n"),
                           ("gettid.cpp", "#include <unistd.h>\nint main() { return gettid(); }\n"),
                           ("memfd.cpp", "#include <linux/memfd.h>\n")):
            with open(self.path(name), "w", encoding="utf-8") as f:
                f.write(text)
            with self.assertRaises(AssertionError, msg=name):
                compile_with_aosp_headers(self, [self.path(name)])

    def test_the_orders(self):
        patch = guard.patch_text()
        for rel in ("NanoOrder.h", "NanoOrder.cpp", "NanoSetupGate.h", "test/NanoOrder_test.cpp",
                    "test/NanoSetupGate_test.cpp"):
            guard.extract(patch, f"{ORDER}/{rel}", self.tmp)
        compile_with_aosp_headers(self, [self.path(n) for n in ("NanoOrder.cpp", "NanoOrder_test.cpp",
                                                                "NanoSetupGate_test.cpp")], [self.tmp])

    def test_the_passwords(self):
        patch = guard.patch_text()
        for rel in ("NanoSecrets.h", "NanoSecrets.cpp", "test/nano_secrets_test.cpp"):
            guard.extract(patch, f"{SHAREFS}/{rel}", self.tmp)
        compile_with_aosp_headers(self, [self.path(n) for n in ("NanoSecrets.cpp", "nano_secrets_test.cpp")],
                                  [self.tmp])
