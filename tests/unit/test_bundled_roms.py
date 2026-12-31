import contextlib
import hashlib
import io
import json
import os
import shutil
import tarfile
import zipfile

from tests import util

br = util.load_script("bundled_roms")
PNG = b"\x89PNG\r\n\x1a\n" + b"png data"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def exits(testcase, func, *args):
    """Runs FUNC(*ARGS), which must sys.exit(); returns its message."""
    with testcase.assertRaises(SystemExit) as e, contextlib.redirect_stdout(io.StringIO()):
        func(*args)
    return str(e.exception)


class Parse(util.TestCase):
    def test_entries(self):
        p = self.write("list.txt", "\n".join([
            "# comment", "",
            "upstream  gb/Up.gb  license=CC0",
            "add  nes/Game.nes  license=MIT  url=https://example.org/g.nes  sha256=" + "a" * 64,
            "tree  pico8/  license=CC0  url=https://example.org/t.zip  sha256=" + "b" * 64 + "  member=carts",
            "local  scummvm/G.scummvm  license=GPL",
            "folder  n64",
        ]) + "\n")
        entries = br.parse(p)
        self.assertEqual([(k, t) for k, t, _ in entries],
                         [("upstream", "gb/Up.gb"), ("add", "nes/Game.nes"), ("tree", "pico8/"),
                          ("local", "scummvm/G.scummvm"), ("folder", "n64")])
        self.assertEqual(entries[2][2]["member"], "carts")

    def test_errors(self):
        for line, message in [
            ("upstream  gb/Up.gb", "can't parse"),
            ("bogus  x  license=CC0", "can't parse"),
            ("local x.scummvm license=GPL", "can't parse"),
            ("local  x.scummvm  license", "can't parse"),
            ("folder", "can't parse"),
            ("add  x  license=CC0  url=u", "add needs url= and sha256="),
            ("tree  x/  license=CC0  url=u  sha256=s", "tree needs member="),
            # A misspelt base would otherwise drop the line on both bases.
            ("local  x.scummvm  license=GPL  base=1.4.4", "base= must be nano or 1.2"),
            ("folder  n64  base=Nano", "base= must be nano or 1.2"),
            # So would base= itself misspelt, which ships the line on both.
            ("local  x.scummvm  license=GPL  bas=nano", "unknown field bas"),
        ]:
            p = self.write("list.txt", line + "\n")
            self.assertIn(message, exits(self, br.parse, p))


