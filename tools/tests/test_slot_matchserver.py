"""A stand-in match server for test_slot_processes.ps1: answers every Blaze call with 200, writes
each one (path, X-Blaze-Slot, JSON body) as a line to the log, and names OUTDATED in presence
answers. Usage: test_slot_matchserver.py <port> <log file> <outdated name,...>"""
import json
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT, LOG, OUTDATED = int(sys.argv[1]), sys.argv[2], [n for n in sys.argv[3].split(",") if n]


class Handler(BaseHTTPRequestHandler):
    def _answer(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        try:
            parsed = json.loads(body) if body else None
        except ValueError:
            parsed = None
        with open(LOG, "a", encoding="utf-8") as log:
            log.write(json.dumps({"path": self.path, "slot": self.headers.get("X-Blaze-Slot"), "body": parsed}) + "\n")
        reply = {"players": 0, "outdated": OUTDATED} if self.path == "/api/server/presence" else {}
        data = json.dumps(reply).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    do_GET = do_POST = _answer

    def log_message(self, *args):
        pass


ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
