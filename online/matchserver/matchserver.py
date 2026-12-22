"""NHL Legacy Recomp match server: accounts, stats, roster packs, and the game tunnel.

One process, Python standard library only, so it runs on any small VPS (Pillow, if
installed, also draws the picture a shared profile link previews with):

    python matchserver.py --db matchserver.db --http-port 8470

Control plane (HTTP + JSON; put it behind a TLS reverse proxy such as Caddy in
production - passwords and tokens travel in request bodies/headers):

    POST   /api/register      {"username", "password"}  -> {"token", "username"}; a username
           follows namefilter.py (3-15 letters, digits or _, and no swearing, slurs or sexual
           words however spelled), as does a rename and one made from a Discord name
    POST   /api/login         {"username", "password"}  -> {"token", "username"}
    POST   /api/logout        (auth)                     -> this sign-in ends
    POST   /api/game-ticket   (auth) {"version", "platform"} -> {"ticket"}: the game's proof of
                                                            the account (game tunnel, Blaze sign-in);
                                                            426 when a newer release is out (--updates)
    POST   /api/server/peer-probe (X-Server-Key) {"a", "b": XUIDs} -> {"ok", "direct_ms", "server_ms"}:
           the two games' direct round trip and each one's to the tunnel (Tunnel.peer_probe)
    GET    /api/server/verify?xuid=&ip= (X-Server-Key)   -> {"verified", "username"}: is a
                                                            verified game of that account online
                                                            from that address (Blaze sign-in)
    GET    /api/server/name?xuid= (X-Server-Key)         -> {"username"} (null: no such account):
                                                            Blaze names an offline GM Connected
                                                            member it has not seen sign in
    POST   /api/password      {"password", "new_password"} (auth) -> {"token"}: every other
                                                            sign-in ends
    GET    /api/release?version=&platform=               -> {"latest", "notice", "title", "restart_at"}:
                                                            what a running game on that release shows
                                                            ("" when current and no restart is coming);
                                                            with a sign-in (optional), also "Update ready"
                                                            for a player on a draining Blaze slot or
                                                            with an outdated game
    GET    /api/me                                       -> {"username", "user_id", "discord", "has_password",
                                                            "id_name", "next_rename"}
    POST   /api/account/username {"username"}  (auth)    -> {"username", "id_name", "next_rename"}: a new
           username, once every RENAME_COOLDOWN. The game's XUID stays built from id_name (the
           name the account signed up with), so saves, clubs and friends stay the player's; the
           old name is held for RENAME_COOLDOWN and /api/players/<old name> answers with the
           player under the new one
                                                            (discord: {"id", "name", "avatar"} or null)
    GET    /api/auth/dev      (auth)                     -> 204 for a "dev" account, 403 for others, 401
                                                            signed out: Caddy's forward_auth in front of
                                                            the staging server's /updates/
    GET    /api/staging       (auth, "dev" only)         -> {"url"}: the staging server's address
                                                            (--staging-url-file); 404 with none
    POST   /api/auth/main     {"token"}                  -> {"token", "username"}: on a staging server
           (--main-server-url, else 404), a dev's main-server session, checked with the main server
           (its 401/403 passed on, 502 when it can't be asked), signs in to the staging account
           linked to that main account (made or renamed to match; 409 when an unlinked account
           has the name)
    GET    /api/discord/app                              -> {"client_id"}: the Discord application's id
                                                            (public; the game's Rich Presence uses it), 404
                                                            without Discord sign-in set up
    POST   /api/discord/start {"mode": "login"|"link"}   -> {"url", "poll", "code"}: open url in the browser
                                                            (link: auth), then poll
    POST   /api/discord/poll  {"poll"}                   -> {"status": "pending"} | {"status": "signed_in",
                                                            "token", "username", ...} | {"status": "linked", ...}
    POST   /api/discord/unlink (auth)                    -> {"status": "unlinked"}; 409 for an account
                                                            with no password (Discord is its only way in)
    GET    /auth/discord?code=&state=                    -> Discord's redirect back: a page asking the
                                                            player to confirm (with the launcher's code)
    POST   /auth/discord      state=&answer=yes|no       -> the confirm page's answer: only now is the
                                                            account signed in to, made or linked
    GET    /api/modes                                    -> {"modes": [...]}
    GET    /api/matches/<id>                             -> match record
    GET    /api/leaderboard?mode=ranked_versus&limit=50  -> {"players": [{"username", "rating", "rank", ...}]}
    GET    /api/eashl                                    -> {"clubs": [by record], "games": [latest club games]}
    GET    /api/players/<username>                       -> stats, rank, verified, card_bg (the player card
                                                            background they equipped), and recent matches
    GET    /api/card-backgrounds (auth)                  -> {"equipped", "line": bool, "backgrounds": [{"id",
                                                            "stat", "need", "progress", "granted", "unlocked"}]}: the
                                                            player card backgrounds (CARD_BACKGROUNDS) and
                                                            how far along each one's challenge you are (an
                                                            admin's grant-card unlocks any); ?fresh=1:
                                                            the EASHL line at most 3 s old, not 60
    POST   /api/card-backgrounds {"id"} (auth)           -> {"equipped"}: equips one; 403 while it is locked,
                                                            503 when the EASHL line can't be read to check
                                                            (a "secret" one is listed only once unlocked)
    POST   /api/card-backgrounds/secret {"code"} (auth)  -> {"unlocked": id}: a secret code (CARD_SECRETS)
                                                            unlocks its background for good; 404 otherwise
    POST   /api/card-backgrounds/redeem (auth)           -> {"unlocked": id, "redeem": {"games", "every",
                                                            "earned", "used", "available", "next_in", "left"}}
                                                            (the list above has "redeem" too): a random one
                                                            of the "random" backgrounds you don't hold, one
                                                            for every 5 EASHL games; 409 none earned yet or
                                                            none left, 503 when the EASHL line can't be read
    GET    /api/players/<username>/history               -> {"points": [{"rating", "change", "time"}]}
                                                            (ranked rating after each game)
    GET    /api/players/<username>/vs/<opponent>         -> head-to-head {"wins", "losses", "draws"}
    GET    /api/players/<username>/last-ranked           -> latest ranked game: {"change", "rating",
                                                            "rank_before", "rank", "promoted",
                                                            "next_rank", "to_next"}
    GET    /api/summary                                  -> {"players", "games", "online",
                                                            "recent": [last games]} (website)
    GET    /api/status                                   -> {"uptime_s", "blaze": {"up", "reporting_s",
                                                            "players"}, "matches", "tunnel_games", "latency":
                                                            players' average relay rtt/jitter/loss of the last
                                                            5 min or null, "release", "restart_at"} (the bot's /status)
    GET    /terms, /privacy                              -> the terms of service and privacy policy (web/terms.html,
           web/privacy.html), linked from the Discord bot's application page
    GET    /admin                                        -> the admin dashboard (web/admin.html); its
           /api/admin/... answers only accounts whose linked Discord id is in --admins-file:
           overview, history?days=, matches?status=&mode=&player=, POST matches/<id>
           {"action": "score", "host_score", "guest_score"} | {"action": "void"} (ratings are
           then counted again from the whole history), club-games, players?q=&sort=, POST
           players/<name>/role {"role"}, POST players/<name>/verified {"verified": bool}, POST
           ips/<name> (the
           addresses the account was seen from, Accounts.ip_report), POST restart {"minutes"} (warn the games of a server
           restart, 0 takes it back; also --announce-restart), log (what admins changed)
    POST   /api/live  (auth) {"away", "home", "away_score", "home_score", "period", "clock", "side"?, "position"?}
           -> {}: the scoreboard of the game the player is in (online/client/match/live_score.cpp), every few
           seconds; /api/lobbies shows the newest one on a game being played as its "score".
           "side" ("home" / "away"): the player's own side; /api/lobbies groups a game's players
           by it as its "sides". "position" ("C", "RW", "LW", "RD", "LD" or "G"): what they play,
           shown with the player there
    GET    /api/lobbies                                  -> {"rooms": [{"name", "kind", "locked", "capacity",
                                                            "host", "members": [{"username", "avatar",
                                                            "status"}]}], "games": [{"mode", "playing",
                                                            "minutes", "players", "clubs", "score"}], "queues":
                                                            [{"mode", "players"}] searching, "players"}:
                                                            Community > Lobby and the games going on (the
                                                            Blaze server's, with its presence report)
    GET    /                                             -> leaderboard website (web/)
    GET    /player/<username>                            -> the website on that profile; its link preview
                                                            (title, text, picture) is the player's
    GET    /og/player/<username>.png                     -> that preview picture, 1200x630 (Pillow; 404
                                                            without it, and the preview uses og-image.png)
    GET    /rosters/latest.nhlpack                       -> the roster pack (--rosters, tools/content/roster_pack.py)
    GET    /rosters/latest.json                          -> {"name", "sha256", "size"} of that pack
    POST   /api/reports  (auth, text body <= 4 MB)       -> {"report"}: a player's game log, kept in
           reports/ next to the database (the newest MAX_REPORTS)
    POST   /api/desync  (auth, binary body <= 4 MB)      -> {"trace"}: a Team Play game's sync snapshots
           (online/client/diagnostics/desync_trace.cpp), kept in reports/desync/ (the newest MAX_DESYNC_TRACES);
           tools/analysis/desync_compare.py finds where copies of a game parted
           With --upload-guard (default on) reports, traces and netstats also take the game ticket
           (X-RinkSide-Ticket) instead of the sign-in, at most UPLOADS_PER_HOUR an hour per account
    GET    /api/gmc/roster (auth)                        -> {"roster": {"name", "uploaded", "players", "added",
           "released"} or null}: the account's GM Connected custom roster (gmc_custom.py), which the leagues it
           creates start from
    POST   /api/gmc/roster?name=<file name> (auth, roster save <= 8 MB) -> {"roster"}: makes it that; 400 with
           the reason when the roster cannot make a league (a team without 2 goalies and 18 skaters); at most
           UPLOADS_PER_HOUR["gmcroster"] an hour
    DELETE /api/gmc/roster (auth)                        -> {}: back to the official roster for new leagues
    GET    /api/gmc/leagues (auth)                       -> {"leagues": [{"id", "name", "members", "season", "created",
           "advanced", "deletes_at"}], "unused_days"}: the GM Connected leagues the account is the commissioner of;
           one not advanced for unused_days (gmconnected.UNUSED_DAYS) is deleted at deletes_at
    DELETE /api/gmc/leagues/<id> (auth)                  -> {}: deletes that league (its commissioner only: 403;
           404 when there is no such league)
    POST   /api/netstats (auth, JSON object <= 64 KB)    -> {}: a game's own connection stats (numbers),
           kept by account in --telemetry-dir; GET /api/server/telemetry sums them up one value per
           account, accounts far outside the rest dropped
    POST   /api/server/telemetry (X-Server-Key, JSON lines <= 256 KB) -> {"accepted", "rejected"}: the
           relay's and Blaze's per-player, per-match and event lines, by Blaze game id (telemetry.py
           has the format), kept a JSONL file per UTC day for --telemetry-days; TELEMETRY_POSTS_PER_MIN
           per sender address. /api/lobbies then adds to a game being played (matched by its Blaze
           game id, the presence report's "id") "quality": each slot's latest connection grade, and
           "events": the goals its players' scoreboards (/api/live) show, oldest first
    GET    /api/server/telemetry (X-Server-Key)          -> {"games": [recent games' tick stats and players'
           quality], "netstats": {stat: {"accounts", "dropped", "p50", "mean"}}} (admin)
    POST   /api/server/results  (X-Server-Key)           -> a finished game from the Blaze server
           {"match_id", "mode", "host", "guest", "host_score", "guest_score"} -> {"status"}
    POST   /api/server/forfeit  (X-Server-Key)           -> a player left a game in progress
           {"match_id", "mode", "quitter", "opponent", "elapsed", "no_forfeit"?} -> {"status":
           "voided" (within EARLY_DISCONNECT_GRACE seconds, or no_forfeit: both dropped or the
           game had finished) | "forfeit" (quitter loses: at the score both games showed when
           the opponent was ahead on it, Presence.forfeit_score, else 0-1)}
           The three result posts (results, forfeit, club-game) take an optional Idempotency-Key
           (the match UUID): a repeat gets the first answer and changes nothing.
    POST   /api/server/presence  (X-Server-Key)          -> what signed-in players are doing (and
           "rooms": the lobby rooms and their members' names)
           {"players": {username: status}} -> {"players": count, "outdated": [lower-case usernames
           whose game is on an older release]}; shown as "status" in /api/online, /api/players and
           /api/friends ("In launcher" / "In menus" otherwise). A Blaze slot (blue/green deploys)
           names itself with X-Blaze-Slot (or "slot") and says "draining": true while it lets its
           matches finish; each slot's report is kept apart and merged for every reader
    POST   /api/server/tunnel  (X-Server-Key) {"op", ...} -> a tunnel process's lookup (--role tunnel:
           tickets, friends, GM Connected, the presence it pulls; tunnelsplit.py)
    POST   /api/server/club-game  (X-Server-Key)         -> a finished EASHL club game
           {"game_id", "home": {"id", "name", "score"}, "away": {...}, "overtime"} -> {"status"}
    POST   /api/ticklog/<uuid>?offset=N (X-Node, X-Node-Mac; whole JSON lines <= 64 KB) -> {"size"}: a
           game host's relay tick log, streamed by rinkside-node as it is written and appended to
           --ticklog-dir/<uuid>.jsonl (ticklogs.py has the MAC and offset rules); only with --node-keys

           With --blaze-api and an observer key, /api/lobbies adds to each game "watchable" (the
           in-game lobby lists it) and "watchers" (its in-game spectators), from the Blaze
           server's spectatable list (spectate.py); never "watchable" on a draining Blaze slot
    POST   /api/spectate  (auth) {"gameId"}              -> {"status": "sent" | "no_client", "id"}: the
           website's Watch: the account's running game joins that game as a spectator. One request
           per account, kept SPECTATE_TTL; "no_client" when its game hasn't polled lately (it is kept
           anyway). 404 for a game that can't be watched; SPECTATES_PER_ACCOUNT every SPECTATE_WINDOW
    GET    /api/spectate/pending?wait=N  (auth: the game's) -> {"id", "gameId", "mode"} once, else 204;
           a long-poll: held up to N (at most SPECTATE_HOLD) seconds, answered at once when a Watch
           comes for the account. A held or recent call marks its game as open
           (online/client/spectating/spectate_remote.cpp)
    POST   /api/spectate/ack  (auth) {"id", "result": "joined"|"busy"|"not_online"|"failed"} -> {}
    GET    /api/spectate/status  (auth)                  -> {"id", "gameId", "state": "none" | "waiting" |
           "joining" | "expired" | a result, "client": the game polled lately}
    POST   /api/rink/<gameId>  (X-Rink-Key, JSON <= 64 KB) -> {"samples"}: a second of an observer
           copy's 2D rink (online/client/spectating/rink_feed.cpp); only with a rink key
    GET    /api/rink/<gameId>/stream                     -> server-sent events, one per batch, each
           sent once the game's spectator delay has passed (at once for 0), a comment every 15 s;
           "end" when it stops

    GET    /api/friends                                  -> {"friends": [{"username", "online"}],
                                                             "incoming": [names], "outgoing": [names]}
    POST   /api/friends          {"username"}            -> {"status": "requested" | "friends"}
                                                            (asking back accepts a request)
    DELETE /api/friends/<username>                       -> removes a friend or a request either way

    Authenticated calls send "Authorization: Bearer <token>".

Results: only the Blaze server reports them (POST /api/server/results and
/api/server/forfeit, with its X-Server-Key), and they count at once. Ranked
modes move the rating and the record; other modes are in the history only.
No player-facing route reports or confirms a result.
"""

from __future__ import annotations

import argparse
import collections
import hashlib
import html
import http.cookies
import hmac
import io
import json
import logging
import os
import pathlib
import re
import secrets
import socket
import sqlite3
import struct
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from spectate import (Observers, OtpLines, RemoteSpectate, RinkFeed, SlotObservers, SpectateError, RINK_MAX_BODY, SPECTATE_HOLD,
                      SPECTATE_RESULTS, blaze_apis)
from namefilter import USERNAME_RE, name_problem

log = logging.getLogger("matchserver")

MODES = ("versus", "ranked_versus")
# A Discord picture write that keeps one an admin took down (admin_reset_avatar) off; binds the picture twice.
_UNBLOCKED = "CASE WHEN ? IS avatar_blocked THEN NULL ELSE ? END"
RENAME_COOLDOWN = 7 * 24 * 3600  # a username change, then a week before the next
MIN_PASSWORD = 8
TOKEN_TTL = 30 * 24 * 3600
# A sign-in is looked up in the database at most this often per token (logout, a password
# change and a rename drop it at once); the cache is emptied past AUTH_CACHE_MAX tokens.
AUTH_CACHE_TTL, AUTH_CACHE_MAX = 60, 10000
# The IP log (Accounts.note_ip): an account's address of one kind is written once per this.
IP_LOG_EVERY = 600
PLAYERS_CACHE_TTL = 5.0  # /api/players' accounts are at most this old (Blaze caches them 30 s)
PLAYERS_REBUILD_MIN = 1.0  # after a write they are rebuilt, but no more often than this
LOBBIES_CACHE_TTL = 1.0  # /api/lobbies is rebuilt at most this often (every visitor polls it)
# Posts that change what /api/lobbies shows: its cached answer is rebuilt after one of them.
# The rest (watchers, the rink flag) may be up to LOBBIES_CACHE_TTL old.
LOBBIES_INPUTS = ("/api/server/presence", "/api/live", "/api/server/telemetry")
# scrypt's n for the account passwords: the stored hashes were made with it, so it never changes
# (the tests lower it).
PASSWORD_COST = 2**14
ONLINE_CACHE_TTL = 2.0 # /api/online is rebuilt at most this often (every game polls it every 10 s)
MAX_LEAGUE_BODY = 16 << 20    # a GM Connected advance uploads every team's players
# A game ticket lasts three days of play: a game left running past a day lost its league
# service (GM Connected answered "not signed in": "server not available" until a restart).
TICKET_TTL_GAME = 3 * 24 * 3600
RANKED_MODES = ("ranked_versus",)
START_RATING = 1000.0
ELO_K = 32.0
# The most a tunnel datagram is read as: a game datagram (DirtySock's, up to 1264 bytes) and the
# tunnel's 16-byte header fit, with room to spare.
MAX_DATAGRAM = 2048


PLACEMENT_GAMES = 5         # ranked games before a player gets a rank and a leaderboard spot
UNRANKED = "Unranked"
EARLY_DISCONNECT_GRACE = 30  # real seconds of play: a player leaving before this voids the match
ONLINE_TTL = 2 * 60         # a signed-in player counts as online this long after a request (launcher, menus)
PRESENCE_TTL = 30           # a status from the Blaze server holds this long (it resends every 20 s)
LIVE_SCORE_TTL = 60         # a game's scoreboard holds this long (games send it every 5-20 s)
# A forfeit's score comes from scoreboards up to this old: the quitter's game stops sending when
# they leave, and the Blaze server waits 30 s before it decides the forfeit.
FORFEIT_SCORE_TTL = 120
ACTIVITY_TTL = 45           # offline activity refreshes every 20 s; expires after exit/crash
LIVE_TEAM_RE = re.compile(r"^[A-Za-z0-9()]{1,5}$")  # "(A)" / "(H)": both sides the same team
LIVE_PERIOD_RE = re.compile(r"^[A-Za-z0-9]{1,6}$")
LIVE_CLOCK_RE = re.compile(r"^(\d{1,2}:\d{2}|\d{1,2}\.\d)?$")


RANK_THRESHOLDS = ((900, "Prospect"), (1100, "Starter"), (1300, "All-Star"), (1500, "Hall of Fame"))
RANK_ORDER = (UNRANKED, "Rookie", "Prospect", "Starter", "All-Star", "Hall of Fame")


def rank_for(rating: float, ranked_games: int) -> str:
    """The rank shown for a player: none until placement games are done."""
    return rank_for_rating(rating) if ranked_games >= PLACEMENT_GAMES else UNRANKED


def rank_for_rating(rating: float) -> str:
    """Five hockey-themed Elo tiers; the starting 1000 rating is Prospect."""
    if rating >= 1500:
        return "Hall of Fame"
    if rating >= 1300:
        return "All-Star"
    if rating >= 1100:
        return "Starter"
    if rating >= 900:
        return "Prospect"
    return "Rookie"


# The built-in roles (name, colour, glow), seeded into the roles table; admins add others
# (admin roles). Each replaces the rank tag. dev also signs in on the staging server
# (/api/auth/dev), so it can be recoloured but not renamed or deleted.
# The scorer card backgrounds an admin can grant: the ids in online/client/ui/nhl_scorer_backgrounds.cpp
# (kBackgrounds) past the default.
SCORER_CARDS = ("frozen_pond", "retro_arcade", "neon", "zamboni", "broadcast", "tournament_champion",
                "frutiger_aero", "frutiger_metro", "y2k_chrome", "vaporwave", "northern_lights", "goal_light",
                "piracy_screen",
                "duck_pond", "shark_week", "space_cat", "penguin_slide", "angry_goose", "octo_toss",
                "capybara_spa", "dino_skate", "jellyfish_drift", "crab_rave", "koi_pond", "trash_panda",
                "yeti_sighting", "pizza_party", "donut_shop", "ramen_night", "sushi_train", "movie_night",
                "maple_stack", "beam_me_up", "potion_lab", "ghost_party", "disco_fever", "kaiju_attack",
                "pixel_quest", "pinball", "claw_machine", "bubble_hockey", "lava_lamp", "mixtape",
                "flying_toast", "screensaver", "cherry_blossom", "campfire", "thunderstorm", "great_wave",
                "snow_globe", "hot_air_balloons", "comic_pow", "chalk_talk")


def scorer_cards_of(db, user_id: int) -> list[str]:
    held = {r[0] for r in db.execute("SELECT card FROM scorer_cards WHERE user_id = ?", (user_id,))}
    return [c for c in SCORER_CARDS if c in held]


BUILTIN_ROLES = (("dev", 0xA71936, 0xA71936), ("donator", 0x5CFF7A, 0x1AFF4A))
# In-game gamertag style: text color and an optional glow color (0xRRGGBB). Deep
# gem tones that read on white ice without an outline (unranked and Rookie share
# the default dark grey).
NAME_TAGS = {
    UNRANKED: (0x2B2F36, None),
    "Rookie": (0x2B2F36, None),
    "Prospect": (0x146B4A, None),  # dark emerald
    "Starter": (0x0643A3, None),  # sapphire blue
    "All-Star": (0x6330B5, 0x6330B5),  # royal violet
    "Hall of Fame": (0xA67C24, 0xA67C24),  # rich gold
}


# The player card backgrounds (the game draws them: online/client/ui/nhl_scorer_backgrounds.cpp
# kBackgrounds, same ids and challenges; the Rust port's card_bg.rs too): id -> (what unlocks it,
# how much). A stat is a total of the player's EASHL line (OtpLines: every finished team game) or its
# player level ("level");
# "granted" ones only come from an admin's grant (scorer_cards, grant_card), which also unlocks any
# other one whatever its challenge; "" is everyone's. Ids are stable: stored in users.card_bg and
# sent to games, never reused.
CARD_BACKGROUNDS = {
    "classic": ("", 0),
    "frozen_pond": ("games", 25),
    "retro_arcade": ("goals", 25),
    "neon": ("assists", 50),
    "zamboni": ("wins", 50),
    "broadcast": ("points", 150),
    "tournament_champion": ("granted", 1),
    # The player level ("level", 1..100: Blaze EashlStats.Level, in the same line) unlocks these.
    "frutiger_aero": ("level", 10),
    "frutiger_metro": ("level", 20),
    "y2k_chrome": ("level", 35),
    "vaporwave": ("level", 50),
    "northern_lights": ("games", 100),
    "goal_light": ("goals", 100),
    # Secret: unlocked by its code (CARD_SECRETS) and listed only once unlocked.
    "piracy_screen": ("secret", 1),
    # At random: one for every REDEEM_EVERY EASHL games, redeemed in the launcher (redeem_card).
    "duck_pond": ("random", 1),
    "shark_week": ("random", 1),
    "space_cat": ("random", 1),
    "penguin_slide": ("random", 1),
    "angry_goose": ("random", 1),
    "octo_toss": ("random", 1),
    "capybara_spa": ("random", 1),
    "dino_skate": ("random", 1),
    "jellyfish_drift": ("random", 1),
    "crab_rave": ("random", 1),
    "koi_pond": ("random", 1),
    "trash_panda": ("random", 1),
    "yeti_sighting": ("random", 1),
    "pizza_party": ("random", 1),
    "donut_shop": ("random", 1),
    "ramen_night": ("random", 1),
    "sushi_train": ("random", 1),
    "movie_night": ("random", 1),
    "maple_stack": ("random", 1),
    "beam_me_up": ("random", 1),
    "potion_lab": ("random", 1),
    "ghost_party": ("random", 1),
    "disco_fever": ("random", 1),
    "kaiju_attack": ("random", 1),
    "pixel_quest": ("random", 1),
    "pinball": ("random", 1),
    "claw_machine": ("random", 1),
    "bubble_hockey": ("random", 1),
    "lava_lamp": ("random", 1),
    "mixtape": ("random", 1),
    "flying_toast": ("random", 1),
    "screensaver": ("random", 1),
    "cherry_blossom": ("random", 1),
    "campfire": ("random", 1),
    "thunderstorm": ("random", 1),
    "great_wave": ("random", 1),
    "snow_globe": ("random", 1),
    "hot_air_balloons": ("random", 1),
    "comic_pow": ("random", 1),
    "chalk_talk": ("random", 1),
}
# EASHL games for each random background.
REDEEM_EVERY = 5
CARD_DEFAULT = "classic"
# Secret codes (POST /api/card-backgrounds/secret) -> the background each unlocks: an easter egg the
# game sends when it's entered in its menus (online/client/profile/konami.h: the Konami code).
CARD_SECRETS = {"UUDDLRLRBA": "piracy_screen"}


def cards_not_held(grants) -> list[str]:
    """The random backgrounds a player doesn't hold."""
    return [bg for bg, (stat, _) in CARD_BACKGROUNDS.items() if stat == "random" and bg not in grants]


def redeem_state(games: int, used: int, grants) -> dict:
    """Where a player stands with the random backgrounds: `games` EASHL games played (all of them
    count, past ones too), `used` redeems made, `grants` held."""
    games = max(games, 0)
    earned, left = games // REDEEM_EVERY, len(cards_not_held(grants))
    return {"games": games, "every": REDEEM_EVERY, "earned": earned, "used": used,
            "available": min(max(earned - used, 0), left), "next_in": REDEEM_EVERY - games % REDEEM_EVERY, "left": left}


def card_unlocked(bg: str, line: dict | None, grants: set[str]) -> bool:
    """Whether a background is unlocked by this EASHL line (None: unknown) and these grants."""
    stat, need = CARD_BACKGROUNDS[bg]
    if not stat or bg in grants:
        return True
    if stat in ("granted", "secret", "random"):
        return False
    return line is not None and int(line.get(stat) or 0) >= need


def name_tag(rank: str, role_style: tuple | None = None) -> dict:
    """The gamertag's colour and glow: the role's (its roles row), else the rank's."""
    color, glow = role_style or NAME_TAGS[rank]
    return {"color": color, "glow": glow}
MAX_REPORT = 4 * 1024 * 1024
# The most of a too-large body read and dropped before its 413 (Handler._too_large).
MAX_DRAIN = 1024 * 1024
# Guessing passwords: failed sign-ins per address and per account, sign-ups per address.
LOGIN_FAILS_PER_IP = 20
LOGIN_FAILS_PER_USER = 10
LOGIN_WINDOW = 15 * 60
REGISTERS_PER_IP = 5
REGISTER_WINDOW = 60 * 60
MAX_REPORTS = 200
MAX_DESYNC_TRACES = 1000
# Uploads per account per hour (--upload-guard): a launcher's "Report a problem", a Team Play
# match's sync trace (one per match), a game's netstats.
UPLOADS_PER_HOUR = {"reports": 10, "desync": 20, "netstats": 120, "gmcroster": 10}
MAX_NETSTATS = 64 * 1024
# Telemetry posts per sender address per minute: a relay or Blaze host batches every 10 s and
# at each match end, so this leaves room for many matches ending at once.
TELEMETRY_POSTS_PER_MIN = 600
# Website Watch presses per account (POST /api/spectate): each one can pull the account's
# running game out of its menus.
SPECTATES_PER_ACCOUNT, SPECTATE_WINDOW = 10, 300
MAX_SERVER_POSTS = 10000  # result posts whose answers a retry gets back


# --------------------------------------------------------------------------
# Accounts
# --------------------------------------------------------------------------

class RateLimit:
    """At most `limit` events per key in a sliding `window` (seconds)."""

    def __init__(self, limit: int, window: float):
        self.limit, self.window = limit, window
        self._events: dict[str, collections.deque] = {}
        self._lock = threading.Lock()

    def _recent(self, key: str, now: float) -> collections.deque:
        q = self._events.setdefault(key, collections.deque())
        while q and now - q[0] > self.window:
            q.popleft()
        return q

    def wait(self, key: str) -> int:
        """Seconds until `key` may try again (0: now)."""
        now = time.time()
        with self._lock:
            if key not in self._events:  # only add() makes an entry: asking with new keys costs nothing
                return 0
            q = self._recent(key, now)
            return int(q[0] + self.window - now) + 1 if len(q) >= self.limit else 0

    def add(self, key: str) -> None:
        now = time.time()
        with self._lock:
            self._recent(key, now).append(now)
            if len(self._events) > 100000:  # forget idle keys
                self._events = {k: v for k, v in self._events.items() if v and now - v[-1] <= self.window}

    def clear(self, key: str) -> None:
        with self._lock:
            self._events.pop(key, None)