class Fetch(util.TestCase):
    def setUp(self):
        super().setUp()
        if not shutil.which("curl"):
            self.skipTest("no curl")
        self.cache = self.path("cache")
        os.makedirs(self.cache)

    def url(self, rel):
        return "file://" + self.path(rel)

    def test_fetch_and_cache(self):
        self.write("dl/game.bin", b"the real rom")
        fields = {"url": self.url("dl/game.bin"), "sha256": sha(b"the real rom")}
        self.assertEqual(br.fetch("gb/x.gb", fields, self.cache), b"the real rom")
        os.remove(self.path("dl/game.bin"))
        # Served from the cache by its sha256 now.
        self.assertEqual(br.fetch("gb/x.gb", fields, self.cache), b"the real rom")

    def test_bad_download_is_not_kept(self):
        """M4: a download that fails its checksum is deleted, so the next build fetches it again."""
        self.write("dl/game.bin", b"an error page")
        fields = {"url": self.url("dl/game.bin"), "sha256": sha(b"the real rom")}
        self.assertIn("(download deleted from the cache)", exits(self, br.fetch, "gb/x.gb", fields, self.cache))
        self.assertEqual(os.listdir(self.cache), [])
        self.write("dl/game.bin", b"the real rom")
        self.assertEqual(br.fetch("gb/x.gb", fields, self.cache), b"the real rom")

    def test_a_page_in_place_of_an_archive_is_not_kept(self):
        """A server that answers with a web page: the page stayed in the cache, and every later build ended
        in the same tarfile.ReadError until someone deleted it by hand."""
        self.write("dl.zip", b"<html>Too many requests</html>")
        fields = {"url": self.url("dl.zip"), "sha256": sha(b"zipped rom"), "member": "game.nes"}
        self.assertIn("nes/g.nes: can't read game.nes", exits(self, br.fetch, "nes/g.nes", fields, self.cache))
        self.assertEqual(os.listdir(self.cache), [])
        with zipfile.ZipFile(self.path("dl.zip"), "w") as z:
            z.writestr("game.nes", b"zipped rom")
        self.assertEqual(br.fetch("nes/g.nes", fields, self.cache), b"zipped rom")

    def fetch_quietly(self, func, *args):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            return func(*args, self.cache), out.getvalue()

    def test_a_new_file_at_the_same_address(self):
        """The list follows an author who replaced the file: the download an earlier build kept is
        fetched again, not reported as a wrong checksum."""
        self.write("dl/game.bin", b"version 1")
        url = self.url("dl/game.bin")
        br.fetch("gb/x.gb", {"url": url, "sha256": sha(b"version 1")}, self.cache)
        self.write("dl/game.bin", b"version 2")
        data, out = self.fetch_quietly(br.fetch, "gb/x.gb", {"url": url, "sha256": sha(b"version 2")})
        self.assertEqual(data, b"version 2")
        self.assertIn("downloading it again", out)
        # A checksum neither file has: one more download, then the refusal.
        self.assertIn("(download deleted from the cache)",
                      exits(self, br.fetch, "gb/x.gb", {"url": url, "sha256": "0" * 64}, self.cache))

    def test_a_new_archive_at_the_same_address(self):
        """The same with archives, where the old one has no such member (zip and tar) or another checksum (tree)."""
        def pack(kind, name, data):
            if kind == "tar":
                with tarfile.open(self.path("dl.pack"), "w:gz") as t:
                    info = tarfile.TarInfo(name)
                    info.size = len(data)
                    t.addfile(info, io.BytesIO(data))
            else:
                with zipfile.ZipFile(self.path("dl.pack"), "w") as z:
                    z.writestr(name, data)
        for kind in ("zip", "tar"):
            with self.subTest(kind=kind):
                for n in ("1", "2"):
                    pack(kind, f"game-{n}.nes", f"{kind} {n}".encode())
                    fields = {"url": self.url("dl.pack"), "sha256": sha(f"{kind} {n}".encode()),
                              "member": f"game-{n}.nes"}
                    data, _ = self.fetch_quietly(br.fetch, "nes/g.nes", fields)
                    self.assertEqual(data, f"{kind} {n}".encode())
        for n in ("1", "2"):
            pack("zip", f"carts/{n}.p8", n.encode())
            fields = {"url": self.url("dl.pack"), "sha256": util.sha256_file(self.path("dl.pack")), "member": "carts"}
            files, _ = self.fetch_quietly(br.fetch_tree, "pico8/", fields)
            self.assertEqual(files, {f"pico8/{n}.p8": n.encode()})

    def test_member_of_archives(self):
        with zipfile.ZipFile(self.path("dl.zip"), "w") as z:
            z.writestr("pkg/sub/game.nes", b"zipped rom")
        fields = {"url": self.url("dl.zip"), "sha256": sha(b"zipped rom"), "member": "pkg/sub/game.nes"}
        self.assertEqual(br.fetch("nes/g.nes", fields, self.cache), b"zipped rom")
        with tarfile.open(self.path("dl.tar.gz"), "w:gz") as t:
            info = tarfile.TarInfo("top/dir/game.sms")
            info.size = 9
            t.addfile(info, io.BytesIO(b"tared rom"))
        fields = {"url": self.url("dl.tar.gz"), "sha256": sha(b"tared rom"), "member": "dir/game.sms"}
        self.assertEqual(br.fetch("sms/g.sms", fields, self.cache), b"tared rom")
        # A member that fails its checksum takes its archive download with it.
        fields = {"url": self.url("dl.zip"), "sha256": "0" * 64, "member": "pkg/sub/game.nes"}
        exits(self, br.fetch, "nes/g.nes", fields, self.cache)
        self.assertFalse([n for n in os.listdir(self.cache) if n.startswith("download-")
                          and util.sha256_file(os.path.join(self.cache, n)) == util.sha256_file(self.path("dl.zip"))])

    def test_tree(self):
        with zipfile.ZipFile(self.path("t.zip"), "w") as z:
            z.writestr("repo/carts/a.p8.png", b"A")
            z.writestr("repo/carts/sub/b.p8.png", b"B")
            z.writestr("repo/carts/sub/", b"")
            z.writestr("repo/other.txt", b"O")
        good = util.sha256_file(self.path("t.zip"))
        files = br.fetch_tree("pico8/", {"url": self.url("t.zip"), "sha256": good, "member": "repo/carts/"}, self.cache)
        self.assertEqual(files, {"pico8/a.p8.png": b"A", "pico8/sub/b.p8.png": b"B"})
        missing = {"url": self.url("t.zip"), "sha256": good, "member": "repo/none"}
        self.assertIn("nothing under repo/none/", exits(self, br.fetch_tree, "pico8/", missing, self.cache))

    def test_bad_tree_archive_is_not_kept(self):
        with zipfile.ZipFile(self.path("t.zip"), "w") as z:
            z.writestr("repo/carts/a.p8.png", b"A")
        fields = {"url": self.url("t.zip"), "sha256": "0" * 64, "member": "repo/carts"}
        self.assertIn("archive sha256 doesn't match", exits(self, br.fetch_tree, "pico8/", fields, self.cache))
        self.assertEqual(os.listdir(self.cache), [])


