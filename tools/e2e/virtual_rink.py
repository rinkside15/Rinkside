"""Exercise real match server election, SSE and failover with synthetic players. No game."""
import http.client, http.server, json, os, pathlib, secrets, socket, socketserver
import subprocess, sys, tempfile, threading, time

GAME = "42"
SERVER_KEY, OBSERVER_KEY = secrets.token_hex(20), secrets.token_hex(20)
PASSWORD = secrets.token_hex(12)

def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def call(port, method, path, body=None, headers=None, raw=False, timeout=10):
    """(status, parsed JSON or bytes, response headers)"""
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    data = body if isinstance(body, (bytes, type(None))) else json.dumps(body).encode()
    h = {"Content-Type": "application/json"} if data is not None and not isinstance(body, bytes) else {}
    h.update(headers or {})
    c.request(method, path, body=data, headers=h)
    r = c.getresponse()
    payload = r.read()
    c.close()
    if raw:
        return r.status, payload, dict(r.getheaders())
    try:
        return r.status, json.loads(payload or b"null"), dict(r.getheaders())
    except ValueError:
        return r.status, payload, dict(r.getheaders())

def wait_for(fn, seconds, step=0.25):
    end = time.time() + seconds
    while time.time() < end:
        v = fn()
        if v:
            return v
        time.sleep(step)
    return fn()


# Stand-in for the private Blaze roster endpoint.

class Quiet(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass


def start_blaze(port, players):
    class H(Quiet):
        def do_GET(self):
            if self.path.endswith("/spectatable") and self.headers.get("X-Observer-Key") == OBSERVER_KEY:
                body = json.dumps({GAME: {"delay": 0, "mode": "teamplay", "watchers": [], "players": players}}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
            else:
                body = b""
                self.send_response(403 if self.path.endswith("/spectatable") else 404)
            self.send_header("Connection", "close")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    srv = socketserver.ThreadingTCPServer(("127.0.0.1", port), H)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


def run(port):
    def ready():
        try:
            return call(port, "GET", "/api/lobbies")[0] == 200
        except OSError:
            return False
    assert wait_for(ready, 12)
    auth = {}
    for user in ("alice", "bob", "carol"):
        data = dict(username=user, password=PASSWORD)
        call(port, "POST", "/api/register", data)
        auth[user] = {"Authorization": "Bearer " + call(port, "POST", "/api/login", data)[1]["token"]}
    game = dict(id=GAME, mode="Versus", players=["alice", "bob"], playing=True, minutes=3)
    assert call(port, "POST", "/api/server/presence", dict(players={}, games=[game], draining=False),
                {"X-Server-Key": SERVER_KEY})[0] == 200

    def listed():
        return next((g for g in call(port,"GET","/api/lobbies")[1]["games"] if g["id"] == GAME), {})
    assert wait_for(lambda: listed().get("watchable"), 15)

    def report(user, degraded=False):
        body = dict(gameId=GAME, fps=100, slowestMs=17, pingMs=20 if user=="alice" else 50, degraded=degraded)
        status, result, _ = call(port, "POST", "/api/rink/report", body, auth[user])
        assert status == (403 if user=="carol" else 200), (status, result)
        return (result.get("rink") or {}).get("key")

    assert not report("carol")
    assert not report("bob") and not report("alice")
    assert wait_for(lambda: listed().get("rink"), 3)
    c = http.client.HTTPConnection("127.0.0.1",port,timeout=6)
    c.request("GET", "/api/rink/42/stream")
    stream = c.getresponse()
    assert stream.status == 200 and stream.readline().startswith(b"retry:")
    assert not report("bob")
    first = report("alice")
    assert first

    def post(key, tick):
        sample = dict(puck=[1,2,3],players=[[0,9,1,2]], private="must never reach viewer")
        return call(port, "POST", "/api/rink/42", dict(t=tick,hz=20,samples=[sample]), {"X-Rink-Key":key})[0]

    def receive(tick):
        for _ in range(10):
            line = stream.readline()
            if line.startswith(b"data: "):
                assert b"private" not in line and json.loads(line[6:])["t"] == tick
                return
        raise AssertionError("missing SSE sample")

    assert post(first,100) == 200
    receive(100)
    assert not report("alice",True)
    assert post(first,101) == 403
    second = report("bob")
    assert second and second != first and not report("alice")
    assert post(second,102) == 200
    receive(102)
    # Bob can still check in but his motion sampler has stopped.
    for _ in range(4):
        time.sleep(1.6)
        report("bob")
    assert post(second,103) == 403
    assert not report("alice"), "degraded player was re-elected during cooldown"
    stream.close()
    c.close()

    return ["outsider rejected","idle until watched","listed without operator key","best ping",
            "motion only","degraded source revoked","same stream handoff","stalled motion revoked","cooldown"]


if __name__ == "__main__":
    out = pathlib.Path("out/virtual-rink").resolve()
    out.mkdir(parents=True, exist_ok=True)
    port, blaze = free_port(), free_port()
    start_blaze(blaze, ["alice","bob"])
    with tempfile.TemporaryDirectory() as tmp, (out/"server.log").open("wb") as log:
        key = pathlib.Path(tmp)/"observer.key"
        key.write_text(OBSERVER_KEY)
        proc = subprocess.Popen([str(pathlib.Path(sys.argv[1]).resolve()),"--db","test.db","--host","127.0.0.1",
          "--http-port",str(port),"--tunnel-port",str(free_port()),"--server-key",SERVER_KEY,
          "--blaze-api",f"http://127.0.0.1:{blaze}/nhl14","--observer-key-file",str(key)],
          stdout=log, stderr=subprocess.STDOUT, cwd=tmp, env=dict(os.environ,RINKSIDE_BROADCAST="1",RINKSIDE_RINK_KEY=""))
        try:
            checks = run(port)
            (out/"report.json").write_text(json.dumps(checks,indent=2))
            print(checks)
        finally:
            proc.terminate()
            proc.wait(timeout=10)
