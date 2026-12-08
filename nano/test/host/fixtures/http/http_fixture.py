#!/usr/bin/env python3
# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""A local HTTP (and HTTPS) server for the Http seam's end-to-end tests (CU-HTTP-SEAM).

The host's fake Http (nano/platform/host/Http.cpp) sends every URL whose host is not a loopback
address to the origin in THIMSY_HTTP_FIXTURE, with the host as the path's first segment:
https://gitlab.com/es-de/themes.json arrives here as GET /gitlab.com/es-de/themes.json and is served
from <root>/gitlab.com/es-de/themes.json (a folder's "index" file for a path ending in "/"; the query
is ignored). A scenario lays the files out under --root and passes the origin this prints.

Besides the files, the routes of nano/test/host/fixtures/http/mini_server.h (the C++ tests' server):

  /hello      200 "hello world"            /big       200, 100000 pattern bytes
  /missing    404 "not here"               /redirect  302 to /hello
  /range      1000 pattern bytes, a single "Range: bytes=a-b" gets 206
  /chunked    "abc" "defg" "h" chunked     /slow      one byte every 200 ms, 50 bytes
  /endless    4 KiB blocks until the client goes
  /icy        "ICY 200 OK", icy-name, then "OggS" and 4 KiB blocks until the client goes
  /echo       the request's head as the body
  /status/N   status N with an empty body

Files under --root support single byte ranges too. With --tls-port the same routes are served over
TLS with a certificate made at start for "localhost" and trusted by nobody, so a client that verifies
(every Http does) fails with Status::Tls. It needs the openssl program; without it the TLS port is
not opened ("tls_port": null).

Usage:
  http_fixture.py --root DIR [--port 0] [--tls-port 0] [--bind 127.0.0.1]

It prints one JSON line, {"origin": "http://127.0.0.1:N", "port": N, "tls_port": M}, then serves
until its standard input closes (so a runner that dies takes it along; give it a pipe, not
/dev/null), or with --until-killed until it is killed.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Optional, Tuple

BIG_SIZE = 100000


def pattern_at(i: int) -> int:
    """Byte i of the test pattern (mini_server.h's patternAt)."""
    return ord("A") + (i * 7 + i // 26) % 26


def pattern(n: int) -> bytes:
    return bytes(pattern_at(i) for i in range(n))


RANGE = re.compile(r"^bytes=(\d+)-(\d*)$")


def parse_range(value: Optional[str], size: int) -> Optional[Tuple[int, int]]:
    """(first, last) for a single satisfiable "bytes=a-b" or "bytes=a-", else None."""
    if not value:
        return None
    m = RANGE.match(value.strip())
    if not m:
        return None
    first = int(m.group(1))
    last = int(m.group(2)) if m.group(2) else size - 1
    if first > last or first >= size:
        return None
    return first, min(last, size - 1)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "thimsy-http-fixture"
    root = "."  # set by make_server

    def log_message(self, fmt, *args):  # quiet: a test's output stays readable
        if os.environ.get("THIMSY_HTTP_FIXTURE_LOG"):
            sys.stderr.write("http_fixture: " + (fmt % args) + "\n")

    # --- helpers ---------------------------------------------------------------------------------
    def _head(self, code: int, headers=(), length: Optional[int] = None) -> None:
        self.send_response(code)
        self.send_header("Connection", "close")
        for k, v in headers:
            self.send_header(k, v)
        if length is not None:
            self.send_header("Content-Length", str(length))
        self.end_headers()
        self.close_connection = True

    def _reply(self, code: int, body: bytes, headers=()) -> None:
        self._head(code, headers, len(body))
        if self.command != "HEAD":
            self.wfile.write(body)

    def _bytes(self, data: bytes, headers=()) -> None:
        rng = parse_range(self.headers.get("Range"), len(data))
        if rng is None:
            self._reply(200, data, headers)
            return
        a, b = rng
        self._reply(206, data[a:b + 1],
                    tuple(headers) + (("Content-Range", "bytes %d-%d/%d" % (a, b, len(data))),))

    def _forever(self, block: bytes) -> None:
        try:
            for _ in range(600000):
                self.wfile.write(block)
                self.wfile.flush()
                time.sleep(0.001)
        except (BrokenPipeError, ConnectionResetError, ssl.SSLError, OSError):
            pass

    # --- routes ----------------------------------------------------------------------------------
    def do_HEAD(self):  # noqa: N802 (http.server's names)
        self.do_GET()

    def do_GET(self):  # noqa: N802
        path = self.path.split("?", 1)[0].split("#", 1)[0]
        if path == "/hello":
            self._reply(200, b"hello world", (("Content-Type", "text/plain"),))
        elif path == "/big":
            self._reply(200, pattern(BIG_SIZE))
        elif path == "/missing":
            self._reply(404, b"not here")
        elif path == "/redirect":
            self._reply(302, b"", (("Location", "/hello"),))
        elif path == "/range":
            self._bytes(pattern(1000))
        elif path.startswith("/status/") and path[8:].isdigit():
            self._reply(int(path[8:]), b"")
        elif path == "/chunked":
            self._head(200, (("Transfer-Encoding", "chunked"),))
            if self.command != "HEAD":
                self.wfile.write(b"3\r\nabc\r\n4\r\ndefg\r\n1\r\nh\r\n0\r\n\r\n")
        elif path == "/slow":
            self._head(200)
            if self.command != "HEAD":
                try:
                    for i in range(50):
                        self.wfile.write(bytes([pattern_at(i)]))
                        self.wfile.flush()
                        time.sleep(0.2)
                except (BrokenPipeError, ConnectionResetError, ssl.SSLError, OSError):
                    pass
        elif path == "/endless":
            self._head(200)
            if self.command != "HEAD":
                self._forever(pattern(4096))
        elif path == "/icy":
            self.close_connection = True
            try:
                self.wfile.write(b"ICY 200 OK\r\nicy-name: Thimsy Test\r\n\r\nOggS")
            except OSError:
                return
            self._forever(pattern(4096))
        elif path == "/echo":
            head = self.requestline + "\r\n" + "".join("%s: %s\r\n" % (k, v) for k, v in self.headers.items())
            self._reply(200, head.encode("latin-1"))
        else:
            self._file(path)

    def _file(self, path: str) -> None:
        rel = path.lstrip("/")
        parts = [p for p in rel.split("/") if p not in ("", ".")]
        if any(p == ".." for p in parts):
            self._reply(403, b"no")
            return
        full = os.path.join(self.root, *parts) if parts else self.root
        if os.path.isdir(full):
            full = os.path.join(full, "index")
        if not os.path.isfile(full):
            self._reply(404, ("no route " + path).encode("utf-8", "replace"))
            return
        with open(full, "rb") as f:
            data = f.read()
        self._bytes(data)


class FixtureServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def make_server(root: str, bind: str = "127.0.0.1", port: int = 0) -> FixtureServer:
    handler = type("FixtureHandler", (Handler,), {"root": os.path.abspath(root)})
    return FixtureServer((bind, port), handler)


def make_tls_context(workdir: str) -> Optional[ssl.SSLContext]:
    """A server context with a throwaway self-signed certificate for localhost, or None without
    the openssl program."""
    openssl = shutil.which("openssl")
    if not openssl:
        return None
    key = os.path.join(workdir, "fixture.key")
    crt = os.path.join(workdir, "fixture.crt")
    rc = subprocess.run([openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", key, "-out", crt,
                         "-days", "1", "-subj", "/CN=localhost"],
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode
    if rc != 0 or not os.path.isfile(crt):
        return None
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(crt, key)
    return ctx


def serve_in_thread(server: FixtureServer) -> threading.Thread:
    t = threading.Thread(target=server.serve_forever, name="http-fixture", daemon=True)
    t.start()
    return t


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("--root", required=True, help="the folder files are served from")
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--tls-port", type=int, default=None, help="also serve TLS (0: any free port)")
    ap.add_argument("--until-killed", action="store_true",
                    help="ignore standard input and serve until killed (default: until stdin closes)")
    args = ap.parse_args(argv)
    if not os.path.isdir(args.root):
        ap.error("--root is not a folder: %s" % args.root)

    plain = make_server(args.root, args.bind, args.port)
    serve_in_thread(plain)
    tls_port = None
    workdir = tempfile.mkdtemp(prefix="thimsy-http-fixture-")
    try:
        if args.tls_port is not None:
            ctx = make_tls_context(workdir)
            if ctx is not None:
                tls = make_server(args.root, args.bind, args.tls_port)
                tls.socket = ctx.wrap_socket(tls.socket, server_side=True)
                serve_in_thread(tls)
                tls_port = tls.server_address[1]
        port = plain.server_address[1]
        print(json.dumps({"origin": "http://%s:%d" % (args.bind, port), "port": port, "tls_port": tls_port}),
              flush=True)
        try:
            if args.until_killed:
                while True:
                    time.sleep(3600)
            while sys.stdin.read(4096):
                pass
        except (KeyboardInterrupt, OSError, ValueError):
            pass
    finally:
        shutil.rmtree(workdir, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