def _too_many(seconds: int) -> ApiError:
    minutes = max(1, (seconds + 59) // 60)
    return ApiError(429, f"too many attempts; try again in {minutes} minute{'s' if minutes > 1 else ''}")


class Accounts:
    def __init__(self, path: str):
        self._db = sqlite3.connect(path, check_same_thread=False)
        self._lock = threading.Lock()
        self.login_by_ip = RateLimit(LOGIN_FAILS_PER_IP, LOGIN_WINDOW)
        self.login_by_user = RateLimit(LOGIN_FAILS_PER_USER, LOGIN_WINDOW)
        self.register_by_ip = RateLimit(REGISTERS_PER_IP, REGISTER_WINDOW)
        self._seen: dict[int, tuple[str, float]] = {}  # user id -> (username, last signed-in request)
        # Recent sign-ins: token hash -> (user id, username, session expiry, cached at), so a
        # signed-in request (the game's Watch long-poll, the website) skips the database.
        self._auth_cache: dict[bytes, tuple[int, str, float, float]] = {}
        self._ip_noted: dict[tuple[int, str, str], float] = {}  # note_ip's last write of each
        # Renamed accounts: lower-cased username -> the name their XUID is built from.
        self._id_names: dict[str, str] = {}
        with self._lock, self._db:
            self._db.executescript(
                """
                CREATE TABLE IF NOT EXISTS users (
                    id INTEGER PRIMARY KEY,
                    username TEXT NOT NULL UNIQUE COLLATE NOCASE,
                    pw_salt BLOB NOT NULL,
                    pw_hash BLOB NOT NULL,
                    created REAL NOT NULL
                );
                CREATE TABLE IF NOT EXISTS sessions (
                    token_hash BLOB PRIMARY KEY,
                    user_id INTEGER NOT NULL REFERENCES users(id),
                    expires REAL NOT NULL
                );
                CREATE TABLE IF NOT EXISTS game_tickets (
                    ticket_hash BLOB PRIMARY KEY,
                    user_id INTEGER NOT NULL REFERENCES users(id),
                    expires REAL NOT NULL
                );
                CREATE TABLE IF NOT EXISTS ip_log (
                    user_id INTEGER NOT NULL REFERENCES users(id),
                    kind TEXT NOT NULL,
                    ip TEXT NOT NULL,
                    first_seen REAL NOT NULL,
                    last_seen REAL NOT NULL,
                    times INTEGER NOT NULL DEFAULT 1,
                    PRIMARY KEY (user_id, kind, ip)
                );
                CREATE INDEX IF NOT EXISTS ip_log_ip ON ip_log(ip);
                """
            )
            self._db.execute("CREATE TABLE IF NOT EXISTS scorer_cards (user_id INTEGER NOT NULL, card TEXT NOT NULL, "
                             "granted REAL NOT NULL, PRIMARY KEY (user_id, card))")
            # The random ones a player redeemed (REDEEM_EVERY): a row a redeem, kept when a card is
            # revoked (the redeem stays used).
            self._db.execute("CREATE TABLE IF NOT EXISTS card_redeems (id INTEGER PRIMARY KEY, user_id INTEGER NOT NULL, "
                             "card TEXT NOT NULL, redeemed REAL NOT NULL)")
            self._db.execute("CREATE INDEX IF NOT EXISTS card_redeems_user ON card_redeems(user_id)")
            self._db.execute("CREATE TABLE IF NOT EXISTS roles (name TEXT PRIMARY KEY COLLATE NOCASE, "
                             "color INTEGER NOT NULL, glow INTEGER, created REAL NOT NULL)")
            for name, color, glow in BUILTIN_ROLES:
                self._db.execute("INSERT OR IGNORE INTO roles (name, color, glow, created) VALUES (?, ?, ?, ?)",
                                 (name, color, glow, time.time()))
            cols = {r[1] for r in self._db.execute("PRAGMA table_info(users)")}
            if "role" not in cols:
                self._db.execute("ALTER TABLE users ADD COLUMN role TEXT NOT NULL DEFAULT ''")
            # The verified badge beside the gamertag in the game's menus (set_verified).
            if "verified" not in cols:
                self._db.execute("ALTER TABLE users ADD COLUMN verified INTEGER NOT NULL DEFAULT 0")
            # The player card background equipped (CARD_BACKGROUNDS; grants: scorer_cards).
            if "card_bg" not in cols:
                self._db.execute(f"ALTER TABLE users ADD COLUMN card_bg TEXT NOT NULL DEFAULT '{CARD_DEFAULT}'")
            # The release the launcher that asked for a ticket runs (ReleaseGate).
            cols = {r[1] for r in self._db.execute("PRAGMA table_info(game_tickets)")}
            if "version" not in cols:
                self._db.execute("ALTER TABLE game_tickets ADD COLUMN version TEXT")
                self._db.execute("ALTER TABLE game_tickets ADD COLUMN platform TEXT")
            # Discord (DiscordAuth): the linked account's id, name and picture. pw_set is 0 for
            # an account made with Discord, which has no password until one is set.
            cols = {r[1] for r in self._db.execute("PRAGMA table_info(users)")}
            if "discord_id" not in cols:
                self._db.execute("ALTER TABLE users ADD COLUMN discord_id TEXT")
                self._db.execute("ALTER TABLE users ADD COLUMN discord_name TEXT")
                self._db.execute("ALTER TABLE users ADD COLUMN discord_avatar TEXT")
                self._db.execute("ALTER TABLE users ADD COLUMN pw_set INTEGER NOT NULL DEFAULT 1")
            # When the Discord picture was last looked up (DiscordPictures).
            if "discord_checked" not in cols:
                self._db.execute("ALTER TABLE users ADD COLUMN discord_checked REAL")
            self._db.execute("CREATE UNIQUE INDEX IF NOT EXISTS users_discord_id ON users(discord_id) "
                             "WHERE discord_id IS NOT NULL")
            # Username changes: id_name is the name the account signed up with (NULL until the
            # first change), which the XUID stays built from; name_history the names it had.
            if "id_name" not in cols:
                self._db.execute("ALTER TABLE users ADD COLUMN id_name TEXT COLLATE NOCASE")
                self._db.execute("ALTER TABLE users ADD COLUMN renamed_at REAL")
            self._db.execute("CREATE UNIQUE INDEX IF NOT EXISTS users_id_name ON users(id_name) "
                             "WHERE id_name IS NOT NULL")
            # On a staging server (--main-server-url): the main server's account id this one belongs to.
            if "main_id" not in cols:
                self._db.execute("ALTER TABLE users ADD COLUMN main_id INTEGER")
            self._db.execute("CREATE UNIQUE INDEX IF NOT EXISTS users_main_id ON users(main_id) "
                             "WHERE main_id IS NOT NULL")
            self._db.execute("CREATE TABLE IF NOT EXISTS name_history (user_id INTEGER NOT NULL "
                             "REFERENCES users(id), name TEXT NOT NULL COLLATE NOCASE, changed REAL NOT NULL)")
            self._db.execute("CREATE INDEX IF NOT EXISTS name_history_name ON name_history(name, changed)")
            # An admin's reset (admin_reset_username): that name is never taken again, by anyone.
            if "by_admin" not in {r[1] for r in self._db.execute("PRAGMA table_info(name_history)")}:
                self._db.execute("ALTER TABLE name_history ADD COLUMN by_admin INTEGER NOT NULL DEFAULT 0")
            # An admin took the Discord picture down (admin_reset_avatar): that picture stays off
            # until the player sets another one on Discord.
            if "avatar_blocked" not in cols:
                self._db.execute("ALTER TABLE users ADD COLUMN avatar_blocked TEXT")
            self._id_names = {n.lower(): i for n, i in self._db.execute(
                "SELECT username, id_name FROM users WHERE id_name IS NOT NULL")}
            # XUID -> account id. An XUID is a 32-bit hash of a name (xuid_for), so two names can
            # share one, and the tunnel, Blaze and the league service know a player by it alone: a
            # name whose XUID is another account's is refused (_xuid_taken_locked).
            self._xuids: dict[int, int] = {}
            for uid, name, id_name in self._db.execute("SELECT id, username, id_name FROM users ORDER BY id"):
                xuid = xuid_for(id_name or name)
                if xuid in self._xuids:  # signed up before the check: for the operator to settle
                    log.warning("accounts %d and %d share the XUID %016X", self._xuids[xuid], uid, xuid)
                self._xuids.setdefault(xuid, uid)

    def set_role(self, username: str, role: str) -> str:
        """Grant a role from the roles table, or clear it with "". Returns the stored username."""
        with self._lock, self._db:
            if role:
                found = self._db.execute("SELECT name FROM roles WHERE name = ?", (role,)).fetchone()
                if not found:
                    names = [r[0] for r in self._db.execute("SELECT name FROM roles ORDER BY created, name")]
                    raise ApiError(400, "role must be one of: " + ", ".join(names))
                role = found[0]
            row = self._db.execute("SELECT username FROM users WHERE username = ?",
                                   (username,)).fetchone()
            if not row:
                raise ApiError(404, "no such player")
            self._db.execute("UPDATE users SET role = ? WHERE username = ?", (role, username))
        return row[0]

    def grant_card(self, username: str, card: str, grant: bool) -> tuple[str, list[str]]:
        """An admin's grant (or revoke) of a scorer card background: the game unlocks a granted one
        whatever its challenge. Returns the player's name and every card they hold now."""
        if card not in SCORER_CARDS:
            raise ApiError(400, "no such scorer card")
        with self._lock, self._db:
            row = self._db.execute("SELECT id, username FROM users WHERE username = ?", (username,)).fetchone()
            if not row:
                raise ApiError(404, "no such player")
            if grant:
                self._db.execute("INSERT OR IGNORE INTO scorer_cards (user_id, card, granted) VALUES (?, ?, ?)",
                                 (row[0], card, time.time()))
            else:
                self._db.execute("DELETE FROM scorer_cards WHERE user_id = ? AND card = ?", (row[0], card))
                # Taken back while equipped: Classic again (the player re-equips it if earned).
                self._db.execute("UPDATE users SET card_bg = ? WHERE id = ? AND card_bg = ?", (CARD_DEFAULT, row[0], card))
            return row[1], scorer_cards_of(self._db, row[0])

    def set_verified(self, username: str, verified: bool) -> str:
        """Give or take the verified badge (granted by hand, like a role). Returns the stored
        username."""
        with self._lock, self._db:
            row = self._db.execute("SELECT username FROM users WHERE username = ?",
                                   (username,)).fetchone()
            if not row:
                raise ApiError(404, "no such player")
            self._db.execute("UPDATE users SET verified = ? WHERE username = ?", (int(bool(verified)), username))
        return row[0]

    def card_state(self, user_id: int) -> tuple[str, set[str]]:
        """(the equipped card background, the granted ones: scorer_cards) of an account."""
        with self._lock:
            row = self._db.execute("SELECT card_bg FROM users WHERE id = ?", (user_id,)).fetchone()
            if not row:
                raise ApiError(404, "no such player")
            grants = set(scorer_cards_of(self._db, user_id))
        return (row[0] if row[0] in CARD_BACKGROUNDS else CARD_DEFAULT), grants

    def card_redeems(self, user_id: int) -> int:
        """How many random backgrounds an account has redeemed."""
        with self._lock:
            return self._db.execute("SELECT COUNT(*) FROM card_redeems WHERE user_id = ?", (user_id,)).fetchone()[0]

    def redeem_card(self, user_id: int, games: int) -> tuple[str, dict]:
        """Draws one of the random backgrounds the account doesn't hold and unlocks it, for `games`
        EASHL games played (REDEEM_EVERY). Returns it and where the account stands now. Counted and
        given in one transaction: two redeems at once can't share a game."""
        with self._lock, self._db:
            grants = set(scorer_cards_of(self._db, user_id))
            pool = cards_not_held(grants)
            if not pool:
                raise ApiError(409, "you have every random banner already")
            used = self._db.execute("SELECT COUNT(*) FROM card_redeems WHERE user_id = ?", (user_id,)).fetchone()[0]
            if games // REDEEM_EVERY <= used:
                more = (used + 1) * REDEEM_EVERY - games
                raise ApiError(409, f"play {more} more EASHL game{'' if more == 1 else 's'} for the next one")
            card = secrets.choice(pool)
            self._db.execute("INSERT INTO card_redeems (user_id, card, redeemed) VALUES (?, ?, ?)", (user_id, card, time.time()))
            self._db.execute("INSERT OR IGNORE INTO scorer_cards (user_id, card, granted) VALUES (?, ?, ?)",
                             (user_id, card, time.time()))
        return card, redeem_state(games, used + 1, grants | {card})

    def set_card_bg(self, user_id: int, bg: str) -> None:
        with self._lock, self._db:
            self._db.execute("UPDATE users SET card_bg = ? WHERE id = ?", (bg, user_id))

    def admin_reset_username(self, username: str) -> tuple[int, str, str]:
        """An admin's reset of an unfit username: the account becomes "Player" + digits and may
        pick a new name at once (no RENAME_COOLDOWN), but the old name is held for good, from
        everyone. The XUID stays built from id_name, so saves and friends stay. Returns
        (user id, old name, new name)."""
        now = time.time()
        with self._lock, self._db:
            row = self._db.execute("SELECT id, username, id_name FROM users WHERE username = ?",
                                   (username,)).fetchone()
            if not row:
                raise ApiError(404, "no such player")
            uid, old, id_name = row
            for _ in range(50):
                new_name = f"Player{secrets.randbelow(1000000):06d}"
                if not self._db.execute("SELECT 1 FROM users WHERE username = ?", (new_name,)).fetchone() \
                        and not self._name_held_locked(new_name, uid):
                    break
            else:
                raise ApiError(500, "couldn't find a free username")
            id_name = id_name or old
            self._db.execute("UPDATE users SET username = ?, id_name = ?, renamed_at = NULL WHERE id = ?",
                             (new_name, id_name, uid))
            self._db.execute("INSERT INTO name_history (user_id, name, changed, by_admin) VALUES (?, ?, ?, 1)",
                             (uid, old, now))
            self._id_names.pop(old.lower(), None)
            self._id_names[new_name.lower()] = id_name
            self._forget_sessions_locked(uid)  # cached sign-ins carry the old name
        log.info("account %s was reset to %s by an admin", old, new_name)
        return uid, old, new_name

    def admin_reset_avatar(self, username: str) -> str:
        """An admin takes an account's Discord picture down: the letter shows instead, and that
        picture stays off (refreshes and Discord sign-ins skip it) until the player sets
        another one on Discord. Returns the stored username."""
        with self._lock, self._db:
            row = self._db.execute("SELECT username, discord_avatar FROM users WHERE username = ?",
                                   (username,)).fetchone()
            if not row:
                raise ApiError(404, "no such player")
            if not row[1]:
                raise ApiError(400, "that player has no profile picture")
            self._db.execute("UPDATE users SET discord_avatar = NULL, avatar_blocked = ? WHERE username = ?",
                             (row[1], username))
        return row[0]

    def verified_names(self, names) -> set[str]:
        """The lower-cased usernames among `names` that have the verified badge."""
        names = sorted({n.lower() for n in names if n})
        out: set[str] = set()
        with self._lock:
            for i in range(0, len(names), 500):
                chunk = names[i:i + 500]
                rows = self._db.execute(
                    "SELECT username FROM users WHERE verified != 0 "
                    "AND username IN (%s)" % ",".join("?" * len(chunk)), chunk).fetchall()  # NOCASE: its index
                out.update(r[0].lower() for r in rows)
        return out

    def refused_names(self) -> list[str]:
        """Accounts whose username the current rules would refuse (made before them): an admin
        renames them; logged at startup."""
        with self._lock:
            names = [r[0] for r in self._db.execute("SELECT username FROM users WHERE main_id IS NULL")]
        return [n for n in names if name_problem(n) and n.lower() != "rinkside"]

    def role(self, user_id: int) -> str:
        with self._lock:
            row = self._db.execute("SELECT role FROM users WHERE id = ?", (user_id,)).fetchone()
        return row[0] if row else ""

    @staticmethod
    def _hash_password(password: str, salt: bytes) -> bytes:
        return hashlib.scrypt(password.encode(), salt=salt, n=PASSWORD_COST, r=8, p=1, dklen=32)

    @staticmethod
    def _hash_token(token: str) -> bytes:
        return hashlib.sha256(token.encode()).digest()

    def register(self, username: str, password: str, ip: str = "") -> str:
        if wait := self.register_by_ip.wait(ip):
            raise _too_many(wait)
        if problem := name_problem(username):  # characters, length, and the word filter
            raise ApiError(400, problem)
        if username.lower() == "rinkside":  # the server's own lines in the chat (GlobalChat.announce)
            raise ApiError(409, "username taken")
        if len(password or "") < MIN_PASSWORD:
            raise ApiError(400, f"password must be at least {MIN_PASSWORD} characters")
        with self._lock:  # before the costly hash: a taken name is refused for nothing
            if self._db.execute("SELECT 1 FROM users WHERE username = ?", (username,)).fetchone() \
                    or self._name_held_locked(username) or self._xuid_taken_locked(username):
                raise ApiError(409, "username is taken")
        salt = secrets.token_bytes(16)
        pw_hash = self._hash_password(password, salt)
        try:
            with self._lock, self._db:
                if self._name_held_locked(username) or self._xuid_taken_locked(username):
                    raise ApiError(409, "username is taken")
                cur = self._db.execute(
                    "INSERT INTO users (username, pw_salt, pw_hash, created) VALUES (?, ?, ?, ?)",
                    (username, salt, pw_hash, time.time()),
                )
                user_id = cur.lastrowid
                self._xuids[xuid_for(username)] = user_id
        except sqlite3.IntegrityError:
            raise ApiError(409, "username is taken")
        self.register_by_ip.add(ip)
        return self._new_session(user_id)

    def login(self, username: str, password: str, ip: str = "") -> tuple[str, str]:
        user_key = (username or "").lower()
        if wait := max(self.login_by_ip.wait(ip), self.login_by_user.wait(user_key)):
            raise _too_many(wait)
        with self._lock:
            row = self._db.execute(
                "SELECT id, username, pw_salt, pw_hash FROM users WHERE username = ?",
                (username or "",),
            ).fetchone()
        # Hash even for unknown users so response time doesn't reveal which exist.
        salt = row[2] if row else b"\0" * 16
        candidate = self._hash_password(password or "", salt)
        if not row or not hmac.compare_digest(candidate, row[3]):
            self.login_by_ip.add(ip)
            self.login_by_user.add(user_key)
            raise ApiError(401, "wrong username or password")
        self.login_by_user.clear(user_key)
        return self._new_session(row[0]), row[1]

    def _name_held_locked(self, name: str, user_id: int = 0) -> bool:
        """A name another account can't take: some account's sign-up name (its XUID is built
        from it), a name an account gave up within RENAME_COOLDOWN, or one an admin reset
        (admin_reset_username: held for good, from its old owner too)."""
        return self._db.execute(
            "SELECT 1 FROM users WHERE id_name = ? AND id != ? UNION ALL "
            "SELECT 1 FROM name_history WHERE name = ? AND (by_admin != 0 OR (user_id != ? AND changed > ?))",
            (name, user_id, name, user_id, time.time() - RENAME_COOLDOWN)).fetchone() is not None

    def _xuid_taken_locked(self, name: str, user_id: int = 0) -> bool:
        """Another account's XUID is the one `name` hashes to (32 bits: names collide), so a game
        signed in with the name would be that account to the tunnel, Blaze and GM Connected."""
        return self._xuids.get(xuid_for(name), user_id) != user_id

    def xuid(self, username: str) -> int:
        """The XUID an account's game signs in with: built from the name it signed up with."""
        return xuid_for(self._id_names.get(username.lower(), username))

    def name_info(self, user_id: int) -> dict:
        """{"id_name", "next_rename"}: the name the game's XUID is built from (the launcher
        hands it to the game) and when the username may change again (0: now)."""
        with self._lock:
            row = self._db.execute("SELECT username, id_name, renamed_at FROM users WHERE id = ?",
                                   (user_id,)).fetchone()
        if not row:
            raise ApiError(401, "not logged in")
        next_at = (row[2] or 0) + RENAME_COOLDOWN
        return {"id_name": row[1] or row[0], "next_rename": next_at if next_at > time.time() else 0}

    def rename(self, user_id: int, new_name: str, by_admin: bool = False) -> dict:
        """A new username. A change of capitals only is free; any other waits RENAME_COOLDOWN
        after the last, and the old name is held that long (then free to take). `by_admin`: an
        admin's edit (admin players/<name>/username), with no cooldown and the player's own
        cooldown left as it was."""
        new_name = (new_name or "").strip()
        if problem := name_problem(new_name):  # a change of capitals only is checked too
            raise ApiError(400, problem)
        if new_name.lower() == "rinkside":
            raise ApiError(409, "username is taken")
        now = time.time()
        with self._lock, self._db:
            row = self._db.execute("SELECT username, id_name, renamed_at FROM users WHERE id = ?",
                                   (user_id,)).fetchone()
            if not row:
                raise ApiError(401, "not logged in")
            old, id_name, renamed_at = row
            if new_name == old:
                raise ApiError(400, "that is already your username")
            capitals_only = new_name.lower() == old.lower()
            if not capitals_only and not by_admin:
                wait = (renamed_at or 0) + RENAME_COOLDOWN - now
                if wait > 0:
                    days = max(1, round(wait / 86400))
                    plural = "s" if days != 1 else ""
                    raise ApiError(429, f"you can change your username again in {days} day{plural}")
            if not capitals_only:
                taken = self._db.execute("SELECT 1 FROM users WHERE username = ? AND id != ?",
                                         (new_name, user_id)).fetchone()
                if taken or self._name_held_locked(new_name, user_id) or self._xuid_taken_locked(new_name, user_id):
                    raise ApiError(409, "username is taken")
            id_name = id_name or old
            self._db.execute("UPDATE users SET username = ?, id_name = ?, renamed_at = ? WHERE id = ?",
                             (new_name, id_name, renamed_at if capitals_only or by_admin else now, user_id))
            if not capitals_only:
                self._db.execute("INSERT INTO name_history (user_id, name, changed) VALUES (?, ?, ?)",
                                 (user_id, old, now))
            self._id_names.pop(old.lower(), None)
            self._id_names[new_name.lower()] = id_name
            self._forget_sessions_locked(user_id)  # cached sign-ins carry the old name
        log.info("account %s is now %s", old, new_name)
        return {"username": new_name, **self.name_info(user_id)}

    @staticmethod
    def _builtin_role(name: str) -> bool:
        return any(b[0] == name.lower() for b in BUILTIN_ROLES)

    def roles(self) -> list:
        """Every role: {name, color, glow, players, builtin}, oldest first."""
        with self._lock:
            rows = self._db.execute(
                "SELECT r.name, r.color, r.glow, (SELECT COUNT(*) FROM users u WHERE u.role = r.name) "
                "FROM roles r ORDER BY r.created, r.name").fetchall()
        return [{"name": n, "color": c, "glow": g, "players": p, "builtin": self._builtin_role(n)}
                for n, c, g, p in rows]

    def save_role(self, old: str, name: str, color: int, glow: int | None) -> str:
        """Adds a role (`old` empty) or edits one, which may be renamed (its players keep it); a
        built-in role keeps its name."""
        name = (name or "").strip()
        if not re.fullmatch(r"[A-Za-z0-9 _-]{1,20}", name):
            raise ApiError(400, "a role name is 1-20 letters, digits, spaces, _ or -")
        if not (0 <= color <= 0xFFFFFF) or (glow is not None and not 0 <= glow <= 0xFFFFFF):
            raise ApiError(400, "colours are 0xRRGGBB")
        with self._lock, self._db:
            if self._db.execute("SELECT 1 FROM roles WHERE name = ? AND name != ?", (name, old)).fetchone():
                raise ApiError(409, "a role with that name exists")
            if not old:
                self._db.execute("INSERT INTO roles (name, color, glow, created) VALUES (?, ?, ?, ?)",
                                 (name, color, glow, time.time()))
                return name
            found = self._db.execute("SELECT name FROM roles WHERE name = ?", (old,)).fetchone()
            if not found:
                raise ApiError(404, "no such role")
            if found[0].lower() != name.lower() and self._builtin_role(found[0]):
                raise ApiError(400, "a built-in role can't be renamed")
            self._db.execute("UPDATE roles SET name = ?, color = ?, glow = ? WHERE name = ?",
                             (name, color, glow, found[0]))
            self._db.execute("UPDATE users SET role = ? WHERE role = ?", (name, found[0]))
        return name

    def delete_role(self, name: str) -> int:
        """Deletes a role and takes it from its players. Returns how many had it."""
        if self._builtin_role(name):
            raise ApiError(400, "a built-in role can't be deleted")
        with self._lock, self._db:
            found = self._db.execute("SELECT name FROM roles WHERE name = ?", (name,)).fetchone()
            if not found:
                raise ApiError(404, "no such role")
            n = self._db.execute("UPDATE users SET role = '' WHERE role = ?", (found[0],)).rowcount
            self._db.execute("DELETE FROM roles WHERE name = ?", (found[0],))
        return n

    def resolve(self, username: str) -> tuple[int, str] | None:
        """(id, username) of the account named `username` now, else of the one that had the
        name last (an old profile link)."""
        with self._lock:
            return self._resolve_locked(username)

    def _resolve_locked(self, username: str) -> tuple[int, str] | None:
        row = self._db.execute("SELECT id, username FROM users WHERE username = ?", (username,)).fetchone()
        if row is None:
            row = self._db.execute("SELECT u.id, u.username FROM name_history h JOIN users u ON u.id = h.user_id "
                                   "WHERE h.name = ? ORDER BY h.changed DESC LIMIT 1", (username,)).fetchone()
        return (row[0], row[1]) if row else None

    def logout(self, token: str) -> None:
        with self._lock, self._db:
            self._db.execute("DELETE FROM sessions WHERE token_hash = ?", (self._hash_token(token),))
            self._auth_cache.pop(self._hash_token(token), None)

    def _forget_sessions_locked(self, user_id: int) -> None:
        """Drops an account's cached sign-ins (its sessions ended, or its name changed)."""
        for h in [h for h, v in self._auth_cache.items() if v[0] == user_id]:
            del self._auth_cache[h]

    def end_sessions(self, user_id: int) -> None:
        """Every sign-in and game ticket of an account ends (a ban, Moderation.ban)."""
        with self._lock, self._db:
            self._db.execute("DELETE FROM sessions WHERE user_id = ?", (user_id,))
            self._db.execute("DELETE FROM game_tickets WHERE user_id = ?", (user_id,))
            self._forget_sessions_locked(user_id)

    def change_password(self, user_id: int, password: str, new_password: str, reset: bool = False) -> str:
        """A new password (the current one must be right, unless `reset`: a forgotten password,
        after signing in with Discord); every sign-in ends but a new one, returned."""
        if len(new_password or "") < MIN_PASSWORD:
            raise ApiError(400, f"password must be at least {MIN_PASSWORD} characters")
        key = f"id:{user_id}"
        if wait := self.login_by_user.wait(key):
            raise _too_many(wait)
        with self._lock:
            salt, pw_hash, pw_set = self._db.execute("SELECT pw_salt, pw_hash, pw_set FROM users WHERE id = ?",
                                                     (user_id,)).fetchone()
        # An account made with Discord has no password yet: its first one needs no current one.
        if pw_set and not reset and not hmac.compare_digest(self._hash_password(password or "", salt), pw_hash):
            self.login_by_user.add(key)
            raise ApiError(403, "the current password is wrong")
        salt = secrets.token_bytes(16)
        pw_hash = self._hash_password(new_password, salt)  # not under the lock every request waits on
        with self._lock, self._db:
            self._db.execute("UPDATE users SET pw_salt = ?, pw_hash = ?, pw_set = 1 WHERE id = ?",
                             (salt, pw_hash, user_id))
            self._db.execute("DELETE FROM sessions WHERE user_id = ?", (user_id,))
            self._db.execute("DELETE FROM game_tickets WHERE user_id = ?", (user_id,))
            self._forget_sessions_locked(user_id)
        return self._new_session(user_id)

    def _new_session(self, user_id: int) -> str:
        token = secrets.token_urlsafe(32)
        with self._lock, self._db:
            self._db.execute("DELETE FROM sessions WHERE expires < ?", (time.time(),))
            self._db.execute(
                "INSERT INTO sessions (token_hash, user_id, expires) VALUES (?, ?, ?)",
                (self._hash_token(token), user_id, time.time() + TOKEN_TTL),
            )
        return token

    # --- Discord (DiscordAuth) ---

    def discord_info(self, user_id: int) -> dict:
        """{"discord": {"id", "name", "avatar"} or None, "has_password"}: for /api/me."""
        with self._lock:
            row = self._db.execute("SELECT discord_id, discord_name, discord_avatar, pw_set FROM users "
                                   "WHERE id = ?", (user_id,)).fetchone()
        if not row:
            raise ApiError(401, "not logged in")
        discord = {"id": row[0], "name": row[1], "avatar": row[2]} if row[0] else None
        return {"discord": discord, "has_password": bool(row[3])}

    def user_for_discord(self, discord_id: str) -> tuple[int, str] | None:
        with self._lock:
            row = self._db.execute("SELECT id, username FROM users WHERE discord_id = ?",
                                   (discord_id,)).fetchone()
        return (row[0], row[1]) if row else None

    def link_discord(self, user_id: int, profile: dict) -> None:
        """Ties a Discord account to this one (or refreshes its name and picture). A Discord
        account belongs to one RinkSide account at most."""
        owner = self.user_for_discord(profile["id"])
        if owner and owner[0] != user_id:
            raise ApiError(409, f"that Discord account is already linked to {owner[1]}")
        with self._lock, self._db:
            row = self._db.execute("SELECT discord_id FROM users WHERE id = ?", (user_id,)).fetchone()
            if not row:
                raise ApiError(401, "not logged in")
            if row[0] and row[0] != profile["id"]:
                raise ApiError(409, "this account is linked to another Discord account; unlink it first")
            try:
                self._db.execute("UPDATE users SET discord_id = ?, discord_name = ?, discord_avatar = " + _UNBLOCKED +
                                 ", discord_checked = ? WHERE id = ?",
                                 (profile["id"], profile["name"], profile["avatar"], profile["avatar"],
                                  time.time(), user_id))
            except sqlite3.IntegrityError:  # linked elsewhere a moment ago
                raise ApiError(409, "that Discord account is already linked to another RinkSide account")

    def unlink_discord(self, user_id: int) -> None:
        with self._lock, self._db:
            row = self._db.execute("SELECT pw_set FROM users WHERE id = ?", (user_id,)).fetchone()
            if not row:
                raise ApiError(401, "not logged in")
            if not row[0]:
                # Its only way in: unlinking would lock the player out.
                raise ApiError(409, "set a password first: this account signs in only with Discord")
            self._db.execute("UPDATE users SET discord_id = NULL, discord_name = NULL, discord_avatar = NULL, "
                             "discord_checked = NULL, avatar_blocked = NULL WHERE id = ?", (user_id,))

    def admin_reset_password(self, username: str) -> tuple[str, str]:
        """A temporary password for an account (for a player who can't sign in another way):
        (the account's name, the password). Every sign-in ends."""
        with self._lock:
            row = self._db.execute("SELECT id, username FROM users WHERE username = ? COLLATE NOCASE",
                                   (username,)).fetchone()
        if not row:
            raise ApiError(404, f"no account named {username}")
        temp = "-".join(secrets.token_hex(2) for _ in range(3))
        self.change_password(row[0], "", temp, reset=True)
        return row[1], temp

    def discord_due(self, before: float, limit: int) -> list[tuple[int, str]]:
        """Linked accounts whose picture was last looked up before `before`, oldest first:
        (user id, Discord id)."""
        with self._lock:
            return [(r[0], r[1]) for r in self._db.execute(
                "SELECT id, discord_id FROM users WHERE discord_id IS NOT NULL "
                "AND COALESCE(discord_checked, 0) < ? ORDER BY COALESCE(discord_checked, 0) LIMIT ?",
                (before, limit))]

    def discord_link_of(self, user_id: int) -> tuple[str, float] | None:
        """(Discord id, when its picture was last looked up) for a linked account."""
        with self._lock:
            row = self._db.execute("SELECT discord_id, COALESCE(discord_checked, 0) FROM users "
                                   "WHERE id = ? AND discord_id IS NOT NULL", (user_id,)).fetchone()
        return (row[0], row[1]) if row else None

    def refresh_discord(self, user_id: int, discord_id: str, name: str | None, avatar: str | None) -> None:
        """The Discord account's current name and picture (None: only note the lookup). Skipped
        when the account was unlinked or linked to another Discord account meanwhile."""
        with self._lock, self._db:
            if name is None:
                self._db.execute("UPDATE users SET discord_checked = ? WHERE id = ? AND discord_id = ?",
                                 (time.time(), user_id, discord_id))
            else:
                self._db.execute("UPDATE users SET discord_name = ?, discord_avatar = " + _UNBLOCKED +
                                 ", discord_checked = ? WHERE id = ? AND discord_id = ?",
                                 (name, avatar, avatar, time.time(), user_id, discord_id))

    def register_discord(self, profile: dict, ip: str = "") -> tuple[int, str]:
        """A new account for a Discord account: its username from the Discord one (made to fit
        USERNAME_RE, with digits added when taken) and no password until one is set."""
        if wait := self.register_by_ip.wait(ip):
            raise _too_many(wait)
        base = re.sub(r"[^A-Za-z0-9_]", "", (profile.get("username") or "").replace(".", "_"))
        base = re.sub(r"_{2,}", "_", base).strip("_")[:15].rstrip("_")
        if len(base) < 3 or base.lower() == "rinkside":
            base = ("player_" + base)[:15].rstrip("_")
        if name_problem(base) or name_problem(base[:11]):
            base = "player"  # nothing of a refused Discord name is kept
        salt = secrets.token_bytes(16)
        unusable = self._hash_password(secrets.token_urlsafe(32), salt)  # no password works
        for attempt in range(20):
            name = base if attempt == 0 else f"{base[:11]}{secrets.randbelow(10000):04d}"
            if name_problem(name):  # the digits can spell a word too ("sh" + "17..")
                continue
            try:
                with self._lock, self._db:
                    if self._name_held_locked(name) or self._xuid_taken_locked(name):
                        continue
                    cur = self._db.execute(
                        "INSERT INTO users (username, pw_salt, pw_hash, created, pw_set, discord_id, "
                        "discord_name, discord_avatar) VALUES (?, ?, ?, ?, 0, ?, ?, ?)",
                        (name, salt, unusable, time.time(), profile["id"], profile["name"], profile["avatar"]))
                    self._xuids[xuid_for(name)] = cur.lastrowid
                self.register_by_ip.add(ip)
                return cur.lastrowid, name
            except sqlite3.IntegrityError:
                if self.user_for_discord(profile["id"]):  # signed up meanwhile: that account
                    return self.user_for_discord(profile["id"])
        raise ApiError(409, "couldn't find a free username; sign up with a username instead")

    def new_session(self, user_id: int) -> str:
        return self._new_session(user_id)

    def link_main(self, main_id: int, username: str) -> int:
        """The staging account of a main-server dev account (--main-server-url): made on its
        first sign-in with no usable password, renamed when it was renamed there, and a dev.
        An account here not linked to it never changes hands: its name gives a 409."""
        taken = ApiError(409, "that name is taken on the staging server")
        with self._lock, self._db:
            row = self._db.execute("SELECT id, username, id_name FROM users WHERE main_id = ?",
                                   (main_id,)).fetchone()
            uid = row[0] if row else 0
            if (not row or row[1] != username) and (
                    self._db.execute("SELECT 1 FROM users WHERE username = ? AND id != ?",
                                     (username, uid)).fetchone() or self._name_held_locked(username, uid)
                    or self._xuid_taken_locked(username, uid)):
                raise taken
            if not row:
                salt = secrets.token_bytes(16)
                unusable = secrets.token_bytes(32)  # no password hashes to it (no scrypt under the lock)
                try:
                    uid = self._db.execute(
                        "INSERT INTO users (username, pw_salt, pw_hash, created, pw_set, role, main_id) "
                        "VALUES (?, ?, ?, ?, 0, 'dev', ?)",
                        (username, salt, unusable, time.time(), main_id)).lastrowid
                except sqlite3.IntegrityError:  # made meanwhile
                    raise taken
                self._xuids[xuid_for(username)] = uid
                return uid
            if row[1] != username:
                # As rename(): the XUID stays built from the first name, so the staging saves stay.
                id_name = row[2] or row[1]
                self._db.execute("UPDATE users SET username = ?, id_name = ? WHERE id = ?", (username, id_name, uid))
                self._id_names.pop(row[1].lower(), None)
                self._id_names[username.lower()] = id_name
            self._db.execute("UPDATE users SET role = 'dev' WHERE id = ?", (uid,))
        return uid

    def new_game_ticket(self, user_id: int, version: str | None = None, platform: str | None = None) -> str:
        """A ticket the launcher gives the game: proof of the account for the game tunnel and the
        Blaze sign-in, good for nothing else (it travels in the tunnel's datagrams)."""
        ticket = secrets.token_urlsafe(24)
        now = time.time()
        with self._lock, self._db:
            self._db.execute("DELETE FROM game_tickets WHERE expires < ?", (now,))
            self._db.execute("INSERT INTO game_tickets (ticket_hash, user_id, expires, version, platform) "
                             "VALUES (?, ?, ?, ?, ?)",
                             (self._hash_token(ticket), user_id, now + TICKET_TTL_GAME,
                              version if isinstance(version, str) else None,
                              platform if isinstance(platform, str) else None))
        return ticket

    def user_for_ticket(self, ticket: str) -> tuple[int, str] | None:
        info = self.ticket_info(ticket)
        return (info[0], info[1]) if info else None

    def ticket_info(self, ticket: str, ip: str = "") -> tuple[int, str, str | None, str | None] | None:
        """(user id, username, launcher version, platform) of a live game ticket; `ip`: the game's
        address in the tunnel, logged against the account (note_ip "game")."""
        with self._lock:
            row = self._db.execute(
                "SELECT u.id, u.username, t.expires, t.version, t.platform FROM game_tickets t "
                "JOIN users u ON u.id = t.user_id WHERE t.ticket_hash = ?", (self._hash_token(ticket),)).fetchone()
        if not row or row[2] < time.time():
            return None
        if ip:
            self.note_ip(row[0], "game", ip)
        return (row[0], row[1], row[3], row[4])

    def note_ip(self, user_id: int, kind: str, ip: str) -> None:
        """Logs an address an account was seen from ("web": the launcher's or website's signed-in
        requests; "game": a game in the tunnel), for telling accounts apart (admin ips/<name>). One
        row per account, kind and address; written at most once per IP_LOG_EVERY each."""
        if not ip:
            return
        key = (user_id, kind, ip)
        now = time.time()
        with self._lock:
            if now - self._ip_noted.get(key, 0.0) < IP_LOG_EVERY:
                return
            if len(self._ip_noted) >= AUTH_CACHE_MAX:
                self._ip_noted.clear()
            self._ip_noted[key] = now
            with self._db:
                self._db.execute(
                    "INSERT INTO ip_log (user_id, kind, ip, first_seen, last_seen) VALUES (?, ?, ?, ?, ?) "
                    "ON CONFLICT (user_id, kind, ip) DO UPDATE SET last_seen = excluded.last_seen, "
                    "times = times + 1", (user_id, kind, ip, now, now))

    def ip_report(self, name: str) -> dict:
        """An account's logged addresses and, for each, the other accounts seen on it."""
        with self._lock:
            u = self._db.execute("SELECT id, username, discord_id FROM users WHERE username = ?",
                                 (name,)).fetchone()
            if not u:
                raise ApiError(404, "no such player")
            rows = self._db.execute(
                "SELECT ip, kind, first_seen, last_seen, times FROM ip_log WHERE user_id = ? "
                "ORDER BY last_seen DESC", (u[0],)).fetchall()
            ips = []
            for ip, kind, first, last, times in rows:
                others = [{"username": o[0], "discord_id": o[1] or None} for o in self._db.execute(
                    "SELECT DISTINCT x.username, x.discord_id FROM ip_log l JOIN users x ON x.id = l.user_id "
                    "WHERE l.ip = ? AND l.user_id != ? ORDER BY x.username", (ip, u[0]))]
                ips.append({"ip": ip, "kind": kind, "first_seen": first, "last_seen": last, "times": times,
                            "also": others})
        return {"username": u[1], "discord_id": u[2] or None, "ips": ips}

    def authenticate(self, token: str, seen: bool = True) -> tuple[int, str]:
        """(id, username) of a session; `seen` counts it as a signed-in request (seen_recently) and
        caches it (without, a sign-in that was just made: an out-of-process --reset-password ends it
        at once, as before the sign-in gate looked it up)."""
        h = self._hash_token(token)
        now = time.time()
        with self._lock:
            hit = self._auth_cache.get(h)
            if hit and now - hit[3] <= AUTH_CACHE_TTL:
                row = hit[:3]
            else:
                row = self._db.execute(
                    "SELECT u.id, u.username, s.expires FROM sessions s JOIN users u ON u.id = s.user_id "
                    "WHERE s.token_hash = ?", (h,)).fetchone()
                if row and seen:
                    if len(self._auth_cache) >= AUTH_CACHE_MAX:
                        self._auth_cache.clear()
                    self._auth_cache[h] = (row[0], row[1], row[2], now)
        if not row or row[2] < now:
            raise ApiError(401, "not logged in")
        if seen:
            self._seen[row[0]] = (row[1], now)
        return row[0], row[1]

    def avatars(self, names) -> dict[str, str]:
        """Discord pictures by lower-cased username, for the accounts that have one."""
        names = sorted({n.lower() for n in names if n})
        out: dict[str, str] = {}
        with self._lock:
            for i in range(0, len(names), 500):
                chunk = names[i:i + 500]
                rows = self._db.execute(
                    "SELECT username, discord_avatar FROM users WHERE discord_avatar IS NOT NULL "
                    "AND username IN (%s)" % ",".join("?" * len(chunk)), chunk).fetchall()  # NOCASE: its index
                out.update((r[0].lower(), r[1]) for r in rows)
        return out

    def seen_recently(self, ttl: float = ONLINE_TTL) -> list[str]:
        """Usernames that made a signed-in request in the last `ttl` seconds (RinkSide
        open, or the game's menus): kept in memory only."""
        now = time.time()
        stale = [uid for uid, (_, t) in list(self._seen.items()) if now - t > ttl]
        for uid in stale:
            self._seen.pop(uid, None)
        return sorted((name for name, _ in list(self._seen.values())), key=str.lower)


# --------------------------------------------------------------------------
# Friends
# --------------------------------------------------------------------------

MAX_FRIENDS = 100  # what the game's friends list holds


def xuid_for(username: str) -> int:
    """The XUID the game signs in with for an account (shared/profile/profile.cpp): the Live form
    of FNV-1a over the lowercased name (at most 15 characters)."""
    h = 2166136261
    for ch in username[:15].lower().encode():
        h = ((h ^ ch) * 16777619) & 0xFFFFFFFF
    return 0x0009000000000000 | h


class Friends:
    """Friendships are two accepted rows (a->b, b->a); a request is one pending row."""

    def __init__(self, accounts: Accounts):
        self.accounts = accounts
        self._db, self._lock = accounts._db, accounts._lock
        self._by_xuid: dict[int, tuple[int, str]] = {}
        self._by_xuid_at = 0.0
        with self._lock, self._db:
            self._db.executescript(
                """
                CREATE TABLE IF NOT EXISTS friends (
                    user_id INTEGER NOT NULL REFERENCES users(id),
                    friend_id INTEGER NOT NULL REFERENCES users(id),
                    accepted INTEGER NOT NULL DEFAULT 0,
                    created REAL NOT NULL,
                    PRIMARY KEY (user_id, friend_id)
                );
                """
            )

    def _id_of(self, username: str) -> tuple[int, str]:
        row = self._db.execute("SELECT id, username FROM users WHERE username = ?", (username or "",)).fetchone()
        if not row:
            raise ApiError(404, "no player with that name")
        return row[0], row[1]

    def request(self, user_id: int, username: str) -> str:
        with self._lock, self._db:
            other, _ = self._id_of(username)
            if other == user_id:
                raise ApiError(400, "that's you")
            mine = self._db.execute("SELECT accepted FROM friends WHERE user_id = ? AND friend_id = ?",
                                    (user_id, other)).fetchone()
            if mine and mine[0]:
                return "friends"
            count = self._db.execute("SELECT COUNT(*) FROM friends WHERE user_id = ? AND accepted = 1",
                                     (user_id,)).fetchone()[0]
            if count >= MAX_FRIENDS:
                raise ApiError(400, f"you already have {MAX_FRIENDS} friends")
            theirs = self._db.execute("SELECT accepted FROM friends WHERE user_id = ? AND friend_id = ?",
                                      (other, user_id)).fetchone()
            now = time.time()
            if theirs:  # they asked first: this accepts
                self._db.execute("UPDATE friends SET accepted = 1 WHERE user_id = ? AND friend_id = ?",
                                 (other, user_id))
                self._db.execute("INSERT OR REPLACE INTO friends VALUES (?, ?, 1, ?)", (user_id, other, now))
                return "friends"
            self._db.execute("INSERT OR IGNORE INTO friends VALUES (?, ?, 0, ?)", (user_id, other, now))
            return "requested"

    def remove(self, user_id: int, username: str) -> None:
        with self._lock, self._db:
            other, _ = self._id_of(username)
            self._db.execute("DELETE FROM friends WHERE (user_id = ? AND friend_id = ?) OR "
                             "(user_id = ? AND friend_id = ?)", (user_id, other, other, user_id))

    def listing(self, user_id: int) -> dict:
        with self._lock:
            friends = [r[0] for r in self._db.execute(
                "SELECT u.username FROM friends f JOIN users u ON u.id = f.friend_id "
                "WHERE f.user_id = ? AND f.accepted = 1 ORDER BY u.username COLLATE NOCASE", (user_id,))]
            incoming = [r[0] for r in self._db.execute(
                "SELECT u.username FROM friends f JOIN users u ON u.id = f.user_id "
                "WHERE f.friend_id = ? AND f.accepted = 0 ORDER BY f.created", (user_id,))]
            outgoing = [r[0] for r in self._db.execute(
                "SELECT u.username FROM friends f JOIN users u ON u.id = f.friend_id "
                "WHERE f.user_id = ? AND f.accepted = 0 ORDER BY f.created", (user_id,))]
        return {"friends": friends, "incoming": incoming, "outgoing": outgoing}

    def user_for_xuid(self, xuid: int) -> tuple[int, str] | None:
        """The account a game's XUID belongs to (XUIDs are derived from names)."""
        hit = self._by_xuid.get(xuid)
        if hit is None and time.time() - self._by_xuid_at > 5:
            with self._lock:
                rows = self._db.execute("SELECT id, username, id_name FROM users").fetchall()
            self._by_xuid = {xuid_for(id_name or name): (uid, name) for uid, name, id_name in rows}
            self._by_xuid_at = time.time()
            hit = self._by_xuid.get(xuid)
        return hit

    def forget_names(self) -> None:
        """After a username change: the XUID map holds names, so it's built again."""
        self._by_xuid, self._by_xuid_at = {}, 0.0

    def are_friends(self, a: int, b: int) -> bool:
        with self._lock:
            return self._db.execute("SELECT 1 FROM friends WHERE user_id = ? AND friend_id = ? AND accepted = 1",
                                    (a, b)).fetchone() is not None


# --------------------------------------------------------------------------
# Match records, stats and ratings
# --------------------------------------------------------------------------

MATCH_COLS = ("id", "mode", "host", "guest", "status", "host_score", "guest_score", "created")
MATCH_SELECT = ("SELECT m.id, m.mode, h.username, g.username, m.status, m.host_score, "
                "m.guest_score, m.created FROM matches m JOIN users h ON h.id = m.host_id "
                "JOIN users g ON g.id = m.guest_id")
PLAYER_MATCH_COLS = MATCH_COLS + (
    "host_rating", "guest_rating", "host_elo_change", "guest_elo_change",
    "host_elo_after", "guest_elo_after"
)
PLAYER_MATCH_SELECT = (
    "SELECT m.id, m.mode, h.username, g.username, m.status, m.host_score, m.guest_score, "
    "m.created, COALESCE(sh.rating, ?), COALESCE(sg.rating, ?), "
    "m.host_elo_change, m.guest_elo_change, m.host_elo_after, m.guest_elo_after "
    "FROM matches m JOIN users h ON h.id = m.host_id JOIN users g ON g.id = m.guest_id "
    "LEFT JOIN stats sh ON sh.user_id = m.host_id LEFT JOIN stats sg ON sg.user_id = m.guest_id"
)


class Records:
    """Match history + per-player stats, in the accounts database."""

    def __init__(self, accounts: Accounts):
        self.accounts = accounts
        self._db = accounts._db
        self._lock = accounts._lock
        with self._lock, self._db:
            self._db.executescript(
                """
                CREATE TABLE IF NOT EXISTS matches (
                    id TEXT PRIMARY KEY,
                    mode TEXT NOT NULL,
                    host_id INTEGER NOT NULL REFERENCES users(id),
                    guest_id INTEGER NOT NULL REFERENCES users(id),
                    created REAL NOT NULL,
                    status TEXT NOT NULL DEFAULT 'playing',
                    host_score INTEGER,
                    guest_score INTEGER,
                    reported_at REAL,
                    resolved_at REAL,
                    host_elo_change REAL,
                    guest_elo_change REAL,
                    host_elo_after REAL,
                    guest_elo_after REAL
                );
                CREATE INDEX IF NOT EXISTS matches_host ON matches(host_id, created);
                CREATE INDEX IF NOT EXISTS matches_guest ON matches(guest_id, created);
                CREATE INDEX IF NOT EXISTS matches_status ON matches(status, reported_at);
                CREATE INDEX IF NOT EXISTS matches_status_created ON matches(status, created);
                CREATE TABLE IF NOT EXISTS eashl_clubs (
                    id INTEGER PRIMARY KEY,
                    name TEXT NOT NULL,
                    wins INTEGER NOT NULL DEFAULT 0,
                    losses INTEGER NOT NULL DEFAULT 0,
                    otl INTEGER NOT NULL DEFAULT 0,
                    goals_for INTEGER NOT NULL DEFAULT 0,
                    goals_against INTEGER NOT NULL DEFAULT 0,
                    last_played REAL
                );
                CREATE TABLE IF NOT EXISTS eashl_games (
                    id TEXT PRIMARY KEY,
                    home_id INTEGER NOT NULL,
                    home_name TEXT NOT NULL,
                    home_score INTEGER NOT NULL,
                    away_id INTEGER NOT NULL,
                    away_name TEXT NOT NULL,
                    away_score INTEGER NOT NULL,
                    overtime INTEGER NOT NULL DEFAULT 0,
                    created REAL NOT NULL
                );
                CREATE INDEX IF NOT EXISTS eashl_games_created ON eashl_games(created);
                CREATE TABLE IF NOT EXISTS stats (
                    user_id INTEGER PRIMARY KEY REFERENCES users(id),
                    rating REAL NOT NULL,
                    games INTEGER NOT NULL DEFAULT 0,
                    wins INTEGER NOT NULL DEFAULT 0,
                    losses INTEGER NOT NULL DEFAULT 0,
                    draws INTEGER NOT NULL DEFAULT 0,
                    goals_for INTEGER NOT NULL DEFAULT 0,
                    goals_against INTEGER NOT NULL DEFAULT 0,
                    ranked_games INTEGER NOT NULL DEFAULT 0
                );
                """
            )
            match_columns = {row[1] for row in self._db.execute("PRAGMA table_info(matches)")}
            if "host_elo_change" not in match_columns:
                self._db.execute("ALTER TABLE matches ADD COLUMN host_elo_change REAL")
            if "guest_elo_change" not in match_columns:
                self._db.execute("ALTER TABLE matches ADD COLUMN guest_elo_change REAL")
            if "host_elo_after" not in match_columns:
                self._db.execute("ALTER TABLE matches ADD COLUMN host_elo_after REAL")
            if "guest_elo_after" not in match_columns:
                self._db.execute("ALTER TABLE matches ADD COLUMN guest_elo_after REAL")
            if "forfeit_by" not in match_columns:
                self._db.execute("ALTER TABLE matches ADD COLUMN forfeit_by INTEGER")
            # Version 1: records (games, W/L/D, goals) count ranked games only. Older
            # databases also counted casual Versus and Team Play: rebuild them from the
            # confirmed ranked matches. Ratings were ranked-only already and stay.
            if self._db.execute("PRAGMA user_version").fetchone()[0] < 1:
                self._rebuild_records_locked()
                self._db.execute("PRAGMA user_version = 1")

    def _rebuild_records_locked(self) -> None:
        marks = ",".join("?" * len(RANKED_MODES))
        self._db.execute(
            "UPDATE stats SET games = 0, wins = 0, losses = 0, draws = 0, goals_for = 0, "
            "goals_against = 0, ranked_games = 0")
        for side, mine, theirs in (("host_id", "host_score", "guest_score"),
                                   ("guest_id", "guest_score", "host_score")):
            self._db.execute(
                f"UPDATE stats SET games = games + t.n, ranked_games = ranked_games + t.n, "
                f"wins = wins + t.w, losses = losses + t.l, draws = draws + t.d, "
                f"goals_for = goals_for + t.gf, goals_against = goals_against + t.ga "
                f"FROM (SELECT {side} AS uid, COUNT(*) AS n, SUM({mine} > {theirs}) AS w, "
                f"SUM({mine} < {theirs}) AS l, SUM({mine} = {theirs}) AS d, SUM({mine}) AS gf, "
                f"SUM({theirs}) AS ga FROM matches WHERE status = 'confirmed' AND mode IN ({marks}) "
                f"GROUP BY {side}) AS t WHERE stats.user_id = t.uid", RANKED_MODES)

    def _row(self, match_id: str):
        row = self._db.execute(
            "SELECT id, mode, host_id, guest_id, status, host_score, guest_score FROM matches "
            "WHERE id = ?", (match_id,)).fetchone()
        if not row:
            raise ApiError(404, "no such match")
        return row

    def server_result(self, match_id: str, mode: str, host: str, guest: str, host_score, guest_score) -> str:
        """A result the Blaze server took from the game's own end-of-match reports (both
        players' games send one): counted at once. Unknown accounts and repeats are ignored."""
        if mode not in MODES:
            raise ApiError(400, "unknown mode")
        if not all(isinstance(v, int) and not isinstance(v, bool) and 0 <= v <= 99
                   for v in (host_score, guest_score)):
            raise ApiError(400, "scores must be integers 0-99")
        with self._lock, self._db:
            ids = {}
            for name in (host, guest):
                row = self._db.execute("SELECT id FROM users WHERE username = ? COLLATE NOCASE",
                                       (name,)).fetchone()
                if not row:
                    return f"no account {name}"
                ids[name] = row[0]
            if ids[host] == ids[guest]:
                raise ApiError(400, "a player can't play themselves")
            if self._db.execute("SELECT 1 FROM matches WHERE id = ?", (match_id,)).fetchone():
                return "already recorded"
            self._db.execute(
                "INSERT INTO matches (id, mode, host_id, guest_id, created, status, host_score, "
                "guest_score, reported_at) VALUES (?, ?, ?, ?, ?, 'reported', ?, ?, ?)",
                (match_id, mode, ids[host], ids[guest], time.time(), host_score, guest_score,
                 time.time()))
            self._apply_locked(self._row(match_id))
            return "confirmed"

    def server_forfeit(self, match_id: str, mode: str, quitter: str, opponent: str, elapsed,
                       no_forfeit: bool = False, score: tuple[int, int] | None = None) -> str:
        """A player the Blaze server saw leave (or drop) mid-game. Before
        EARLY_DISCONNECT_GRACE seconds of play the match is voided for both; after it,
        the quitter loses: with `score` (opponent's goals, quitter's goals: the score both
        games showed, Presence.forfeit_score) when known, else 0-1. no_forfeit (both players
        dropped, or the game had already finished without a full result) voids it too. A
        result already recorded stands."""
        if mode not in MODES:
            raise ApiError(400, "unknown mode")
        if not isinstance(elapsed, (int, float)) or isinstance(elapsed, bool) or elapsed < 0:
            raise ApiError(400, "elapsed must be a non-negative number of seconds")
        with self._lock, self._db:
            ids = {}
            for name in (quitter, opponent):
                row = self._db.execute("SELECT id FROM users WHERE username = ? COLLATE NOCASE",
                                       (name,)).fetchone()
                if not row:
                    return f"no account {name}"
                ids[name] = row[0]
            if ids[quitter] == ids[opponent]:
                raise ApiError(400, "a player can't play themselves")
            if self._db.execute("SELECT 1 FROM matches WHERE id = ?", (match_id,)).fetchone():
                return "already recorded"
            now = time.time()
            if no_forfeit or elapsed < EARLY_DISCONNECT_GRACE:
                self._db.execute(
                    "INSERT INTO matches (id, mode, host_id, guest_id, created, status, resolved_at, "
                    "forfeit_by) VALUES (?, ?, ?, ?, ?, 'voided', ?, ?)",
                    (match_id, mode, ids[opponent], ids[quitter], now, now, ids[quitter]))
                return "voided"
            self._db.execute(
                "INSERT INTO matches (id, mode, host_id, guest_id, created, status, host_score, "
                "guest_score, reported_at, forfeit_by) VALUES (?, ?, ?, ?, ?, 'reported', ?, ?, ?, ?)",
                (match_id, mode, ids[opponent], ids[quitter], now, *(score or (1, 0)), now, ids[quitter]))
            self._apply_locked(self._row(match_id))
            return "forfeit"

    def _rating_locked(self, user_id: int) -> float:
        self._db.execute("INSERT OR IGNORE INTO stats (user_id, rating) VALUES (?, ?)",
                         (user_id, START_RATING))
        return self._db.execute("SELECT rating FROM stats WHERE user_id=?", (user_id,)).fetchone()[0]

    def _apply_locked(self, m) -> None:
        match_id, mode, host_id, guest_id, _, hs, gs = m
        if mode in RANKED_MODES:
            self._count_locked(match_id, host_id, guest_id, hs, gs)
        # Casual Versus and Team Play: in the history, not on anyone's record.
        self._db.execute("UPDATE matches SET status='confirmed', resolved_at=? WHERE id=?",
                         (time.time(), match_id))

    def _recount_locked(self) -> None:
        """Every rating and record counted again from the confirmed ranked matches, in the
        order they were settled (after an admin changes or voids one)."""
        self._db.execute("UPDATE stats SET rating = ?, games = 0, wins = 0, losses = 0, draws = 0, "
                         "goals_for = 0, goals_against = 0, ranked_games = 0", (START_RATING,))
        self._db.execute("UPDATE matches SET host_elo_change = NULL, guest_elo_change = NULL, "
                         "host_elo_after = NULL, guest_elo_after = NULL")
        marks = ",".join("?" * len(RANKED_MODES))
        for match_id, host_id, guest_id, hs, gs in self._db.execute(
                "SELECT id, host_id, guest_id, host_score, guest_score FROM matches WHERE status = 'confirmed' "
                f"AND mode IN ({marks}) AND host_score IS NOT NULL AND guest_score IS NOT NULL "
                "ORDER BY COALESCE(resolved_at, created), created", RANKED_MODES).fetchall():
            self._count_locked(match_id, host_id, guest_id, hs, gs)

    def admin_match(self, match_id: str) -> dict:
        with self._lock:
            row = self._db.execute(MATCH_SELECT + " WHERE m.id = ?", (match_id,)).fetchone()
        if not row:
            raise ApiError(404, "no such match")
        return dict(zip(MATCH_COLS, row))

    def admin_edit(self, match_id: str, action, host_score=None, guest_score=None) -> dict:
        """An admin's change to a match: "score" (any match: these scores, confirmed) or
        "void" (on no one's record). Ratings and records are counted again."""
        if action not in ("score", "void"):
            raise ApiError(400, "action must be score or void")
        if action == "score" and not all(isinstance(v, int) and not isinstance(v, bool) and 0 <= v <= 99
                                         for v in (host_score, guest_score)):
            raise ApiError(400, "scores must be whole numbers 0-99")
        now = time.time()
        with self._lock, self._db:
            if not self._db.execute("SELECT 1 FROM matches WHERE id = ?", (match_id,)).fetchone():
                raise ApiError(404, "no such match")
            if action == "void":
                self._db.execute("UPDATE matches SET status = 'voided', resolved_at = COALESCE(resolved_at, ?) "
                                 "WHERE id = ?", (now, match_id))
            else:
                self._db.execute("UPDATE matches SET host_score = ?, guest_score = ?, status = 'confirmed', "
                                 "reported_at = COALESCE(reported_at, ?), resolved_at = COALESCE(resolved_at, ?) "
                                 "WHERE id = ?", (host_score, guest_score, now, now, match_id))
            self._recount_locked()
        return self.admin_match(match_id)

    def _count_locked(self, match_id: str, host_id: int, guest_id: int, hs: int, gs: int) -> None:
        """A ranked result on both players' ratings and records."""
        rh, rg = self._rating_locked(host_id), self._rating_locked(guest_id)
        score_h = 1.0 if hs > gs else 0.0 if hs < gs else 0.5
        expect_h = 1.0 / (1.0 + 10 ** ((rg - rh) / 400.0))
        delta = ELO_K * (score_h - expect_h)
        for uid, mine, theirs, d, outcome in ((host_id, hs, gs, delta, score_h),
                                             (guest_id, gs, hs, -delta, 1.0 - score_h)):
            self._db.execute(
                "UPDATE stats SET rating = rating + ?, games = games + 1, wins = wins + ?, "
                "losses = losses + ?, draws = draws + ?, goals_for = goals_for + ?, "
                "goals_against = goals_against + ?, ranked_games = ranked_games + 1 "
                "WHERE user_id = ?",
                (d, int(outcome == 1.0), int(outcome == 0.0), int(outcome == 0.5), mine, theirs, uid))
        self._db.execute(
            "UPDATE matches SET host_elo_change=?, guest_elo_change=?, host_elo_after=?, "
            "guest_elo_after=? WHERE id=?",
            (delta, -delta, rh + delta, rg - delta, match_id))

    def match_info(self, match_id: str) -> dict:
        with self._lock, self._db:
            row = self._db.execute(MATCH_SELECT + " WHERE m.id = ?", (match_id,)).fetchone()
        if not row:
            raise ApiError(404, "no such match")
        return dict(zip(MATCH_COLS, row))

    def leaderboard(self, mode: str, limit: int) -> list[dict]:
        ranked = mode in RANKED_MODES
        order = "s.rating DESC" if ranked else "s.wins DESC, (s.goals_for - s.goals_against) DESC"
        where = f"s.ranked_games >= {PLACEMENT_GAMES}" if ranked else "s.games > 0"
        with self._lock, self._db:
            rows = self._db.execute(
                "SELECT u.username, s.rating, s.games, s.wins, s.losses, s.draws, s.goals_for, "
                f"s.goals_against, COALESCE(u.discord_avatar, '') FROM stats s JOIN users u ON u.id = s.user_id "
                f"WHERE {where} ORDER BY {order} LIMIT ?", (max(1, min(limit, 200)),)).fetchall()
        keys = ("username", "rating", "games", "wins", "losses", "draws", "goals_for",
                "goals_against", "avatar")
        return [dict(zip(keys, r), rating=round(r[1]), rank=rank_for_rating(r[1])) for r in rows]

    def players(self) -> list[dict]:
        """Every account with its rating and record, best rating first (the game's
        Community leaderboard and player list)."""
        with self._lock, self._db:
            rows = self._db.execute(
                "SELECT u.username, COALESCE(s.rating, ?), COALESCE(s.games, 0), COALESCE(s.wins, 0), "
                "COALESCE(s.losses, 0), COALESCE(s.draws, 0), COALESCE(s.ranked_games, 0) "
                "FROM users u LEFT JOIN stats s ON s.user_id = u.id "
                "ORDER BY COALESCE(s.rating, ?) DESC, u.username COLLATE NOCASE",
                (START_RATING, START_RATING)).fetchall()
        keys = ("username", "rating", "games", "wins", "losses", "draws")
        return [dict(zip(keys, r), rating=round(r[1]), rank=rank_for(r[1], r[6]),
                     placement={"played": min(r[6], PLACEMENT_GAMES), "required": PLACEMENT_GAMES})
                for r in rows]

    # --- EA SPORTS Hockey League clubs ------------------------------------------------
    # The Blaze server sends each finished club game (two clubs, a score, whether it went
    # past regulation); the website shows the clubs by record and the latest games.

    def server_club_game(self, game_id: str, home: dict, away: dict, overtime) -> str:
        sides = []
        for side in (home, away):
            if not isinstance(side, dict):
                raise ApiError(400, "home and away must be objects")
            cid, name, score = side.get("id"), str(side.get("name", ""))[:40], side.get("score")
            if not isinstance(cid, int) or isinstance(cid, bool) or cid <= 0:
                raise ApiError(400, "a club id must be a positive integer")
            if not isinstance(score, int) or isinstance(score, bool) or not 0 <= score <= 99:
                raise ApiError(400, "scores must be integers 0-99")
            sides.append((cid, name or f"Club {cid}", score))
        (hid, hname, hs), (aid, aname, as_) = sides
        if hid == aid:
            raise ApiError(400, "a club can't play itself")
        if not game_id or hs == as_:
            raise ApiError(400, "a club game needs an id and a winner")
        now = time.time()
        with self._lock, self._db:
            if self._db.execute("SELECT 1 FROM eashl_games WHERE id = ?", (game_id,)).fetchone():
                return "already recorded"
            self._db.execute(
                "INSERT INTO eashl_games (id, home_id, home_name, home_score, away_id, away_name, "
                "away_score, overtime, created) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                (game_id, hid, hname, hs, aid, aname, as_, 1 if overtime else 0, now))
            for cid, name, gf, ga in ((hid, hname, hs, as_), (aid, aname, as_, hs)):
                won = gf > ga
                column = "wins" if won else "otl" if overtime else "losses"
                self._db.execute(
                    "INSERT INTO eashl_clubs (id, name) VALUES (?, ?) "
                    "ON CONFLICT(id) DO UPDATE SET name = excluded.name", (cid, name))
                self._db.execute(
                    f"UPDATE eashl_clubs SET {column} = {column} + 1, goals_for = goals_for + ?, "
                    "goals_against = goals_against + ?, last_played = ? WHERE id = ?", (gf, ga, now, cid))
            return "recorded"

    def eashl(self, limit: int = 50) -> dict:
        """Clubs by points (2 a win, 1 an overtime loss), then wins and goal difference;
        and the latest club games."""
        with self._lock, self._db:
            clubs = self._db.execute(
                "SELECT name, wins, losses, otl, goals_for, goals_against FROM eashl_clubs "
                "ORDER BY 2 * wins + otl DESC, wins DESC, goals_for - goals_against DESC, name "
                "LIMIT ?", (max(1, min(limit, 200)),)).fetchall()
            games = self._db.execute(
                "SELECT home_name, home_score, away_name, away_score, overtime, created FROM eashl_games "
                "ORDER BY created DESC LIMIT 12").fetchall()
        return {
            "clubs": [dict(zip(("name", "wins", "losses", "otl", "goals_for", "goals_against"), c),
                           games=c[1] + c[2] + c[3], points=2 * c[1] + c[3]) for c in clubs],
            "games": [dict(zip(("home", "home_score", "away", "away_score", "overtime", "created"), g))
                      for g in games],
        }

    def summary(self) -> dict:
        """Accounts, counted games and the latest results (the website's front page)."""
        with self._lock, self._db:
            players = self._db.execute("SELECT COUNT(*) FROM users").fetchone()[0]
            games = self._db.execute("SELECT COUNT(*) FROM matches WHERE status = 'confirmed'").fetchone()[0]
            recent = self._db.execute(MATCH_SELECT + " WHERE m.status = 'confirmed' ORDER BY m.created DESC "
                                      "LIMIT 8").fetchall()
        return {"players": players, "games": games, "recent": [dict(zip(MATCH_COLS, r)) for r in recent]}

    def _user_id_locked(self, username: str) -> tuple[int, str]:
        row = self.accounts._resolve_locked(username)
        if not row:
            raise ApiError(404, "no such player")
        return row

    def rating_history(self, username: str, limit: int = 100) -> dict:
        """Rating after each counted ranked game, oldest first (profile graph)."""
        with self._lock, self._db:
            uid, name = self._user_id_locked(username)
            rows = self._db.execute(
                "SELECT m.id, m.resolved_at, CASE WHEN m.host_id = ? THEN m.host_elo_after "
                "ELSE m.guest_elo_after END, CASE WHEN m.host_id = ? THEN m.host_elo_change "
                "ELSE m.guest_elo_change END FROM matches m WHERE (m.host_id = ? OR m.guest_id = ?) "
                "AND m.status = 'confirmed' AND m.mode IN (%s) ORDER BY m.resolved_at DESC LIMIT ?"
                % ",".join("?" * len(RANKED_MODES)),
                (uid, uid, uid, uid, *RANKED_MODES, max(1, min(limit, 500)))).fetchall()
        return {"username": name, "start": START_RATING, "points": [
            {"match_id": r[0], "time": r[1], "rating": round(r[2]), "change": round(r[3])}
            for r in reversed(rows) if r[2] is not None]}

    def head_to_head(self, a: str, b: str) -> dict:
        """Counted ranked games between two players, from a's side."""
        with self._lock, self._db:
            ida, name_a = self._user_id_locked(a)
            idb, name_b = self._user_id_locked(b)
            rows = self._db.execute(
                "SELECT host_id, host_score, guest_score, created FROM matches WHERE status = "
                "'confirmed' AND ((host_id = ? AND guest_id = ?) OR (host_id = ? AND guest_id = ?)) "
                "AND mode IN (%s) ORDER BY created" % ",".join("?" * len(RANKED_MODES)),
                (ida, idb, idb, ida, *RANKED_MODES)).fetchall()
        wins = losses = draws = 0
        for host, hs, gs, _ in rows:
            mine, theirs = (hs, gs) if host == ida else (gs, hs)
            wins += mine > theirs
            losses += mine < theirs
            draws += mine == theirs
        return {"player": name_a, "opponent": name_b, "games": len(rows), "wins": wins,
                "losses": losses, "draws": draws, "last": rows[-1][3] if rows else None}

    def last_ranked(self, username: str) -> dict | None:
        """The player's latest counted ranked game, for the post-game rating summary
        and rank-up notices: rating change, rank before and after, and the next tier."""
        with self._lock, self._db:
            uid, name = self._user_id_locked(username)
            row = self._db.execute(
                "SELECT m.id, m.resolved_at, CASE WHEN m.host_id = ? THEN m.host_elo_after "
                "ELSE m.guest_elo_after END, CASE WHEN m.host_id = ? THEN m.host_elo_change "
                "ELSE m.guest_elo_change END, m.forfeit_by FROM matches m WHERE (m.host_id = ? OR "
                "m.guest_id = ?) AND m.status = 'confirmed' AND m.mode IN (%s) "
                "ORDER BY m.resolved_at DESC LIMIT 1" % ",".join("?" * len(RANKED_MODES)),
                (uid, uid, uid, uid, *RANKED_MODES)).fetchone()
            if not row or row[2] is None:
                return None
            games = self._db.execute("SELECT ranked_games FROM stats WHERE user_id = ?",
                                     (uid,)).fetchone()[0]
        after, change = row[2], row[3]
        before_rank = rank_for(after - change, games - 1)
        after_rank = rank_for(after, games)
        upcoming = [(t, n) for t, n in RANK_THRESHOLDS if t > after]
        return {
            "username": name, "match_id": row[0], "time": row[1], "rating": round(after),
            "change": round(change), "rank_before": before_rank, "rank": after_rank,
            "promoted": RANK_ORDER.index(after_rank) > RANK_ORDER.index(before_rank),
            "forfeit": row[4] is not None,
            "next_rank": upcoming[0][1] if upcoming and after_rank != UNRANKED else None,
            "to_next": round(upcoming[0][0] - after) if upcoming and after_rank != UNRANKED else None,
        }

    def player(self, username: str) -> dict:
        with self._lock, self._db:
            found = self.accounts._resolve_locked(username)
            u = found and self._db.execute("SELECT id, username, created, role, discord_avatar, verified, card_bg FROM users "
                                           "WHERE id = ?", (found[0],)).fetchone()
            if not u:
                raise ApiError(404, "no such player")
            s = self._db.execute(
                "SELECT rating, games, wins, losses, draws, goals_for, goals_against, ranked_games "
                "FROM stats WHERE user_id = ?", (u[0],)).fetchone() or (START_RATING, 0, 0, 0, 0, 0, 0, 0)
            # The profile lists ranked games only (casual, friends and Team Play stay off it).
            recent = self._db.execute(
                PLAYER_MATCH_SELECT + " WHERE (m.host_id = ? OR m.guest_id = ?) "
                "AND m.status IN ('confirmed', 'reported', 'disputed') AND m.mode IN (%s) "
                "ORDER BY m.created DESC LIMIT 20" % ",".join("?" * len(RANKED_MODES)),
                (START_RATING, START_RATING, u[0], u[0], *RANKED_MODES)).fetchall()
            style = self._db.execute("SELECT color, glow FROM roles WHERE name = ?", (u[3],)).fetchone() if u[3] else None
            cards = scorer_cards_of(self._db, u[0])
        rank = rank_for(s[0], s[7])
        return {
            "username": u[1], "joined": u[2], "rating": round(s[0]), "rank": rank,
            "placement": {"played": min(s[7], PLACEMENT_GAMES), "required": PLACEMENT_GAMES},
            "role": u[3], "tag": name_tag(rank, style), "avatar": u[4] or "", "verified": bool(u[5]),
            "card_bg": u[6] if u[6] in CARD_BACKGROUNDS else CARD_DEFAULT,
            "scorer_cards": cards, "games": s[1], "wins": s[2],
            "losses": s[3], "draws": s[4], "goals_for": s[5], "goals_against": s[6],
            "recent": [dict(zip(PLAYER_MATCH_COLS, r)) for r in recent],
        }


# --------------------------------------------------------------------------
# Game tunnel (native online)
# --------------------------------------------------------------------------
#
# The game's peer-to-peer traffic (UDP) through the server, so players behind any
# home router reach each other without forwarded ports (online/client/network/datagrams.cpp,
# NHL_ONLINE_TUNNEL). Each game registers and gets a virtual address in 10.66/16,
# which it advertises instead of its own; datagrams to a virtual address go to the
# tunnel, which forwards them to that game. A game can only send as the address its
# own endpoint holds. Packets: "NHLT", u8 kind, 3 zero bytes, then (little-endian;
# addresses as 4 bytes in network order)
#   1 HELLO     u32 nonce, u64 xuid[, game ticket] -> 2 WELCOME u32 nonce, address
#               the ticket (/api/game-ticket) proves the account behind the XUID: DATA,
#               friends, invites and the Blaze sign-in (/api/server/verify) need it, and only
#               a game it proves takes an XUID another verified game holds
#   3 KEEPALIVE (keeps the registration; one every few seconds)
#   4 DATA      out: dest address, u16 dest port, u16 source port, payload
#               in:  source address, u16 source port, u16 dest port, payload
#   5 FRIENDS?  u32 nonce                  -> 6 FRIENDS u32 nonce, u8 count, count x
#               (u64 xuid, u8 flags (1 = in the game now), char name[16])
#   7 INVITE    out: u32 id, u64 to xuid, u8 n, session info[n]
#               in (8): u32 id, u64 from xuid, char from name[16], u8 n, session info[n],
#                       u8 m, what[m] (UTF-8, "a Versus game"; m 0 when the sender's game mode
#                       isn't known: invite_what)
#               -> 9 INVITE-ACK u32 id, u8 status (0 delivered, 1 not in the game, 2 not friends);
#               friends, GM Connected league mates and players in one lobby room may invite
#  10 VOICE     u64 game id, u16 seq, u8 flags, u8 0, Opus payload[1..400]
#               -> 11 VOICE u64 game id, u64 sender xuid, char sender name[16],
#                       u16 seq, u8 flags, u8 0, Opus payload
#  12 VOICE-JOIN u64 game id, u8 flags (bit 0 leaving, bit 1 voice off: in the match for the
#               players list only, bit 2 voice with its own side only: EASHL), u8 side (0 / 1,
#               255 not known). Every RinkSide game in a match sends it, voice on or off.
#               -> 13 VOICE-ROSTER u64 game id, u8 status (0 joined, 1 unverified, 2 not in
#                       game, 3 left, 4 the match isn't on: voice is for the match, not its
#                       lobby), u8 count, count x (u64 xuid, char name[16], u8 side, u8 voice on):
#                       the other players of the match, both sides
#  14 MESSAGE   out: u32 id, u64 to xuid, u16 n, text[n] (UTF-8): a message to a friend or
#               league mate, as the Guide's message composer sent one (GM Connected's Invite
#               Friends: "Join my league ...")
#               in (15): u32 id, u64 from xuid, char from name[16], u16 n, text[n], u8 m,
#                        league[m] (UTF-8: the GM Connected league it invites to, or m 0)
#               -> 9 INVITE-ACK u32 id, u8 status (as INVITE's). A GM Connected invite is kept
#               (GmConnected.note_invite) whether or not the friend is in the game now.
#  16 DIRECT-HELLO u32 nonce, u64 xuid, from the game's second (direct) socket every few seconds:
#               the tunnel keeps where that socket is seen from (the router's mapping) for the
#               game the XUID's verified endpoint holds, when both come from one address
#               -> 16 u32 nonce, address, u16 port: where it is seen from
#  17 PROBE-START (to a game) token[8], peer address, peer direct ip, u16 peer direct port, u16 0:
#               the Blaze server asked (POST /api/server/peer-probe) whether the two players
#               reach each other faster directly than through the server; each game pings the
#               other's direct socket (kinds 19 / 20, never through the tunnel)
#  18 PROBE-REPORT token[8], i32 direct round trip ms (-1: no answer), i32 its round trip to the
#               tunnel ms (-1: not known)
#  19 / 20 / 21 are between two games' direct sockets only: PING / PONG and DIRECT-DATA
#               (online/client/network/direct_path.cpp; the token proves the pair)
# The game's friends list and invites (online/client/social/friends_invites.cpp) come from the
# accounts the XUIDs belong to (Friends).

TUNNEL_MAGIC = b"NHLT"

# What an invite is to, from the sender's status (online/blazeserver/Presence.cs ModeName),
# for the invited game's prompt: "1emil invited you to a Team Play lobby".
INVITE_WHAT = {"Versus": "a Versus game", "Ranked": "a Ranked game", "Team Play": "a Team Play lobby",
               "EASHL Drop-In": "an EASHL Drop-In game", "EASHL Club": "an EASHL Club game",
               "HUT": "a HUT game"}


def invite_what(status: str | None) -> str:
    """The game mode an invite is to ("a Versus game"), from the sender's presence status
    ("Lobby: Versus", "Playing Team Play", "Playing EASHL Drop-In (3v3)"); "" when it says no mode
    ("In menus")."""
    if not status:
        return ""
    for prefix in ("Lobby: ", "Playing ", "Queue: "):
        if status.startswith(prefix):
            return INVITE_WHAT.get(status[len(prefix):].split(" (")[0], "")
    return ""
TUNNEL_IDLE_TTL = 60.0
TUNNEL_ONLINE_TTL = 30.0  # games re-register every 10 s
# Live registrations from one address (a household or a LAN party), so one host can't take the
# 62,500 addresses; and the addresses tried for a new game before it is refused (the table is then
# all but full).
TUNNEL_PER_IP, TUNNEL_PROBES = 32, 64
# --role tunnel: lookups waiting for the api process, in all and per endpoint. Past them a datagram
# is dropped (the game sends it again).
TUNNEL_MAX_PENDING, TUNNEL_PENDING_EACH = 256, 4
VOICE_TTL = 6.0
# A game's direct socket says DIRECT-HELLO every 2 s; one quiet this long is not probed.
DIRECT_TTL = 10.0
# A peer probe waits this long for both games' reports (they ping each other for 1.5 s).
PROBE_WAIT = 3.0


def _hears(side: int, flags: int, other_side: int, other_flags: int) -> bool:
    """Two players of a match hear each other: both have voice on (JOIN flag bit 1 clear),
    and, when either is limited to its side (bit 2: EASHL), they are on the same side."""
    if flags & 2 or other_flags & 2:
        return False
    return not (flags & 4 or other_flags & 4) or (side == other_side and side != 255)


def _name16(name: str) -> bytes:
    return name.encode()[:15].ljust(16, b"\0")


class Tunnel(threading.Thread):
    def __init__(self, host: str, port: int, friends: Friends | None = None):
        super().__init__(daemon=True, name="tunnel")
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((host, port))
        self.port = self.sock.getsockname()[1]
        self._closing = False
        self.friends = friends
        self._by_addr = {}      # virtual address (4 bytes) -> [endpoint, last seen]
        self._by_endpoint = {}  # endpoint -> virtual address
        self._xuid_of = {}      # endpoint -> xuid
        self._endpoint_of = {}  # xuid -> endpoint
        self._verified = {}     # endpoint -> (user id, username), from its game ticket
        self._release = {}      # endpoint -> (launcher version, platform), from its game ticket
        self.gate: ReleaseGate | None = None  # online only on the newest release
        self.gmc = None  # GM Connected: its league mates may invite each other as friends do
        self.presence: Presence | None = None  # players in one lobby room may too
        self._voice = {}  # endpoint -> (game id, last join, token count, token time, side, JOIN flags)
        # Accounts an admin muted in voice or banned (Moderation): their voice goes to no one.
        self.voice_muted: frozenset[int] = frozenset()
        # --role tunnel: tickets, friends and invites are looked up in the api process over HTTP,
        # on these threads (a ThreadPoolExecutor), so a slow or restarting api never holds up
        # the forwarding. None: looked up here, as the datagram comes.
        self.later = None
        self._checking: set = set()  # endpoints whose ticket is being looked up (self.later)
        self._pending = collections.Counter()  # endpoint -> its lookups waiting on self.later
        self._pending_total = 0
        self._pending_lock = threading.Lock()
        self._voice_games = {}  # game id -> its endpoints in _voice (a voice packet's fan-out)
        self._per_ip = collections.Counter()  # source address -> its endpoints in _by_endpoint
        self._swept = self._refused_at = self._voice_swept = 0.0
        self._direct = {}  # virtual address -> [its game's direct socket endpoint, last seen]
        self._probes = {}  # token -> {"vips": (a, b), "reports": {vip: (direct ms, server ms)}, "done": Event}
        self._probe_lock = threading.Lock()

    def _check_ticket(self, data: bytes, xuid: int, endpoint) -> None:
        """A HELLO's game ticket, if any: the endpoint is the account's when the XUID is its own."""
        if endpoint in self._verified or len(data) <= 20 or not self.friends:
            return
        ticket = data[20:84].decode("ascii", "ignore").strip("\0")
        if self.later is None:
            self._verify_ticket(ticket, xuid, endpoint)
        elif endpoint not in self._checking:  # else the game's next HELLO (every few seconds) asks again
            self._checking.add(endpoint)
            if not self._run(self._verify_ticket, ticket, xuid, endpoint):
                self._checking.discard(endpoint)

    def _verify_ticket(self, ticket: str, xuid: int, endpoint) -> None:
        try:
            info = self.friends.accounts.ticket_info(ticket, endpoint[0])
        finally:
            self._checking.discard(endpoint)
        user = (info[0], info[1]) if info else None
        # Looked up off this thread: the endpoint may have registered as someone else meanwhile. One
        # that lost the XUID to a newer verified game (no _xuid_of) stays unverified.
        if user and self._xuid(user[1]) == xuid and self._xuid_of.get(endpoint) == xuid:
            # Only a game whose ticket proves the account takes the XUID from another endpoint.
            old = self._endpoint_of.get(xuid)
            if old is not None and old != endpoint:
                self._xuid_of.pop(old, None)
                self._verified.pop(old, None)
                self._release.pop(old, None)
            self._endpoint_of[xuid] = endpoint
            self._verified[endpoint] = user
            self._release[endpoint] = (info[2], info[3])
            log.info("tunnel: %s is %s (verified)", endpoint, user[1])

    def _xuid(self, username: str) -> int:
        return self.friends.accounts.xuid(username) if self.friends else xuid_for(username)

    def _run(self, lookup, *args) -> bool:
        """A datagram's lookup: at once, or on self.later's threads (--role tunnel). False: dropped,
        too many are waiting (the game sends the datagram again)."""
        if self.later is None:
            lookup(*args)
            return True
        endpoint = args[-1]  # every lookup's last argument
        with self._pending_lock:
            if self._pending_total >= TUNNEL_MAX_PENDING or self._pending[endpoint] >= TUNNEL_PENDING_EACH:
                return False
            self._pending_total += 1
            self._pending[endpoint] += 1

        def job():
            try:
                lookup(*args)
            except OSError as e:  # the api process is restarting or unreachable: the game asks again
                log.warning("tunnel: lookup failed: %s", e)
            except Exception:  # noqa: BLE001 - one bad lookup must not stop the next
                log.exception("tunnel lookup")
            finally:
                with self._pending_lock:
                    self._pending_total -= 1
                    self._pending[endpoint] -= 1
                    if self._pending[endpoint] <= 0:
                        del self._pending[endpoint]
        self.later.submit(job)
        return True

    def renamed(self, user_id: int, username: str) -> None:
        """An account's games in the tunnel go by its new name."""
        for endpoint, user in list(self._verified.items()):
            if user[0] == user_id:
                self._verified[endpoint] = (user_id, username)

    def verified_user(self, endpoint) -> tuple[int, str] | None:
        return self._verified.get(endpoint)

    def verify(self, xuid: int, ip: str) -> str | None:
        """The username of a verified game of `xuid` online from `ip`, else None."""
        endpoint = self._endpoint_of.get(xuid)
        if endpoint is None or endpoint[0] != ip or not self.online(xuid):
            return None
        user = self._verified.get(endpoint)
        if user and not self.current(endpoint):
            log.info("tunnel: %s may not sign in, a newer release is out", user[1])
            return None
        return user[1] if user else None

    def current(self, endpoint) -> bool:
        """The game's launcher is on the newest release (always, with no gate)."""
        return not self.gate or self.gate.current(*self._release.get(endpoint, (None, None)))

    def outdated_users(self) -> list[str]:
        """Verified games online on an older release than the newest: the Blaze server signs
        them out once they aren't in a game."""
        return sorted({user[1] for endpoint, user in list(self._verified.items())
                       if self.online(self._xuid(user[1])) and not self.current(endpoint)}, key=str.lower)

    def online_users(self) -> list[str]:
        """Usernames of the verified games in the tunnel right now."""
        return sorted({user[1] for user in list(self._verified.values()) if self.online(self._xuid(user[1]))},
                      key=str.lower)

    def online_xuids(self) -> list[int]:
        """The XUIDs of the games in the tunnel right now (online())."""
        return [x for x in list(self._endpoint_of) if self.online(x)]

    def online_count(self) -> int:
        """Games in the tunnel right now (registered within TUNNEL_ONLINE_TTL)."""
        now = time.time()
        return sum(1 for endpoint, seen in list(self._by_addr.values()) if now - seen <= TUNNEL_ONLINE_TTL)

    def online(self, xuid: int) -> bool:
        endpoint = self._endpoint_of.get(xuid)
        vip = self._by_endpoint.get(endpoint) if endpoint else None
        held = self._by_addr.get(vip) if vip else None
        return bool(held and held[0] == endpoint and time.time() - held[1] <= TUNNEL_ONLINE_TTL)

    def _send(self, kind: int, body: bytes, endpoint) -> None:
        self.sock.sendto(TUNNEL_MAGIC + bytes((kind, 0, 0, 0)) + body, endpoint)

    def _friends_reply(self, nonce: int, endpoint) -> None:
        entries = []
        me = self._verified.get(endpoint)
        if me:
            for name in self.friends.listing(me[0])["friends"][:MAX_FRIENDS]:
                xuid = self._xuid(name)
                entries.append(struct.pack("<QB", xuid, 1 if self.online(xuid) else 0) + _name16(name))
        self._send(6, struct.pack("<IB", nonce, len(entries)) + b"".join(entries), endpoint)

    def _invite(self, data: bytes, endpoint) -> None:
        invite_id, to_xuid, n = struct.unpack_from("<IQB", data, 8)
        info = data[21:21 + n]
        from_xuid = self._xuid_of.get(endpoint, 0)
        sender = self._verified.get(endpoint)
        target = self.friends.user_for_xuid(to_xuid) if self.friends else None
        status = 2
        mates = self.gmc is not None and from_xuid and self.gmc.league_mates(from_xuid, to_xuid)
        if sender and target and not mates and self.presence is not None:
            mates = self.presence.room_mates(sender[1], target[1])
        if sender and target and (mates or self.friends.are_friends(sender[0], target[0])):
            status = 1
            if self.online(to_xuid):
                what = invite_what(self.presence.get(sender[1]) if self.presence is not None else None)
                what_bytes = what.encode()[:255]
                self._send(8, struct.pack("<IQ", invite_id, from_xuid) + _name16(sender[1])
                           + bytes((len(info),)) + info + bytes((len(what_bytes),)) + what_bytes,
                           self._endpoint_of[to_xuid])
                status = 0
                log.info("tunnel: %s invited %s%s", sender[1], target[1], f" to {what}" if what else "")
        self._send(9, struct.pack("<IB", invite_id, status), endpoint)

    def _message(self, data: bytes, endpoint) -> None:
        message_id, to_xuid, n = struct.unpack_from("<IQH", data, 8)
        text = data[22:22 + min(n, 1000)].decode("utf-8", "replace")
        from_xuid = self._xuid_of.get(endpoint, 0)
        sender = self._verified.get(endpoint)
        target = self.friends.user_for_xuid(to_xuid) if self.friends else None
        status = 2
        mates = self.gmc is not None and from_xuid and self.gmc.league_mates(from_xuid, to_xuid)
        if sender and target and (mates or self.friends.are_friends(sender[0], target[0])):
            status = 1
            leagues = self.gmc.note_invite(from_xuid, to_xuid, text) if self.gmc is not None else []
            if self.online(to_xuid):
                body = text.encode()[:1000]
                league = (leagues[0] if leagues else "").encode()[:255]
                self._send(15, struct.pack("<IQ", message_id, from_xuid) + _name16(sender[1])
                           + struct.pack("<H", len(body)) + body + bytes((len(league),)) + league,
                           self._endpoint_of[to_xuid])
                status = 0
            log.info("tunnel: %s sent %s a message%s%s", sender[1], target[1],
                     f" (GM Connected league {leagues[0]!r})" if leagues else "", "" if status == 0 else " (offline)")
        self._send(9, struct.pack("<IB", message_id, status), endpoint)

    def _voice_players(self, game_id: int) -> frozenset[str] | None:
        return self.presence.game_players(game_id) if self.presence is not None else None

    def _voice_playing(self, game_id: int) -> bool:
        return self.presence is not None and self.presence.game_playing(game_id)

    def _voice_set(self, endpoint, entry: tuple) -> None:
        old = self._voice.get(endpoint)
        if old and old[0] != entry[0]:
            self._voice_drop(endpoint)
        self._voice[endpoint] = entry
        self._voice_games.setdefault(entry[0], set()).add(endpoint)

    def _voice_drop(self, endpoint) -> tuple | None:
        old = self._voice.pop(endpoint, None)
        if old:
            game = self._voice_games[old[0]]
            game.discard(endpoint)
            if not game:
                del self._voice_games[old[0]]
        return old

    def _voice_join(self, data: bytes, endpoint, now: float) -> None:
        if len(data) < 17:
            return
        game_id, flags = struct.unpack_from("<QB", data, 8)
        # The player's side in the match (0 / 1; 255 or absent: not known). Flags: bit 1 voice
        # off (in the match for the roster only), bit 2 voice with its own side only (EASHL).
        side = data[17] if len(data) > 17 else 255
        user = self._verified.get(endpoint)
        if now - self._voice_swept >= 1.0:  # a walk of every entry: not on each JOIN
            self._voice_swept = now
            for stale in [e for e, v in self._voice.items() if now - v[1] > VOICE_TTL * 10]:
                self._voice_drop(stale)  # games that went quiet without leaving
        if flags & 1:
            old = self._voice_drop(endpoint)
            status = 3
            if old and user:
                log.info("tunnel: voice: %s left game %s", user[1], old[0])
        elif not user:
            status = 1
        elif ((players := self._voice_players(game_id)) is None or user[1].lower() not in players) and not (
                # The game picks the first game its GameManager lists, which could be a stale or
                # other one: the player's own game (Blaze presence) is the one, and the roster
                # answer names it, so the game sends and listens under that id from then on.
                self.presence is not None and (actual := self.presence.game_of(user[1])) is not None
                and (players := self._voice_players(actual)) is not None and (game_id := actual)):
            status = 2
        elif not self._voice_playing(game_id):
            # Voice is for the match only, in every mode: not the lobby before it (nor after it,
            # should the game go back to one). The game asks again every 2 s.
            if self._voice_drop(endpoint):
                log.info("tunnel: voice: %s left game %s (not being played)", user[1], game_id)
            status = 4
        else:
            # A re-join (every 2 s) keeps the rate limit's tokens; only a new join is logged.
            old = self._voice.get(endpoint)
            if old and old[0] == game_id:
                self._voice_set(endpoint, (game_id, now, old[2], old[3], side, flags))
            else:
                self._voice_set(endpoint, (game_id, now, 20.0, now, side, flags))
                log.info("tunnel: voice: %s joined game %s", user[1], game_id)
            status = 0
        entries = []
        if status == 0:
            # Everyone else of the match: the in-match players list (both sides, voice on or off).
            for other in self._voice_games.get(game_id, ()):
                _, seen, _, _, other_side, other_flags = self._voice[other]
                other_user = self._verified.get(other)
                if (other != endpoint and now - seen <= VOICE_TTL
                        and other_user and other_user[1].lower() in players):
                    voice_on = not other_flags & 2 and other_user[0] not in self.voice_muted
                    entries.append(struct.pack("<Q", self._xuid(other_user[1])) + _name16(other_user[1])
                                   + bytes((other_side, 1 if voice_on else 0)))
        self._send(13, struct.pack("<QBB", game_id, status, len(entries)) + b"".join(entries), endpoint)

    def _voice_packet(self, data: bytes, endpoint, now: float) -> None:
        if len(data) < 20:
            return
        game_id, seq, flags = struct.unpack_from("<QHB", data, 8)
        payload = data[20:]
        user = self._verified.get(endpoint)
        players = self._voice_players(game_id)
        entry = self._voice.get(endpoint)
        if (not payload or len(payload) > 400 or not user or players is None
                or user[1].lower() not in players or not entry or entry[0] != game_id
                or now - entry[1] > VOICE_TTL or entry[5] & 2 or not self._voice_playing(game_id)
                or user[0] in self.voice_muted):
            return
        tokens = min(20.0, entry[2] + max(0.0, now - entry[3]) * 60.0)
        if tokens < 1:
            self._voice[endpoint] = (entry[0], entry[1], tokens, now, entry[4], entry[5])
            return
        self._voice[endpoint] = (entry[0], entry[1], tokens - 1, now, entry[4], entry[5])
        body = struct.pack("<QQ", game_id, self._xuid(user[1])) + _name16(user[1]) + struct.pack("<HBB", seq, flags, 0) + payload
        for other in self._voice_games.get(game_id, ()):
            _, seen, _, _, other_side, other_flags = self._voice[other]
            other_user = self._verified.get(other)
            if (other != endpoint and now - seen <= VOICE_TTL
                    and other_user and other_user[1].lower() in players
                    and _hears(entry[4], entry[5], other_side, other_flags)):
                self._send(11, body, other)

    def _address_for(self, xuid: int, endpoint, now: float) -> bytes | None:
        """A stable address per player (from the XUID), never one another live endpoint holds;
        None when TUNNEL_PROBES tries find none."""
        for i in range(TUNNEL_PROBES):
            n = (xuid + i * 7919) % (250 * 250)
            vip = bytes((10, 66, 1 + n // 250, 1 + n % 250))
            held = self._by_addr.get(vip)
            if not held or held[0] == endpoint or now - held[1] > TUNNEL_IDLE_TTL:
                return vip
        return None

    def _forget_endpoint(self, endpoint) -> None:
        """Drops an endpoint's entry in _by_endpoint, and its count in _per_ip."""
        if self._by_endpoint.pop(endpoint, None) is not None:
            self._per_ip[endpoint[0]] -= 1
            if self._per_ip[endpoint[0]] <= 0:
                del self._per_ip[endpoint[0]]

    def _sweep(self, now: float) -> None:
        """Forgets the endpoints quiet past TUNNEL_IDLE_TTL (their addresses are free already), so
        made-up XUIDs and gone games don't pile up and _per_ip counts the live ones."""
        for endpoint in set(self._by_endpoint) | set(self._xuid_of) | set(self._verified):
            vip = self._by_endpoint.get(endpoint)
            held = self._by_addr.get(vip) if vip else None
            if held and held[0] == endpoint and now - held[1] <= TUNNEL_IDLE_TTL:
                continue
            self._forget_endpoint(endpoint)
            if held and held[0] == endpoint:
                del self._by_addr[vip]
            xuid = self._xuid_of.pop(endpoint, None)
            if xuid is not None and self._endpoint_of.get(xuid) == endpoint:
                del self._endpoint_of[xuid]
            self._verified.pop(endpoint, None)
            self._release.pop(endpoint, None)
        for vip in [v for v, d in self._direct.items() if now - d[1] > TUNNEL_IDLE_TTL]:
            del self._direct[vip]

    def _direct_hello(self, data: bytes, endpoint, now: float) -> None:
        """A game's direct socket: kept for its virtual address when its verified tunnel endpoint
        is on the same address (nobody registers a socket for another player's game)."""
        nonce, xuid = struct.unpack_from("<IQ", data, 8)
        main = self._endpoint_of.get(xuid)
        vip = self._by_endpoint.get(main) if main else None
        if not vip or main not in self._verified or main[0] != endpoint[0]:
            return
        old = self._direct.get(vip)
        self._direct[vip] = [endpoint, now]
        if not old or old[0] != endpoint:
            log.info("tunnel: %s's direct socket is %s", self._verified[main][1], endpoint)
        self._send(16, struct.pack("<I", nonce) + socket.inet_aton(endpoint[0]) + struct.pack("<H", endpoint[1]),
                   endpoint)

    def peer_probe(self, xuid_a: int, xuid_b: int, wait: float = PROBE_WAIT) -> dict:
        """Asks two games to ping each other directly (the Blaze server choosing between a peer-hosted
        and a game-server match): {"ok", "direct_ms" (the slower side's, -1 when either got no
        answer), "server_ms": [a's, b's round trip to the tunnel]} or {"ok": False, "why"}."""
        now = time.time()
        sides = []
        for xuid in (xuid_a, xuid_b):
            main = self._endpoint_of.get(xuid)
            vip = self._by_endpoint.get(main) if main else None
            direct = self._direct.get(vip) if vip else None
            if not vip or main not in self._verified or not direct or now - direct[1] > DIRECT_TTL:
                return {"ok": False, "why": "a game has no direct socket"}
            sides.append((main, vip, direct[0]))
        if sides[0][1] == sides[1][1]:
            return {"ok": False, "why": "one game"}
        token = os.urandom(8)
        entry = {"vips": (sides[0][1], sides[1][1]), "reports": {}, "done": threading.Event()}
        with self._probe_lock:
            self._probes[token] = entry
        try:
            for me, other in ((sides[0], sides[1]), (sides[1], sides[0])):
                self._send(17, token + other[1] + socket.inet_aton(other[2][0]) + struct.pack("<HH", other[2][1], 0),
                           me[0])
            entry["done"].wait(wait)
        finally:
            with self._probe_lock:
                self._probes.pop(token, None)
        reports = dict(entry["reports"])
        if len(reports) < 2:
            return {"ok": False, "why": "no report"}
        a, b = reports[sides[0][1]], reports[sides[1][1]]
        return {"ok": True, "direct_ms": -1 if a[0] < 0 or b[0] < 0 else max(a[0], b[0]),
                "server_ms": [a[1], b[1]]}

    def _probe_report(self, data: bytes, vip: bytes) -> None:
        direct_ms, server_ms = struct.unpack_from("<ii", data, 16)
        with self._probe_lock:
            entry = self._probes.get(data[8:16])
            if entry is None or vip not in entry["vips"]:
                return
            entry["reports"][vip] = (direct_ms, server_ms)
            if len(entry["reports"]) == 2:
                entry["done"].set()

    def _refuse(self, now: float, why: str) -> None:
        if now - self._refused_at > 60:  # once a minute at most: a flood must not fill the log
            self._refused_at = now
            log.warning("tunnel: a new game was refused: %s", why)

    def close(self) -> None:
        """Ends run(). On Linux close() alone does not wake a thread blocked in recvfrom:
        shutdown() does (it raises ENOTCONN on an unconnected UDP socket, after the wakeup)."""
        self._closing = True
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.sock.close()

    def run(self) -> None:
        while True:
            try:
                data, endpoint = self.sock.recvfrom(MAX_DATAGRAM)
                if self._closing:
                    return
                self.handle(data, endpoint)
            except OSError:
                if self._closing or self.sock.fileno() < 0:
                    return
            except Exception:  # noqa: BLE001 - one bad datagram must not stop the tunnel
                log.exception("tunnel datagram")

    def handle(self, data: bytes, endpoint) -> None:
        if len(data) < 8 or not data.startswith(TUNNEL_MAGIC):
            return
        kind, now = data[4], time.time()
        if now - self._swept > TUNNEL_IDLE_TTL:
            self._swept = now
            self._sweep(now)
        if kind == 1 and len(data) >= 20:
            nonce, xuid = struct.unpack_from("<IQ", data, 8)
            # A game re-registers every few seconds as its keepalive: it keeps the
            # address it has (it advertises that one to its opponents). The same endpoint
            # with another XUID (another account's game on it) registers anew.
            vip = self._by_endpoint.get(endpoint)
            if (vip is not None and self._by_addr.get(vip, [None])[0] == endpoint
                    and self._xuid_of.get(endpoint, xuid) == xuid):
                self._by_addr[vip][1] = now
                self._endpoint_of.setdefault(xuid, endpoint)  # its holder was swept
                self._check_ticket(data, xuid, endpoint)
                self.sock.sendto(TUNNEL_MAGIC + bytes((2, 0, 0, 0)) + struct.pack("<I", nonce) + vip, endpoint)
                return
            if endpoint not in self._by_endpoint and self._per_ip[endpoint[0]] >= TUNNEL_PER_IP:
                self._refuse(now, f"{TUNNEL_PER_IP} games already registered from its address")
                return
            self._forget_endpoint(endpoint)
            vip = self._address_for(xuid, endpoint, now)
            if vip is None:
                self._refuse(now, "no free address")
                return
            prev = self._xuid_of.get(endpoint)
            if prev is not None and prev != xuid and self._endpoint_of.get(prev) == endpoint:
                del self._endpoint_of[prev]  # the account whose game this endpoint was is gone from it
            stale = self._by_addr.get(vip)
            if stale:
                self._forget_endpoint(stale[0])
            self._by_addr[vip] = [endpoint, now]
            self._by_endpoint[endpoint] = vip
            self._per_ip[endpoint[0]] += 1
            # A verified game keeps its XUID until a game whose ticket proves the account takes
            # it (_verify_ticket): a HELLO alone names no one.
            old = self._endpoint_of.get(xuid)
            if old is None or old == endpoint or old not in self._verified:
                self._endpoint_of[xuid] = endpoint
            self._verified.pop(endpoint, None)
            self._release.pop(endpoint, None)
            self._xuid_of[endpoint] = xuid
            self._check_ticket(data, xuid, endpoint)
            self.sock.sendto(TUNNEL_MAGIC + bytes((2, 0, 0, 0)) + struct.pack("<I", nonce) + vip, endpoint)
            log.info("tunnel: %s is %s", endpoint, socket.inet_ntoa(vip))
            return
        if kind == 16 and len(data) >= 20:
            self._direct_hello(data, endpoint, now)
            return
        vip = self._by_endpoint.get(endpoint)
        if vip is None:
            return
        self._by_addr[vip][1] = now
        # A game no ticket proved gets the answers the lookups would give it (no friends, "not
        # friends") at once: it makes no lookups, and sends no game data.
        verified = endpoint in self._verified
        if kind == 5 and len(data) >= 12:
            if verified:
                self._run(self._friends_reply, struct.unpack_from("<I", data, 8)[0], endpoint)
            else:
                self._send(6, data[8:12] + bytes((0,)), endpoint)
            return
        if kind == 7 and len(data) >= 21:
            if verified:
                self._run(self._invite, data, endpoint)
            else:
                self._send(9, data[8:12] + bytes((2,)), endpoint)
            return
        if kind == 14 and len(data) >= 22:
            if verified:
                self._run(self._message, data, endpoint)
            else:
                self._send(9, data[8:12] + bytes((2,)), endpoint)
            return
        if kind == 12:
            self._voice_join(data, endpoint, now)
            return
        if kind == 10:
            self._voice_packet(data, endpoint, now)
            return
        if kind == 18 and len(data) >= 24 and verified:
            self._probe_report(data, vip)
            return
        if kind == 4 and len(data) >= 16 and verified:
            dest = self._by_addr.get(data[8:12])
            if dest and now - dest[1] <= TUNNEL_IDLE_TTL:
                dport, sport = struct.unpack_from("<HH", data, 12)
                self.sock.sendto(TUNNEL_MAGIC + bytes((4, 0, 0, 0)) + vip + struct.pack("<HH", sport, dport)
                                 + data[16:], dest[0])


# --------------------------------------------------------------------------
# HTTP API
# --------------------------------------------------------------------------

class Presence:
    """What each player is doing, as the Blaze server last said ("In menus", "Queue: Ranked",
    "Playing Team Play"; online/blazeserver/Presence.cs). In memory only. With several Blaze slots
    (blue/green deploys) each reports apart (X-Blaze-Slot) and every reader sees them merged;
    a slot that stops reporting drops out after PRESENCE_TTL. No slot is the slot ""."""

    ROOM_KINDS = ("versus", "team_play", "player")

    def __init__(self):
        self._lock = threading.Lock()
        # slot -> {"statuses": lower-case username -> status, "rooms", "games", "game_players":
        # game id -> lower-case names, "playing": game ids being played (Blaze IN_GAME, not their
        # lobby), "draining": the slot takes no new games, "at": when it reported, "since": when
        # its current run of reports began (a report after a quiet spell starts one)}
        self._slots: dict[str, dict] = {}
        # The scoreboards players' games send (POST /api/live): lower-case username -> (board, when,
        # the player's own side "home" / "away" or None).
        self._scores: dict[str, tuple[dict, float, str | None, str | None]] = {}
        self._activities: dict[str, tuple[str, float]] = {}

    def activity(self, username: str, b: dict) -> None:
        """Authenticated game reports a known offline mode, never arbitrary status text."""
        mode, in_match = b.get("mode"), b.get("in_match")
        if mode not in ("", "Play Now", "Be a Pro", "Be a GM", "Playoffs", "Shootout",
                        "Winter Classic", "Practice", "Classic Mode", "Hockey Ultimate Team") or not isinstance(in_match, bool):
            raise ApiError(400, "activity needs a known offline mode and boolean in_match")
        status = ("Playing " + (mode or "Offline Match")) if in_match else ("Menus: " + mode if mode else "In menus")
        now = time.time()
        with self._lock:
            self._activities = {k: v for k, v in self._activities.items() if now - v[1] <= ACTIVITY_TTL}
            self._activities[username.lower()] = (status, now)

    def live(self, username: str, b: dict) -> dict:
        """A player's game's scoreboard (online/client/match/live_score.cpp): {away, home, away_score,
        home_score, period, clock}. Shown on the game they're in while it's being played."""
        try:
            board = {"away": str(b["away"]), "home": str(b["home"]), "away_score": int(b["away_score"]),
                     "home_score": int(b["home_score"]), "period": str(b["period"]), "clock": str(b.get("clock") or "")}
        except (KeyError, TypeError, ValueError):
            raise ApiError(400, "a scoreboard needs away, home, away_score, home_score and period")
        if not (LIVE_TEAM_RE.match(board["away"]) and LIVE_TEAM_RE.match(board["home"])
                and LIVE_PERIOD_RE.match(board["period"]) and LIVE_CLOCK_RE.match(board["clock"])
                and 0 <= board["away_score"] <= 99 and 0 <= board["home_score"] <= 99):
            raise ApiError(400, "that isn't a scoreboard")
        side = b.get("side")
        if side is not None and side not in ("home", "away"):
            raise ApiError(400, "side is home or away")
        position = b.get("position")
        if position is not None and position not in ("C", "RW", "LW", "RD", "LD", "G"):
            raise ApiError(400, "position is C, RW, LW, RD, LD or G")
        now = time.time()
        with self._lock:
            self._scores = {k: v for k, v in self._scores.items() if now - v[1] <= FORFEIT_SCORE_TTL}
            self._scores[username.lower()] = (board, now, side, position)
        return board

    def score_of(self, players) -> dict | None:
        """The newest scoreboard any of these players' games sent lately."""
        now = time.time()
        with self._lock:
            fresh = [self._scores[p.lower()] for p in players if p.lower() in self._scores]
        fresh = [s for s in fresh if now - s[1] <= LIVE_SCORE_TTL]
        return dict(max(fresh, key=lambda s: s[1])[0]) if fresh else None

    def sides_of(self, players, score: dict | None) -> dict | None:
        """These players by the side their own game says they're on: {"away": [...], "home":
        [...]} (the game's spelling of the names), from scoreboards of the same two teams as the
        game's score; None while nobody's side is known."""
        if not score:
            return None
        now = time.time()
        sides: dict[str, list[str]] = {"away": [], "home": []}
        with self._lock:
            for p in players:
                s = self._scores.get(p.lower())
                if s and s[2] and now - s[1] <= LIVE_SCORE_TTL and (s[0]["away"], s[0]["home"]) == (score["away"], score["home"]):
                    sides[s[2]].append(p)
        return sides if sides["away"] or sides["home"] else None

    def position_of(self, player: str) -> str | None:
        """The position this player's game last said they play."""
        with self._lock:
            s = self._scores.get(player.lower())
        return s[3] if s else None

    def forfeit_score(self, stayer: str, quitter: str) -> tuple[int, int] | None:
        """The score a forfeit is saved with, (stayer's goals, quitter's goals), when both
        players' games sent a scoreboard lately, of the same two teams, each naming its own side
        and the two sides differing, and the player who stayed was ahead on it. Where the two
        games differ, each team's lower count. None otherwise: the forfeit is saved 1-0."""
        now = time.time()
        with self._lock:
            got = [self._scores.get(n.lower()) for n in (stayer, quitter)]
        if not all(s and s[2] and now - s[1] <= FORFEIT_SCORE_TTL for s in got):
            return None
        (sb, _, s_side, _), (qb, _, q_side, _) = got
        if s_side == q_side or (sb["away"], sb["home"]) != (qb["away"], qb["home"]):
            return None
        goals = {side: min(sb[side + "_score"], qb[side + "_score"]) for side in ("away", "home")}
        mine, theirs = goals[s_side], goals[q_side]
        return (mine, theirs) if mine > theirs else None

    @staticmethod
    def _names(value, limit=24) -> list[str]:
        return [str(n)[:40] for n in value or [] if isinstance(n, str) and n][:limit] if isinstance(value, list) else []

    def update(self, players, rooms=None, games=None, slot: str = "", draining: bool = False) -> int:
        if not isinstance(players, dict):
            raise ApiError(400, "players must be an object of username -> status")
        statuses = {str(n).lower(): str(v)[:40] for n, v in players.items() if n and isinstance(v, str)}
        kept = []
        for r in rooms if isinstance(rooms, list) else []:
            if not isinstance(r, dict) or not isinstance(r.get("name"), str):
                continue
            members = [str(m)[:40] for m in r.get("members") or [] if isinstance(m, str) and m][:200]
            kept.append({"name": r["name"][:40],
                         "kind": r.get("kind") if r.get("kind") in self.ROOM_KINDS else "player",
                         "locked": r.get("locked") is True,
                         "capacity": r["capacity"] if isinstance(r.get("capacity"), int) else 0,
                         "host": str(r.get("host") or "")[:40],
                         "members": members})
        live = []
        game_players = {}
        playing = set()
        for g in games if isinstance(games, list) else []:
            if not isinstance(g, dict):
                continue
            names = self._names(g.get("players"))
            if not names:
                continue
            try:
                game_players[int(g.get("id"))] = frozenset(n.lower() for n in names)
                if g.get("playing") is True:
                    playing.add(int(g.get("id")))
            except (TypeError, ValueError):
                pass
            clubs = None
            if isinstance(g.get("clubs"), list):
                clubs = [{"name": str(c.get("name") or "")[:40], "players": self._names(c.get("players"))}
                         for c in g["clubs"][:2] if isinstance(c, dict)]
            live.append({"id": str(g.get("id") or "")[:24], "mode": str(g.get("mode") or "Online")[:24],
                         "playing": g.get("playing") is True,
                         "minutes": g["minutes"] if isinstance(g.get("minutes"), int) and g["minutes"] >= 0 else 0,
                         "capacity": g["capacity"] if isinstance(g.get("capacity"), int) and 0 < g["capacity"] <= 64 else 0,
                         "players": names, "clubs": clubs})
        with self._lock:
            old = self._slots.get(slot) or {"rooms": [], "games": [], "game_players": {}, "playing": set(), "at": 0.0}
            now = time.time()
            self._slots[slot] = {"statuses": statuses, "at": now, "draining": draining is True,
                                 "since": old["since"] if now - old["at"] <= PRESENCE_TTL else now,
                                 "rooms": kept[:100] if rooms is not None else old["rooms"],
                                 "games": live[:100] if games is not None else old["games"],
                                 "game_players": game_players if games is not None else old["game_players"],
                                 "playing": playing if games is not None else old["playing"]}
        return len(statuses)

    def _fresh(self) -> list[dict]:
        """The slots still reporting, the latest report last (it wins a player two slots list:
        one moving to the new slot). Called holding the lock."""
        now = time.time()
        return sorted((s for s in self._slots.values() if now - s["at"] <= PRESENCE_TTL), key=lambda s: s["at"])

    def blaze(self) -> dict:
        """The Blaze server as its reports show it: {"up", "reporting_s"} (how long a slot has been
        reporting without a gap, a floor on its uptime), and how many players it lists."""
        with self._lock:
            fresh = self._fresh()
            return {"up": bool(fresh), "reporting_s": int(time.time() - min(s["since"] for s in fresh)) if fresh else 0,
                    "players": len(self._statuses())}

    def snapshot(self) -> dict:
        """The slots' reports as JSON, ages instead of times (clocks differ between machines):
        a tunnel process (--role tunnel) pulls them for invites and voice."""
        now = time.time()
        with self._lock:
            return {k: dict(s, at=None, since=None, age=now - s["at"], playing=sorted(s["playing"]),
                            game_players={str(g): sorted(p) for g, p in s["game_players"].items()})
                    for k, s in self._slots.items()}

    def load(self, snapshot: dict) -> None:
        """Takes the api process's snapshot() in place of its own reports."""
        now = time.time()
        slots = {str(k): dict(s, at=now - float(s["age"]), since=now - float(s["age"]), playing=set(s["playing"]),
                              game_players={int(g): frozenset(p) for g, p in s["game_players"].items()})
                 for k, s in snapshot.items()}
        with self._lock:
            self._slots = slots

    def _statuses(self) -> dict[str, str]:
        out: dict[str, str] = {}
        for s in self._fresh():
            out.update(s["statuses"])
        return out

    def any_games(self, slot: str | None = None) -> bool:
        """Whether the Blaze server (one slot, or any) lists any game now (no copying)."""
        with self._lock:
            return any(s["games"] for k, s in self._slots.items()
                       if (slot is None or k == slot) and time.time() - s["at"] <= PRESENCE_TTL)

    def games(self) -> list[dict]:
        """The games going on; none once the Blaze server goes quiet."""
        with self._lock:
            return [dict(g, players=list(g["players"]),
                         clubs=[dict(c, players=list(c["players"])) for c in g["clubs"]] if g["clubs"] else None)
                    for s in self._fresh() for g in s["games"]]

    def game_players(self, game_id: int) -> frozenset[str] | None:
        """The players in a game, or None once the Blaze server goes quiet."""
        with self._lock:
            return next((s["game_players"][game_id] for s in reversed(self._fresh())
                         if game_id in s["game_players"]), None)

    def game_playing(self, game_id: int) -> bool:
        """The game's match is on (from loading to the end; not its lobby)."""
        with self._lock:
            return any(game_id in s["playing"] for s in self._fresh())

    def game_of(self, username: str) -> int | None:
        """The game a player is in (the first, should the Blaze server list them in two)."""
        name = username.lower()
        with self._lock:
            return next((g for s in reversed(self._fresh()) for g, players in s["game_players"].items()
                         if name in players), None)

    def queues(self) -> dict[str, int]:
        """How many players are searching in each mode ("Queue: EASHL Drop-In" statuses)."""
        with self._lock:
            counts: dict[str, int] = {}
            for status in self._statuses().values():
                if status.startswith("Queue: "):
                    counts[status[7:]] = counts.get(status[7:], 0) + 1
            return counts

    def room_mates(self, a: str, b: str) -> bool:
        """Both players are in one lobby room now (a room's members may invite each other to a
        game session, friends or not: EASHL > Lobby's Invite to Game)."""
        a, b = a.lower(), b.lower()
        with self._lock:
            return any(a in names and b in names for s in self._fresh()
                       for names in ({m.lower() for m in r["members"]} for r in s["rooms"]))

    def rooms(self) -> list[dict]:
        """The lobby rooms and their members' names; none once the Blaze server goes quiet."""
        with self._lock:
            return [dict(r, members=list(r["members"])) for s in self._fresh() for r in s["rooms"]]

    def get(self, username: str) -> str | None:
        name = username.lower()
        with self._lock:  # the newest slot's, as _statuses() merges them, without merging them all
            status = next((s["statuses"][name] for s in reversed(self._fresh()) if name in s["statuses"]), None)
            activity = self._activities.get(name)
            if status in (None, "In menus") and activity and time.time() - activity[1] <= ACTIVITY_TTL:
                return activity[0]
            return status

    def slot_draining(self, slot: str) -> bool:
        """The slot still reports and is draining."""
        with self._lock:
            s = self._slots.get(slot)
            return bool(s and s["draining"] and time.time() - s["at"] <= PRESENCE_TTL)

    def draining(self, username: str) -> bool:
        """The player is on a slot that is draining (an update waits for its matches to end):
        the slot reporting them last says so."""
        name = username.lower()
        with self._lock:
            return next((s["draining"] for s in reversed(self._fresh()) if name in s["statuses"]), False)


class GlobalChat:
    """The menus' chat room: every signed-in player, outside an online game (the game's own chat
    is the Blaze server's). Only the last HISTORY lines are kept, in memory: nothing is written
    to disk and the text is never logged. The game filters words before it sends and as it shows."""
    HISTORY = 100
    MAX_TEXT = 96

    def __init__(self):
        self._lines: collections.deque = collections.deque(maxlen=self.HISTORY)
        self._next = 1
        self._lock = threading.Lock()
        self._limit = RateLimit(5, 5.0)  # a line a second on average, short bursts allowed

    def accept(self, name: str, text) -> str:
        """A player's line as it is kept (control characters out, MAX_TEXT): 400 when empty,
        429 past the rate limit (shared by the global and post-game rooms)."""
        text = "".join(c for c in str(text or "") if c >= " ").strip()[:self.MAX_TEXT]
        if not text:
            raise ApiError(400, "empty message")
        if self._limit.wait(name):
            raise ApiError(429, "slow down")
        self._limit.add(name)
        return text

    def post(self, name: str, text) -> int:
        text = self.accept(name, text)
        with self._lock:
            line = {"id": self._next, "from": name, "text": text, "at": int(time.time())}
            self._next += 1
            self._lines.append(line)
            return line["id"]

    def announce(self, text: str) -> None:
        """A line from the server itself (a new release), shown like any other."""
        with self._lock:
            self._lines.append({"id": self._next, "from": "RinkSide", "text": text, "at": int(time.time())})
            self._next += 1

    def after(self, last: int, limit: int = 50) -> dict:
        """Lines newer than id `last` (the newest `limit` of them) and the newest id."""
        with self._lock:
            lines = [l for l in self._lines if l["id"] > last][-limit:]
            return {"messages": lines, "last": self._next - 1}


class GameChat:
    """Post-game chat rooms, one per Blaze game. A game's own chat is the Blaze server's, but the
    game leaves its Blaze game the moment it reports the result, so from the final whistle until
    a player leaves the post-game screens the game's chat goes through here
    (GET/POST /api/chat with "game": the game's id). Only players the Blaze server listed in that
    game (its presence pushes, games[].players) may read or post, while the game is listed and
    for KEEP seconds after; nothing is written to disk and text is never logged."""
    HISTORY = 50
    KEEP = 15 * 60
    MAX_ROOMS = 2000

    def __init__(self):
        self._rooms: dict[str, dict] = {}
        self._lock = threading.Lock()

    def note_games(self, games) -> None:
        """A presence push's games: [{"id", "players": [names]}]. Players add up over a game's life."""
        now = time.time()
        with self._lock:
            for g in games if isinstance(games, list) else []:
                if not isinstance(g, dict) or not isinstance(g.get("players"), list):
                    continue
                gid = str(g.get("id") or "")[:24]
                if not gid:
                    continue
                room = self._rooms.setdefault(gid, {"players": set(), "lines": collections.deque(maxlen=self.HISTORY),
                                                    "next": 1})
                room["players"].update(str(n).lower() for n in g["players"] if isinstance(n, str) and n)
                room["seen"] = now
            for gid in [k for k, r in self._rooms.items() if now - r["seen"] > self.KEEP]:
                del self._rooms[gid]
            while len(self._rooms) > self.MAX_ROOMS:
                del self._rooms[min(self._rooms, key=lambda k: self._rooms[k]["seen"])]

    def _room(self, game: str, name: str) -> dict:
        room = self._rooms.get(str(game)[:24])
        if room is None or time.time() - room["seen"] > self.KEEP:
            raise ApiError(404, "no such game")
        if name.lower() not in room["players"]:
            raise ApiError(403, "not a player of this game")
        return room

    def post(self, game: str, name: str, text: str) -> int:
        """`text` already cleaned by GlobalChat.post's rules (the caller's)."""
        with self._lock:
            room = self._room(game, name)
            line = {"id": room["next"], "from": name, "text": text, "at": int(time.time())}
            room["next"] += 1
            room["lines"].append(line)
            return line["id"]

    def after(self, game: str, name: str, last: int, limit: int = 50) -> dict:
        with self._lock:
            room = self._room(game, name)
            return {"messages": [l for l in room["lines"] if l["id"] > last][-limit:], "last": room["next"] - 1}


def parse_version(v) -> tuple[int, ...] | None:
    """"0.17.1" -> (0, 17, 1); None for anything else ("dev", missing)."""
    if not isinstance(v, str) or not re.fullmatch(r"\d+(\.\d+){0,3}", v.strip()):
        return None
    return tuple(int(x) for x in v.strip().split("."))


class ReleaseGate:
    """Online play only on the newest release: everyone in a game must run the same
    build, so a game ticket (the way online) goes only to launchers on the release
    their platform's update channel holds (tools/deploy/publish_update.ps1:
    <updates>/manifest.json for Windows, <updates>/linux/manifest.json for Linux).
    No --updates folder (development, tests): no check."""

    # Launchers from before the check send no version; they are this release or older.
    UNVERSIONED = (0, 17, 0)

    def __init__(self, folder: str | None):
        self.folder = pathlib.Path(folder) if folder else None
        self._cache: dict[pathlib.Path, tuple[float, tuple[int, ...] | None, str]] = {}
        self._announced: str | None = None
        self._lock = threading.Lock()

    def latest(self, platform: str) -> tuple[tuple[int, ...] | None, str]:
        """The channel's release, as (parsed, text); (None, "") when it can't be read."""
        if not self.folder:
            return None, ""
        path = self.folder / ("linux" if platform == "linux" else "") / "manifest.json"
        try:
            mtime = path.stat().st_mtime
        except OSError:
            return None, ""
        with self._lock:
            hit = self._cache.get(path)
            if hit and hit[0] == mtime:
                return hit[1], hit[2]
        try:
            text = str(json.loads(path.read_text(encoding="utf-8-sig")).get("version", ""))
        except (OSError, ValueError, AttributeError):
            return None, ""
        with self._lock:
            self._cache[path] = (mtime, parse_version(text), text)
        return parse_version(text), text

    def _required(self, version, platform) -> str | None:
        """The release the launcher must update to, or None when it is current."""
        if not self.folder:
            return None
        if version is None and platform is None:
            # An old launcher: its platform is unknown, so it may play until both
            # channels have moved past it.
            newest = [v for v in (self.latest("windows"), self.latest("linux")) if v[0]]
            return min(newest)[1] if newest and min(newest)[0] > self.UNVERSIONED else None
        want, text = self.latest("linux" if platform == "linux" else "windows")
        if want is None:
            return None  # no release published on that channel: nothing to hold the launcher to
        have = parse_version(version)
        return text if have is None or have < want else None

    def current(self, version, platform) -> bool:
        return self._required(version, platform) is None

    def required(self, version, platform) -> str | None:
        """The release a game on `version` must update to, or None."""
        return self._required(version, platform)

    def check(self, version, platform) -> None:
        """Raises ApiError 426 when the launcher isn't on its channel's newest release."""
        required = self._required(version, platform)
        if required:
            raise ApiError(426, f"RinkSide {required} is out: update RinkSide to play online")

    def announcement(self) -> str | None:
        """Once per new Windows release (not the one there when the server started): the
        line the menus' chat tells everyone with."""
        _, text = self.latest("windows")
        if not text:
            return None
        with self._lock:
            seen, self._announced = self._announced, text
        if seen is not None and text != seen:
            return f"RinkSide {text} is out. Close the game and restart RinkSide to update and play online."
        return None


class RestartWarning:
    """A server restart announced ahead (--announce-restart, or the admin dashboard's
    Overview), for a deploy: the games' corner notice (/api/release) counts down to it, and
    the menus' chat says it once. Kept as a Unix time in <db>.restart, so a command run next
    to the running server sets it; a match server starting clears it (the restart happened)."""

    # Past the time, "restarting now" for this long (the deploy may run late), then nothing.
    SHOWN_AFTER = 15 * 60
    MAX_MINUTES = 24 * 60

    def __init__(self, path: str | pathlib.Path | None):
        self.path = pathlib.Path(path) if path else None  # None: nothing announced, ever
        self._announced: float | None = None
        self._lock = threading.Lock()

    def clear(self) -> None:
        if self.path:
            self.path.unlink(missing_ok=True)

    def set(self, minutes) -> float | None:
        """Restart in `minutes` (0 cancels); the time, or None when cancelled."""
        try:
            minutes = float(minutes)
        except (TypeError, ValueError):
            raise ApiError(400, "minutes must be a number")
        if minutes != minutes or minutes < 0 or minutes > self.MAX_MINUTES:
            raise ApiError(400, f"minutes must be 0 to {self.MAX_MINUTES}")
        if not self.path:
            raise ApiError(404, "no restart file on this server")
        if minutes == 0:
            self.clear()
            return None
        at = time.time() + minutes * 60
        tmp = self.path.with_name(self.path.name + ".tmp")
        tmp.write_text(f"{at:.0f}\n", encoding="utf-8")
        tmp.replace(self.path)
        return at

    def at(self) -> float | None:
        """When the announced restart is (still shown), else None."""
        if not self.path:
            return None
        try:
            at = float(self.path.read_text(encoding="utf-8").strip())
        except (OSError, ValueError):
            return None
        return at if time.time() <= at + self.SHOWN_AFTER else None

    def text(self) -> str:
        """The countdown's sentence, "" with no restart announced."""
        at = self.at()
        if at is None:
            return ""
        left = at - time.time()
        if left <= 0:
            return "The servers are restarting now. Online play is back in a few minutes."
        minutes = max(1, round(left / 60))
        return f"The servers restart in {minutes} minute{'' if minutes == 1 else 's'}."

    def announcement(self) -> str | None:
        """Once per newly announced restart: the line the menus' chat tells everyone with."""
        at = self.at()
        with self._lock:
            new = at is not None and at != self._announced and at > time.time()
            self._announced = at
        if not new:
            return None
        return self.text()[:-1] + ". Finish your games before then."

    def notice(self, required: str | None, update: bool = False) -> tuple[str, str]:
        """(title, text) of the games' corner notice: a release to update to (or `update`: the
        player's Blaze slot is draining, or their game is outdated), a restart coming, or both;
        ("", "") for neither."""
        restart = self.text()
        if required or update:
            text = (f"RinkSide {required} is ready. " if required else "") + "Finish your match, then restart RinkSide."
            return "Update ready", text + (" " + restart if restart else "")
        if restart:
            return "Server restart", restart + (" Finish your games before then." if "restart in" in restart else "")
        return "", ""


class ApiError(Exception):
    def __init__(self, status: int, message: str):
        super().__init__(message)
        self.status = status
        self.message = message


def main_server_dev(main_url: str, token: str) -> tuple[int, str]:
    """(user id, username) on the main server of the dev account signed in with `token`.
    The token is forwarded to the main server because only it can check it: its sessions
    live in its own database. Its 401 or 403 is passed on; anything else is a 502."""
    if not token:
        raise ApiError(401, "not signed in on the main server")

    def get(path: str) -> bytes:
        req = urllib.request.Request(main_url.rstrip("/") + path, headers={"Authorization": f"Bearer {token}"})
        with urllib.request.urlopen(req, timeout=5) as r:
            if r.status != (204 if path == "/api/auth/dev" else 200):
                raise ValueError(f"{path} answered {r.status}")
            return r.read()

    try:
        get("/api/auth/dev")
        me = json.loads(get("/api/me"))
        uid, name = me["user_id"], me["username"]
    except urllib.error.HTTPError as e:
        e.close()
        if e.code == 401:
            raise ApiError(401, "not signed in on the main server; sign in there again")
        if e.code == 403:
            raise ApiError(403, "developers only")
        raise ApiError(502, f"the main server answered {e.code}")
    except (OSError, ValueError, KeyError, TypeError) as e:  # unreachable, timed out, or not its answer
        log.warning("main server sign-in check failed: %s", e)
        raise ApiError(502, "can't check the sign-in with the main server")
    if type(uid) is not int or not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9_]{1,32}", name):
        raise ApiError(502, "the main server's answer made no sense")
    return uid, name


WEB_ROOT = pathlib.Path(__file__).resolve().parent / "web"
WEB_TYPES = {".html": "text/html; charset=utf-8", ".css": "text/css; charset=utf-8",
             ".js": "text/javascript; charset=utf-8", ".svg": "image/svg+xml",
             ".png": "image/png", ".ico": "image/x-icon"}


DISCORD_FLOW_TTL = 10 * 60      # a sign-in started in the launcher must finish in the browser by then
DISCORD_STARTS_PER_IP = 30
DISCORD_START_WINDOW = 15 * 60


def discord_avatar_url(discord_id: str, avatar: str | None) -> str:
    """The Discord profile picture, or Discord's default one when none is set."""
    if avatar:
        return f"https://cdn.discordapp.com/avatars/{discord_id}/{avatar}.png?size=256"
    return f"https://cdn.discordapp.com/embed/avatars/{(int(discord_id) >> 22) % 6}.png"


class DiscordPictures(threading.Thread):
    """Keeps linked players' Discord names and pictures current. Discord drops an old
    picture's address when a player changes it, so a stored one goes stale. With the Discord
    application's bot token it looks each linked account up (GET /users/{id}): a player
    opening RinkSide whose picture is older than POKE_AFTER, and everyone once a DAY, one
    lookup every PACE seconds. Off without a token: pictures then refresh on Discord sign-in."""

    API = "https://discord.com/api/v10/users/"
    POKE_AFTER = 6 * 3600
    DAY = 24 * 3600
    PACE = 1.0

    def __init__(self, accounts: Accounts, token: str | None):
        super().__init__(daemon=True, name="discord-pictures")
        self.accounts, self.token = accounts, token
        self._poked: collections.OrderedDict[int, None] = collections.OrderedDict()
        self._wake = threading.Event()
        self._lock = threading.Lock()

    @property
    def enabled(self) -> bool:
        return bool(self.token)

    def poke(self, user_id: int) -> None:
        """A player opened RinkSide: look their picture up soon if it's old."""
        if not self.enabled:
            return
        link = self.accounts.discord_link_of(user_id)
        if link and time.time() - link[1] > self.POKE_AFTER:
            with self._lock:
                self._poked[user_id] = None
            self._wake.set()

    def fetch_user(self, discord_id: str) -> dict | None:
        """{"name", "avatar"} for a Discord account, None when it no longer exists. Tests
        replace this."""
        req = urllib.request.Request(self.API + urllib.parse.quote(discord_id), headers={
            "Authorization": f"Bot {self.token}", "User-Agent": "DiscordBot (https://zamboni.gg/rinkside, 1)"})
        try:
            with urllib.request.urlopen(req, timeout=10) as r:
                user = json.loads(r.read())
        except urllib.error.HTTPError as e:
            if e.code == 404:
                return None
            raise
        return {"name": user.get("username") or "", "avatar": discord_avatar_url(discord_id, user.get("avatar"))}

    def next_up(self) -> tuple[int, str] | None:
        """The next account to look up: a poked one, else the longest unchecked one due."""
        with self._lock:
            while self._poked:
                uid, _ = self._poked.popitem(last=False)
                link = self.accounts.discord_link_of(uid)
                if link:
                    return uid, link[0]
        due = self.accounts.discord_due(time.time() - self.DAY, 1)
        return due[0] if due else None

    def step(self) -> bool:
        """Looks one account up. False when nothing is due."""
        job = self.next_up()
        if not job:
            return False
        uid, discord_id = job
        user = self.fetch_user(discord_id)
        if user is None:  # the Discord account is gone: keep what we have
            self.accounts.refresh_discord(uid, discord_id, None, None)
        else:
            self.accounts.refresh_discord(uid, discord_id, user["name"], user["avatar"])
        return True

    def run(self) -> None:
        while self.enabled:
            try:
                busy = self.step()
            except urllib.error.HTTPError as e:
                if e.code == 401:
                    log.error("Discord pictures: the bot token was refused; picture refresh is off")
                    self.token = None
                    return
                wait = 60.0
                if e.code == 429:
                    try:
                        wait = float(json.loads(e.read() or b"{}").get("retry_after", 60))
                    except (ValueError, AttributeError):
                        pass
                log.warning("Discord pictures: HTTP %s, waiting %.0fs", e.code, wait)
                time.sleep(min(max(wait, 1.0), 600.0))
                continue
            except Exception as e:  # network trouble: try again later
                log.warning("Discord pictures: %s", e)
                busy = False
            if busy:
                time.sleep(self.PACE)
            else:
                self._wake.wait(600)
                self._wake.clear()


# --------------------------------------------------------------------------
# The Discord bot (discordbot.py: also a service of its own) and its Ed25519 checks
# --------------------------------------------------------------------------

from discordbot import (BOT_BLURPLE, BOT_COMMANDS, BOT_GREY, BOT_RED, RANK_COLORS,  # noqa: E402,F401
                        DiscordBot, _ED_G, _ED_L, _ed_bytes, _ed_mul, ed25519_verify)


class LocalBotData:
    """The Discord bot's answers from the match server's own records (DiscordBot's `data`)."""

    def __init__(self, records: "Records", accounts: "Accounts", presence: "Presence"):
        self.records, self.accounts, self.presence = records, accounts, presence

    def leaderboard(self, limit: int) -> dict:
        return {"players": self.records.leaderboard("ranked_versus", limit), "placement_games": PLACEMENT_GAMES}

    def player(self, name: str):
        try:
            return self.records.player(name)
        except ApiError:
            return None

    def name_for_discord(self, discord_id: str):
        found = self.accounts.user_for_discord(discord_id)
        return found[1] if found else None

    def lobbies(self) -> dict:
        games = [dict(g, score=self.presence.score_of(g["players"]) if g["playing"] else None)
                 for g in self.presence.games()]
        games.sort(key=lambda g: (not g["playing"], -g["minutes"]))
        queues = [{"mode": m, "players": n} for m, n in sorted(self.presence.queues().items(), key=lambda kv: -kv[1])]
        return {"games": games, "queues": queues, "players": sum(len(r["members"]) for r in self.presence.rooms())}


DISCORD_RESET_TTL = 15 * 60  # after a "forgot password" Discord sign-in, a new password within this
DISCORD_CODE_ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"  # no 0/O or 1/I to mix up
DISCORD_COOKIE = "rs_discord"


class DiscordAuth:
    """Sign in, sign up and linking with Discord (OAuth2, the identify scope: id, username,
    picture). The launcher starts a flow (start), opens the returned Discord page in the
    browser and asks for the outcome (poll); Discord sends the browser back to
    <public url>/auth/discord, where the code becomes the Discord account (callback).

    Nothing happens to an account on Discord's redirect alone: the browser then asks the
    player to confirm (confirm), showing the short code their own launcher shows. So a
    Discord link someone else started and sent them can't sign the sender in to their
    account without them seeing a code they don't have and confirming anyway. The confirm
    button works only in the browser Discord sent back (a SameSite=Strict cookie).

    The browser carries only `state`; the launcher polls with a separate key, so the
    address bar alone can't pick up the sign-in. Flows live in memory for DISCORD_FLOW_TTL.
    """

    AUTHORIZE = "https://discord.com/oauth2/authorize"
    TOKEN_URL = "https://discord.com/api/oauth2/token"
    ME_URL = "https://discord.com/api/users/@me"

    def __init__(self, accounts: Accounts, client_id: str | None, client_secret: str | None,
                 public_url: str | None):
        self.accounts = accounts
        self.client_id, self.client_secret = client_id or "", client_secret or ""
        self.redirect_uri = (public_url or "").rstrip("/") + "/auth/discord"
        self.starts_by_ip = RateLimit(DISCORD_STARTS_PER_IP, DISCORD_START_WINDOW)
        self._flows: dict[bytes, dict] = {}  # state hash -> flow
        self._resets: dict[bytes, tuple[int, float]] = {}  # reset key hash -> (user id, until)
        self._by_poll: dict[bytes, bytes] = {}  # poll key hash -> state hash
        self._lock = threading.Lock()

    @property
    def enabled(self) -> bool:
        return bool(self.client_id and self.client_secret and self.redirect_uri.startswith("http"))

    @staticmethod
    def _h(secret: str) -> bytes:
        return hashlib.sha256(secret.encode()).digest()

    def _sweep(self, now: float) -> None:
        for key in [k for k, f in self._flows.items() if f["expires"] < now]:
            self._by_poll.pop(self._flows.pop(key)["poll_hash"], None)

    def start(self, mode: str, user_id: int | None, ip: str = "") -> dict:
        """A new flow: {"url": the Discord page to open, "poll": the key to ask with,
        "code": what the launcher shows, for the player to match in the browser}."""
        if not self.enabled:
            raise ApiError(503, "Discord sign-in isn't set up on this server")
        if mode not in ("login", "link", "reset"):
            raise ApiError(400, "mode must be login, link or reset")
        if wait := self.starts_by_ip.wait(ip):
            raise _too_many(wait)
        self.starts_by_ip.add(ip)
        state, poll = secrets.token_urlsafe(24), secrets.token_urlsafe(24)
        code = "".join(secrets.choice(DISCORD_CODE_ALPHABET) for _ in range(6))
        code = f"{code[:3]}-{code[3:]}"
        now = time.time()
        with self._lock:
            self._sweep(now)
            self._flows[self._h(state)] = {"poll_hash": self._h(poll), "mode": mode, "user_id": user_id,
                                           "ip": ip, "expires": now + DISCORD_FLOW_TTL, "status": "pending",
                                           "code": code}
            self._by_poll[self._h(poll)] = self._h(state)
        # Discord always shows its own approval screen (no prompt=none).
        query = urllib.parse.urlencode({"client_id": self.client_id, "response_type": "code",
                                        "redirect_uri": self.redirect_uri, "scope": "identify",
                                        "state": state})
        return {"url": f"{self.AUTHORIZE}?{query}", "poll": poll, "code": code}

    def fetch_profile(self, code: str) -> dict:
        """The Discord account a code stands for: {"id", "name", "avatar"} (name is the
        Discord username, avatar a picture URL). Tests replace this."""
        form = urllib.parse.urlencode({"client_id": self.client_id, "client_secret": self.client_secret,
                                       "grant_type": "authorization_code", "code": code,
                                       "redirect_uri": self.redirect_uri}).encode()
        headers = {"Content-Type": "application/x-www-form-urlencoded", "User-Agent": "RinkSide (matchserver, 1)"}
        req = urllib.request.Request(self.TOKEN_URL, data=form, headers=headers)
        with urllib.request.urlopen(req, timeout=10) as r:
            access = json.loads(r.read())["access_token"]
        req = urllib.request.Request(self.ME_URL, headers={"Authorization": f"Bearer {access}",
                                                            "User-Agent": headers["User-Agent"]})
        with urllib.request.urlopen(req, timeout=10) as r:
            me = json.loads(r.read())
        return {"id": str(me["id"]), "username": me.get("username") or "", "name": me.get("username") or "",
                "avatar": discord_avatar_url(str(me["id"]), me.get("avatar"))}

    def callback(self, query: dict) -> tuple[int, bytes, str | None]:
        """Discord's redirect back: learns the Discord account, then asks the player to
        confirm. (HTTP status, the page, the confirm cookie to set)."""
        state = query.get("state", "")
        with self._lock:
            self._sweep(time.time())
            flow = self._flows.get(self._h(state)) if state else None
            if not flow or flow["status"] != "pending":
                return 400, discord_page(False, "This sign-in link has expired or was already used. "
                                                "Start again from RinkSide."), None
            flow["status"] = "working"
        try:
            if query.get("error") or not query.get("code"):
                raise ApiError(400, "Discord sign-in was cancelled")
            try:
                profile = self.fetch_profile(query["code"])
            except (OSError, ValueError, KeyError) as e:
                log.warning("discord: code exchange failed: %s", e)
                raise ApiError(502, "couldn't reach Discord; try again")
        except ApiError as e:
            return 400, self._fail(flow, e), None
        cookie = secrets.token_urlsafe(18)
        with self._lock:
            flow.update(status="confirm", profile=profile, confirm_hash=self._h(cookie))
        return 200, discord_confirm_page(state, flow["mode"], profile, flow["code"]), cookie

    def confirm(self, form: dict, cookie: str) -> tuple[int, bytes]:
        """The player's answer on the confirm page: only now is the account signed in to,
        made or linked."""
        state = form.get("state", "")
        with self._lock:
            self._sweep(time.time())
            flow = self._flows.get(self._h(state)) if state else None
            if not flow or flow["status"] != "confirm":
                return 400, discord_page(False, "This sign-in link has expired or was already used. "
                                                "Start again from RinkSide.")
            if not cookie or not hmac.compare_digest(self._h(cookie), flow["confirm_hash"]):
                # Not the browser Discord sent back: refused, the flow stays open.
                return 403, discord_page(False, "Confirm in the browser tab Discord opened.")
            flow["status"] = "working"
        profile = flow["profile"]
        try:
            if form.get("answer") != "yes":
                raise ApiError(400, "Discord sign-in was cancelled")
            if flow["mode"] == "link":
                self.accounts.link_discord(flow["user_id"], profile)
                uid = flow["user_id"]
                message = f"Linked Discord account {profile['name']}. You can close this tab and go back to RinkSide."
            elif flow["mode"] == "reset":
                # A forgotten password: only an account this Discord account is linked to.
                found = self.accounts.user_for_discord(profile["id"])
                if not found:
                    raise ApiError(400, f"Discord account {profile['name']} isn't linked to a RinkSide account. "
                                        "Sign in with your password, then link Discord in Settings")
                uid = found[0]
                self.accounts.link_discord(uid, profile)
                message = "Signed in with Discord. Go back to RinkSide to set a new password."
            else:
                found = self.accounts.user_for_discord(profile["id"])
                if found:
                    uid = found[0]
                    self.accounts.link_discord(uid, profile)  # the newest name and picture
                else:
                    uid, name = self.accounts.register_discord(profile, flow["ip"])
                    log.info("discord: new account %s for Discord %s", name, profile["name"])
                message = "Signed in with Discord. You can close this tab and go back to RinkSide."
        except ApiError as e:
            return 400, self._fail(flow, e)
        except Exception:  # never leave the launcher waiting on a broken flow
            log.exception("discord: confirm failed")
            return 500, self._fail(flow, ApiError(500, "something went wrong on the server; try again"))
        with self._lock:
            flow.update(status="done", result_user=uid)
        return 200, discord_page(True, message)

    def _fail(self, flow: dict, e: ApiError) -> bytes:
        with self._lock:
            flow.update(status="error", error=e.message)
        return discord_page(False, e.message[:1].upper() + e.message[1:] + ".")

    def poll(self, poll: str) -> dict:
        """Where a flow stands: pending, or (once) its outcome: a new session for a sign-in,
        the linked account for a link."""
        with self._lock:
            self._sweep(time.time())
            key = self._by_poll.get(self._h(poll or ""))
            flow = self._flows.get(key) if key else None
            if not flow:
                raise ApiError(404, "this Discord sign-in expired; start again")
            if flow["status"] in ("pending", "working", "confirm"):
                return {"status": "pending"}
            self._flows.pop(key, None)
            self._by_poll.pop(flow["poll_hash"], None)
        if flow["status"] == "error":
            raise ApiError(400, flow["error"])
        uid = flow["result_user"]
        info = self.accounts.discord_info(uid)
        if flow["mode"] == "link":
            return {"status": "linked", **info}
        with self.accounts._lock:
            name = self.accounts._db.execute("SELECT username FROM users WHERE id = ?", (uid,)).fetchone()[0]
        out = {"status": "signed_in", "token": self.accounts.new_session(uid), "username": name, **info,
               **self.accounts.name_info(uid)}
        if flow["mode"] == "reset":
            # One new password without the current one, within RESET_TTL.
            key = secrets.token_urlsafe(24)
            with self._lock:
                self._resets[self._h(key)] = (uid, time.time() + DISCORD_RESET_TTL)
            out["reset"] = key
        return out

    def take_reset(self, key: str, user_id: int, use: bool = True) -> bool:
        """Whether a password-reset key from a reset sign-in is this account's and still good;
        `use` spends it."""
        with self._lock:
            now = time.time()
            for k in [k for k, (_, until) in self._resets.items() if until < now]:
                del self._resets[k]
            hit = self._resets.get(self._h(key or ""))
            if not hit or hit[0] != user_id:
                return False
            if use:
                del self._resets[self._h(key)]
            return True


DISCORD_PAGE_STYLE = """
  body { margin: 0; min-height: 100vh; display: grid; place-items: center; background: #f5f5f2; color: #111;
         font: 400 16px/1.5 "Segoe UI", system-ui, sans-serif; }
  main { max-width: 520px; padding: 40px 24px; }
  .line { height: 8px; width: 120px; margin-bottom: 28px; }
  h1 { font-size: 44px; line-height: 1; letter-spacing: -.04em; margin: 0 0 16px; font-weight: 800; }
  p { margin: 0 0 12px; color: #4a4a47; }
  .who { display: flex; align-items: center; gap: 12px; margin: 22px 0; font-weight: 700; font-size: 18px; }
  .who img { width: 48px; height: 48px; border-radius: 50%; }
  .code { font: 800 34px/1 ui-monospace, Consolas, monospace; letter-spacing: .08em; margin: 6px 0 18px; }
  .warn { color: #c8102e; font-weight: 600; }
  .row { display: flex; gap: 10px; margin-top: 26px; }
  button { font: inherit; font-weight: 700; border: 0; border-radius: 999px; padding: 12px 22px; cursor: pointer; }
  .yes { background: #c8102e; color: #fff; }
  .no { background: transparent; color: #111; box-shadow: inset 0 0 0 1.5px rgba(17,17,17,.3); }
"""


def discord_page(ok: bool, message: str) -> bytes:
    """The browser tab after Discord: what happened, in the site's look."""
    color = "#137a4b" if ok else "#c8102e"
    title = "You're in" if ok else "Discord sign-in failed"
    return f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>RinkSide - Discord</title><style>{DISCORD_PAGE_STYLE}</style></head>
<body><main><div class="line" style="background:{color}"></div><h1>{html.escape(title)}</h1>
<p>{html.escape(message)}</p></main></body></html>
""".encode()


def discord_confirm_page(state: str, mode: str, profile: dict, code: str) -> bytes:
    """Asks the player to confirm, with the code their launcher shows."""
    title = {"link": "Link this Discord account?", "reset": "Reset your RinkSide password?"}.get(mode, "Sign in to RinkSide?")
    action = {"link": "link it to your RinkSide account",
              "reset": "sign in and set a new password"}.get(mode, "sign in to RinkSide")
    return f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>RinkSide - Discord</title><style>{DISCORD_PAGE_STYLE}</style></head>
<body><main><div class="line" style="background:#0033a0"></div><h1>{html.escape(title)}</h1>
<div class="who"><img src="{html.escape(profile["avatar"])}" alt="">{html.escape(profile["name"])}</div>
<p>RinkSide (the launcher, or the RinkSide website) is showing a code where you started. Continue only if it's this same code:</p>
<p class="code">{html.escape(code)}</p>
<p class="warn">If someone sent you this link, don't continue: they would get into your account.</p>
<form method="post" action="/auth/discord">
<input type="hidden" name="state" value="{html.escape(state)}">
<div class="row"><button class="yes" name="answer" value="yes">Yes, {html.escape(action)}</button>
<button class="no" name="answer" value="no">Cancel</button></div>
</form></main></body></html>
""".encode()

# --------------------------------------------------------------------------
# Share cards: a player's profile link previews with a picture of the profile's top
# --------------------------------------------------------------------------

try:  # optional (python3-pil): without it, profile links preview with the site's own picture
    from PIL import Image, ImageDraw, ImageFilter, ImageFont
except ImportError:
    Image = None

CARD_W, CARD_H = 1200, 630
CARD_PAD = 64
# The website's dark theme (index.html): the name tags' colours and glows are made for it.
CARD_THEME = {"ground": 0x0E0E0D, "ground2": 0x171716, "ink": 0xF2F2EE, "ink2": 0xB4B4AD, "ink3": 0x828279}
CARD_RANKS = {"Rookie": 0xA6B8CC, "Prospect": 0x66D6AD, "Starter": 0x66B8FF, "All-Star": 0xC294F5,
              "Hall of Fame": 0xF0BF59}
CARD_CACHE = 512                # players' cards kept drawn
CARD_AVATARS = 256              # Discord pictures kept downloaded
CARD_RETRY = 10 * 60           # a Discord picture that failed to download is tried again after this


def _rgb(c: int, alpha: int = 255) -> tuple:
    return (c >> 16 & 255, c >> 8 & 255, c & 255, alpha)


def _mix(c: int, over: int, amount: float) -> tuple:
    """`amount` of colour `c` over `over`, as the site's color-mix() tints."""
    a, b = _rgb(c), _rgb(over)
    return tuple(round(a[i] * amount + b[i] * (1 - amount)) for i in range(3)) + (255,)


class PlayerCards:
    """The 1200x630 picture a profile link shows when shared (Discord, iMessage, X): the
    top of the player's profile - rank badge and picture, name, rank, rating and stats -
    drawn with Pillow in the website's look. Cards are kept until the player's numbers
    change."""

    def __init__(self, records: Records, site: str | None = None):
        self.records = records
        self.site = (site or "").rstrip("/")
        self.enabled = Image is not None
        self._lock = threading.Lock()
        # name -> (version, PNG, drawn at, picture missing); url -> (picture or None, fetched at)
        self._cards: collections.OrderedDict[str, tuple[str, bytes, float, bool]] = collections.OrderedDict()
        self._avatars: collections.OrderedDict[str, tuple[bytes | None, float]] = collections.OrderedDict()
        self._fonts: dict = {}
        # Cards drawn at once: anyone may ask for any player's, and past CARD_CACHE names every
        # ask draws, so drawing never takes more of the process than this.
        self._drawing = threading.BoundedSemaphore(2)

    @staticmethod
    def version(p: dict) -> str:
        """Changes whenever the card would: the image address carries it, so a shared link
        never shows an old card from a cache."""
        keep = {k: p.get(k) for k in ("username", "rating", "rank", "placement", "role", "avatar", "games",
                                      "wins", "losses", "draws", "goals_for", "goals_against", "joined")}
        return hashlib.sha256(json.dumps(keep, sort_keys=True).encode()).hexdigest()[:12]

    @staticmethod
    def summary(p: dict) -> tuple[str, str]:
        """(title, description) for a profile link's preview text."""
        record = f"{p['wins']}-{p['losses']}" + (f"-{p['draws']}" if p["draws"] else "")
        games = f"{p['games']} {'game' if p['games'] == 1 else 'games'}"
        if p["rank"] == UNRANKED:
            pl = p["placement"]
            standing = f"In placement, {pl['played']} of {pl['required']} ranked games played."
        else:
            standing = f"{p['rank']}, {p['rating']} rating."
        played = f" {record} over {games}, {round(100 * p['wins'] / p['games'])}% won." if p["games"] else ""
        return f"{p['username']} on RinkSide", standing + played + " NHL Legacy online, on your PC."

    def png(self, username: str) -> bytes:
        """The player's card; ApiError 404 for no such player (or no Pillow)."""
        if not self.enabled:
            raise ApiError(404, "not found")
        p = self.records.player(username)
        key, ver = p["username"].lower(), self.version(p)
        now = time.time()
        with self._lock:
            hit = self._cards.get(key)
            if hit and hit[0] == ver and not (hit[3] and now - hit[2] > CARD_RETRY):
                self._cards.move_to_end(key)
                return hit[1]
        if not self._drawing.acquire(timeout=10):
            raise ApiError(503, "busy; try again in a minute")
        try:
            picture = self._avatar(p.get("avatar") or "")
            raw = self.draw(p, picture)
        finally:
            self._drawing.release()
        with self._lock:
            self._cards[key] = (ver, raw, now, bool(p.get("avatar")) and picture is None)
            self._cards.move_to_end(key)
            while len(self._cards) > CARD_CACHE:
                self._cards.popitem(last=False)
        return raw

    def _avatar(self, url: str):
        """The player's Discord picture as an image, or None (none, or it won't load)."""
        if not url.startswith("https://cdn.discordapp.com/"):
            return None
        with self._lock:
            raw, when = self._avatars.get(url, (b"", 0.0))
        if raw == b"" or (raw is None and time.time() - when > CARD_RETRY):
            try:
                req = urllib.request.Request(url, headers={"User-Agent": "RinkSide (share cards)"})
                with urllib.request.urlopen(req, timeout=4) as r:
                    raw = r.read(4 * 1024 * 1024)
            except (urllib.error.URLError, OSError, ValueError):
                raw = None
            with self._lock:
                self._avatars[url] = (raw, time.time())
                while len(self._avatars) > CARD_AVATARS:
                    self._avatars.popitem(last=False)
        if not raw:
            return None
        try:

            return Image.open(io.BytesIO(raw)).convert("RGBA")
        except Exception:  # not a picture Pillow can read
            return None

    def _font(self, weight: str, size: int):
        key = (weight, size)
        if key not in self._fonts:
            self._fonts[key] = ImageFont.truetype(str(WEB_ROOT / "fonts" / f"Archivo-{weight}.ttf"), size)
        return self._fonts[key]

    @staticmethod
    def _text(draw, x: float, y: float, s: str, font, fill, tracking: float = 0, anchor: str = "ls") -> float:
        """Draws `s` with the site's tight letter-spacing (`tracking` em) from its left
        (anchor l...) or right (r...) edge; returns its width."""
        step = tracking * font.size
        width = font.getlength(s) + step * max(len(s) - 1, 0)
        left = x - width if anchor[0] == "r" else x
        if not step:
            draw.text((left, y), s, font=font, fill=fill, anchor="l" + anchor[1])
            return width
        for i, ch in enumerate(s):  # each letter where the kerned run puts it, pulled in
            draw.text((left + font.getlength(s[:i]) + step * i, y), ch, font=font, fill=fill, anchor="l" + anchor[1])
        return width

    @staticmethod
    def _circle(img, size: int):
        """`img` cut to a smooth circle `size` across."""
        w, h = img.size
        side = min(w, h)
        img = img.crop(((w - side) // 2, (h - side) // 2, (w + side) // 2, (h + side) // 2))
        img = img.resize((size, size), Image.LANCZOS)
        mask = Image.new("L", (size * 4, size * 4), 0)
        ImageDraw.Draw(mask).ellipse((0, 0, size * 4 - 1, size * 4 - 1), fill=255)
        mask = mask.resize((size, size), Image.LANCZOS)
        out = Image.new("RGBA", (size, size), (0, 0, 0, 0))
        out.paste(img, (0, 0), Image.composite(img.getchannel("A"), Image.new("L", (size, size), 0), mask))
        return out

    def _disc(self, size: int, fill) -> "Image.Image":
        big = Image.new("RGBA", (size * 4, size * 4), (0, 0, 0, 0))
        ImageDraw.Draw(big).ellipse((0, 0, size * 4 - 1, size * 4 - 1), fill=fill)
        return big.resize((size, size), Image.LANCZOS)

    def draw(self, p: dict, avatar=None) -> bytes:
        t = CARD_THEME
        ground = _rgb(t["ground"])
        img = Image.new("RGBA", (CARD_W, CARD_H), ground)
        d = ImageDraw.Draw(img)
        placed = p["rank"] != UNRANKED
        rank_c = CARD_RANKS.get(p["rank"], t["ink2"])
        right = CARD_W - CARD_PAD

        # Top: the RinkSide mark and the site's address.
        logo = Image.open(WEB_ROOT / "rinkside.png").convert("RGBA").resize((44, 44), Image.LANCZOS)
        img.alpha_composite(logo, (CARD_PAD, 44))
        self._text(d, CARD_PAD + 56, 66, "RinkSide", self._font("ExtraBold", 30), _rgb(t["ink"]), -0.03, "lm")
        host = urllib.parse.urlsplit(self.site).netloc if self.site else ""
        if host:
            self._text(d, right, 66, host, self._font("Medium", 22), _rgb(t["ink3"]), 0, "rm")

        # The head: badge (rank picture, theirs on its corner; before placement, theirs alone).
        top, badge = 150, 176
        if placed:
            mark = Image.open(WEB_ROOT / "ranks" / f"{p['rank'].lower().replace(' ', '-')}.png").convert("RGBA")
            img.alpha_composite(mark.resize((badge, badge), Image.LANCZOS), (CARD_PAD, top))
            if avatar is not None:
                corner, ring = 68, 5
                cx, cy = CARD_PAD + badge - corner + 10, top + badge - corner + 4
                img.alpha_composite(self._disc(corner + ring * 2, ground), (cx - ring, cy - ring))
                img.alpha_composite(self._circle(avatar, corner), (cx, cy))
        else:
            size = 156
            ax, ay = CARD_PAD + (badge - size) // 2, top + (badge - size) // 2
            if avatar is not None:
                img.alpha_composite(self._circle(avatar, size), (ax, ay))
            else:
                img.alpha_composite(self._disc(size, _rgb(t["ink"])), (ax, ay))
                d.text((ax + size / 2, ay + size / 2), (p["username"] or "?")[0].upper(),
                       font=self._font("ExtraBold", 70), fill=ground, anchor="mm")

        # Rating (or placement progress), right.
        big = f"{p['rating']}" if placed else f"{p['placement']['played']}/{p['placement']['required']}"
        rating_w = self._text(d, right, top + 112, big, self._font("ExtraBold", 136),
                              _rgb(rank_c if placed else t["ink"]), -0.04, "rs")
        self._text(d, right, top + 148, "Rating" if placed else "Placement games", self._font("Bold", 22),
                   _rgb(t["ink3"]), 0, "rs")

        # Name: the server's name tag colour and glow, as on the profile and in the game.
        nx = CARD_PAD + badge + 40
        room = right - rating_w - 48 - nx
        name, size = p["username"], 104
        while size > 44 and self._font("ExtraBold", size).getlength(name) * 0.95 > room:
            size -= 4
        font = self._font("ExtraBold", size)
        while len(name) > 1 and font.getlength(name) * 0.95 > room:
            name = name[:-2] + "…"
        tag = p.get("tag") or {}
        colour = tag.get("color") if tag.get("color") not in (None, 0xFFFFFF) else t["ink"]
        base = top + 98
        if tag.get("glow") is not None and colour != t["ink"]:
            glow = Image.new("RGBA", img.size, (0, 0, 0, 0))
            self._text(ImageDraw.Draw(glow), nx, base, name, font, _rgb(tag["glow"]), -0.05)
            img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(12)))
            d = ImageDraw.Draw(img)
        self._text(d, nx, base, name, font, _rgb(colour), -0.05)

        # Under the name: role and rank chips, then how long they've played.
        x, chip_y, chip_h = nx, base + 30, 42
        chips = []
        if p.get("role"):
            chips.append((p["role"], tag.get("color") or 0x888888))
        chips.append((p["rank"] if placed else f"Placement {p['placement']['played']}/{p['placement']['required']}",
                      rank_c if placed else t["ink2"]))
        cf = self._font("ExtraBold", 20)
        for label, c in chips:
            w = cf.getlength(label) + 36
            d.rounded_rectangle((x, chip_y, x + w, chip_y + chip_h), radius=chip_h // 2, fill=_mix(c, t["ground"], 0.14))
            d.text((x + w / 2, chip_y + chip_h / 2), label, font=cf, fill=_rgb(c), anchor="mm")
            x += w + 14
        since = time.strftime("%B %Y", time.gmtime(p["joined"]))
        d.text((x + 2, chip_y + chip_h / 2), f"On RinkSide since {since}", font=self._font("Medium", 21),
               fill=_rgb(t["ink2"]), anchor="lm")

        # The stats row.
        pct = round(100 * p["wins"] / p["games"]) if p["games"] else 0
        stats = [("Record", f"{p['wins']}-{p['losses']}" + (f"-{p['draws']}" if p["draws"] else "")),
                 ("Games", str(p["games"])), ("Win rate", f"{pct}%"),
                 ("Goals for:against", f"{p['goals_for']}:{p['goals_against']}")]
        gap, box_top, box_bottom = 16, 404, CARD_H - CARD_PAD
        box_w = (CARD_W - 2 * CARD_PAD - gap * 3) / 4
        vs = 62  # one size for every number, the largest that fits them all
        while vs > 34 and max(self._font("ExtraBold", vs).getlength(v) for _, v in stats) > box_w - 56:
            vs -= 4
        vf = self._font("ExtraBold", vs)
        for i, (label, value) in enumerate(stats):
            bx = CARD_PAD + i * (box_w + gap)
            d.rounded_rectangle((bx, box_top, bx + box_w, box_bottom), radius=24, fill=_rgb(t["ground2"]))
            d.text((bx + 28, box_top + 44), label, font=self._font("Bold", 22), fill=_rgb(t["ink2"]), anchor="ls")
            self._text(d, bx + 28, box_bottom - 34, value, vf, _rgb(t["ink"]), -0.03)


        out = io.BytesIO()
        img.convert("RGB").save(out, "PNG", optimize=True)
        return out.getvalue()


# --------------------------------------------------------------------------
# Admin dashboard (/admin on the website)
# --------------------------------------------------------------------------

HTTP_POLL = 0.5                  # serve_forever's shutdown latency (the tests lower it)
SAMPLE_EVERY = 60                # seconds between samples of who's online
SAMPLES_KEPT = 90 * 24 * 3600    # how long the samples are kept
MATCH_STATUSES = ("playing", "reported", "confirmed", "disputed", "voided")
ADMIN_MATCH_COLS = MATCH_COLS + ("resolved_at", "host_elo_change", "guest_elo_change", "forfeit_by")


# --- Moderation: bans (by account and by machine) and chat / voice mutes ----------------------
#
# The launcher sends a hardware ID with every request (X-RinkSide-Hwid, built in
# launcher/core/src/hwid.rs): "v1;tpm=<hash>;smb=<hash>;dsk=<hash>;mac=<hash>",
# each a 128-bit hash (32 hex digits) of one part of the machine, read from the hardware, not from
# the registry: the TPM's endorsement key, the SMBIOS system UUID and serials, the boot disk's
# serial and the network adapters' burned-in addresses. Parts a machine lacks are left out.
# Two machines are one when the weights of the parts they share add up to HWID_MATCH, so changing
# one part (a new network card, a spoofed disk serial) does not get round a ban.
HWID_HEADER = "X-RinkSide-Hwid"
HWID_WEIGHTS = {"tpm": 3, "smb": 2, "dsk": 2, "mac": 1}
HWID_MATCH = 3
# A part hash on more accounts than this is a generic value (a VM image, an OEM default the
# launcher did not know), not one machine: it never counts.
HWID_SHARED_MAX = 8
SANCTION_KINDS = ("ban", "chat", "voice")
SANCTION_MAX_MINUTES = 10 * 365 * 24 * 60
SANCTION_COLS = ("id", "kind", "hwid", "reason", "created", "until", "admin", "linked_to", "lifted", "lifted_by")


def parse_hwid(text: str | None) -> dict[str, str]:
    """The parts of an X-RinkSide-Hwid header ({kind: hash}); {} when it is absent or not v1.
    Unknown kinds and malformed hashes are dropped, not refused (a newer launcher may send more)."""
    if not text or len(text) > 512:
        return {}
    fields = text.strip().split(";")
    if fields[0] != "v1":
        return {}
    out = {}
    for field in fields[1:]:
        kind, _, value = field.partition("=")
        if kind in HWID_WEIGHTS and re.fullmatch(r"[0-9a-f]{32}", value):
            out[kind] = value
    return out


def _until_text(until: float | None) -> str:
    return time.strftime("%Y-%m-%d %H:%M UTC", time.gmtime(until)) if until else ""


class Moderation:
    """Admins' bans and mutes. A ban ends the account's sign-ins and refuses new ones, its game
    tickets and its Blaze sign-in, and mutes it everywhere; a hardware ban also refuses every
    account on the same machine (and bans it along: "linked"). A chat mute keeps the account
    out of the menus' chat (/api/chat) and the game chat (Blaze, through the presence reply); a
    voice mute keeps its voice off the tunnel. Each lasts until a time or until lifted; history
    is kept. Shares the accounts database and lock."""

    def __init__(self, accounts: "Accounts"):
        self.accounts = accounts
        self._db, self._lock = accounts._db, accounts._lock
        self.listeners: list = []  # called with the voice-muted account ids after each change
        # The admins' Discord ids (AdminList.ids): an admin is never banned along with another
        # account on the same machine (an admin who signed in on a player's computer, or tested
        # with an alt on their own), only by a ban of their own account.
        self.admin_ids = lambda: frozenset()
        self._state: dict = {"ban": {}, "chat": {}, "voice": {}}  # kind -> {user id: lower name}
        self._next_expiry = float("inf")
        self._refreshed_at = 0.0
        with self._lock, self._db:
            self._db.executescript(
                """
                CREATE TABLE IF NOT EXISTS sanctions (
                    id INTEGER PRIMARY KEY,
                    user_id INTEGER NOT NULL REFERENCES users(id),
                    kind TEXT NOT NULL,
                    hwid INTEGER NOT NULL DEFAULT 0,
                    reason TEXT NOT NULL DEFAULT '',
                    created REAL NOT NULL,
                    until REAL,
                    admin TEXT NOT NULL,
                    linked_to INTEGER,
                    lifted REAL,
                    lifted_by TEXT
                );
                CREATE INDEX IF NOT EXISTS sanctions_user ON sanctions(user_id, kind);
                CREATE TABLE IF NOT EXISTS hwids (
                    user_id INTEGER NOT NULL REFERENCES users(id),
                    kind TEXT NOT NULL,
                    hash TEXT NOT NULL,
                    first_seen REAL NOT NULL,
                    last_seen REAL NOT NULL,
                    PRIMARY KEY (user_id, kind, hash)
                );
                CREATE INDEX IF NOT EXISTS hwids_hash ON hwids(kind, hash);
                """
            )
        self.refresh()

    # -- what is in force -----------------------------------------------------------------------
    def refresh(self) -> None:
        """Reloads the sanctions in force (after a change, a rename, or one running out)."""
        now = time.time()
        with self._lock:
            rows = self._db.execute(
                "SELECT s.kind, s.user_id, u.username, s.until FROM sanctions s JOIN users u ON u.id = s.user_id "
                "WHERE s.lifted IS NULL AND (s.until IS NULL OR s.until > ?)", (now,)).fetchall()
        state: dict = {"ban": {}, "chat": {}, "voice": {}}
        next_expiry = float("inf")
        for kind, uid, name, until in rows:
            if kind in state:
                state[kind][uid] = name.lower()
            if until:
                next_expiry = min(next_expiry, until)
        self._state, self._next_expiry, self._refreshed_at = state, next_expiry, now
        voice = frozenset(state["voice"]) | frozenset(state["ban"])
        for listener in self.listeners:
            listener(voice)

    def _current(self) -> dict:
        # Also refresh on a short TTL, not only at the next expiry: a lift made
        # outside this process (the CLI writes the database directly) must
        # reach banned_names() and the player list, not just the DB-backed
        # moderation page. A no-end ban has no expiry, so expiry alone never
        # refreshed it.
        if time.time() >= self._next_expiry or time.time() - self._refreshed_at >= 5.0:
            self.refresh()
        return self._state

    def banned(self, user_id: int) -> bool:
        return user_id in self._current()["ban"]

    def chat_muted(self, user_id: int) -> bool:
        st = self._current()
        return user_id in st["chat"] or user_id in st["ban"]

    def voice_muted_ids(self) -> frozenset[int]:
        st = self._current()
        return frozenset(st["voice"]) | frozenset(st["ban"])

    def chat_muted_names(self) -> list[str]:
        st = self._current()
        return sorted(set(st["chat"].values()) | set(st["ban"].values()))

    def banned_names(self) -> list[str]:
        return sorted(self._current()["ban"].values())

    def _active_locked(self, user_id: int, kind: str):
        return self._db.execute(
            "SELECT " + ", ".join(SANCTION_COLS) + " FROM sanctions WHERE user_id = ? AND kind = ? AND lifted IS NULL "
            "AND (until IS NULL OR until > ?) ORDER BY id DESC LIMIT 1", (user_id, kind, time.time())).fetchone()

    @staticmethod
    def ban_message(reason: str, until: float | None, what: str = "account") -> str:
        text = f"This {what} is banned until {_until_text(until)}." if until else f"This {what} is banned."
        return text + (f" Reason: {reason}" if reason else "")

    def chat_refusal(self, user_id: int) -> ApiError | None:
        """The error for a chat line from a muted account, else None."""
        if not self.chat_muted(user_id):
            return None
        with self._lock:
            row = self._active_locked(user_id, "chat") or self._active_locked(user_id, "ban")
        until = row[5] if row else None
        return ApiError(403, f"You are muted in chat until {_until_text(until)}." if until
                        else "You are muted in chat.")

    # -- the machine ---------------------------------------------------------------------------
    def record(self, user_id: int, parts: dict[str, str]) -> None:
        if not parts:
            return
        now = time.time()
        with self._lock, self._db:
            for kind, value in parts.items():
                self._db.execute(
                    "INSERT INTO hwids (user_id, kind, hash, first_seen, last_seen) VALUES (?, ?, ?, ?, ?) "
                    "ON CONFLICT (user_id, kind, hash) DO UPDATE SET last_seen = excluded.last_seen",
                    (user_id, kind, value, now, now))

    def _sharing_locked(self, parts: dict[str, str], exclude: int = 0) -> dict[int, int]:
        """{user id: score} of the other accounts seen on a machine with these parts, by the
        weights of the parts they share; generic part hashes (HWID_SHARED_MAX) count nothing."""
        scores: dict[int, int] = {}
        for kind, value in parts.items():
            users = [r[0] for r in self._db.execute(
                "SELECT DISTINCT user_id FROM hwids WHERE kind = ? AND hash = ?", (kind, value))]
            if len(users) > HWID_SHARED_MAX:
                continue
            for uid in users:
                if uid != exclude:
                    scores[uid] = scores.get(uid, 0) + HWID_WEIGHTS[kind]
        return scores

    def _parts_locked(self, user_id: int) -> dict[str, set[str]]:
        out: dict[str, set[str]] = {}
        for kind, value in self._db.execute("SELECT kind, hash FROM hwids WHERE user_id = ?", (user_id,)):
            out.setdefault(kind, set()).add(value)
        return out

    def _linked_locked(self, user_id: int) -> dict[int, int]:
        """{user id: score} of the accounts on one of this account's machines (HWID_MATCH)."""
        scores: dict[int, int] = {}
        for kind, values in self._parts_locked(user_id).items():
            seen: set[int] = set()
            for value in values:
                users = [r[0] for r in self._db.execute(
                    "SELECT DISTINCT user_id FROM hwids WHERE kind = ? AND hash = ?", (kind, value))]
                if len(users) <= HWID_SHARED_MAX:
                    seen.update(u for u in users if u != user_id)
            for uid in seen:  # a kind counts once, however many of its hashes match
                scores[uid] = scores.get(uid, 0) + HWID_WEIGHTS[kind]
        return {u: s for u, s in scores.items() if s >= HWID_MATCH}

    def _is_admin_locked(self, user_id: int) -> bool:
        row = self._db.execute("SELECT discord_id FROM users WHERE id = ?", (user_id,)).fetchone()
        return bool(row and row[0] and row[0] in self.admin_ids())

    def _hardware_ban_locked(self, parts: dict[str, str], exclude: int = 0):
        """The hardware ban in force on a machine with these parts: (sanction row, banned user's
        name), else None."""
        now = time.time()
        for uid, score in sorted(self._sharing_locked(parts, exclude).items(), key=lambda kv: -kv[1]):
            if score < HWID_MATCH:
                continue
            row = self._db.execute(
                "SELECT s.id, s.reason, s.until, u.username FROM sanctions s JOIN users u ON u.id = s.user_id "
                "WHERE s.user_id = ? AND s.kind = 'ban' AND s.hwid != 0 AND s.lifted IS NULL "
                "AND (s.until IS NULL OR s.until > ?) ORDER BY s.id DESC LIMIT 1", (uid, now)).fetchone()
            if row:
                return row
        return None

    # -- the gates -----------------------------------------------------------------------------
    def check_machine(self, parts: dict[str, str], require: bool) -> None:
        """Before an account is made: refuses a banned machine (and, with --require-hwid, none)."""
        if require and not parts:
            raise ApiError(403, "Update RinkSide to sign in: this server needs the newest launcher.")
        if not parts:
            return
        with self._lock:
            hit = self._hardware_ban_locked(parts)
        if hit:
            log.info("moderation: sign-up refused on a machine banned with %s", hit[3])
            raise ApiError(403, self.ban_message(hit[1], hit[2], "computer"))

    def admit(self, user_id: int, parts: dict[str, str], require: bool) -> None:
        """A sign-in or game ticket for an account: records the machine, then refuses a banned
        account, or a machine under a hardware ban (banning this account along with it)."""
        if require and not parts:
            raise ApiError(403, "Update RinkSide to sign in: this server needs the newest launcher.")
        self.record(user_id, parts)
        with self._lock, self._db:
            row = self._active_locked(user_id, "ban")
            if row:
                raise ApiError(403, self.ban_message(row[3], row[5]))
            hit = self._hardware_ban_locked(parts, exclude=user_id) if parts else None
            if not hit or self._is_admin_locked(user_id):
                return
            sid, reason, until, source = hit
            self._db.execute(
                "INSERT INTO sanctions (user_id, kind, hwid, reason, created, until, admin, linked_to) "
                "VALUES (?, 'ban', 1, ?, ?, ?, 'RinkSide', ?)", (user_id, reason, time.time(), until, sid))
            name = self._db.execute("SELECT username FROM users WHERE id = ?", (user_id,)).fetchone()
        log.info("moderation: %s banned: signed in on a machine banned with %s", name[0] if name else user_id, source)
        self.accounts.end_sessions(user_id)
        self.refresh()
        raise ApiError(403, self.ban_message(reason, until))

    # -- the admins' actions -------------------------------------------------------------------
    @staticmethod
    def _until(minutes) -> float | None:
        if minutes is None or minutes == 0:
            return None
        if isinstance(minutes, bool) or not isinstance(minutes, (int, float)) or not 0 < minutes <= SANCTION_MAX_MINUTES:
            raise ApiError(400, f"minutes must be 1 to {SANCTION_MAX_MINUTES}, or 0 / null for no end")
        return time.time() + minutes * 60

    @staticmethod
    def _reason(reason) -> str:
        if reason is not None and not isinstance(reason, str):
            raise ApiError(400, "reason must be text")
        return "".join(c for c in (reason or "") if c.isprintable()).strip()[:200]

    def _user_locked(self, name: str) -> tuple[int, str]:
        row = self.accounts._resolve_locked(name)
        if not row:
            raise ApiError(404, "no such player")
        return row

    def _lift_locked(self, user_id: int, kind: str, admin: str, now: float) -> int:
        cur = self._db.execute(
            "UPDATE sanctions SET lifted = ?, lifted_by = ? WHERE user_id = ? AND kind = ? AND lifted IS NULL "
            "AND (until IS NULL OR until > ?)", (now, admin, user_id, kind, now))
        return cur.rowcount

    def ban(self, name: str, minutes, reason, hwid: bool, admin: str) -> dict:
        """Bans an account (a ban in force is replaced); with `hwid` its machines too, and every
        other account seen on them. Returns {"username", "until", "linked": [names]}."""
        until, reason = self._until(minutes), self._reason(reason)
        if not isinstance(hwid, bool):
            raise ApiError(400, "hwid must be true or false")
        now = time.time()
        with self._lock, self._db:
            uid, username = self._user_locked(name)
            self._lift_locked(uid, "ban", admin, now)
            sid = self._db.execute(
                "INSERT INTO sanctions (user_id, kind, hwid, reason, created, until, admin) VALUES (?, 'ban', ?, ?, ?, ?, ?)",
                (uid, int(hwid), reason, now, until, admin)).lastrowid
            linked: list[tuple[int, str]] = []
            if hwid:
                for other in self._linked_locked(uid):
                    if self._active_locked(other, "ban") or self._is_admin_locked(other):
                        continue  # banned already (that ban stays as it is), or an admin
                    self._db.execute(
                        "INSERT INTO sanctions (user_id, kind, hwid, reason, created, until, admin, linked_to) "
                        "VALUES (?, 'ban', 1, ?, ?, ?, ?, ?)", (other, reason, now, until, admin, sid))
                    row = self._db.execute("SELECT username FROM users WHERE id = ?", (other,)).fetchone()
                    linked.append((other, row[0] if row else str(other)))
        for user in [uid] + [u for u, _ in linked]:
            self.accounts.end_sessions(user)
        self.refresh()
        return {"username": username, "until": until, "linked": sorted((n for _, n in linked), key=str.lower)}

    def unban(self, name: str, admin: str) -> dict:
        """Lifts an account's ban and the bans that followed from it on other accounts."""
        now = time.time()
        with self._lock, self._db:
            uid, username = self._user_locked(name)
            ids = [r[0] for r in self._db.execute(
                "SELECT id FROM sanctions WHERE user_id = ? AND kind = 'ban' AND lifted IS NULL "
                "AND (until IS NULL OR until > ?)", (uid, now))]
            if not ids:
                raise ApiError(400, f"{username} is not banned")
            linked = [r[0] for r in self._db.execute(
                "SELECT u.username FROM sanctions s JOIN users u ON u.id = s.user_id WHERE s.linked_to IN (%s) "
                "AND s.lifted IS NULL AND (s.until IS NULL OR s.until > ?)" % ",".join("?" * len(ids)), ids + [now])]
            self._db.execute("UPDATE sanctions SET lifted = ?, lifted_by = ? WHERE linked_to IN (%s) AND lifted IS NULL"
                             % ",".join("?" * len(ids)), [now, admin] + ids)
            self._lift_locked(uid, "ban", admin, now)
        self.refresh()
        return {"username": username, "linked": sorted(linked, key=str.lower)}

    def mute(self, name: str, chat, voice, minutes, reason, admin: str) -> dict:
        """Mutes an account's chat, voice or both (a mute of that kind in force is replaced)."""
        if not isinstance(chat, bool) or not isinstance(voice, bool) or not (chat or voice):
            raise ApiError(400, "say chat, voice or both (true / false)")
        until, reason = self._until(minutes), self._reason(reason)
        now = time.time()
        with self._lock, self._db:
            uid, username = self._user_locked(name)
            for kind in [k for k, on in (("chat", chat), ("voice", voice)) if on]:
                self._lift_locked(uid, kind, admin, now)
                self._db.execute(
                    "INSERT INTO sanctions (user_id, kind, reason, created, until, admin) VALUES (?, ?, ?, ?, ?, ?)",
                    (uid, kind, reason, now, until, admin))
        self.refresh()
        return {"username": username, "chat": chat, "voice": voice, "until": until}

    def unmute(self, name: str, chat, voice, admin: str) -> dict:
        if not isinstance(chat, bool) or not isinstance(voice, bool) or not (chat or voice):
            raise ApiError(400, "say chat, voice or both (true / false)")
        now = time.time()
        with self._lock, self._db:
            uid, username = self._user_locked(name)
            lifted = sum(self._lift_locked(uid, kind, admin, now) for kind, on in (("chat", chat), ("voice", voice)) if on)
        if not lifted:
            raise ApiError(400, f"{username} is not muted")
        self.refresh()
        return {"username": username, "chat": chat, "voice": voice}

    # -- what admins see -----------------------------------------------------------------------
    def player(self, name: str) -> dict:
        """One account's sanctions in force, its history and the accounts on its machines."""
        now = time.time()
        with self._lock:
            uid, username = self._user_locked(name)
            rows = self._db.execute("SELECT " + ", ".join(SANCTION_COLS) + " FROM sanctions WHERE user_id = ? "
                                    "ORDER BY id DESC LIMIT 100", (uid,)).fetchall()
            linked = self._linked_locked(uid)
            names = {u: n for u, n in self._db.execute(
                "SELECT id, username FROM users WHERE id IN (%s)" % ",".join("?" * len(linked)), list(linked))} \
                if linked else {}
            machines = self._db.execute("SELECT COUNT(DISTINCT kind || hash), MAX(last_seen) FROM hwids WHERE user_id = ?",
                                        (uid,)).fetchone()
        history = []
        active = {"ban": None, "chat": None, "voice": None}
        for r in rows:
            s = dict(zip(SANCTION_COLS, r))
            s["hwid"] = bool(s["hwid"])
            s["active"] = s["lifted"] is None and (s["until"] is None or s["until"] > now)
            if s["active"] and s["kind"] in active and active[s["kind"]] is None:
                active[s["kind"]] = s
            history.append(s)
        return {"username": username, "active": active, "history": history,
                "linked": sorted(({"username": names.get(u, str(u)), "score": sc, "banned": u in self._state["ban"]}
                                  for u, sc in linked.items()), key=lambda d: d["username"].lower()),
                "hardware_parts": machines[0], "hardware_seen": machines[1]}

    def summary(self) -> dict:
        """{lower name: {"ban", "chat", "voice"}} of every account with a sanction in force."""
        st = self._current()
        out: dict[str, dict] = {}
        for kind in SANCTION_KINDS:
            for name in st[kind].values():
                out.setdefault(name, {"ban": False, "chat": False, "voice": False})[kind] = True
        return out



class AdminList:
    """The Discord ids allowed into the admin dashboard: a file, one id per line ('#' starts
    a comment), read again whenever it changes, so admins are added or removed without a
    restart. No file, no admins."""

    def __init__(self, path: str | None):
        self.path = pathlib.Path(path) if path else None
        self._ids: frozenset[str] = frozenset()
        self._stamp: float | None = None
        self._lock = threading.Lock()

    def ids(self) -> frozenset[str]:
        if not self.path:
            return frozenset()
        try:
            stamp = self.path.stat().st_mtime
        except OSError:
            return frozenset()
        with self._lock:
            if stamp != self._stamp:
                ids = set()
                for line in self.path.read_text(encoding="utf-8", errors="replace").splitlines():
                    line = line.split("#", 1)[0].strip()
                    if line.isdigit():
                        ids.add(line)
                self._ids, self._stamp = frozenset(ids), stamp
            return self._ids


class AdminDashboard:
    """What the admin dashboard reads and changes: who's online now and over time, the
    accounts, every match (scores can be changed, matches voided; ratings are then counted
    again from the whole history), and a log of what admins changed. Only accounts whose
    linked Discord id is in the admins file get in."""

    def __init__(self, accounts: "Accounts", records: "Records", presence: "Presence",
                 tunnel: "Tunnel | None", admins_file: str | None, restart: "RestartWarning | None" = None,
                 friends: "Friends | None" = None, moderation: "Moderation | None" = None):
        self.accounts, self.records, self.presence, self.tunnel = accounts, records, presence, tunnel
        self.friends = friends
        self.moderation = moderation or Moderation(accounts)
        self.restart = restart or RestartWarning(None)
        self.admins = AdminList(admins_file)
        self.moderation.admin_ids = self.admins.ids
        self._db, self._lock = accounts._db, accounts._lock
        self._pruned = 0.0
        with self._lock, self._db:
            self._db.executescript(
                """
                CREATE TABLE IF NOT EXISTS online_samples (
                    t REAL PRIMARY KEY,
                    online INTEGER NOT NULL,
                    in_game INTEGER NOT NULL,
                    games INTEGER NOT NULL,
                    searching INTEGER NOT NULL
                );
                CREATE TABLE IF NOT EXISTS admin_log (
                    id INTEGER PRIMARY KEY,
                    t REAL NOT NULL,
                    admin TEXT NOT NULL,
                    action TEXT NOT NULL,
                    target TEXT NOT NULL,
                    detail TEXT NOT NULL DEFAULT ''
                );
                """
            )

    # -- who may ----------------------------------------------------------------------------
    def is_admin(self, user_id: int) -> bool:
        with self._lock:
            row = self._db.execute("SELECT discord_id FROM users WHERE id = ?", (user_id,)).fetchone()
        return bool(row and row[0] and row[0] in self.admins.ids())

    # -- right now -------------------------------------------------------------------------
    def now(self) -> dict:
        in_game = set(n.lower() for n in self.tunnel.online_users()) if self.tunnel else set()
        online = in_game | set(n.lower() for n in self.accounts.seen_recently())
        games = self.presence.games()
        return {"online": len(online), "in_game": len(in_game),
                "games": sum(1 for g in games if g["playing"]),
                "setting_up": sum(1 for g in games if not g["playing"]),
                "searching": sum(self.presence.queues().values())}

    def sample(self) -> None:
        """One sample of who's online (every SAMPLE_EVERY seconds, from MatchServer)."""
        n = self.now()
        t = time.time()
        with self._lock, self._db:
            self._db.execute("INSERT OR REPLACE INTO online_samples VALUES (?, ?, ?, ?, ?)",
                             (t, n["online"], n["in_game"], n["games"], n["searching"]))
            if t - self._pruned > 3600:
                self._db.execute("DELETE FROM online_samples WHERE t < ?", (t - SAMPLES_KEPT,))
                self._pruned = t

    def history(self, days: float) -> dict:
        """The samples of the last `days`, at most ~720 points (each the busiest minute of
        its stretch), and the peaks."""
        days = min(max(days, 1 / 24), 90)
        since = time.time() - days * 86400
        with self._lock:
            rows = self._db.execute("SELECT t, online, in_game, games FROM online_samples WHERE t >= ? "
                                    "ORDER BY t", (since,)).fetchall()
        step = max(1, len(rows) // 720)
        points = []
        for i in range(0, len(rows), step):
            chunk = rows[i:i + step]
            busiest = max(chunk, key=lambda r: r[1])
            points.append({"t": busiest[0], "online": busiest[1], "in_game": max(r[2] for r in chunk),
                           "games": max(r[3] for r in chunk)})
        peak = max(rows, key=lambda r: r[1]) if rows else None
        return {"days": days, "every": SAMPLE_EVERY * step, "points": points,
                "peak": {"online": peak[1], "t": peak[0]} if peak else None,
                "peak_in_game": max((r[2] for r in rows), default=0)}

    def overview(self) -> dict:
        now = time.time()
        day, week = now - 86400, now - 7 * 86400
        with self._lock:
            one = lambda sql, *a: self._db.execute(sql, a).fetchone()[0]  # noqa: E731
            totals = {
                "accounts": one("SELECT COUNT(*) FROM users"),
                "new_24h": one("SELECT COUNT(*) FROM users WHERE created >= ?", day),
                "new_7d": one("SELECT COUNT(*) FROM users WHERE created >= ?", week),
                "discord_linked": one("SELECT COUNT(*) FROM users WHERE discord_id IS NOT NULL"),
                "ranked_placed": one("SELECT COUNT(*) FROM stats WHERE ranked_games >= ?", PLACEMENT_GAMES),
                "matches": one("SELECT COUNT(*) FROM matches WHERE status = 'confirmed'"),
                "matches_24h": one("SELECT COUNT(*) FROM matches WHERE status = 'confirmed' AND created >= ?", day),
                "matches_7d": one("SELECT COUNT(*) FROM matches WHERE status = 'confirmed' AND created >= ?", week),
                "reported": one("SELECT COUNT(*) FROM matches WHERE status = 'reported'"),
                "disputed": one("SELECT COUNT(*) FROM matches WHERE status = 'disputed'"),
                "voided_7d": one("SELECT COUNT(*) FROM matches WHERE status = 'voided' AND created >= ?", week),
                "club_games_7d": one("SELECT COUNT(*) FROM eashl_games WHERE created >= ?", week),
            }
            modes = self._db.execute("SELECT mode, COUNT(*) FROM matches WHERE status = 'confirmed' AND created >= ? "
                                     "GROUP BY mode ORDER BY COUNT(*) DESC", (week,)).fetchall()
            per_day = self._db.execute(
                "SELECT date(created, 'unixepoch') AS d, COUNT(*) FROM matches WHERE status = 'confirmed' "
                "AND created >= ? GROUP BY d ORDER BY d", (now - 30 * 86400,)).fetchall()
            club_day = dict(self._db.execute(
                "SELECT date(created, 'unixepoch') AS d, COUNT(*) FROM eashl_games WHERE created >= ? GROUP BY d",
                (now - 30 * 86400,)).fetchall())
        days = [time.strftime("%Y-%m-%d", time.gmtime(now - i * 86400)) for i in range(29, -1, -1)]
        counted = dict(per_day)
        games = [{"day": d, "matches": counted.get(d, 0), "club_games": club_day.get(d, 0)} for d in days]
        live = []
        for g in self.presence.games():
            live.append(dict(g, score=self.presence.score_of(g["players"]) if g["playing"] else None))
        return {"now": self.now(), "restart_at": self.restart.at(), "totals": totals, "modes_7d": [{"mode": m, "matches": n} for m, n in modes],
                "per_day": games, "games_on": live, "queues": self.presence.queues()}

    # -- matches ---------------------------------------------------------------------------
    def matches(self, q: dict) -> dict:
        where, args = [], []
        if q.get("status") in MATCH_STATUSES:
            where.append("m.status = ?")
            args.append(q["status"])
        if q.get("mode"):
            where.append("m.mode = ?")
            args.append(q["mode"][:32])
        if q.get("player"):
            where.append("(h.username = ? COLLATE NOCASE OR g.username = ? COLLATE NOCASE)")
            args += [q["player"][:32]] * 2
        clause = (" WHERE " + " AND ".join(where)) if where else ""
        limit = min(max(int(q.get("limit") or 50), 1), 200)
        offset = max(int(q.get("offset") or 0), 0)
        sql = ("SELECT m.id, m.mode, h.username, g.username, m.status, m.host_score, m.guest_score, m.created, "
               "m.resolved_at, m.host_elo_change, m.guest_elo_change, f.username FROM matches m "
               "JOIN users h ON h.id = m.host_id JOIN users g ON g.id = m.guest_id "
               "LEFT JOIN users f ON f.id = m.forfeit_by")
        with self._lock:
            total = self._db.execute("SELECT COUNT(*) FROM matches m JOIN users h ON h.id = m.host_id "
                                     "JOIN users g ON g.id = m.guest_id" + clause, args).fetchone()[0]
            rows = self._db.execute(sql + clause + " ORDER BY m.created DESC LIMIT ? OFFSET ?",
                                    args + [limit, offset]).fetchall()
        return {"total": total, "matches": [dict(zip(ADMIN_MATCH_COLS, r)) for r in rows]}

    def club_games(self, limit: int = 100) -> dict:
        with self._lock:
            rows = self._db.execute("SELECT id, home_name, home_score, away_name, away_score, overtime, created "
                                    "FROM eashl_games ORDER BY created DESC LIMIT ?", (min(limit, 500),)).fetchall()
        keys = ("id", "home", "home_score", "away", "away_score", "overtime", "created")
        return {"games": [dict(zip(keys, r)) for r in rows]}

    # -- players ---------------------------------------------------------------------------
    def players(self, q: dict) -> dict:
        search = (q.get("q") or "").strip()[:32]
        order = {"rating": "COALESCE(s.rating, ?) DESC", "joined": "u.created DESC",
                 "games": "COALESCE(s.ranked_games, 0) DESC"}.get(q.get("sort") or "", "u.created DESC")
        args: list = [START_RATING, PLACEMENT_GAMES]
        where = ""
        if search:
            where = " WHERE (u.username LIKE ? ESCAPE '\\' OR u.discord_name LIKE ? ESCAPE '\\')"
            like = "%" + search.replace("\\", "\\\\").replace("%", "\\%").replace("_", "\\_") + "%"
            args += [like, like]
        if q.get("only") == "sanctioned":  # accounts with a ban or mute in force
            names = list(self.moderation.summary())
            where += (" AND " if where else " WHERE ") + "LOWER(u.username) IN (%s)" % (",".join("?" * len(names)) or "NULL")
            args += names
        if order.startswith("COALESCE(s.rating"):
            args.append(START_RATING)
        limit = min(max(int(q.get("limit") or 100), 1), 500)
        with self._lock:
            total = self._db.execute("SELECT COUNT(*) FROM users").fetchone()[0]
            rows = self._db.execute(
                "SELECT u.username, u.created, COALESCE(s.rating, ?), COALESCE(s.ranked_games, 0), "
                "COALESCE(s.wins, 0), COALESCE(s.losses, 0), COALESCE(s.draws, 0), u.role, u.discord_name, "
                "u.discord_avatar, COALESCE(s.ranked_games, 0) >= ?, u.verified FROM users u "
                "LEFT JOIN stats s ON s.user_id = u.id" + where + f" ORDER BY {order} LIMIT ?",
                args + [limit]).fetchall()
        in_game = set(n.lower() for n in self.tunnel.online_users()) if self.tunnel else set()
        seen = set(n.lower() for n in self.accounts.seen_recently())
        sanctions = self.moderation.summary()
        keys = ("username", "joined", "rating", "ranked_games", "wins", "losses", "draws", "role",
                "discord", "avatar", "placed", "verified")
        out = []
        for r in rows:
            p = dict(zip(keys, r))
            p["sanctions"] = sanctions.get(p["username"].lower(), {"ban": False, "chat": False, "voice": False})
            p["rating"] = round(p["rating"])
            p["placed"] = bool(p["placed"])
            p["verified"] = bool(p["verified"])
            p["online"] = "game" if p["username"].lower() in in_game else "launcher" if p["username"].lower() in seen else ""
            out.append(p)
        return {"total": total, "players": out}

    # -- the log ---------------------------------------------------------------------------
    def log(self, admin: str, action: str, target: str, detail: str = "") -> None:
        with self._lock, self._db:
            self._db.execute("INSERT INTO admin_log (t, admin, action, target, detail) VALUES (?, ?, ?, ?, ?)",
                             (time.time(), admin, action, target, detail[:500]))

    def entries(self, limit: int = 200) -> dict:
        with self._lock:
            rows = self._db.execute("SELECT t, admin, action, target, detail FROM admin_log ORDER BY id DESC LIMIT ?",
                                    (min(limit, 1000),)).fetchall()
        return {"entries": [dict(zip(("t", "admin", "action", "target", "detail"), r)) for r in rows]}

    # -- the routes ------------------------------------------------------------------------
    def route(self, method: str, path: str, q: dict, body: dict, admin: str):
        """(status, reply) for /api/admin/<path>; the caller checked is_admin."""
        if method == "GET" and path == "me":
            return 200, {"admin": True, "username": admin}
        if method == "GET" and path == "overview":
            return 200, self.overview()
        if method == "GET" and path == "history":
            try:
                days = float(q.get("days") or 1)
            except ValueError:
                raise ApiError(400, "days must be a number")
            return 200, self.history(days)
        if method == "GET" and path == "matches":
            return 200, self.matches(q)
        if method == "GET" and path == "club-games":
            return 200, self.club_games()
        if method == "GET" and path == "players":
            return 200, self.players(q)
        if method == "GET" and path == "log":
            return 200, self.entries()
        if method == "GET" and path == "roles":
            return 200, {"roles": self.accounts.roles()}
        if method == "GET" and path == "scorer-cards":
            return 200, {"cards": list(SCORER_CARDS)}
        if method == "POST" and path == "roles":
            # Add a role or edit one (`old`: its name before; empty adds).
            def rgb(k):
                v = body.get(k)
                if v is None:
                    return None
                if not isinstance(v, int) or isinstance(v, bool):
                    raise ApiError(400, "colours are 0xRRGGBB")
                return v
            color, glow = rgb("color"), rgb("glow")
            if color is None:
                raise ApiError(400, "a role needs a colour")
            old = str(body.get("old") or "")
            name = self.accounts.save_role(old, str(body.get("name") or ""), color, glow)
            what = "add role" if not old else f"edit role (was {old})" if old.lower() != name.lower() else "edit role"
            self.log(admin, what, name, f"#{color:06X}, " + (f"glow #{glow:06X}" if glow is not None else "no glow"))
            return 200, {"name": name, "roles": self.accounts.roles()}
        if method == "POST" and path == "roles/delete":
            name = str(body.get("name") or "")
            n = self.accounts.delete_role(name)
            self.log(admin, "delete role", name, f"taken from {n} player(s)")
            return 200, {"removed_from": n, "roles": self.accounts.roles()}
        m = re.fullmatch(r"ips/([A-Za-z0-9_]{1,32})", path)
        if method == "GET" and m:
            return 200, self.accounts.ip_report(m.group(1))
        if method == "POST" and path == "restart":
            # Warn the games of a server restart in `minutes` (0 takes the warning back).
            at = self.restart.set(body.get("minutes"))
            self.log(admin, "restart warning", "servers",
                     time.strftime("%H:%M UTC", time.gmtime(at)) if at else "cancelled")
            return 200, {"restart_at": at}
        m = re.fullmatch(r"matches/([A-Za-z0-9_-]{1,64})", path)
        if method == "POST" and m:
            action = body.get("action")
            before = self.records.admin_match(m.group(1))
            after = self.records.admin_edit(m.group(1), action, body.get("host_score"), body.get("guest_score"))
            was = f"{before['host']} {before['host_score']}-{before['guest_score']} {before['guest']} ({before['status']})"
            now = f"{after['host_score']}-{after['guest_score']} ({after['status']})"
            self.log(admin, "void match" if action == "void" else "set score", m.group(1), f"{was} -> {now}")
            return 200, {"match": after}
        m = re.fullmatch(r"players/([A-Za-z0-9_]{1,32})/role", path)
        if method == "POST" and m:
            role = str(body.get("role") or "")
            name = self.accounts.set_role(m.group(1), role)
            self.log(admin, "set role", name, role or "none")
            return 200, {"username": name, "role": role}
        m = re.fullmatch(r"players/([A-Za-z0-9_]{1,32})/(grant|revoke)-card", path)
        if method == "POST" and m:
            grant = m.group(2) == "grant"
            card = str(body.get("card") or "")
            name, cards = self.accounts.grant_card(m.group(1), card, grant)
            self.log(admin, "grant scorer card" if grant else "revoke scorer card", name, card)
            return 200, {"username": name, "scorer_cards": cards}
        m = re.fullmatch(r"players/([A-Za-z0-9_]{1,32})/verified", path)
        if method == "POST" and m:
            if not isinstance(body.get("verified"), bool):
                raise ApiError(400, "verified must be true or false")
            name = self.accounts.set_verified(m.group(1), body["verified"])
            self.log(admin, "set verified", name, "yes" if body["verified"] else "no")
            return 200, {"username": name, "verified": body["verified"]}
        m = re.fullmatch(r"players/([A-Za-z0-9_]{1,32})/username", path)
        if method == "POST" and m:
            row = self.accounts.resolve(m.group(1))
            if not row or row[1].lower() != m.group(1).lower():
                raise ApiError(404, "no such player")
            out = self.accounts.rename(row[0], str(body.get("username") or ""), by_admin=True)
            if self.tunnel:
                self.tunnel.renamed(row[0], out["username"])
            if self.friends:
                self.friends.forget_names()
            self.log(admin, "set username", row[1], f"now {out['username']}")
            return 200, {"username": out["username"], "old": row[1]}
        m = re.fullmatch(r"players/([A-Za-z0-9_]{1,32})/reset-username", path)
        if method == "POST" and m:
            uid, old, new = self.accounts.admin_reset_username(m.group(1))
            if self.tunnel:
                self.tunnel.renamed(uid, new)
            if self.friends:
                self.friends.forget_names()
            self.log(admin, "reset username", old, f"now {new}")
            return 200, {"username": new, "old": old}
        m = re.fullmatch(r"players/([A-Za-z0-9_]{1,32})/reset-avatar", path)
        if method == "POST" and m:
            name = self.accounts.admin_reset_avatar(m.group(1))
            self.log(admin, "reset picture", name)
            return 200, {"username": name}
        m = re.fullmatch(r"players/([A-Za-z0-9_]{1,32})/moderation", path)
        if method == "GET" and m:
            return 200, self.moderation.player(m.group(1))
        m = re.fullmatch(r"players/([A-Za-z0-9_]{1,32})/(ban|unban|mute|unmute)", path)
        if method == "POST" and m:
            return 200, self._moderate(m.group(1), m.group(2), body, admin)
        raise ApiError(404, "not found")

    def _moderate(self, name: str, action: str, body: dict, admin: str) -> dict:
        """An admin's ban, unban, mute or unmute, logged."""
        mod = self.moderation
        reason = mod._reason(body.get("reason"))
        why = f": {reason}" if reason else ""
        if action == "ban":
            hwid = body.get("hwid", True)
            out = mod.ban(name, body.get("minutes"), reason, hwid, admin)
            detail = ("hardware, " if hwid else "account only, ") + (
                f"until {_until_text(out['until'])}" if out["until"] else "no end")
            if out["linked"]:
                detail += "; also " + ", ".join(out["linked"])
            self.log(admin, "ban", out["username"], detail + why)
        elif action == "unban":
            out = mod.unban(name, admin)
            self.log(admin, "unban", out["username"], ("also " + ", ".join(out["linked"])) if out["linked"] else "")
        elif action == "mute":
            out = mod.mute(name, body.get("chat"), body.get("voice"), body.get("minutes"), reason, admin)
            what = "chat and voice" if out["chat"] and out["voice"] else "chat" if out["chat"] else "voice"
            self.log(admin, "mute", out["username"], f"{what}, " + (
                f"until {_until_text(out['until'])}" if out["until"] else "no end") + why)
        else:
            out = mod.unmute(name, body.get("chat"), body.get("voice"), admin)
            self.log(admin, "unmute", out["username"],
                     "chat and voice" if out["chat"] and out["voice"] else "chat" if out["chat"] else "voice")
        return out


def make_handler(accounts: Accounts, records: Records, rosters: str | None = None,
                 server_key: str | None = None, reports_dir: pathlib.Path | None = None,
                 friends: Friends | None = None, tunnel: Tunnel | None = None,
                 chat: GlobalChat | None = None, presence: Presence | None = None,
                 releases: ReleaseGate | None = None, discord: DiscordAuth | None = None,
                 pictures: DiscordPictures | None = None, bot: DiscordBot | None = None,
                 cards: PlayerCards | None = None, gmc=None, telemetry=None, upload_guard: bool = False,
                 ticklogs=None, observers: Observers | None = None, rink: RinkFeed | None = None,
                 remote: RemoteSpectate | None = None, admin: AdminDashboard | None = None,
                 restart: RestartWarning | None = None, staging_url: str | None = None,
                 main_server_url: str | None = None, otp_lines: OtpLines | None = None,
                 moderation: Moderation | None = None, require_hwid: bool = False):
    chat = chat or GlobalChat()
    game_chat = GameChat()  # post-game rooms, fed by the presence pushes
    moderation = moderation or (admin.moderation if admin else Moderation(accounts))
    uploads = {kind: RateLimit(n, 3600) for kind, n in UPLOADS_PER_HOUR.items()}
    telemetry_posts = RateLimit(TELEMETRY_POSTS_PER_MIN, 60)
    spectate_presses = RateLimit(SPECTATES_PER_ACCOUNT, SPECTATE_WINDOW)
    observers = observers or Observers(None, None)
    otp_lines = otp_lines or OtpLines({}, None)
    rink = rink or RinkFeed(None)
    remote = remote or RemoteSpectate()
    discord = discord or DiscordAuth(accounts, None, None, None)
    releases = releases or ReleaseGate(None)
    restart = restart or RestartWarning(None)
    presence = presence or Presence()
    started = time.time()
    # /api/lobbies, built at most once per LOBBIES_CACHE_TTL and sent as the same bytes to
    # every visitor. A post to one of LOBBIES_INPUTS starts a new build, so a caller never
    # misses its own change. [built at (monotonic), writes seen, JSON bytes]
    writes = [0]
    lobbies_cache: list = [0.0, -1, b""]
    lobbies_lock = threading.Lock()

    def lobbies_raw() -> bytes:
        with lobbies_lock:  # concurrent visitors wait for one build instead of each building
            at, seen, raw = lobbies_cache
            if seen == writes[0] and time.monotonic() - at < LOBBIES_CACHE_TTL:
                return raw
            lobbies_cache[:] = [time.monotonic(), writes[0], json.dumps(lobby_listing()).encode()]
            return lobbies_cache[2]

    # /api/players' accounts (records.players() walks every account). Any other write drops
    # them, so a registration, rename or match report shows within PLAYERS_REBUILD_MIN; only
    # the time-based settling of stale matches may lag by up to PLAYERS_CACHE_TTL. Any POST
    # counts as a write, even an anonymous one to no route, hence the floor: writes can't make
    # it rebuild more than once a PLAYERS_REBUILD_MIN. The online/playing status is not cached.
    # [built at (monotonic), writes seen, accounts]
    players_writes = [0]
    players_cache: list = [0.0, -1, []]
    players_lock = threading.Lock()

    def players_raw() -> list:
        with players_lock:
            at, seen, rows = players_cache
            age = time.monotonic() - at
            if age >= PLAYERS_CACHE_TTL or (seen != players_writes[0] and age >= PLAYERS_REBUILD_MIN):
                seen = players_writes[0]
                rows = records.players()
                players_cache[:] = [time.monotonic(), seen, rows]
            return rows

    # /api/online, as /api/lobbies: [built at (monotonic), JSON bytes]
    online_cache: list = [float("-inf"), b""]
    online_lock = threading.Lock()

    def online_raw() -> bytes:
        with online_lock:
            if time.monotonic() - online_cache[0] >= ONLINE_CACHE_TTL:
                online_cache[:] = [time.monotonic(), json.dumps(online_listing()).encode()]
            return online_cache[1]

    def online_names() -> tuple[set[str], set[str]]:
        """(in a game through the tunnel, online): online is signed in recently (RinkSide or the
        game's menus) or in a game."""
        playing = set(tunnel.online_users()) if tunnel else set()
        return playing, set(accounts.seen_recently()) | playing

    def online_listing() -> dict:
        """Who is online (online_names). `in_game` counts every game in the tunnel, signed in or not."""
        playing, names = online_names()
        names = sorted(names, key=str.lower)
        pics, verified = accounts.avatars(names), accounts.verified_names(names)
        return {"players": [{"username": n, "in_game": n in playing, "avatar": pics.get(n.lower(), ""),
                             "verified": n.lower() in verified,
                             "status": status_of(n, n in playing, True)} for n in names],
                "in_game": tunnel.online_count() if tunnel else 0}

    def lobby_listing() -> dict:
        """The lobby rooms (Community > Lobby) and who is in each, with their pictures and
        what they're doing (in the room, or in one of its games)."""
        rooms, games = presence.rooms(), presence.games()
        pics = accounts.avatars([m for r in rooms for m in r["members"]] + [p for g in games for p in g["players"]])
        person = lambda n: {"username": n, "avatar": pics.get(n.lower(), "")}  # noqa: E731
        for r in rooms:
            r["members"] = [dict(person(m), status=presence.get(m) or "In menus")
                            for m in sorted(r["members"], key=str.lower)]
        for g in games:
            # Its scoreboard, while it's being played (from the players' own games).
            g["score"] = presence.score_of(g["players"]) if g["playing"] else None
            # Who's on which side, from the players' own scoreboards (newer games send it).
            sides = presence.sides_of(g["players"], g["score"])
            if sides:
                g["sides"] = sides
            # Telemetry is keyed by Blaze game id, which the Blaze server's presence report
            # sends as the game's "id"; goals come from the same players' scoreboard pushes.
            if telemetry and g["score"]:
                quality = telemetry.quality(int(g["id"])) if g["id"].isdigit() else None
                events = telemetry.events(g["players"], LIVE_SCORE_TTL)
                if quality:
                    g["quality"] = quality
                if events:
                    g["events"] = events
            # Whether the in-game lobby lists it as watchable (the website's Watch button), and
            # who is watching it: the Blaze server's spectatable list, polled every few seconds.
            if observers.enabled:
                g["watchable"] = observers.can_watch(g["id"])
                g["watchers"] = observers.watchers(g["id"])
            # Whether an observer copy posts its 2D rink (GET /api/rink/<id>/stream).
            if rink.enabled:
                g["rink"] = rink.live(g["id"])
            g["players"] = [person(p) for p in g["players"]]
            if "sides" in g:
                g["sides"] = {k: [dict(person(p), **({"position": at} if (at := presence.position_of(p)) else {}))
                                  for p in v] for k, v in g["sides"].items()}
            for c in g["clubs"] or []:
                c["players"] = [person(p) for p in c["players"]]
        # Being played first, longest first; then the ones being set up.
        games.sort(key=lambda g: (not g["playing"], -g["minutes"]))
        queues = [{"mode": m, "players": n} for m, n in sorted(presence.queues().items(), key=lambda kv: -kv[1])]
        return {"rooms": rooms, "games": games, "queues": queues,
                "players": sum(len(r["members"]) for r in rooms)}

    def status_of(name: str, game_open: bool, seen: bool) -> str | None:
        """A player's status: the Blaze server's when signed in there, else "In menus" for a
        game open through the tunnel, "In launcher" for RinkSide alone, None when offline."""
        status = presence.get(name) or ("In menus" if game_open else "In launcher" if seen else None)
        # GM Connected runs in the game's menus (its league service is HTTP, not a Blaze game), and
        # its head-to-head games are Blaze games of no mode of ours ("Online").
        # A league request needs the game open, whatever the tunnel says ("In launcher").
        if status in (None, "In launcher", "In menus", "Playing Online", "Lobby: Online") and gmc is not None \
                and gmc.in_league(accounts.xuid(name)):
            return "Playing GM Connected"
        return status

    def tunnel_lookup(b: dict) -> dict:
        """A tunnel process's lookup (--role tunnel, tunnelsplit.ApiLink)."""
        op = b.get("op")
        if op == "ticket":
            info = accounts.ticket_info(str(b["ticket"]), str(b.get("ip") or ""))
            return {"user": info and {"id": info[0], "username": info[1], "version": info[2], "platform": info[3],
                                      "xuid": accounts.xuid(info[1])}}
        if op == "friends":
            names = friends.listing(int(b["user_id"]))["friends"] if friends else []
            return {"friends": [{"username": n, "xuid": accounts.xuid(n)} for n in names]}
        if op == "user_for_xuid":
            user = friends.user_for_xuid(int(b["xuid"])) if friends else None
            return {"user": user and {"id": user[0], "username": user[1]}}
        if op == "are_friends":
            return {"friends": bool(friends) and friends.are_friends(int(b["a"]), int(b["b"]))}
        if op == "league_mates":
            return {"mates": gmc is not None and gmc.league_mates(int(b["a"]), int(b["b"]))}
        if op == "note_invite":
            return {"leagues": gmc.note_invite(int(b["sender"]), int(b["invitee"]), str(b["text"]))
                    if gmc is not None else []}
        if op == "presence":
            return {"presence": presence.snapshot(), "voice_muted": sorted(moderation.voice_muted_ids()),
                    "releases": {platform: releases.latest(platform)[1] for platform in ("windows", "linux")}}
        raise ValueError(op)

    def status_now(name: str, seen: set[str]) -> str | None:
        """`seen`: the lower-cased seen_recently(), built once per request."""
        game_open = bool(tunnel and tunnel.online(accounts.xuid(name)))
        return status_of(name, game_open, name.lower() in seen)

    # The answers to the Blaze server's result posts, by (path, Idempotency-Key): it retries a
    # post whose answer it lost, and the repeat gets the first answer and changes nothing.
    # ponytail: in memory, so a repeat after a restart gets the records' "already recorded".
    server_posts: dict[tuple[str, str], str] = {}
    server_posts_lock = threading.Lock()
    rosters_info: list = [None, b""]  # the roster pack's (mtime, size) and /rosters/latest.json's answer

    class Handler(BaseHTTPRequestHandler):
        server_version = "nhl-matchserver/1"
        # Each read or write of the connection: a client that stalls (or never sends) lets go of
        # its thread. Long-polls wait on events, not the socket, and the rink stream writes every 15 s.
        timeout = 60

        def log_message(self, fmt, *args):  # route through logging
            log.debug("%s %s", self.address_string(), fmt % args)

        def _send(self, status: int, body: dict) -> None:
            self._send_raw(status, json.dumps(body).encode())

        def _send_raw(self, status: int, raw: bytes) -> None:
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def _too_large(self, message: str, unread: int) -> ApiError:
            """A 413 after reading and dropping up to MAX_DRAIN of the unread body: answering while
            the client is still sending resets the connection before it reads the answer."""
            self.rfile.read(min(unread, MAX_DRAIN))
            self.close_connection = True
            return ApiError(413, message)

        def _length(self) -> int:
            self._unread = False
            try:
                n = int(self.headers.get("Content-Length") or 0)
            except ValueError:
                n = -1
            if n < 0:  # read(-1) would read until the client closes, past every limit
                self.close_connection = True  # where the body ends is unknown
                raise ApiError(400, "bad Content-Length")
            return n

        def _chunk_size(self) -> int:
            # A bounded readline: a line with no end would otherwise be kept whole, past every limit.
            line = self.rfile.readline(65537)
            try:
                if not line.endswith(b"\n"):  # longer than any size line, or the body ended
                    raise ValueError
                size = int(line.split(b";")[0].strip() or b"0", 16)
                if size < 0:
                    raise ValueError
            except ValueError:
                self.close_connection = True
                raise ApiError(400, "bad chunk size")
            return size

        def _raw_body(self, limit: int) -> bytes:
            """The request body, also when it is sent chunked (no Content-Length)."""
            self._unread = False
            if "chunked" in self.headers.get("Transfer-Encoding", "").lower():
                parts, total, dropped = [], 0, None  # dropped: bytes read past the limit, once over it
                while True:
                    size = self._chunk_size()
                    if size == 0:
                        self.rfile.readline(65537)
                        break
                    if dropped is None and total + size <= limit:
                        parts.append(self.rfile.read(size))  # joined once: += copies the whole body per chunk
                        total += size
                    elif (dropped or 0) + size > MAX_DRAIN:
                        break
                    else:
                        dropped = (dropped or 0) + len(self.rfile.read(size))
                    self.rfile.readline(65537)
                if dropped is not None or size:
                    raise self._too_large("request too large", 0)
                return b"".join(parts)
            n = self._length()
            if n > limit:
                raise self._too_large("request too large", n)
            return self.rfile.read(n)

        def _body(self) -> dict:
            try:
                body = json.loads(self._raw_body(4096) or b"{}")
            except json.JSONDecodeError:
                raise ApiError(400, "invalid JSON")
            if not isinstance(body, dict):
                raise ApiError(400, "expected a JSON object")
            return body

        def _static(self, path: str) -> bool:
            rel = "index.html" if path in ("", "/") else path.lstrip("/")
            target = (WEB_ROOT / rel).resolve()
            if WEB_ROOT not in target.parents or not target.is_file():
                return False
            st = target.stat()
            etag = f'"{st.st_mtime_ns:x}-{st.st_size:x}"'
            # A page is checked on every visit; the files it loads have no version in their names,
            # so a changed one shows within the hour.
            cache = "no-cache" if target.suffix == ".html" else "public, max-age=3600"
            # Caddy's encode answers with "<etag>-gzip" (or -zstd), which comes back as is.
            given = {re.sub(r'-(gzip|zstd)"$', '"', t.strip().removeprefix("W/"))
                     for t in self.headers.get("If-None-Match", "").split(",")}
            if etag in given:
                self.send_response(304)
                self.send_header("ETag", etag)
                self.send_header("Cache-Control", cache)
                self.end_headers()
                return True
            raw = target.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", WEB_TYPES.get(target.suffix, "application/octet-stream"))
            self.send_header("Content-Length", str(len(raw)))
            self.send_header("ETag", etag)
            self.send_header("Cache-Control", cache)
            self.end_headers()
            self.wfile.write(raw)
            return True

        def _player_page(self, name: str) -> None:
            """The website at /player/<name>, its link preview (title, text, picture) that
            player's: the shareable address of a profile."""
            page = (WEB_ROOT / "index.html").read_text(encoding="utf-8")
            status = 200
            try:
                p = records.player(name)
            except ApiError:
                p, status = None, 404
            if p:
                title, text = PlayerCards.summary(p)
                site = (cards.site if cards and cards.site else f"http://{self.headers.get('Host', 'localhost')}")
                quoted = urllib.parse.quote(p["username"], safe="")
                tags = {"og:title": title, "twitter:title": title, "og:description": text,
                        "twitter:description": text, "description": text, "og:url": f"{site}/player/{quoted}"}
                if cards and cards.enabled:
                    picture = f"{site}/og/player/{quoted}.png?v={PlayerCards.version(p)}"
                    tags.update({"og:image": picture, "twitter:image": picture,
                                 "og:image:alt": f"{p['username']}'s RinkSide profile: {text}"})
                for key, value in tags.items():
                    page = re.sub(r'(<meta (?:property|name)="%s" content=")[^"]*(")' % re.escape(key),
                                  lambda m: m.group(1) + html.escape(value) + m.group(2), page, count=1)
                page = page.replace("<title>RinkSide</title>", f"<title>{html.escape(title)}</title>", 1)
                colour = CARD_RANKS.get(p["rank"])
                if colour:  # Discord's embed stripe
                    page = page.replace("</title>", f'</title>\n<meta name="theme-color" content="#{colour:06x}">', 1)
            raw = page.encode()
            self.send_response(status)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(raw)))
            self.send_header("Cache-Control", "no-cache")
            self.end_headers()
            self.wfile.write(raw)

        def _player_card(self, name: str) -> None:
            raw = cards.png(name) if cards else b""
            if not raw:
                raise ApiError(404, "not found")
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(len(raw)))
            self.send_header("Cache-Control", "public, max-age=600")
            self.end_headers()
            self.wfile.write(raw)

        def _discord_page(self, status: int, page: bytes, cookie: str | None) -> None:
            """A Discord sign-in page; `cookie` sets the confirm cookie ("" clears it)."""
            self.send_response(status)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(page)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("Referrer-Policy", "no-referrer")
            # Not framed by other sites (the confirm button can't be clicked through a frame).
            self.send_header("X-Frame-Options", "DENY")
            self.send_header("Content-Security-Policy", "frame-ancestors 'none'")
            if cookie is not None:
                secure = "; Secure" if discord.redirect_uri.startswith("https:") else ""
                age = DISCORD_FLOW_TTL if cookie else 0
                self.send_header("Set-Cookie", f"{DISCORD_COOKIE}={cookie}; Path=/auth/discord; Max-Age={age}; "
                                               f"HttpOnly; SameSite=Strict{secure}")
            self.end_headers()
            self.wfile.write(page)

        def _report(self) -> str:
            """Saves a player's game log ("Report a problem" in the launcher)."""
            n = self._length()
            if n > MAX_REPORT:
                raise self._too_large("log too large", n)
            data = self.rfile.read(n)  # before any refusal: a reply first resets the connection
            _, username = self._uploader("reports")
            if reports_dir is None:
                raise ApiError(404, "reports are off")
            reports_dir.mkdir(parents=True, exist_ok=True)
            name = f"{time.strftime('%Y%m%d-%H%M%S')}-{username}.log"
            (reports_dir / name).write_bytes(data)
            for old in sorted(reports_dir.glob("*.log"))[:-MAX_REPORTS]:
                old.unlink(missing_ok=True)
            log.info("report %s (%d bytes)", name, len(data))
            return name

        def _desync_trace(self) -> str:
            """Saves a Team Play game's sync snapshots (online/client/diagnostics/desync_trace.cpp)."""
            n = self._length()
            if n > MAX_REPORT:
                raise self._too_large("trace too large", n)
            data = self.rfile.read(n)  # before any refusal: a reply first resets the connection
            _, username = self._uploader("desync")
            if reports_dir is None:
                raise ApiError(404, "reports are off")
            if not data.startswith(b"NHLDSY"):
                raise ApiError(400, "not a sync trace")
            folder = reports_dir / "desync"
            folder.mkdir(parents=True, exist_ok=True)
            name = f"{time.strftime('%Y%m%d-%H%M%S')}-{username}.bin"
            (folder / name).write_bytes(data)
            for old in sorted(folder.glob("*.bin"))[:-MAX_DESYNC_TRACES]:
                old.unlink(missing_ok=True)
            log.info("desync trace %s (%d bytes)", name, len(data))
            return name

        def _rosters_info(self) -> bool:
            """The pack's identity, so launchers update only when it changed."""
            if not rosters or not pathlib.Path(rosters).is_file():
                return False
            st = pathlib.Path(rosters).stat()
            if rosters_info[0] != (st.st_mtime_ns, st.st_size):  # read and hashed once per pack
                raw = pathlib.Path(rosters).read_bytes()
                name = "rosters"
                if raw[:8] == b"NHLRPAK1" and len(raw) >= 12:
                    header_len = int.from_bytes(raw[8:12], "little")
                    try:
                        name = json.loads(raw[12:12 + header_len]).get("name", name)
                    except ValueError:
                        pass
                info = {"name": name, "sha256": hashlib.sha256(raw).hexdigest(), "size": len(raw)}
                rosters_info[:] = [(st.st_mtime_ns, st.st_size), json.dumps(info).encode()]
            self._send_raw(200, rosters_info[1])
            return True

        def _rosters(self) -> bool:
            if not rosters or not pathlib.Path(rosters).is_file():
                return False
            raw = pathlib.Path(rosters).read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)
            return True

        def _query(self) -> dict:
            return dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(self.path).query))

        def _hwid(self) -> dict[str, str]:
            """The launcher's hardware ID (Moderation), {} when it sent none."""
            return parse_hwid(self.headers.get(HWID_HEADER))

        def _admit(self, token: str, seen: bool = False) -> int:
            """A sign-in that just made `token`: ended again (403) when the account or its
            machine is banned. Returns the account id."""
            uid, _ = accounts.authenticate(token, seen)
            try:
                moderation.admit(uid, self._hwid(), require_hwid)
            except ApiError:
                accounts.logout(token)
                raise
            return uid

        def _ip(self) -> str:
            """The client's address; behind the local reverse proxy, the one it forwards."""
            peer = self.client_address[0]
            forwarded = self.headers.get("X-Forwarded-For", "")
            if peer in ("127.0.0.1", "::1") and forwarded:
                return forwarded.split(",")[-1].strip()
            return peer

        def _conn(self) -> str | None:
            """The client's connection (ip:port): this one, or behind the local reverse proxy the one
            it passes (X-RinkSide-Conn, tools/deploy/setup.sh) when its address is the forwarded one;
            None from a proxy that does not pass it."""
            peer, port = self.client_address[:2]
            if peer not in ("127.0.0.1", "::1"):
                return f"{peer}:{port}"
            conn = self.headers.get("X-RinkSide-Conn", "")
            return conn if conn and conn.rsplit(":", 1)[0].strip("[]") == self._ip() else None

        def _token(self) -> str:
            auth = self.headers.get("Authorization", "")
            return auth[len("Bearer "):] if auth.startswith("Bearer ") else ""

        def _user(self) -> tuple[int, str]:
            auth = self.headers.get("Authorization", "")
            if not auth.startswith("Bearer "):
                raise ApiError(401, "not logged in")
            user = accounts.authenticate(auth[len("Bearer "):])
            accounts.note_ip(user[0], "web", self._ip())
            return user

        def _uploader(self, kind: str) -> tuple[int, str]:
            """The account behind an upload: the launcher's sign-in, or (--upload-guard) the
            game ticket it gave the game; at most UPLOADS_PER_HOUR[kind] an hour each."""
            if not upload_guard and kind != "netstats":  # netstats stay limited: they fill the disk
                return self._user()
            ticket = self.headers.get("X-RinkSide-Ticket", "")
            user = accounts.user_for_ticket(ticket) if ticket and upload_guard and not self._token() else None
            uid, name = user or self._user()
            wait = uploads[kind].wait(str(uid))
            if wait:
                raise _too_many(wait)
            uploads[kind].add(str(uid))
            return uid, name

        def _gmc_roster(self, method: str) -> dict:
            """The account's GM Connected custom roster (gmc_custom.CustomRosters)."""
            import gmc_roster  # with the league service's modules (MatchServer imports gmconnected)
            raw = self._raw_body(gmc_roster.MAX_ROSTER_FILE) if method == "POST" else b""  # read before replying
            if gmc is None:
                raise ApiError(404, "GM Connected is off on this server")
            if method == "POST":
                _, name = self._uploader("gmcroster")
            else:
                _, name = self._user()
            persona = accounts.xuid(name)  # as the league service knows the player (MatchServer identify)
            if method == "GET":
                return {"roster": gmc.custom.info(persona)}
            if method == "DELETE":
                gmc.custom.remove(persona)
                log.info("gmc: %s removed their custom roster", name)
                return {}
            try:
                info = gmc.custom.upload(persona, self._query().get("name", ""), raw)
            except gmc_roster.RosterError as e:
                raise ApiError(400, str(e))
            log.info("gmc: %s uploaded custom roster %r (%s)", name, info["name"], info)
            return {"roster": info}

        def _gmc_leagues(self, delete: str | None = None) -> dict:
            """The account's GM Connected leagues (as commissioner), or deleting one of them."""
            if gmc is None:
                raise ApiError(404, "GM Connected is off on this server")
            _, name = self._user()
            persona = accounts.xuid(name)  # as the league service knows the player (MatchServer identify)
            if delete is None:
                import gmconnected
                return {"leagues": gmc.commissioner_leagues(persona), "unused_days": gmconnected.UNUSED_DAYS}
            if not delete.isdigit():
                raise ApiError(404, "no such league")
            why = gmc.delete_league(int(delete), persona)
            if why:
                raise ApiError(404 if why == "no such league" else 403, why)
            log.info("gmc: %s deleted league %s", name, delete)
            return {}

        def _server_key(self) -> None:
            given = self.headers.get("X-Server-Key", "")
            if not server_key or not hmac.compare_digest(given.encode(), server_key.encode()):
                raise ApiError(403, "bad server key")

        def _league(self, method: str) -> None:
            """GM Connected's league service (online/matchserver/gmconnected.py): the game asks
            <server>:80/nhl16_hm/... (Caddy hands those to this server)."""
            import gmconnected  # only with a league template (MatchServer imports it then)
            # The caller first (the headers say who): no one unknown gets up to MAX_LEAGUE_BODY read.
            if gmc.identify_request(self.headers, self._ip(), self._conn()) is None:
                log.info("gmc: %s %s from %s refused: no ticket", method, self.path.split("?", 1)[0], self._ip())
                raise ApiError(401, "not signed in")
            raw = self._raw_body(MAX_LEAGUE_BODY)
            big = len(raw or b"") >= gmconnected.TRIM_AFTER_BYTES
            status, obj = gmc.handle(method, self.path, self.headers, raw, self._ip(), self._conn())
            raw = None
            out = json.dumps(obj, ensure_ascii=False, separators=(",", ":")).encode()
            obj = None
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(out)))
            self.end_headers()
            self.wfile.write(out)
            if big:  # the upload and everything parsed from it are gone now
                gmconnected.release_memory()

        def _rink_stream(self, game_id: str) -> None:
            """A game's live rink as server-sent events (spectate.RinkFeed.stream)."""
            if not rink.live(game_id):
                raise ApiError(404, "no rink for that game")
            who = self._ip()  # a cap per viewer address as well as in all (spectate.RINK_STREAMS_EACH)
            if not rink.open_stream(who):
                raise ApiError(503, "too many people are watching rinks; try again in a minute")
            try:
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.send_header("Cache-Control", "no-cache")
                self.send_header("X-Accel-Buffering", "no")
                self.end_headers()
                self.close_connection = True

                def write(data: bytes) -> None:
                    self.wfile.write(data)
                    self.wfile.flush()
                try:
                    rink.stream(game_id, observers.delay(game_id), write)
                except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError, TimeoutError, OSError):
                    pass  # the viewer left
            finally:
                rink.close_stream(who)

        def _server_post(self, path: str, run) -> None:
            """Answers a result post from the Blaze server once per Idempotency-Key."""
            key = self.headers.get("Idempotency-Key", "")
            if not key:
                self._send(200, {"status": run()})
                return
            with server_posts_lock:
                if (path, key) not in server_posts:
                    server_posts[(path, key)] = run()  # an ApiError stores nothing: a retry runs again
                    if len(server_posts) > MAX_SERVER_POSTS:
                        del server_posts[next(iter(server_posts))]
                status = server_posts[(path, key)]
            self._send(200, {"status": status})

        def _dispatch(self, method: str) -> None:
            self._unread = method == "POST"
            if method == "POST" and self.path.split("?", 1)[0].rstrip("/") in LOBBIES_INPUTS:
                writes[0] += 1  # what /api/lobbies shows changed: its cached answer is rebuilt
            elif method != "GET":
                players_writes[0] += 1  # may change an account or a record: /api/players is rebuilt
            try:
                path = self.path.split("?", 1)[0].rstrip("/")
                if gmc is not None and path.startswith("/nhl16_hm/"):
                    self._league(method)
                elif method == "POST" and path == "/api/register":
                    b = self._body()
                    moderation.check_machine(self._hwid(), require_hwid)  # no new account on a banned machine
                    token = accounts.register(b.get("username"), b.get("password"), self._ip())
                    self._admit(token)
                    self._send(200, {"token": token, "username": b.get("username")})
                elif method == "POST" and path == "/api/login":
                    b = self._body()
                    token, name = accounts.login(b.get("username"), b.get("password"), self._ip())
                    uid = self._admit(token, seen=True)
                    self._send(200, {"token": token, "username": name, "id_name": accounts.name_info(uid)["id_name"]})
                elif method == "GET" and path == "/api/release":
                    q = self._query()
                    platform = "linux" if q.get("platform") == "linux" else "windows"
                    required = releases.required(q.get("version", ""), platform)
                    # The player, when the game signs the request (online/client/profile/account.cpp FetchUpdateNotice).
                    try:
                        name = accounts.authenticate(self._token())[1] if self._token() else None
                    except ApiError:
                        name = None
                    update = bool(name) and (presence.draining(name) or name.lower() in {
                        n.lower() for n in (tunnel.outdated_users() if tunnel else [])})
                    # Games before "title" show any notice under "New update available".
                    title, notice = restart.notice(required, update)
                    self._send(200, {"latest": releases.latest(platform)[1], "notice": notice, "title": title,
                                     "restart_at": restart.at()})
                elif method == "POST" and path == "/api/game-ticket":
                    b = self._body()
                    uid, name = self._user()
                    moderation.admit(uid, self._hwid(), require_hwid)
                    try:
                        releases.check(b.get("version"), b.get("platform"))
                    except ApiError:
                        log.info("%s: no game ticket for RinkSide %s (%s), a newer release is out",
                                 name, b.get("version", "(no version)"), b.get("platform", "?"))
                        raise
                    self._send(200, {"ticket": accounts.new_game_ticket(uid, b.get("version"), b.get("platform"))})
                elif method == "GET" and path == "/api/server/verify":
                    given = self.headers.get("X-Server-Key", "")
                    if not server_key or not hmac.compare_digest(given.encode(), server_key.encode()):
                        raise ApiError(403, "bad server key")
                    q = self._query()
                    try:
                        xuid = int(q.get("xuid", "0"))
                    except ValueError:
                        raise ApiError(400, "xuid must be a number")
                    name = tunnel.verify(xuid, q.get("ip", "")) if tunnel else None
                    if name and name.lower() in moderation.banned_names():
                        log.info("%s: Blaze sign-in refused, the account is banned", name)
                        name = None
                    self._send(200, {"verified": name is not None, "username": name})
                elif method == "POST" and path == "/api/server/peer-probe":
                    b = self._body()  # read first: a reply before the body resets the connection
                    self._server_key()
                    try:
                        a, c = int(b.get("a", 0)), int(b.get("b", 0))
                    except (TypeError, ValueError, AttributeError):
                        raise ApiError(400, "a and b must be XUIDs")
                    self._send(200, tunnel.peer_probe(a, c) if tunnel else {"ok": False, "why": "no tunnel"})
                elif method == "GET" and path == "/api/server/name":
                    given = self.headers.get("X-Server-Key", "")
                    if not server_key or not hmac.compare_digest(given.encode(), server_key.encode()):
                        raise ApiError(403, "bad server key")
                    try:
                        xuid = int(self._query().get("xuid", "0"))
                    except ValueError:
                        raise ApiError(400, "xuid must be a number")
                    user = friends.user_for_xuid(xuid) if friends else None
                    self._send(200, {"username": user[1] if user else None})
                elif method == "POST" and path == "/api/logout":
                    self._body()
                    accounts.logout(self._token())
                    self._send(200, {"status": "signed out"})
                elif method == "POST" and path == "/api/password":
                    b = self._body()
                    uid, _ = self._user()
                    reset = bool(b.get("reset"))
                    if reset and not discord.take_reset(str(b["reset"]), uid, use=False):
                        raise ApiError(403, "this password reset expired; sign in with Discord again")
                    token = accounts.change_password(uid, b.get("password"), b.get("new_password"), reset=reset)
                    if reset:  # spent only once the new password is in (a too-short one can be retried)
                        discord.take_reset(str(b["reset"]), uid)
                    self._send(200, {"token": token})
                elif method == "GET" and path == "/api/me":
                    uid, name = self._user()
                    if pictures:
                        pictures.poke(uid)  # RinkSide opened: keep the Discord picture current
                    self._send(200, {"user_id": uid, "username": name, **accounts.discord_info(uid),
                                     **accounts.name_info(uid), "admin": bool(admin and admin.is_admin(uid))})
                elif method == "GET" and path in ("/api/auth/dev", "/api/staging"):
                    uid, _ = self._user()
                    if accounts.role(uid) != "dev":
                        raise ApiError(403, "developers only")
                    if path == "/api/auth/dev":
                        self.send_response(204)
                        self.end_headers()
                    elif not staging_url:
                        raise ApiError(404, "no staging server")
                    else:
                        self._send(200, {"url": staging_url})
                elif method == "POST" and path == "/api/auth/main" and main_server_url:
                    main_id, name = main_server_dev(main_server_url, str(self._body().get("token") or ""))
                    uid = accounts.link_main(main_id, name)
                    token = accounts.new_session(uid)
                    self._admit(token)
                    log.info("%s signed in to staging with their main-server session", name)
                    self._send(200, {"token": token, "username": name})
                elif method == "POST" and path == "/api/account/username":
                    uid, old_name = self._user()
                    out = accounts.rename(uid, str(self._body().get("username", "")))
                    if tunnel:
                        tunnel.renamed(uid, out["username"])
                    if friends:
                        friends.forget_names()
                    otp_lines.sign_out(old_name)
                    self._send(200, out)
                elif method == "POST" and path == "/api/discord/interactions" and bot:
                    status, answer = bot.handle(self.headers.get("X-Signature-Ed25519", ""),
                                                self.headers.get("X-Signature-Timestamp", ""),
                                                self._raw_body(65536))
                    self._send(status, answer)
                elif method == "GET" and path == "/api/discord/app":
                    if discord.client_id:
                        self._send(200, {"client_id": discord.client_id})
                    else:
                        self._send(404, {"error": "no Discord application"})
                elif method == "POST" and path == "/api/discord/start":
                    b = self._body()
                    uid = self._user()[0] if b.get("mode") == "link" else None
                    self._send(200, discord.start(b.get("mode", "login"), uid, self._ip()))
                elif method == "POST" and path == "/api/discord/poll":
                    out = discord.poll(str(self._body().get("poll", "")))
                    if out.get("token"):
                        self._admit(out["token"])
                    self._send(200, out)
                elif method == "POST" and path == "/api/discord/unlink":
                    self._body()
                    uid, _ = self._user()
                    accounts.unlink_discord(uid)
                    self._send(200, {"status": "unlinked", **accounts.discord_info(uid)})
                elif method == "GET" and path == "/auth/discord":
                    status, page, cookie = discord.callback(self._query())
                    self._discord_page(status, page, cookie)
                elif method == "POST" and path == "/auth/discord":
                    form = dict(urllib.parse.parse_qsl(self._raw_body(2048).decode("utf-8", "replace")))
                    jar = http.cookies.SimpleCookie(self.headers.get("Cookie", ""))
                    given = jar[DISCORD_COOKIE].value if DISCORD_COOKIE in jar else ""
                    status, page = discord.confirm(form, given)
                    self._discord_page(status, page, "" if status != 403 else None)
                elif method == "GET" and path == "/api/modes":
                    self._send(200, {"modes": list(MODES)})
                elif path.startswith("/api/matches/") and method == "GET":
                    self._send(200, records.match_info(path.split("/")[3]))
                elif method == "GET" and path == "/api/leaderboard":
                    q = self._query()
                    mode = q.get("mode", RANKED_MODES[0])
                    if mode not in MODES:
                        raise ApiError(400, "unknown mode")
                    try:
                        limit = int(q.get("limit", "50"))
                    except ValueError:
                        raise ApiError(400, "limit must be a number")
                    self._send(200, {"mode": mode, "players": records.leaderboard(mode, limit),
                                     "placement_games": PLACEMENT_GAMES})
                elif method == "GET" and path == "/api/eashl":
                    self._send(200, records.eashl())
                elif method == "POST" and path == "/api/server/club-game":
                    b = self._body()
                    given = self.headers.get("X-Server-Key", "")
                    if not server_key or not hmac.compare_digest(given.encode(), server_key.encode()):
                        raise ApiError(403, "bad server key")
                    self._server_post(path, lambda: records.server_club_game(
                        str(b.get("game_id", "")), b.get("home"), b.get("away"), b.get("overtime", False)))
                elif method == "GET" and path == "/api/players":
                    seen = {n.lower() for n in accounts.seen_recently()}
                    playing = {n.lower() for n in tunnel.online_users()} if tunnel else set()
                    players = [dict(p, status=status_of(p["username"], p["username"].lower() in playing,
                                                        p["username"].lower() in seen))
                               for p in players_raw()]
                    self._send(200, {"players": players})
                elif method == "GET" and path == "/api/summary":
                    out = records.summary()
                    out["online"] = tunnel.online_count() if tunnel else 0
                    out["players_online"] = len(online_names()[1])
                    self._send(200, out)
                elif method == "GET" and path == "/api/status":  # counts only, for the Discord bot's /status
                    blaze = presence.blaze()
                    self._send(200, {
                        "uptime_s": int(time.time() - started), "blaze": blaze,
                        "matches": sum(1 for g in presence.games() if g["playing"]),
                        "tunnel_games": tunnel.online_count() if tunnel else 0,
                        "latency": telemetry.recent_quality() if telemetry else None,
                        "release": releases.latest("windows")[1], "restart_at": restart.at()})
                elif method == "POST" and path == "/api/activity":
                    _, name = self._user()
                    presence.activity(name, self._body())
                    self._send(200, {})
                elif method == "POST" and path == "/api/live":
                    _, name = self._user()
                    board = presence.live(name, self._body())
                    if telemetry:
                        telemetry.board(name, board)
                    self._send(200, {})
                elif method == "GET" and path == "/api/lobbies":
                    self._send_raw(200, lobbies_raw())
                elif method == "POST" and path == "/api/spectate":
                    b = self._body()
                    uid, name = self._user()
                    game_id = str(b.get("gameId", ""))
                    info = observers.watchable(game_id) if game_id.isdigit() and observers.can_watch(game_id) else None
                    if info is None:
                        raise ApiError(404, "that game can't be watched right now")
                    wait = spectate_presses.wait(str(uid))
                    if wait:
                        raise _too_many(wait)
                    spectate_presses.add(str(uid))
                    out = remote.request(uid, game_id, info["mode"])
                    log.info("spectate: %s asked to watch game %s (%s)", name, game_id, out["status"])
                    self._send(200, out)
                elif method == "GET" and path == "/api/spectate/pending":
                    uid, _ = self._user()
                    # ?wait=N: held up to N (<= SPECTATE_HOLD) seconds until a Watch comes.
                    wait = self._query().get("wait", "0")
                    p = remote.pending(uid, wait=min(int(wait), SPECTATE_HOLD) if wait.isdigit() else 0)
                    if p is None:
                        self.send_response(204)
                        self.end_headers()
                    else:
                        self._send(200, p)
                elif method == "POST" and path == "/api/spectate/ack":
                    b = self._body()
                    uid, _ = self._user()
                    if b.get("result") not in SPECTATE_RESULTS:
                        raise ApiError(400, "result must be joined, busy, not_online or failed")
                    if not remote.ack(uid, str(b.get("id", "")), b["result"]):
                        raise ApiError(404, "no such request")
                    self._send(200, {})
                elif method == "GET" and path == "/api/spectate/status":
                    uid, _ = self._user()
                    self._send(200, remote.status(uid))
                elif method == "POST" and (m := re.fullmatch(r"/api/rink/([^/]+)", path)) and rink.enabled:
                    raw = self._raw_body(RINK_MAX_BODY)  # read first: a reply before the body resets the connection
                    if not rink.check_key(self.headers.get("X-Rink-Key", "")):
                        raise ApiError(403, "bad rink key")
                    try:
                        self._send(200, {"samples": rink.ingest(m.group(1), raw)})
                    except SpectateError as e:
                        raise ApiError(e.status, e.message)
                elif method == "GET" and (m := re.fullmatch(r"/api/rink/([^/]+)/stream", path)) and rink.enabled:
                    self._rink_stream(m.group(1))
                elif method == "GET" and path == "/api/online":
                    if self._token():  # RinkSide's poll keeps its player online
                        try:
                            self._user()
                        except ApiError:
                            pass
                    self._send_raw(200, online_raw())
                elif method == "GET" and path.startswith("/api/players/"):
                    parts = [urllib.parse.unquote(p) for p in path[len("/api/players/"):].split("/")]
                    if len(parts) == 1:
                        self._send(200, records.player(parts[0]))
                    elif len(parts) == 2 and parts[1] == "history":
                        self._send(200, records.rating_history(parts[0]))
                    elif len(parts) == 2 and parts[1] == "last-ranked":
                        last = records.last_ranked(parts[0])
                        if last is None:
                            raise ApiError(404, "no ranked games yet")
                        self._send(200, last)
                    elif len(parts) == 3 and parts[1] == "vs":
                        self._send(200, records.head_to_head(parts[0], parts[2]))
                    elif len(parts) == 2 and parts[1] == "otp":
                        # The in-game lobby player card: the Team Play line (OtpLines).
                        try:
                            line = otp_lines.line(parts[0], fresh=self._query().get("fresh") == "1")
                        except SpectateError as e:
                            raise ApiError(e.status, e.message)
                        if line is None:
                            raise ApiError(404, "unknown player")
                        self._send(200, line)
                    else:
                        raise ApiError(404, "not found")
                elif path == "/api/friends" and method in ("GET", "POST") and friends:
                    uid, _ = self._user()
                    if method == "POST":
                        self._send(200, {"status": friends.request(uid, str(self._body().get("username", "")))})
                    else:
                        listing = friends.listing(uid)
                        online = (lambda n: tunnel.online(accounts.xuid(n))) if tunnel else (lambda n: False)
                        pics = accounts.avatars(listing["friends"] + listing["incoming"] + listing["outgoing"])
                        seen = {n.lower() for n in accounts.seen_recently()}
                        listing["friends"] = [{"username": n, "online": online(n), "status": status_now(n, seen),
                                               "avatar": pics.get(n.lower(), "")} for n in listing["friends"]]
                        listing["avatars"] = {n: pics[n.lower()] for n in listing["incoming"] + listing["outgoing"]
                                              if n.lower() in pics}
                        self._send(200, listing)
                elif path == "/api/card-backgrounds/secret" and method == "POST":
                    uid, name = self._user()
                    code = self._body().get("code")
                    bg = CARD_SECRETS.get(code) if isinstance(code, str) else None
                    if not bg:
                        raise ApiError(404, "nothing here")
                    accounts.grant_card(name, bg, True)
                    log.info("card secret: %s unlocked %s", name, bg)
                    self._send(200, {"unlocked": bg})
                elif path == "/api/card-backgrounds/redeem" and method == "POST":
                    uid, name = self._user()
                    try:
                        line = otp_lines.line(name, fresh=True)  # the game that earned it may have just ended
                    except SpectateError:
                        raise ApiError(503, "your EASHL games can't be read right now")
                    card, state = accounts.redeem_card(uid, int((line or {}).get("games") or 0))
                    log.info("card redeem: %s got %s", name, card)
                    self._send(200, {"unlocked": card, "redeem": state})
                elif path == "/api/card-backgrounds" and method in ("GET", "POST"):
                    uid, name = self._user()
                    equipped, grants = accounts.card_state(uid)
                    try:
                        line = otp_lines.line(name, fresh=self._query().get("fresh") == "1")
                    except SpectateError:
                        line = None
                    if method == "POST":
                        bg = self._body().get("id")
                        if not isinstance(bg, str) or bg not in CARD_BACKGROUNDS:
                            raise ApiError(400, "no such card background")
                        stat = CARD_BACKGROUNDS[bg][0]
                        if not card_unlocked(bg, line, grants):
                            if line is None and stat not in ("", "granted", "secret", "random"):
                                raise ApiError(503, "your EASHL line can't be read right now")
                            raise ApiError(403, "that card background is locked")
                        accounts.set_card_bg(uid, bg)
                        self._send(200, {"equipped": bg})
                    else:
                        self._send(200, {"equipped": equipped, "line": line is not None, "backgrounds": [
                            {"id": bg, "stat": stat, "need": need, "granted": bg in grants,
                             "progress": int(bg in grants) if stat in ("granted", "random") else
                             int((line or {}).get(stat) or 0) if stat else 0,
                             "unlocked": card_unlocked(bg, line, grants)}
                            for bg, (stat, need) in CARD_BACKGROUNDS.items()
                            if stat != "secret" or bg in grants],
                            "redeem": redeem_state(int((line or {}).get("games") or 0), accounts.card_redeems(uid), grants)})
                elif path.startswith("/api/friends/") and method == "DELETE" and friends:
                    uid, _ = self._user()
                    friends.remove(uid, urllib.parse.unquote(path[len("/api/friends/"):]))
                    self._send(200, {"status": "removed"})
                elif path == "/api/chat" and method == "GET":
                    _, name = self._user()
                    q = self._query()
                    try:
                        last = int(q.get("after", "0"))
                    except ValueError:
                        raise ApiError(400, "after must be a number")
                    # ?game=<Blaze game id>: that game's post-game room (GameChat), its players only.
                    self._send(200, game_chat.after(q["game"], name, last) if q.get("game") else chat.after(last))
                elif path == "/api/chat" and method == "POST":
                    b = self._body()
                    uid, name = self._user()
                    if refusal := moderation.chat_refusal(uid):
                        raise refusal
                    if b.get("game"):
                        self._send(200, {"id": game_chat.post(str(b["game"]), name, chat.accept(name, b.get("text")))})
                    else:
                        self._send(200, {"id": chat.post(name, b.get("text"))})
                elif path == "/api/gmc/roster" and method in ("GET", "POST", "DELETE"):
                    self._send(200, self._gmc_roster(method))
                elif path == "/api/gmc/leagues" and method == "GET":
                    self._send(200, self._gmc_leagues())
                elif method == "DELETE" and path.startswith("/api/gmc/leagues/"):
                    self._send(200, self._gmc_leagues(path[len("/api/gmc/leagues/"):]))
                elif method == "POST" and path == "/api/reports":
                    self._send(200, {"report": self._report()})
                elif method == "POST" and path == "/api/desync":
                    self._send(200, {"trace": self._desync_trace()})
                elif method == "POST" and path == "/api/netstats" and telemetry:
                    try:
                        b = json.loads(self._raw_body(MAX_NETSTATS) or b"{}")
                    except ValueError:
                        raise ApiError(400, "invalid JSON")
                    uid, _ = self._uploader("netstats")
                    if not isinstance(b, dict) or not telemetry.netstats(uid, b):
                        raise ApiError(400, "expected an object of numbers")
                    self._send(200, {})
                elif method == "POST" and path == "/api/server/telemetry" and telemetry:
                    raw = self._raw_body(telemetry.max_body)  # read first: a reply before the body resets the connection
                    self._server_key()
                    wait = telemetry_posts.wait(self._ip())
                    if wait:
                        raise _too_many(wait)
                    telemetry_posts.add(self._ip())
                    accepted, rejected = telemetry.ingest(raw)
                    self._send(200, {"accepted": accepted, "rejected": rejected})
                elif method == "POST" and (m := re.fullmatch(r"/api/ticklog/([^/]+)", path)) and ticklogs:
                    raw = self._raw_body(ticklogs.max_chunk)  # read first: a reply before the body resets the connection
                    offset = self._query().get("offset", "")
                    status, answer = ticklogs.append(self.headers.get("X-Node", ""), self.headers.get("X-Node-Mac", ""),
                                                     m.group(1), int(offset) if offset.isdigit() else -1, raw)
                    self._send(status, answer)
                elif method == "GET" and path == "/api/server/telemetry" and telemetry:
                    self._server_key()
                    self._send(200, telemetry.admin())
                elif method == "POST" and path == "/api/server/results":
                    b = self._body()  # read first: a reply before the body resets the connection
                    given = self.headers.get("X-Server-Key", "")
                    if not server_key or not hmac.compare_digest(given.encode(), server_key.encode()):
                        raise ApiError(403, "bad server key")
                    self._server_post(path, lambda: records.server_result(
                        str(b.get("match_id", "")), b.get("mode", ""), str(b.get("host", "")),
                        str(b.get("guest", "")), b.get("host_score"), b.get("guest_score")))
                elif method == "POST" and path == "/api/server/tunnel":
                    b = self._body()
                    given = self.headers.get("X-Server-Key", "")
                    if not server_key or not hmac.compare_digest(given.encode(), server_key.encode()):
                        raise ApiError(403, "bad server key")
                    try:
                        self._send(200, tunnel_lookup(b))
                    except (KeyError, TypeError, ValueError):
                        raise ApiError(400, "bad lookup")
                elif method == "POST" and path == "/api/server/presence":
                    b = self._body()
                    given = self.headers.get("X-Server-Key", "")
                    if not server_key or not hmac.compare_digest(given.encode(), server_key.encode()):
                        raise ApiError(403, "bad server key")
                    slot = str(self.headers.get("X-Blaze-Slot") or b.get("slot") or "")[:16]
                    count = presence.update(b.get("players"), b.get("rooms"), b.get("games"), slot,
                                            b.get("draining") is True)
                    game_chat.note_games(b.get("games"))
                    for notice in (releases.announcement(), restart.announcement()):
                        if notice:
                            chat.announce(notice)
                    # Bans and chat mutes for Blaze: no game chat from these; the banned are signed
                    # out once out of a game (online/blazeserver/Presence.cs).
                    self._send(200, {"players": count,
                                     "outdated": [n.lower() for n in tunnel.outdated_users()] if tunnel else [],
                                     "chat_muted": moderation.chat_muted_names(),
                                     "banned": moderation.banned_names()})
                elif method == "POST" and path == "/api/server/forfeit":
                    b = self._body()
                    given = self.headers.get("X-Server-Key", "")
                    if not server_key or not hmac.compare_digest(given.encode(), server_key.encode()):
                        raise ApiError(403, "bad server key")
                    quitter, opponent = str(b.get("quitter", "")), str(b.get("opponent", ""))
                    self._server_post(path, lambda: records.server_forfeit(
                        str(b.get("match_id", "")), b.get("mode", ""), quitter, opponent, b.get("elapsed"),
                        b.get("no_forfeit") is True, presence.forfeit_score(opponent, quitter)))
                elif method == "GET" and (m := re.fullmatch(r"/player/([^/]+)", path)):
                    self._player_page(urllib.parse.unquote(m.group(1)))
                elif method == "GET" and (m := re.fullmatch(r"/og/player/([^/]+)\.png", path)):
                    self._player_card(urllib.parse.unquote(m.group(1)))
                elif method == "GET" and path == "/rosters/latest.json" and self._rosters_info():
                    pass
                elif method == "GET" and path == "/rosters/latest.nhlpack" and self._rosters():
                    pass
                elif path.startswith("/api/admin/") and admin:
                    uid, name = self._user()
                    if not admin.is_admin(uid):
                        raise ApiError(403, "admins only")
                    body = self._body() if method == "POST" else {}
                    self._send(*admin.route(method, path[len("/api/admin/"):], self._query(), body, name))
                elif method == "GET" and path == "/admin" and self._static("/admin.html"):
                    pass
                elif method == "GET" and path in ("/terms", "/privacy") and self._static(path + ".html"):
                    pass
                elif method == "GET" and not path.startswith("/api/") and self._static(path):
                    pass
                else:
                    raise ApiError(404, "not found")
            except ApiError as e:
                refused = self._drain() or e
                self._send(refused.status, {"error": refused.message})
            except Exception:
                log.exception("unhandled error")
                refused = self._drain() or ApiError(500, "internal error")
                self._send(refused.status, {"error": refused.message})

        def _drain(self) -> ApiError | None:
            """Reads a body no route read (refused before reading it, or no such route): answering
            with it unread resets the connection, sometimes before the client reads the answer.
            A body that can't be read (a bad Content-Length or chunk) gives its 400, the answer then."""
            if self._unread:
                try:
                    self._raw_body(MAX_DRAIN)
                except ApiError as e:
                    return e if e.status == 400 else None
            return None

        def do_GET(self):
            self._dispatch("GET")

        def do_POST(self):
            self._dispatch("POST")

        def do_DELETE(self):
            self._dispatch("DELETE")

    return Handler


