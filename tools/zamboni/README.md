# Vendored Zamboni game servers

ZamboniDedicated (Online Team Play / shootout game server),
ZamboniGameServerProvider (starts one per game) and ZamboniUltimateTeam (Hockey
Ultimate Team: the CardHouse component), from https://github.com/ZamboniDevelopment
at 34ae1a7, c16e00a and e0acdf3, MIT (see each LICENSE).

Kept here so RinkSide's fixes ship with the Blaze server (tools/blazeserver
references the provider project):

- Dedicated.cs: joining players are matched by address with a queue of slots per
  address (friends behind one router share a public IP), and every loopback
  address counts as one host (same-PC tests).
- ZamboniUltimateTeam: a club's credits never drop below UltimateTeam.MinimumCredits
  (the server's HutMinimumCredits: unlimited coins); a player's own unfinished name
  reservation does not block their club name; empty text fields of a club are stored
  empty. Its Static card tables: the player, jersey and logo cards are made by
  tools/hut_cards.py from the roster (the NHL 12 originals are in Static/source).