class Names(util.TestCase):
    def test_names_a_games_card_holds(self):
        br.check_names(["ROMs/gb/Lala (gnrom) & Co. [v1.0].gb", "ROMs/gb/Pok\u00e9.gb", "ROMs/nes/Lala.gb"])
        for name in ("ROMs/gb/What?.gb", "ROMs/gb/Zone: 2.gb", "ROMs/gb/tab\t.gb", "ROMs/gb/G/../../x", "ROMs//x"):
            self.assertIn("a games card can't hold this name", exits(self, br.check_names, [name]), name)
        self.assertIn("one file on a games card", exits(self, br.check_names, ["ROMs/gb/a.gb", "ROMs/gb/A.gb"]))


class Media(util.TestCase):
    def test_parse_media(self):
        p = self.write("media.txt", "\n".join([
            "[gb/Game.gb]", "title = Game", "released = 2001", "cover = file=gb/cover.png  license=CC0",
            "screenshot = url=https://example.org/s.png  sha256=" + "c" * 64 + "  license=CC0"]) + "\n")
        media = br.parse_media(p, {"gb/Game.gb"})
        self.assertEqual(media["gb/Game.gb"]["title"], "Game")
        self.assertEqual(media["gb/Game.gb"]["cover"], {"file": "gb/cover.png", "license": "CC0"})
        for text, message in [("[gb/Other.gb]\n", "isn't a game in the bundled list"),
                              ("title = orphan\n", "can't parse"),
                              ("[gb/Game.gb]\nbogus = 1\n", "can't parse"),
                              ("[gb/Game.gb]\ncover = file=x.png\n", "needs license=")]:
            self.write("media.txt", text)
            self.assertIn(message, exits(self, br.parse_media, p, {"gb/Game.gb"}))

    def test_image_ext(self):
        self.assertEqual(br.image_ext("t", PNG), ".png")
        self.assertEqual(br.image_ext("t", b"\xff\xd8\xff\xe0jpeg"), ".jpg")
        self.assertIn("not a PNG or JPEG", exits(self, br.image_ext, "t", b"GIF89a"))