class HttpServer(ThreadingHTTPServer):
    """The API's HTTP server. socketserver listens with a queue of 5 waiting connections: when the
    server was busy (a restart, a burst of launchers and league requests) more were refused (the
    kernel logged SYN flooding on :8470 and ListenOverflows climbed past a thousand)."""
    request_queue_size = 256


class MatchServer:
    """Accounts, records and the game tunnel; start() runs the HTTP server on a thread. role "api": no UDP
    side here; the tunnel processes at tunnel_urls (tunnelsplit.py, --role tunnel) have it."""

    def __init__(self, db: str, host: str = "0.0.0.0", http_port: int = 8470,
                 rosters: str | None = None, server_key: str | None = None,
                 tunnel_port: int = 47801, updates: str | None = None,
                 discord_client_id: str | None = None, discord_secret: str | None = None,
                 public_url: str | None = None, discord_bot_token: str | None = None,
                 discord_public_key: str | None = None, gmc_template: str | None = None,
                 telemetry_dir: str | None = None, telemetry_days: int = 30, upload_guard: bool = True,
                 node_keys: str | None = None, ticklog_dir: str | None = None, ticklog_days: int = 14,
                 ticklog_max_gb: float = 5, blaze_api: str | None = None, observer_key: str | None = None,
                 rink_key: str | None = None, admins_file: str | None = None, discord_bot: bool = True,
                 league_port: int = 0, staging_url: str | None = None, main_server_url: str | None = None,
                 role: str = "all", tunnel_urls: list[str] | None = None, require_hwid: bool = False):
        self.accounts = Accounts(db)
        def warn_refused_names():  # off the start: ~2 ms a name
            if refused := self.accounts.refused_names():
                log.warning("%d username(s) break the username rules: %s", len(refused), ", ".join(refused[:50]))
        threading.Thread(target=warn_refused_names, name="name-check", daemon=True).start()
        self._stopped = threading.Event()  # ends the online sampler on stop()
        # The watchable games; asked of Blaze only while its presence report lists any game.
        apis = blaze_apis(blaze_api)
        if set(apis) <= {""}:
            self.observers = Observers(blaze_api, observer_key, active=lambda: self.presence.any_games())
        else:  # Blaze slots: "a=<url>,b=<url>"
            self.observers = SlotObservers(apis, observer_key, active=lambda slot: self.presence.any_games(slot),
                                           draining=lambda slot: self.presence.slot_draining(slot))
        self.otp_lines = OtpLines(apis, observer_key)       # the lobby player card's EASHL line
        self.rink = RinkFeed(rink_key)                       # the website's live 2D rink
        self.remote = RemoteSpectate()                       # website Watch -> the player's game
        self.discord = DiscordAuth(self.accounts, discord_client_id, discord_secret, public_url)
        self.pictures = DiscordPictures(self.accounts, discord_bot_token)
        self.records = Records(self.accounts)
        self.presence = Presence()  # what players are doing and the lobby rooms (the Blaze server's)
        # The bot here unless it runs as a service of its own (discordbot.py, discord_bot=False).
        self.bot = DiscordBot(LocalBotData(self.records, self.accounts, self.presence), discord_client_id,
                              discord_bot_token if discord_bot else None, public_url, discord_public_key)
        self.cards = PlayerCards(self.records, public_url)
        self.friends = Friends(self.accounts)
        self.releases = ReleaseGate(updates)
        self.role = role
        if role == "api":
            from tunnelsplit import TunnelClient
            self.tunnel = TunnelClient(tunnel_urls or [], server_key or "", self.accounts.xuid)
        else:
            self.tunnel = Tunnel(host, tunnel_port, self.friends)
            self.tunnel.presence = self.presence
            self.tunnel.gate = self.releases if updates else None
        self.gmc = None
        if gmc_template:
            from gmconnected import GmConnected
            accounts = self.accounts

            def identify(headers, ip):
                """The league service's player: the launcher's game ticket (the game sends it
                with each league request, online/client/gm-connected/league_transport.cpp), as the game's XUID."""
                user = accounts.user_for_ticket(headers.get("X-RinkSide-Ticket") or "")
                return accounts.xuid(user[1]) if user else None  # a renamed account's stays its first name's

            def name_of(headers):
                user = accounts.user_for_ticket(headers.get("X-RinkSide-Ticket") or "")
                return user[1] if user else ""

            self.gmc = GmConnected(str(pathlib.Path(db).resolve().parent / "gmconnected.db"), gmc_template, identify,
                                   name_of)
            # Leagues of a 30-team template start again on a 32-team one (GmConnected.restart_for_template).
            self.gmc.restart_for_template()
            if role != "api":
                self.tunnel.gmc = self.gmc
        self.telemetry = None
        if telemetry_dir != "off":
            from telemetry import Telemetry
            self.telemetry = Telemetry(pathlib.Path(telemetry_dir or pathlib.Path(db).resolve().parent / "telemetry"),
                                       telemetry_days)
        self.ticklogs = None
        if node_keys:
            from ticklogs import TickLogs, parse_keys
            self.ticklogs = TickLogs(pathlib.Path(ticklog_dir or pathlib.Path(db).resolve().parent / "ticklogs"),
                                     parse_keys(pathlib.Path(node_keys).read_text().splitlines()), ticklog_days,
                                     int(ticklog_max_gb * 1024 ** 3))
        # A restart announced before this one started has happened now.
        self.restart = RestartWarning(str(pathlib.Path(db).resolve()) + ".restart")
        self.restart.clear()
        self.moderation = Moderation(self.accounts)
        if role != "api":  # a tunnel of its own: told of voice mutes as they change
            tunnel = self.tunnel
            self.moderation.listeners.append(lambda muted: setattr(tunnel, "voice_muted", muted))
            self.moderation.refresh()
        self.admin = AdminDashboard(self.accounts, self.records, self.presence, self.tunnel, admins_file,
                                    self.restart, self.friends, self.moderation)
        self.http = HttpServer((host, http_port), make_handler(
            self.accounts, self.records, rosters, server_key,
            pathlib.Path(db).resolve().parent / "reports", self.friends, self.tunnel,
            presence=self.presence, releases=self.releases, discord=self.discord, pictures=self.pictures,
            bot=self.bot, cards=self.cards, gmc=self.gmc, telemetry=self.telemetry, upload_guard=upload_guard,
            ticklogs=self.ticklogs, observers=self.observers, otp_lines=self.otp_lines, rink=self.rink, remote=self.remote,
            admin=self.admin, restart=self.restart, staging_url=staging_url, main_server_url=main_server_url,
            moderation=self.moderation, require_hwid=require_hwid))
        self.http_port = self.http.server_address[1]
        # GM Connected's league service on the port the game asks for it (80: online/client/gm-connected/league_transport.cpp
        # IsLeagueService). Production has Caddy there; a local test (tools/e2e/online_test.ps1) has this.
        self.league_http = (HttpServer((host, league_port), self.http.RequestHandlerClass)
                            if league_port else None)

    def start(self) -> None:
        if self.role != "api":
            self.tunnel.start()
        self.observers.start()
        if self.pictures.enabled:
            self.pictures.start()
        if self.bot.enabled:
            threading.Thread(target=self.bot.setup, daemon=True, name="discord-bot").start()
        threading.Thread(target=self.http.serve_forever, args=(HTTP_POLL,), daemon=True, name="http").start()
        if self.league_http:
            threading.Thread(target=self.league_http.serve_forever, args=(HTTP_POLL,), daemon=True, name="league-http").start()
        self.sampler = threading.Thread(target=self._sample_online, daemon=True, name="online-samples")
        self.sampler.start()

    def _sample_online(self) -> None:
        """Who's online, every SAMPLE_EVERY seconds, for the admin dashboard's charts."""
        while not self._stopped.wait(SAMPLE_EVERY):
            try:
                self.admin.sample()
                self.moderation.voice_muted_ids()  # a mute or ban that ran out reaches the tunnel
            except Exception:  # noqa: BLE001 - a bad sample must not stop the next
                log.exception("online sample")

    def stop(self) -> None:
        self._stopped.set()
        self.observers.stop()
        self.http.shutdown()
        self.http.server_close()
        if self.league_http:
            self.league_http.shutdown()
            self.league_http.server_close()
        if self.role != "api":
            self.tunnel.close()


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--db", default="matchserver.db")
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--http-port", type=int, default=8470)
    ap.add_argument("--tunnel-port", type=int, default=47801, help="UDP port of the game tunnel")
    ap.add_argument("--role", choices=("all", "tunnel", "api"), default="all",
                    help="all (default): one process; tunnel: only the UDP side (game tunnel, voice; "
                    "tunnelsplit.py), which a deploy of the api never restarts; api: everything "
                    "else. Both split roles need the server key")
    ap.add_argument("--control", default="127.0.0.1:47802", metavar="HOST:PORT",
                    help="--role tunnel: where its control HTTP for the api process listens (server key; "
                    "off loopback, keep it on a private network or behind TLS)")
    ap.add_argument("--tunnel-url", default="http://127.0.0.1:47802",
                    help="--role api: the tunnel processes' control addresses, comma-separated")
    ap.add_argument("--api-url", help="--role tunnel: the api process (default http://127.0.0.1:<--http-port>)")
    ap.add_argument("--rosters", help="roster pack the launcher offers (tools/content/roster_pack.py)")
    ap.add_argument("--server-key", help="shared key the Blaze server reports results with "
                    "(MatchServerKey in its zamboni-config.yml)")
    ap.add_argument("--server-key-file", help="read --server-key from this file")
    ap.add_argument("--set-role", nargs=2, metavar=("USERNAME", "ROLE"),
                    help="give a player a gamertag role (dev, donator, or one an admin added" +
                    ", or none to clear) in --db, then exit")
    ap.add_argument("--set-verified", nargs=2, metavar=("USERNAME", "ON_OFF"),
                    help="give (on) or take (off) a player's verified badge in --db, then exit")
    ap.add_argument("--ips", metavar="USERNAME",
                    help="print the addresses an account was seen from in --db and the other accounts on each, then exit")
    ap.add_argument("--reset-password", metavar="USERNAME",
                    help="give an account a temporary password in --db (printed), then exit")
    ap.add_argument("--announce-restart", type=float, metavar="MINUTES",
                    help="warn the games that the servers restart in MINUTES (0 takes it back): the running "
                    "match server of this --db shows it, counting down, in every game's corner, then exit")
    ap.add_argument("--updates", help="the launcher update folder (/opt/nhl/updates): game tickets "
                    "only for launchers on the newest release published there")
    ap.add_argument("--no-discord-bot", action="store_true",
                    help="the Discord bot runs as a service of its own (discordbot.py): don't register or "
                    "answer its commands here")
    ap.add_argument("--admins-file", help="the Discord ids (one a line) allowed into the admin dashboard "
                    "(/admin); read again when it changes. No file, no admins")
    ap.add_argument("--require-hwid", action="store_true",
                    help="refuse a sign-in or game ticket without the launcher's hardware ID (X-RinkSide-Hwid): "
                    "turn on once every player has a launcher that sends it")
    ap.add_argument("--league-port", type=int, default=0,
                    help="also serve HTTP on this port: GM Connected asks for its league service on port 80 "
                    "of the server (production has Caddy there; a local test needs --league-port 80)")
    ap.add_argument("--gmc-template", help="GM Connected: the league template (tools/content/gmc_template.py, "
                    ".json or .json.gz); the league service is off without it")
    ap.add_argument("--public-url", help="the address players reach this server at "
                    "(https://<server>): Discord sends sign-ins back to <it>/auth/discord")
    ap.add_argument("--discord-client-id", help="the Discord application's client id (sign in with Discord)")
    ap.add_argument("--discord-secret-file", help="file holding the Discord application's client secret")
    ap.add_argument("--discord-bot-token-file", help="file holding the Discord application's bot token: "
                    "keeps linked players' Discord pictures current, and runs the /leaderboard and /stats bot")
    ap.add_argument("--discord-public-key", help="the Discord application's public key (hex); learned with "
                    "the bot token when not given")
    ap.add_argument("--staging-url-file", help="file holding the staging server's address (one line), "
                    "handed to dev accounts by /api/staging")
    ap.add_argument("--main-server-url", help="on a staging server: the main server's address, whose dev "
                    "sessions sign in here (/api/auth/main); empty or unset turns that off")
    ap.add_argument("--telemetry-dir", help="where the relay's and Blaze's telemetry lines and players' netstats "
                    "are kept, a JSONL file a UTC day (default: telemetry/ next to --db); off: no telemetry, "
                    "no /api/netstats, no live quality or goals on /api/lobbies")
    ap.add_argument("--telemetry-days", type=lambda v: int(v) if int(v) >= 1 else ap.error("--telemetry-days must be at least 1"),
                    default=30, help="days of telemetry files kept (default 30)")
    ap.add_argument("--upload-guard", choices=("on", "off"), default="on",
                    help="reports, sync traces and netstats: accept the game ticket as well as the sign-in, "
                    "and at most UPLOADS_PER_HOUR per account (default on)")
    ap.add_argument("--node-keys", help="game hosts' node keys, Blaze's NodeKeysFile (\"<node id> <64 hex>\" "
                    "lines): turns on POST /api/ticklog, where rinkside-node ships relay tick logs")
    ap.add_argument("--ticklog-dir", help="where shipped tick logs are kept, a file per match "
                    "(default: ticklogs/ next to --db)")
    ap.add_argument("--ticklog-days", type=lambda v: int(v) if int(v) >= 1 else ap.error("--ticklog-days must be at least 1"),
                    default=14, help="days shipped tick logs are kept (default 14)")
    ap.add_argument("--ticklog-max-gb", type=float, default=5,
                    help="cap on all shipped tick logs together: the oldest go first, then posts get 507 (default 5)")
    ap.add_argument("--blaze-api", default=os.environ.get("RINKSIDE_BLAZE_API"),
                    help="the Blaze server's API, http://<host>:<ApiServerPort>/<ApiServerIdentifier> "
                    "(env RINKSIDE_BLAZE_API): watcher lists on /api/lobbies, with an observer key; with Blaze "
                    "slots, a=<url>,b=<url>")
    ap.add_argument("--observer-key-file", help="file holding the Blaze server's ObserverKey "
                    "(else env RINKSIDE_OBSERVER_KEY); no watcher lists without one")
    ap.add_argument("--rink-key-file", help="file holding the key observer copies post the live rink with "
                    "(their NHL_RINK_FEED_KEY; else env RINKSIDE_RINK_KEY); the rink is off without one")
    ap.add_argument("-v", "--verbose", action="store_true")
    # Test knobs for the black-box harness (online/rust/crates/match-harness); never in production.
    ap.add_argument("--test-tuning", action="store_true", help=argparse.SUPPRESS)
    ap.add_argument("--discord-api-base", help=argparse.SUPPRESS)
    args = ap.parse_args()
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(asctime)s %(levelname)s %(message)s")
    if args.test_tuning:
        global PASSWORD_COST, PLAYERS_REBUILD_MIN, ONLINE_CACHE_TTL
        # Hashes made with this cost only verify under it: a test database never meets production.
        PASSWORD_COST, PLAYERS_REBUILD_MIN, ONLINE_CACHE_TTL = 2**4, 0, 0
        log.warning("--test-tuning: TEST SETTINGS (weak password hashing, no /api/players or /api/online "
                    "cache floor). Never use this in production.")
    if args.discord_api_base:
        base = args.discord_api_base.rstrip("/")
        DiscordAuth.AUTHORIZE, DiscordAuth.TOKEN_URL = base + "/oauth2/authorize", base + "/api/oauth2/token"
        DiscordAuth.ME_URL, DiscordPictures.API = base + "/api/users/@me", base + "/api/v10/users/"
        DiscordBot.API = base + "/api/v10"
        log.warning("--discord-api-base: Discord calls go to %s (a test stand-in)", base)
    if args.set_role:
        username, role = args.set_role
        try:
            name = Accounts(args.db).set_role(username, "" if role == "none" else role)
        except ApiError as e:
            ap.error(e.message)
        print(f"{name}: {role}")
        return
    if args.set_verified:
        username, state = args.set_verified
        if state not in ("on", "off"):
            ap.error("--set-verified takes on or off")
        try:
            name = Accounts(args.db).set_verified(username, state == "on")
        except ApiError as e:
            ap.error(e.message)
        print(f"{name}: verified {state}")
        return
    if args.ips:
        try:
            rep = Accounts(args.db).ip_report(args.ips)
        except ApiError as e:
            ap.error(e.message)
        print(f"{rep['username']} (Discord {rep['discord_id'] or 'not linked'})")
        for r in rep["ips"]:
            seen = lambda t: time.strftime("%Y-%m-%d %H:%M", time.gmtime(t))
            also = ", ".join(o["username"] for o in r["also"]) or "-"
            print(f"  {r['ip']:<40} {r['kind']:<5} {seen(r['first_seen'])} .. {seen(r['last_seen'])} UTC  x{r['times']}  also: {also}")
        if not rep["ips"]:
            print("  no addresses logged yet")
        return
    if args.announce_restart is not None:
        try:
            at = RestartWarning(str(pathlib.Path(args.db).resolve()) + ".restart").set(args.announce_restart)
        except ApiError as e:
            ap.error(e.message)
        print(time.strftime("servers restart at %H:%M:%S UTC", time.gmtime(at)) if at else "restart warning taken back")
        return
    if args.reset_password:
        try:
            name, temp = Accounts(args.db).admin_reset_password(args.reset_password)
        except ApiError as e:
            ap.error(e.message)
        print(f"{name}: temporary password {temp} (they can change it in Settings)")
        return
    if args.server_key_file:
        args.server_key = pathlib.Path(args.server_key_file).read_text().strip()
    if args.role != "all" and not args.server_key:
        ap.error(f"--role {args.role} needs --server-key or --server-key-file")
    # tunnelsplit imports this file by name: the same module, not a second copy of __main__.
    sys.modules.setdefault("matchserver", sys.modules[__name__])
    if args.role == "tunnel":
        from tunnelsplit import TunnelServer
        udp = TunnelServer(args.host, args.tunnel_port, args.control,
                           args.api_url or f"http://127.0.0.1:{args.http_port}", args.server_key)
        udp.start()
        log.info("game tunnel on udp :%d, control on %s, api %s", udp.tunnel.port,
                 args.control, udp.link.url)
        try:
            threading.Event().wait()
        except KeyboardInterrupt:
            udp.stop()
        return
    discord_secret = None
    if args.discord_secret_file and pathlib.Path(args.discord_secret_file).is_file():
        discord_secret = pathlib.Path(args.discord_secret_file).read_text().strip()
    def secret(path: str | None, env: str) -> str | None:
        """A key from its file, else from the environment."""
        if path:
            return pathlib.Path(path).read_text().strip() or None
        return os.environ.get(env) or None

    bot_token = None
    if args.discord_bot_token_file and pathlib.Path(args.discord_bot_token_file).is_file():
        bot_token = pathlib.Path(args.discord_bot_token_file).read_text().strip() or None
    staging_url = None
    if args.staging_url_file and pathlib.Path(args.staging_url_file).is_file():
        staging_url = pathlib.Path(args.staging_url_file).read_text().strip() or None
    server = MatchServer(args.db, args.host, args.http_port, args.rosters,
                         args.server_key, args.tunnel_port, args.updates,
                         args.discord_client_id, discord_secret, args.public_url, bot_token,
                         args.discord_public_key, args.gmc_template, args.telemetry_dir, args.telemetry_days,
                         args.upload_guard == "on", args.node_keys, args.ticklog_dir, args.ticklog_days,
                         args.ticklog_max_gb, args.blaze_api,
                         secret(args.observer_key_file, "RINKSIDE_OBSERVER_KEY"),
                         secret(args.rink_key_file, "RINKSIDE_RINK_KEY"), args.admins_file,
                         discord_bot=not args.no_discord_bot, league_port=args.league_port,
                         staging_url=staging_url, main_server_url=args.main_server_url or None,
                         role=args.role, tunnel_urls=[u.strip() for u in args.tunnel_url.split(",") if u.strip()],
                         require_hwid=args.require_hwid)
    if not server.observers.enabled:
        log.info("watcher lists are off (needs --blaze-api and --observer-key-file or RINKSIDE_OBSERVER_KEY)")
    if not server.rink.enabled:
        log.info("the live rink is off (needs --rink-key-file or RINKSIDE_RINK_KEY)")
    if not server.discord.enabled:
        log.info("sign in with Discord is off (needs --public-url, --discord-client-id, --discord-secret-file)")
    if not server.pictures.enabled:
        log.info("Discord pictures refresh on Discord sign-in only (no --discord-bot-token-file)")
    server.start()
    if server.role != "api":
        log.info("http on :%d, game tunnel on udp :%d, modes %s", server.http_port,
                 server.tunnel.port, ", ".join(MODES))
    else:
        log.info("http on :%d, modes %s; tunnels at %s", server.http_port, ", ".join(MODES),
                 ", ".join(server.tunnel.urls))
    try:
        threading.Event().wait()
    except KeyboardInterrupt:
        server.stop()


if __name__ == "__main__":
    main()
