# SPDX-License-Identifier: MIT
"""The AOSP system sounds on Linux (parity-12; FEATURE-GAPS S-24).

charging.wav is committed in the common overlay with its marker; the lock sounds
are not imported (Android's Nano mode plays none). scripts/aosp_sounds.sh
reproduces the WAV from its pin; here a stand-in curl and ffmpeg answer instead,
so nothing is downloaded.
"""
from __future__ import annotations

import base64
import hashlib
import os
import re
import shutil
import stat
import subprocess
import tempfile
import unittest
import wave
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
SOUNDS = LINUX / "board/common/rootfs-overlay/usr/share/thimsy/sounds"
FEATURES = LINUX / "board/common/rootfs-overlay/usr/share/thimsy/features"
SCRIPT = REPO / "scripts/aosp_sounds.sh"
BASH = shutil.which("bash") if os.name != "nt" else None
SRC_SHA = "99675f07a622264b1943a2faa87e8aba8a38ebf94b9e9987a25708e3a6b18eb2"
WAV_SHA = "b10aacc71c7f3cd32e280c22905639e8377dd61650bd3b896c69748bbb6c2151"


class TheShippedSounds(unittest.TestCase):
    def test_each_wav_is_the_dmix_format_and_attributed(self):
        attribution = (SOUNDS / "ATTRIBUTION.md").read_text(encoding="utf-8")
        wavs = sorted(SOUNDS.glob("*.wav"))
        self.assertEqual([w.name for w in wavs], ["charging.wav"])
        for wav in wavs:
            data = wav.read_bytes()
            self.assertEqual(data[:4], b"RIFF")
            self.assertEqual(data[8:12], b"WAVE")
            # The design's 512 KiB bound cannot hold the exact conversion: the
            # 2.75 s stereo PCM data alone is 528000 bytes. 600 KiB still pins size.
            self.assertLess(len(data), 600 * 1024)
            with wave.open(str(wav)) as w:
                self.assertEqual((w.getnchannels(), w.getsampwidth(), w.getframerate()),
                                 (2, 2, 48000))
            self.assertIn(hashlib.sha256(data).hexdigest(), attribution)
            self.assertIn(wav.name, attribution)
        self.assertIn(WAV_SHA, attribution)
        self.assertIn(SRC_SHA, attribution)
        self.assertIn("android-15.0.0_r1", attribution)
        self.assertNotIn("Not imported yet", attribution)
        self.assertIn("not imported: Android's Nano mode plays no lock sounds", attribution)

    def test_markers(self):
        self.assertTrue((FEATURES / "charging-sounds").is_file())
        self.assertTrue((SOUNDS / "charging.wav").is_file())
        self.assertFalse((FEATURES / "lock-sounds").exists())
        self.assertFalse((SOUNDS / "lock.wav").exists())
        self.assertFalse((SOUNDS / "unlock.wav").exists())


class TheImportScriptPins(unittest.TestCase):
    """The script's pins, read as text: checked on every host, bash or not."""

    def test_pins(self):
        text = SCRIPT.read_text(encoding="utf-8")
        self.assertIn('AOSP_SOUNDS_TAG="android-15.0.0_r1"', text)
        self.assertIn("ChargingStarted.ogg|%s|charging.wav" % SRC_SHA, text)
        self.assertIn("?format=TEXT", text)
        self.assertIn("-ac 2 -ar 48000 -sample_fmt s16", text)
        self.assertIn("-map_metadata -1", text)
        self.assertIn("-bitexact", text)
        self.assertIn("ffmpeg -nostdin ", text)


