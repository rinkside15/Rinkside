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
- Lag (Dedicated.cs, ReliableConnection.cs): resends are capped go-back-N bursts
  (24 packets, a covered request waits 150 ms, a lost one is resent after 300 ms)
  instead of the whole backlog per resend request, which flooded a lagging player
  with thousands of packets a second; a connection that needed resending gets each
  packet twice for 5 s. During a match, a player whose oldest packet stays
  unacknowledged over 1 s for 3 s in a row, who is silent 750 ms (kicked before
  they come back), or who drops out (silent 500 ms) twice within 90 s is dropped
  (LAGKICK in the log) so the others play on instead of everyone falling into the
  game's resync loop. Why short dropouts matter: the lagger's game re-simulates
  the ticks it missed and that copy does not always land on the same state (float differences); the sync check
  (Guaranteed inputs carry each sender's record) then fails on every copy, all of
  them rewind together, and the 5th one (gNumDesyncsBeforeDisconnect) disconnects
  everyone. NETSTATS lines (Info every 30 s) show each connection; silences of
  300 ms+ in a match are logged. Test with NHL_DEDICATED_LAG (LagSim.cs, which can
  repeat the trouble every N s; never set in production; it also logs every input as
  INPUTDUMP) and NHL_DEDICATED_LAGKICK=0 (kick off).
- ZamboniUltimateTeam: a club's credits never drop below UltimateTeam.MinimumCredits
  (the server's HutMinimumCredits: unlimited coins); a player's own unfinished name
  reservation does not block their club name; empty text fields of a club are stored
  empty. Its Static card tables: the player, jersey and logo cards are made by
  tools/hut_cards.py from the roster (the NHL 12 originals are in Static/source).