class Main(util.TestCase):
    def setUp(self):
        super().setUp()
        if not shutil.which("curl"):
            self.skipTest("no curl")
        self.in_tar = self.path("in.tar")
        with tarfile.open(self.in_tar, "w", format=tarfile.GNU_FORMAT) as t:
            for name in ("sdcard/ROMs", "sdcard/ROMs/gb", "sdcard/ROMs/nes"):
                info = tarfile.TarInfo(name)
                info.type, info.mode, info.uid, info.gid = tarfile.DIRTYPE, 0o2770, 1023, 1023
                t.addfile(info)
            for name, data in (("sdcard/ROMs/gb/Up.gb", b"UP"), ("sdcard/ROMs/gb/Gone.gb", b"GONE"),
                               ("sdcard/ROMs/gb/systeminfo.txt", b"info")):
                info = tarfile.TarInfo(name)
                info.size, info.mode, info.uid, info.gid = len(data), 0o660, 1023, 1023
                t.addfile(info, io.BytesIO(data))
        self.write("dl/new.nes", b"NEW")
        self.write("licenses/gb/Up.gb.license.txt", "up license")
        self.write("licenses/nes/LICENSE.txt", "nes license")
        self.write("licenses/scummvm/G.scummvm.license.txt", "g license")
        self.write("local/scummvm/G.scummvm", "sky")
        self.write("pack-in-art/gb/cover.png", PNG)
        self.list = self.write("list.txt", "\n".join([
            "upstream  gb/Up.gb  license=CC0",
            f"add  nes/New.nes  license=MIT  url=file://{self.path('dl/new.nes')}  sha256={sha(b'NEW')}",
            "local  scummvm/G.scummvm  license=GPL",
            "folder  n64/sub"]) + "\n")
        self.media = self.write("pack-in-media.txt", "[gb/Up.gb]\ntitle = Up & Away\nreleased = 1999-05-01\n"
                                "cover = file=gb/cover.png  license=CC0\n")

    def build(self, *extra, options=(), in_tar=None):
        out = self.path("out.tar")
        proc = util.run_script("bundled_roms", *options, self.list, in_tar or self.in_tar, out, self.path("cache"),
                               self.path("licenses"), self.path("local"), *extra)
        return proc, out

    def test_rebuilds_the_pack(self):
        proc, out = self.build(self.media, "nano")
        self.assertOk(proc)
        self.assertIn("removed sdcard/ROMs/gb/Gone.gb".replace("sdcard/ROMs/", ""), proc.stdout)
        with tarfile.open(out) as t:
            members = {m.name: m for m in t}
            data = {m.name: t.extractfile(m).read() for m in t if m.isfile()}
        self.assertEqual(data["sdcard/ROMs/gb/Up.gb"], b"UP")
        self.assertEqual(data["sdcard/ROMs/nes/New.nes"], b"NEW")
        self.assertEqual(data["sdcard/ROMs/scummvm/G.scummvm"], b"sky")
        self.assertEqual(data["sdcard/ROMs/gb/systeminfo.txt"], b"info")
        self.assertEqual(data["sdcard/ROMs/gb/Up.gb.license.txt"], b"up license")
        self.assertEqual(data["sdcard/ROMs/nes/LICENSE.txt"], b"nes license")
        self.assertNotIn("sdcard/ROMs/gb/Gone.gb", members)
        for d in ("sdcard/ROMs/scummvm", "sdcard/ROMs/n64", "sdcard/ROMs/n64/sub"):
            self.assertTrue(members[d].isdir(), d)
            self.assertEqual((members[d].mode, members[d].uid), (0o2770, 1023))
        self.assertEqual(members["sdcard/ROMs/nes/New.nes"].mode, 0o660)
        self.assertEqual(data["sdcard/ES-DE/downloaded_media/gb/covers/Up.png"], PNG)
        gamelist = data["sdcard/ES-DE/gamelists/gb/gamelist.xml"].decode()
        self.assertIn("<name>Up &amp; Away</name>", gamelist)
        self.assertIn("<releasedate>19990501T000000</releasedate>", gamelist)
        index = json.loads(data["data/system/nano_scrape/index.json"])
        self.assertEqual(index["items"][0]["box"], "/data/media/0/ES-DE/downloaded_media/gb/covers/Up.png")
        nano = members["data/system/nano_scrape/index.json"]
        self.assertEqual((nano.mode, nano.uid, nano.uname), (0o600, 0, "root"))
        self.assertNotIn("data", members)
        self.assertNotIn("data/system", members)

    def test_missing_upstream_game(self):
        with open(self.list, "a") as f:
            f.write("upstream  gb/Absent.gb  license=CC0\n")
        self.write("licenses/gb/Absent.gb.license.txt", "x")
        self.assertFails(self.build()[0], "upstream games not in the pack: gb/Absent.gb")

    def test_missing_license(self):
        os.remove(self.path("licenses/nes/LICENSE.txt"))
        self.assertFails(self.build()[0], "nes/New.nes: no license file")

    def tree_archive(self):
        z = self.path("dl/game.zip")
        with zipfile.ZipFile(z, "w") as f:
            f.writestr("game-1.0/", "")
            f.writestr("game-1.0/game.dsk", b"DSK")
            f.writestr("game-1.0/readme.txt", b"readme")
        return z

    def test_a_name_a_games_card_cannot_hold(self):
        """From inside a tree's archive, where the list doesn't show it. exFAT refuses the copy on the first
        boot, and Nano's box art index is then left out for every game."""
        self.write("licenses/scummvm/G/LICENSE.txt", "tree license")
        good = open(self.list).read()
        for name in ("game-1.0/What now?.txt", "game-1.0/../../evil.txt"):
            with self.subTest(name=name):
                z = self.path("dl/game.zip")
                with zipfile.ZipFile(z, "w") as f:
                    f.writestr(name, b"x")
                self.write("list.txt", good + f"tree  scummvm/G/  url=file://{z}  sha256={util.sha256_file(z)}"
                           "  member=game-1.0  license=Freeware\n")
                proc, out = self.build()
                self.assertFails(proc, "a games card can't hold this name")
                self.assertFalse(os.path.exists(out))

    def test_base_lines(self):
        """base=nano lines ship only on the 1.4.4 base, base=1.2 lines only on 1.2."""
        z = self.tree_archive()
        self.write("licenses/scummvm/G/LICENSE.txt", "tree license")
        with open(self.list, "a") as f:
            f.write(f"tree  scummvm/G/  url=file://{z}  sha256={sha(open(z, 'rb').read())}  member=game-1.0"
                    "  license=Freeware  base=nano\n")
            f.write("local  scummvm/Old.scummvm  license=GPL  base=1.2\n")
        self.write("local/scummvm/Old.scummvm", "old")
        self.write("licenses/scummvm/Old.scummvm.license.txt", "old license")
        for extra, nano in (((self.media, "nano"), True), ((self.media,), False)):
            with self.subTest(nano=nano):
                proc, out = self.build(*extra)
                self.assertOk(proc)
                with tarfile.open(out) as t:
                    data = {m.name: t.extractfile(m).read() for m in t if m.isfile()}
                tree = {"sdcard/ROMs/scummvm/G/game.dsk": b"DSK", "sdcard/ROMs/scummvm/G/readme.txt": b"readme",
                        "sdcard/ROMs/scummvm/G/LICENSE.txt": b"tree license"}
                for name, want in tree.items():
                    self.assertEqual(data.get(name), want if nano else None, name)
                self.assertEqual("sdcard/ROMs/scummvm/Old.scummvm" in data, not nano)
                # A line without base= ships on both.
                self.assertEqual(data["sdcard/ROMs/scummvm/G.scummvm"], b"sky")

    def test_without_a_pack(self):
        """Linux's build (W40-D9b): no pack, ROMs/ and ES-DE/ at the top, the index naming @GAMES@."""
        proc, out = self.build(self.media, "nano", in_tar="-", options=("--root=", "--device-root=@GAMES@/"))
        self.assertOk(proc)
        # Up.gb's only source is GammaOS's pack: left out, with its art.
        self.assertIn("left out gb/Up.gb", proc.stdout)
        with tarfile.open(out) as t:
            members = {m.name: m for m in t}
            data = {m.name: t.extractfile(m).read() for m in t if m.isfile()}
        self.assertEqual(data["ROMs/nes/New.nes"], b"NEW")
        self.assertEqual(data["ROMs/nes/LICENSE.txt"], b"nes license")
        self.assertEqual(data["ROMs/scummvm/G.scummvm"], b"sky")
        self.assertNotIn("ROMs/gb/Up.gb", members)
        self.assertNotIn("ES-DE/gamelists/gb/gamelist.xml", members)
        self.assertFalse(any(name.startswith("sdcard") for name in members))
        for d in ("ROMs", "ROMs/nes", "ROMs/scummvm", "ROMs/n64/sub"):
            self.assertTrue(members[d].isdir(), d)
            self.assertEqual((members[d].mode, members[d].uid, members[d].uname), (0o755, 0, "root"), d)
        self.assertEqual((members["ROMs/nes/New.nes"].mode, members["ROMs/nes/New.nes"].uid), (0o644, 0))
        index = json.loads(data["data/system/nano_scrape/index.json"])
        self.assertEqual(index["items"], [])

    def test_without_a_pack_art_names_the_games_drive(self):
        with open(self.media, "a") as f:
            f.write("[nes/New.nes]\ntitle = New\ncover = file=gb/cover.png  license=CC0\n")
        proc, out = self.build(self.media, "nano", in_tar="-", options=("--root=", "--device-root=@GAMES@/"))
        self.assertOk(proc)
        with tarfile.open(out) as t:
            members = {m.name: m for m in t}
            data = {m.name: t.extractfile(m).read() for m in t if m.isfile()}
        self.assertEqual(data["ES-DE/downloaded_media/nes/covers/New.png"], PNG)
        self.assertTrue(members["ES-DE"].isdir())
        self.assertEqual(members["ES-DE"].mode, 0o755)
        item, = json.loads(data["data/system/nano_scrape/index.json"])["items"]
        self.assertEqual(item["rom"], "@GAMES@/ROMs/nes/New.nes")
        self.assertEqual(item["box"], "@GAMES@/ES-DE/downloaded_media/nes/covers/New.png")

    def test_android_layout_without_a_pack(self):
        """The default root keeps Android's sdcard/ folder, made too."""
        proc, out = self.build(in_tar="-")
        self.assertOk(proc)
        with tarfile.open(out) as t:
            members = {m.name: m for m in t}
        self.assertTrue(members["sdcard"].isdir())
        self.assertIn("sdcard/ROMs/nes/New.nes", members)

    def test_root_options_need_a_slash(self):
        for option in ("--root=x", "--device-root=/games", "--device-root="):
            with self.subTest(option=option):
                self.assertFails(self.build(in_tar="-", options=(option,))[0], "--")


