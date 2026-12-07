#!/usr/bin/env python3
"""A local HTTP server for tests/android_cli_test.sh. It serves made-up bytes only (FIXTURE files, never an Android
image, never Google's apps, never a translator), on 127.0.0.1, with the misbehaviours the downloader must refuse.

    fixture_server.py <dir> <logfile>     writes the fixture files into <dir>, prints the port, serves until killed
"""
import hashlib, os, random, re, sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

root, log = sys.argv[1], sys.argv[2]
FILES = {"vanilla.zip": 300_000, "vendor.zip": 120_000, "gapps.zip": 200_000, "translator-general.bin": 50_000}
rng = random.Random(7)
for name, size in FILES.items():
    data = (b"FIXTURE " + name.encode() + b" -- test bytes, not a real file\n") + bytes(rng.getrandbits(8) for _ in range(size))
    with open(os.path.join(root, name), "wb") as f:
        f.write(data)
    with open(os.path.join(root, name + ".meta"), "w") as f:
        f.write(f"{len(data)} {hashlib.sha256(data).hexdigest()}\n")


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def do_GET(self):
        with open(log, "a") as f:
            f.write(f"GET {self.path} {self.headers.get('Range', '-')}\n")
        port = self.server.server_address[1]
        p = self.path.split("?")[0]
        if p == "/redirect-evil":
            return self.redirect("http://evil.invalid/vanilla.zip")
        if p == "/redirect-localhost":
            return self.redirect(f"http://localhost:{port}/vanilla.zip")
        if p == "/redirect-ok":
            return self.redirect(f"http://127.0.0.1:{port}/vanilla.zip?mirror=1")
        if p == "/missing.zip":
            return self.plain(404)
        mode = None
        m = re.match(r"^/(truncate|wrongsize)/(.+)$", p)
        if m:
            mode, p = m.group(1), "/" + m.group(2)
        name = p.lstrip("/")
        if name not in FILES:
            return self.plain(404)
        data = open(os.path.join(root, name), "rb").read()
        start = 0
        rg = self.headers.get("Range")
        if rg and (m := re.match(r"bytes=(\d+)-$", rg)) and int(m.group(1)) < len(data):
            start = int(m.group(1))
            self.send_response(206)
            self.send_header("Content-Range", f"bytes {start}-{len(data) - 1}/{len(data)}")
        else:
            self.send_response(200)
        body = data[start:]
        announced = len(body) + (1000 if mode == "wrongsize" else 0)
        self.send_header("Content-Length", str(announced))
        self.end_headers()
        if mode == "truncate":
            self.wfile.write(body[: len(body) // 2])
            self.wfile.flush()
            self.close_connection = True
            return
        if mode == "wrongsize":
            self.close_connection = True
        self.wfile.write(body)

    def redirect(self, to):
        self.send_response(302)
        self.send_header("Location", to)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def plain(self, code):
        self.send_response(code)
        self.send_header("Content-Length", "0")
        self.end_headers()


srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
print(srv.server_address[1], flush=True)
srv.serve_forever()