@unittest.skipUnless(BASH and SCRIPT.is_file(), "needs bash")
class TheImportScript(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        self.bin = self.dir / "bin"; self.bin.mkdir()
        self.cache = self.dir / "cache"; self.out = self.dir / "out"

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def tool(self, name, body):
        f = self.bin / name
        f.write_text("#!/bin/sh\n" + body)
        f.chmod(f.stat().st_mode | stat.S_IXUSR)

    def run_script(self, *args, source_list=None):
        env = dict(os.environ, PATH="%s:%s" % (self.bin, os.environ.get("PATH", "")))
        if source_list is None:
            cmd = [BASH, str(SCRIPT)] + list(args)
        else:
            # Sourced, the list can be pointed at a stand-in pin (the CLI's pins
            # stay the real ones); this is how the success path is tested offline.
            cmd = [BASH, "-c", 'source "$1"; AOSP_SOUNDS_LIST="$2"; aosp_sounds_fetch "$3" "$4"',
                   "bash", str(SCRIPT), source_list, str(self.cache), str(self.out)]
        return subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              universal_newlines=True, timeout=60)

    def test_usage(self):
        self.assertEqual(self.run_script().returncode, 2)
        self.assertEqual(self.run_script("fetch", str(self.cache)).returncode, 2)

    def test_a_checksum_mismatch_is_refused(self):
        self.tool("curl", 'while [ $# -gt 0 ]; do [ "$1" = -o ] && out="$2"; shift; done\n'
                          "printf 'bm90IHRoZSBzb3VuZA==' > \"$out\"\n")
        r = self.run_script("fetch", str(self.cache), str(self.out))
        self.assertEqual(r.returncode, 1)
        self.assertIn("does not match its checksum", r.stderr)
        self.assertEqual(list(self.out.iterdir()), [])

    def test_a_failed_download_leaves_nothing(self):
        self.tool("curl", "exit 22\n")
        r = self.run_script("fetch", str(self.cache), str(self.out))
        self.assertEqual(r.returncode, 1)
        self.assertIn("could not be downloaded", r.stderr)
        self.assertEqual(list(self.out.iterdir()), [])

    def test_the_success_path_converts_and_prints_the_hash(self):
        body = b"fake ogg"
        sha = hashlib.sha256(body).hexdigest()
        self.tool("curl", 'while [ $# -gt 0 ]; do [ "$1" = -o ] && out="$2"; shift; done\n'
                          "printf '%s' > \"$out\"\n" % base64.b64encode(body).decode())
        # Stand-in ffmpeg: record its arguments, write the last one.
        self.tool("ffmpeg", 'printf "%s\\n" "$@" > "' + str(self.dir) + '/ffmpeg.args"\n'
                            'for last; do :; done\nprintf "wav" > "$last"\n')
        r = self.run_script(source_list="data/sounds/effects/ogg/X.ogg|%s|x.wav" % sha)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.out / "x.wav").read_bytes(), b"wav")
        self.assertIn(hashlib.sha256(b"wav").hexdigest(), r.stdout)
        args = (self.dir / "ffmpeg.args").read_text()
        for want in ("-ac\n2\n", "-ar\n48000\n", "-sample_fmt\ns16\n"):
            self.assertIn(want, args)

    def test_every_sound_of_a_longer_list_is_converted(self):
        # ffmpeg reads its standard input for keys unless told not to, and the loop's is the list: the
        # second sound was silently left out.
        body = b"fake ogg"
        sha = hashlib.sha256(body).hexdigest()
        self.tool("curl", 'while [ $# -gt 0 ]; do [ "$1" = -o ] && out="$2"; shift; done\n'
                          "printf '%s' > \"$out\"\n" % base64.b64encode(body).decode())
        self.tool("ffmpeg", 'keys=1\nfor last; do [ "$last" = -nostdin ] && keys=0; done\n'
                            '[ $keys = 0 ] || cat > /dev/null\nprintf "wav" > "$last"\n')
        r = self.run_script(source_list="a/X.ogg|%s|x.wav\na/Y.ogg|%s|y.wav" % (sha, sha))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sorted(p.name for p in self.out.iterdir()), ["x.wav", "y.wav"])


if __name__ == "__main__":
    unittest.main()
