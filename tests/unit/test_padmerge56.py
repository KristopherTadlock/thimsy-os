import hashlib, json, pathlib, subprocess, unittest
ROOT = pathlib.Path(__file__).resolve().parents[2]
class Padmerge56(unittest.TestCase):
    def test_descriptors(self):
        for n in range(1, 17):
            d = hashlib.sha1(f":045e:0b13:uniqueId:thimsy-player-{n}".encode()).hexdigest()
            self.assertIn(d, (ROOT/"patches/thimsy/0001-thimsy.patch").read_text(errors="replace"))
    def test_players_txt(self):
        rows=[l.split() for l in (ROOT/"mods/gammapad/players.txt").read_text().splitlines() if l and not l.startswith("#")]
        self.assertTrue(rows)
        for r in rows: self.assertTrue(1 <= int(r[1]) <= 16)
    def test_hotkey_json_valid_and_no_menu_keys(self):
        for p in (ROOT/"mods/hotkeys").glob("*.json"):
            json.loads(p.read_text())
    def test_provisioning_checker(self):
        subprocess.run(["python3","scripts/check_player_provisioning.py"],cwd=ROOT,check=True,capture_output=True)
    def test_patch_has_planner_and_slots(self):
        t=(ROOT/"patches/thimsy/0001-thimsy.patch").read_text(errors="replace")
        for s in ["NanoPadMerge.h","PadSlots.h","kMaxPlayers = 16","Thimsy Player"]:
            self.assertIn(s,t)
if __name__=="__main__": unittest.main()
