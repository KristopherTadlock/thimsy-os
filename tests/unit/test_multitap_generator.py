"""padmerge56 M8: the RetroArch multitap table generator is deterministic -
byte-identical output whatever order the filesystem or adapters file lists
things in, duplicate games merged, ambiguous .dat basenames refused.
(Q12 itself - adapter device ids/options, database coverage - is deferred
to phase 7; shipped adapters.json is still unfilled and errors.)"""
import importlib.util
import json
import pathlib
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location(
    "generate_multitap", ROOT / "tools/retroarch-multitap/generate_multitap.py")
gen = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gen)

DAT = """game (
    name "Zeta Party"
    users 4
)
game (
    name "Alpha Duo"
    users 2
)
game (
    name "Zeta Party"
    users 3
)
game (
    name "Mid Quartet"
    users "4"
)
"""


def adapters(order=("snes", "psx")):
    all_adapters = {
        "snes": {"dat": "snes.dat", "core": "snes9x",
                 "adapter": {"remap": {"input_libretro_device_p2": "257",
                                       "input_libretro_device_p1": "257"},
                             "options": {}}},
        "psx": {"dat": "psx.dat", "core": "pcsx",
                "adapter": {"remap": {}, "options": {"multitap": "enabled"}}},
    }
    return {k: all_adapters[k] for k in order}


class MultitapGenerator(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.db = pathlib.Path(self.tmp.name)
        (self.db / "snes.dat").write_text(DAT)
        (self.db / "psx.dat").write_text(DAT)

    def tearDown(self):
        self.tmp.cleanup()

    def test_deterministic_and_merged(self):
        a = gen.generate(str(self.db), adapters())
        b = gen.generate(str(self.db), adapters(("psx", "snes")))
        self.assertEqual(json.dumps(a, sort_keys=True), json.dumps(b, sort_keys=True))
        zeta = [r for r in a if r["game"] == "Zeta Party" and r["system"] == "snes"]
        self.assertEqual(len(zeta), 1)          # duplicate entries merged
        self.assertEqual(zeta[0]["users"], 4)   # at the highest count
        self.assertFalse(any(r["game"] == "Alpha Duo" for r in a))  # users < 3
        self.assertEqual([(r["system"], r["game"]) for r in a],
                         sorted((r["system"], r["game"]) for r in a))

    def test_ambiguous_dat_refused(self):
        sub = self.db / "elsewhere"
        sub.mkdir()
        (sub / "snes.dat").write_text(DAT)
        with self.assertRaises(SystemExit):
            gen.generate(str(self.db), adapters())

    def test_unfilled_adapter_refused(self):
        bad = {"snes": {"dat": "snes.dat", "core": "snes9x", "adapter": {}}}
        with self.assertRaises(SystemExit):
            gen.generate(str(self.db), bad)


if __name__ == "__main__":
    unittest.main()
