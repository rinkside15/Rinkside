# Vendored Zamboni game servers

ZamboniDedicated (Online Team Play / shootout game server) and
ZamboniGameServerProvider (starts one per game), from
https://github.com/ZamboniDevelopment at 34ae1a7 and c16e00a, MIT (see each LICENSE).

Kept here so RinkSide's fixes ship with the Blaze server (tools/blazeserver
references the provider project):

- Dedicated.cs: joining players are matched by address with a queue of slots per
  address (friends behind one router share a public IP), and every loopback
  address counts as one host (same-PC tests).
