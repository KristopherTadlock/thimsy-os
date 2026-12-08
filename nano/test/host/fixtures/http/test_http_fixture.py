# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""The Http seam's local fixture server (http_fixture.py, CU-HTTP-SEAM): every route the E2E tests and
the C++ tests' twin (mini_server.h) rely on, files from the root by host prefix with ranges, the
refusal to climb out of the root, and the TLS port's untrusted certificate. Runs anywhere Python
does, in seconds:

    py -3.12 -B -m unittest discover -s nano/test/host/fixtures/http -p "test_*.py"
"""
from __future__ import annotations

import http.client
import os
import shutil
import socket
import ssl
import sys
import tempfile
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import http_fixture  # noqa: E402


class FixtureTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root = tempfile.mkdtemp(prefix="http-fixture-test-")
        os.makedirs(os.path.join(cls.root, "gitlab.com", "es-de", "themes"))
        with open(os.path.join(cls.root, "gitlab.com", "es-de", "themes", "themes.json"), "wb") as f:
            f.write(b'{"themes": []}')
        os.makedirs(os.path.join(cls.root, "ip-api.com", "line"))
        with open(os.path.join(cls.root, "ip-api.com", "line", "index"), "wb") as f:
            f.write(b"Europe/Berlin\n")
        cls.server = http_fixture.make_server(cls.root)
        http_fixture.serve_in_thread(cls.server)
        cls.port = cls.server.server_address[1]
        # A proxy in the environment must not catch loopback requests.
        cls.opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        shutil.rmtree(cls.root, ignore_errors=True)

    def url(self, path):
        return "http://127.0.0.1:%d%s" % (self.port, path)

    def get(self, path, headers=None):
        req = urllib.request.Request(self.url(path), headers=headers or {})
        try:
            with self.opener.open(req, timeout=10) as r:
                return r.status, r.read(), r.headers
        except urllib.error.HTTPError as e:
            return e.code, e.read(), e.headers

    def raw(self, path, limit):
        """The first `limit` bytes the server sends for GET path, status line included."""
        with socket.create_connection(("127.0.0.1", self.port), timeout=10) as s:
            s.sendall(("GET %s HTTP/1.1\r\nHost: x\r\n\r\n" % path).encode())
            data = b""
            while len(data) < limit:
                chunk = s.recv(limit - len(data))
                if not chunk:
                    break
                data += chunk
            return data

    def test_pattern_matches_the_cpp_server(self):
        # mini_server.h: 'A' + (i * 7 + i / 26) % 26
        self.assertEqual(http_fixture.pattern(3), b"AHO")
        self.assertEqual(http_fixture.pattern_at(26), ord("A") + (26 * 7 + 1) % 26)

    def test_simple_routes(self):
        self.assertEqual(self.get("/hello")[:2], (200, b"hello world"))
        code, body, _ = self.get("/big")
        self.assertEqual((code, len(body)), (200, http_fixture.BIG_SIZE))
        self.assertEqual(body[:100], http_fixture.pattern(100))
        self.assertEqual(self.get("/missing")[:2], (404, b"not here"))
        self.assertEqual(self.get("/redirect")[:2], (200, b"hello world"))  # urllib follows it
        self.assertEqual(self.get("/chunked")[:2], (200, b"abcdefgh"))
        self.assertEqual(self.get("/status/503")[0], 503)

    def test_head(self):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=10)
        conn.request("HEAD", "/hello")
        r = conn.getresponse()
        self.assertEqual(r.status, 200)
        self.assertEqual(r.getheader("Content-Length"), "11")
        self.assertTrue(r.getheader("Date"))
        self.assertEqual(r.read(), b"")
        conn.close()

    def test_range(self):
        code, body, headers = self.get("/range", {"Range": "bytes=10-19"})
        self.assertEqual(code, 206)
        self.assertEqual(body, http_fixture.pattern(1000)[10:20])
        self.assertEqual(headers["Content-Range"], "bytes 10-19/1000")
        code, body, _ = self.get("/range", {"Range": "bytes=990-"})
        self.assertEqual((code, len(body)), (206, 10))
        self.assertEqual(self.get("/range", {"Range": "bytes=5000-6000"})[0], 200)  # unsatisfiable: whole

    def test_files_by_host(self):
        self.assertEqual(self.get("/gitlab.com/es-de/themes/themes.json")[:2], (200, b'{"themes": []}'))
        self.assertEqual(self.get("/ip-api.com/line/?fields=timezone")[:2], (200, b"Europe/Berlin\n"))
        code, body, _ = self.get("/gitlab.com/es-de/themes/themes.json", {"Range": "bytes=0-0"})
        self.assertEqual((code, body), (206, b"{"))
        self.assertEqual(self.get("/nowhere.example/x")[0], 404)
        self.assertEqual(self.raw("/../etc/passwd", 12)[:12], b"HTTP/1.1 403")

    def test_echo(self):
        code, body, _ = self.get("/echo", {"User-Agent": "gammaos-nano-radio", "Icy-MetaData": "0"})
        self.assertEqual(code, 200)
        self.assertIn(b"GET /echo HTTP/1.1\r\n", body)
        self.assertIn(b"icy-metadata: 0\r\n", body.lower())  # urllib writes Icy-Metadata
        self.assertIn(b"User-Agent: gammaos-nano-radio\r\n", body)

    def test_streams(self):
        icy = self.raw("/icy", 100)
        self.assertTrue(icy.startswith(b"ICY 200 OK\r\n"), icy[:20])
        self.assertIn(b"\r\n\r\nOggS", icy)
        endless = self.raw("/endless", 20000)
        self.assertEqual(len(endless), 20000)
        self.assertTrue(endless.startswith(b"HTTP/1.1 200"))
        slow = self.raw("/slow", 200)  # the head, then a byte at a time; stop after the first bytes
        self.assertTrue(slow.startswith(b"HTTP/1.1 200"))

    def test_tls_port_is_untrusted(self):
        workdir = tempfile.mkdtemp(prefix="http-fixture-tls-")
        try:
            ctx = http_fixture.make_tls_context(workdir)
            if ctx is None:
                self.skipTest("no openssl program")
            tls = http_fixture.make_server(self.root)
            tls.socket = ctx.wrap_socket(tls.socket, server_side=True)
            http_fixture.serve_in_thread(tls)
            try:
                port = tls.server_address[1]
                with self.assertRaises((ssl.SSLCertVerificationError, urllib.error.URLError)):
                    self.opener.open("https://127.0.0.1:%d/hello" % port, timeout=10).read()
                unverified = ssl._create_unverified_context()  # noqa: S323 (the fixture's own check)
                plain_opener = urllib.request.build_opener(urllib.request.ProxyHandler({}),
                                                           urllib.request.HTTPSHandler(context=unverified))
                with plain_opener.open("https://127.0.0.1:%d/hello" % port, timeout=10) as r:
                    self.assertEqual(r.read(), b"hello world")
            finally:
                tls.shutdown()
                tls.server_close()
        finally:
            shutil.rmtree(workdir, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