ANDROID_DOLPHIN = "apk  d.apk  name=Dolphin  package=org.dolphinemu.dolphinemu  url=https://x/d.apk  sha256=0\n"


class Needs(util.TestCase):
    """needs=dolphin: the GameCube and Wii pack-ins ship only with a build that installs Dolphin."""

    def setUp(self):
        super().setUp()
        self.write("licenses/gc/LICENSE.txt", "gc license")
        self.write("licenses/wii/LICENSE.txt", "wii license")
        self.write("licenses/gb/LICENSE.txt", "gb license")
        for name in ("gc/C.dol", "wii/W.dol", "gb/G.gb"):
            self.write("local/" + name, name)
        self.write("pack-in-art/cover.png", PNG)
        self.games = ["local  gc/C.dol  license=MIT  needs=dolphin",
                      "local  wii/W.dol  license=MIT  needs=dolphin",
                      "local  gb/G.gb  license=MIT"]
        self.media = self.write("media.txt", "".join(
            f"[{g}]\ntitle = {g.split('.')[0]}\ncover = file=cover.png  license=CC0\n"
            for g in ("gc/C.dol", "wii/W.dol", "gb/G.gb")))

    def build(self, installs=None, extra=(), pack=False):
        lst = self.write("list.txt", "\n".join(self.games + list(extra)) + "\n")
        in_tar = "-"
        if pack:
            in_tar = self.path("in.tar")
            with tarfile.open(in_tar, "w", format=tarfile.GNU_FORMAT) as t:
                for name in ("sdcard/ROMs", "sdcard/ROMs/gc", "sdcard/ROMs/wii", "sdcard/ROMs/ps2"):
                    info = tarfile.TarInfo(name)
                    info.type, info.mode = tarfile.DIRTYPE, 0o2770
                    t.addfile(info)
                for name in ("sdcard/ROMs/gc/systeminfo.txt", "sdcard/ROMs/ps2/systeminfo.txt"):
                    info = tarfile.TarInfo(name)
                    info.size = 4
                    t.addfile(info, io.BytesIO(b"info"))
        options = [] if installs is None else ["--installs=" + self.write("installs", installs)]
        out = self.path("out.tar")
        proc = util.run_script("bundled_roms", *options, lst, in_tar, out, self.path("cache"),
                               self.path("licenses"), self.path("local"), self.media, "nano")
        self.assertOk(proc)
        with tarfile.open(out) as t:
            return proc.stdout, {m.name: t.extractfile(m).read() if m.isfile() else None for m in t}

    def test_without_dolphin_only_its_games_go(self):
        _, every = self.build()
        for installs in ("# BR2_PACKAGE_DOLPHIN is not set\nBR2_PACKAGE_PPSSPP=y\n",
                         "# " + ANDROID_DOLPHIN, ""):
            with self.subTest(installs=installs):
                said, got = self.build(installs)
                self.assertIn("left out gc/C.dol: the build does not install dolphin", said)
                gone = set(every) - set(got)
                self.assertEqual(set(got) - set(every), set())
                self.assertEqual(sorted(gone), sorted(n for n in every if {"gc", "wii"} & set(n.split("/"))))
                for name in ("sdcard/ROMs/gc", "sdcard/ROMs/wii", "sdcard/ROMs/gc/C.dol",
                             "sdcard/ROMs/gc/LICENSE.txt", "sdcard/ES-DE/gamelists/wii/gamelist.xml",
                             "sdcard/ES-DE/downloaded_media/gc/covers/C.png"):
                    self.assertIn(name, gone)
                index = "data/system/nano_scrape/index.json"
                self.assertEqual([i["title"] for i in json.loads(got[index])["items"]], ["gb/G"])
                for name in set(got) - {index}:
                    self.assertEqual(got[name], every[name], name)

    def test_with_dolphin_they_ship(self):
        _, every = self.build()
        self.assertIn("sdcard/ROMs/gc/C.dol", every)
        for installs in (ANDROID_DOLPHIN, "BR2_PACKAGE_DOLPHIN=y\n", "BR2_PACKAGE_DOLPHIN_EMU=y\n",
                         "BR2_PACKAGE_LIBRETRO_DOLPHIN=y\n"):
            with self.subTest(installs=installs):
                self.assertEqual(self.build(installs)[1], every)

    def test_azahar_s_game_goes_and_comes_by_its_own_emulator(self):
        game = "local  n3ds/A.3dsx  license=MIT  needs=azahar"
        self.write("licenses/n3ds/LICENSE.txt", "n3ds license")
        self.write("local/n3ds/A.3dsx", "a")
        self.assertNotIn("sdcard/ROMs/n3ds/A.3dsx", self.build("BR2_PACKAGE_DOLPHIN=y\n", extra=[game])[1])
        for installs in ("BR2_PACKAGE_THIMSY_AZAHAR=y\n",
                         "apk  azahar.apk  name=Azahar  package=org.azahar_emu.azahar  url=x\n"):
            with self.subTest(installs=installs):
                got = self.build(installs, extra=[game])[1]
                self.assertIn("sdcard/ROMs/n3ds/A.3dsx", got)
                self.assertNotIn("sdcard/ROMs/gc/C.dol", got)

    def test_the_pack_s_emptied_folders_go(self):
        _, got = self.build("", pack=True)
        self.assertEqual([n for n in got if {"gc", "wii"} & set(n.split("/"))], [])
        self.assertEqual(got["sdcard/ROMs/ps2/systeminfo.txt"], b"info")

    def test_a_folder_with_something_else_to_hold_stays(self):
        _, got = self.build("", extra=["folder  gc/mine"], pack=True)
        self.assertIn("sdcard/ROMs/gc/mine", got)
        self.assertEqual(got["sdcard/ROMs/gc/systeminfo.txt"], b"info")
        self.assertNotIn("sdcard/ROMs/gc/C.dol", got)
        self.assertNotIn("sdcard/ROMs/wii", got)

    def test_unknown_need(self):
        p = self.write("bad.txt", "local  gc/C.dol  license=MIT  needs=dolfin\n")
        self.assertIn("needs= must be one of dolphin", exits(self, br.parse, p))

    def test_the_real_lists(self):
        needs = {t: f["needs"] for _, t, f in br.parse(f"{util.MODS}/bundled-roms.txt") if "needs" in f}
        self.assertEqual(needs, {"gc/Vacpyre.dol": "dolphin", "wii/chro.mono.dol": "dolphin",
                                 "n3ds/Anarch.3dsx": "azahar"})
        self.assertEqual(br.installed([f"{util.MODS}/added-apps.txt"]), {"dolphin", "azahar"})
