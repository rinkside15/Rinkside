# Staging servers

The staging Blaze and match servers run on a VPS under Docker Compose, behind that
machine's own Caddy. Production (`../setup.sh`) is a separate machine and is not touched.

| File | On the VPS | Role |
|---|---|---|
| `compose.yml` | `/srv/rinkside-staging/compose.yml` | Postgres, Blaze, match server. Code is mounted read-only from `./current` |
| `deploy.sh` | `/usr/local/sbin/rinkside-staging-deploy` | Reads a package on stdin, switches `current`, restarts, health-checks, rolls back |
| `install.sh` | run once as root | Folders, secrets (`.env`, `config/server.key`), Blaze configs, deploy user, Caddy site |

## Launcher updates (devs only)

Caddy serves `/srv/rinkside-staging/updates` at `https://<staging domain>/updates/`
(`manifest.json` and the versioned files, `.gz` copies preferred), but only to a launcher
signed in to a staging account with the `dev` role: `forward_auth` first asks the match
server's `/api/auth/dev`, with the request's `Authorization: Bearer` header, and anyone else
gets its 401 or 403. Grant the role on the VPS with
`docker compose exec match python3 /app/match/matchserver.py --db /data/matchserver.db --set-role <name> dev`.
`scripts\stage.ps1` builds a release by hand and publishes it there
(`../publish_update.ps1 -Root /srv/rinkside-staging/updates`).

Devs find the staging server through production: with the staging address (one line) in
`/opt/nhl/staging.url` there, `../setup.sh` starts the match server with `--staging-url-file`,
it hands the address to dev accounts at `/api/staging`, and the launcher shows them a
"Use the staging server" switch.

Devs keep their main account: switching, the launcher hands its main session to
`/api/auth/main`, which asks the main server (`MAIN_SERVER_URL` in the VPS's `.env`)
whether it belongs to a dev and answers with a session on a staging account linked to it.

## Deploys

`.github/workflows/deploy-staging.yml` runs on pushes to `staging` that touch
`tools/blazeserver`, `tools/zamboni` or `tools/matchserver` (or by hand from the Actions
tab). It builds Blaze for linux-x64, packs it with `tools/matchserver`, and pipes the
package over SSH to the `rinkside-deploy` user. That user's key can only run the deploy
command, and the Compose file stays on the VPS, so a pushed branch can change the code
that runs but not its user, mounts or ports.

Repository secrets: `STAGING_DEPLOY_KEY` (private key), `STAGING_KNOWN_HOSTS`
(`ssh-keyscan` of the VPS), `STAGING_HOST` (the staging domain).

## Install or update the setup

```sh
scp -r tools/deploy/staging <vps>:/tmp/rinkside-staging-setup
ssh <vps> 'bash /tmp/rinkside-staging-setup/install.sh <staging domain> /tmp/deploy.pub'
```

Re-running keeps secrets, data and Blaze's configs. The DNS record for the staging
domain must be DNS-only (not proxied): the game's Blaze and UDP traffic don't pass
through Cloudflare's proxy.

## Ports

TCP 42124 and 16767 (Blaze), UDP 17600-17619 (Online Team Play relays), TCP 17600-17619
(each relay's spectator stream, on its relay's port), UDP 47801 (game tunnel), HTTPS on 443
through Caddy (match server, 127.0.0.1:8470). The VPS host's own firewall must allow them too.

## Logs

`cd /srv/rinkside-staging && docker compose logs --tail 50 blaze match`
