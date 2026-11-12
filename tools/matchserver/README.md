# Match server

Accounts, mode queues and a UDP relay for NHL Legacy Recomp online play, in one
Python file with no dependencies (Python 3.10+). With Pillow installed (`python3-pil`,
which `tools/deploy/setup.sh` adds), a shared profile link (`/player/<name>`) previews
with a picture of the profile, drawn in the bundled Archivo font (`web/fonts`, SIL Open
Font License); without it the preview uses the site's own picture.

```
python tools/matchserver/matchserver.py --db matchserver.db --http-port 8470 --relay-port 47800
python -m unittest discover -s tools/matchserver -v
```

- **Accounts** - username (3-15 characters, the Xbox gamertag limit) + password,
  scrypt-hashed in SQLite. Login returns a bearer token (30 days).
- **Queues** - `POST /api/queue {"mode": "versus"}` returns a ticket; poll
  `GET /api/queue/<ticket>` until it reports `matched`. The first player queued
  in a mode hosts (slot 0), the second joins (slot 1). Both receive the match
  id, a per-match key and the relay port.
- **Relay** - both players send UDP to the relay, so neither needs a forwarded
  port. Each datagram carries an HMAC tag keyed by the match key; the relay
  drops anything that doesn't verify and forwards the rest unchanged to the
  other player, who verifies it too.

The full protocol is documented at the top of `matchserver.py`.

## Deploying

Run it on any small VPS. Open TCP 8470 (or whatever fronts it) and UDP 47800.
The HTTP API carries passwords and tokens, so put it behind a TLS reverse proxy
(e.g. Caddy: `reverse_proxy localhost:8470`) and only expose the proxy.

Production splits it in two, so a deploy of the API never touches a match:
`--role tunnel` runs the UDP side (game tunnel, voice, relay matches; `tunnelsplit.py`)
and `--role api` everything else. They talk HTTP with the server key: the tunnel looks
up tickets, friends and leagues in the api (`--api-url`), the api reads the tunnels'
state at `--tunnel-url` (comma-separated; each tunnel's `--control`). The tunnel keeps
no database, so it may run on another machine; keep its control port off the internet
or behind TLS. `--role all` (the default) is one process, as before.

## Status

Server side only. Still to do in the game: a relay transport for
`src/netplay.cpp` (wrap/unwrap the `NHLR` header instead of talking to the peer
directly) and the launcher UI for log in / queue.
