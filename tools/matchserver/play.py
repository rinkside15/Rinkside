"""Command-line matchmaking client: log in, queue, launch the match.

The launcher does the same through its UI; this is the scriptable version.

    python tools/matchserver/play.py --server http://localhost:8470 --user alice \
        --password secret123 [--register] --mode versus \
        (--game "C:/Games/NHL Legacy/nhllegacy.exe" | --client "C:/.../nhlstream.exe")

With --game you can host: if matched as host, the game starts streaming through
the relay (NHL_STREAM=host + NHL_STREAM_RELAY/MATCH/KEY). With --client only,
you join as a guest via nhlstream.exe. Pass both to accept either role.
Extra arguments after "--" are passed to the game (dev builds need
--game_data_root etc.).
"""
import argparse
import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request


def api(server, method, path, body=None, token=None):
    req = urllib.request.Request(server.rstrip("/") + path, method=method,
                                 data=json.dumps(body).encode() if body is not None else None)
    req.add_header("Content-Type", "application/json")
    if token:
        req.add_header("Authorization", f"Bearer {token}")
    try:
        with urllib.request.urlopen(req, timeout=10) as r:
            return json.loads(r.read())
    except urllib.error.HTTPError as e:
        raise SystemExit(f"server: {json.loads(e.read()).get('error', e.reason)}")


def main():
    argv = sys.argv[1:]
    game_args = []
    if "--" in argv:
        i = argv.index("--")
        argv, game_args = argv[:i], argv[i + 1:]
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--server", required=True)
    ap.add_argument("--user", required=True)
    ap.add_argument("--password", required=True)
    ap.add_argument("--register", action="store_true")
    ap.add_argument("--mode", default="versus")
    ap.add_argument("--game", help="nhllegacy.exe (enables hosting)")
    ap.add_argument("--client", help="nhlstream.exe (enables joining as guest)")
    ap.add_argument("--workdir", help="working directory for the launched program")
    args = ap.parse_args(argv)
    if not args.game and not args.client:
        raise SystemExit("need --game and/or --client")

    creds = {"username": args.user, "password": args.password}
    auth = api(args.server, "POST", "/api/register" if args.register else "/api/login", creds)
    token = auth["token"]
    print(f"logged in as {auth['username']}")

    ticket = api(args.server, "POST", "/api/queue",
                 {"mode": args.mode, "can_host": bool(args.game)}, token)["ticket"]
    print(f"queued for {args.mode} ({'can host' if args.game else 'guest only'})...")
    while True:
        status = api(args.server, "GET", f"/api/queue/{ticket}", token=token)
        if status["status"] == "matched":
            match = status["match"]
            break
        time.sleep(1)

    relay_host = urllib.parse.urlparse(args.server).hostname
    relay = f"{relay_host}:{match['relay_port']}"
    print(f"matched vs {match['opponent']} as {match['role']} (relay {relay})")
    if match["role"] == "host":
        env = dict(os.environ, NHL_STREAM="host", NHL_STREAM_RELAY=relay,
                   NHL_STREAM_MATCH=match["match_id"], NHL_STREAM_KEY=match["key"],
                   NHL_VK_BACKEND="1")
        cmd = [args.game, *game_args]
    else:
        if not args.client:
            raise SystemExit("matched as guest but no --client given")
        env = dict(os.environ)
        cmd = [args.client, "--relay", relay, "--match", match["match_id"], "--key", match["key"],
               "--name", auth["username"]]
    proc = subprocess.Popen(cmd, env=env, cwd=args.workdir)
    print(f"started {os.path.basename(cmd[0])} (pid {proc.pid})")


if __name__ == "__main__":
    main()
