# Match server

Accounts, stats, roster packs and the game tunnel for NHL Legacy Recomp online play, in one
Python file with no dependencies (Python 3.10+). With Pillow installed (`python3-pil`,
which `tools/deploy/setup.sh` adds), a shared profile link (`/player/<name>`) previews
with a picture of the profile, drawn in the bundled Archivo font (`web/fonts`, SIL Open
Font License); without it the preview uses the site's own picture.

```
python tools/matchserver/matchserver.py --db matchserver.db --http-port 8470
python -m unittest discover -s tools/matchserver -v
```

- **Accounts** - username (3-15 characters, the Xbox gamertag limit) + password,
  scrypt-hashed in SQLite. Login returns a bearer token (30 days).
- **Results** - only the Blaze server reports them (`POST /api/server/results`
  with its server key); ranked games move ratings and records. Players have no
  route to report or confirm a result.
- **Game tunnel** - UDP 47801: carries players' game traffic, so no one needs a
  forwarded port.

The full protocol is documented at the top of `matchserver.py`.

## Deploying

Run it on any small VPS. Open TCP 8470 (or whatever fronts it) and UDP 47801.
The HTTP API carries passwords and tokens, so put it behind a TLS reverse proxy
(e.g. Caddy: `reverse_proxy localhost:8470`) and only expose the proxy.
