"""A launcher update server that misbehaves on purpose, for scripts/e2e/update_resume_test.ps1.

Serves <root>/updates/... like the live Caddy (Range requests on the plain file, the gzip copy
when the client accepts it and asks for no range), but each big file's first tries go wrong:

  try 1  gzip when accepted, connection cut after 40% of the body
  try 2  range honoured, then a stall (--stall seconds of silence) after 1 MB
  try 3  range ignored: 200 with the whole file, cut after 50%
  try 4  range honoured, cut after 30% of what's left
  try 5+ range honoured, served whole

Files under --small bytes are served plainly. Every request is logged as one JSON line to
--log, so the test can check that each failure was met by a resume.
"""
import argparse
import gzip
import json
import os
import socketserver
import threading
import time
from http.server import BaseHTTPRequestHandler, HTTPServer

lock = threading.Lock()
tries = {}


class Server(socketserver.ThreadingMixIn, HTTPServer):
    daemon_threads = True


def make_handler(root, log_path, stall, small, rate):
    gz_cache = {}

    def send(w, data):
        """Writes at `rate` MB/s (0 = as fast as it goes), like a home connection."""
        if not rate:
            w.write(data)
            return
        step = 256 << 10
        for i in range(0, len(data), step):
            w.write(data[i:i + step])
            time.sleep(step / (rate * (1 << 20)))

    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *a):
            pass

        def note(self, **kw):
            kw.update(path=self.path, range=self.headers.get("Range"), ae=self.headers.get("Accept-Encoding"))
            with lock, open(log_path, "a") as f:
                f.write(json.dumps(kw) + "\n")

        def do_GET(self):
            rel = self.path.split("?")[0].lstrip("/").replace("%20", " ")
            full = os.path.normpath(os.path.join(root, rel))
            if not full.startswith(os.path.normpath(root)) or not os.path.isfile(full):
                body = b'{"error": "not found"}'
                self.send_response(404)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                send(self.wfile, body)
                self.note(status=404)
                return
            data = open(full, "rb").read()
            with lock:
                n = tries[rel] = tries.get(rel, 0) + 1
            if len(data) < small:
                n = 99
            rng = self.headers.get("Range")
            gz_ok = "gzip" in (self.headers.get("Accept-Encoding") or "")
            start = 0
            if rng and n != 3:
                start = int(rng.split("=")[1].split("-")[0])
                if start >= len(data):
                    self.send_response(416)
                    self.send_header("Content-Range", f"bytes */{len(data)}")
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    self.note(try_=n, status=416)
                    return
            if not rng and gz_ok and n == 1:
                if rel not in gz_cache:
                    gz_cache[rel] = gzip.compress(data, 1)
                body = gz_cache[rel]
                self.send_response(200)
                self.send_header("Content-Encoding", "gzip")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                cut = int(len(body) * 0.4)
                send(self.wfile, body[:cut])
                self.note(try_=n, status=200, gzip=True, sent=cut, of=len(body), cut=True)
                self.close_connection = True
                return
            body = data[start:]
            if start:
                self.send_response(206)
                self.send_header("Content-Range", f"bytes {start}-{len(data) - 1}/{len(data)}")
            else:
                self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Accept-Ranges", "bytes")
            self.end_headers()
            try:
                if n == 2:
                    send(self.wfile, body[: 1 << 20])
                    self.wfile.flush()
                    self.note(try_=n, status=206 if start else 200, start=start, sent=1 << 20, stalled=stall)
                    time.sleep(stall)
                    self.close_connection = True
                    return
                if n in (3, 4):
                    cut = int(len(body) * (0.5 if n == 3 else 0.3))
                    send(self.wfile, body[:cut])
                    self.note(try_=n, status=206 if start else 200, start=start, sent=cut, cut=True)
                    self.close_connection = True
                    return
                send(self.wfile, body)
                self.note(try_=n, status=206 if start else 200, start=start, sent=len(body))
            except OSError as e:
                self.note(try_=n, error=str(e))
                self.close_connection = True

    return H


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", required=True)
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--log", required=True)
    ap.add_argument("--stall", type=float, default=70)
    ap.add_argument("--small", type=int, default=1 << 20)
    ap.add_argument("--port-file", required=True)
    ap.add_argument("--rate", type=float, default=40, help="MB/s for the big files, 0 = unlimited")
    a = ap.parse_args()
    srv = Server(("127.0.0.1", a.port), make_handler(a.root, a.log, a.stall, a.small, a.rate))
    with open(a.port_file, "w") as f:
        f.write(str(srv.server_address[1]))
    srv.serve_forever()
