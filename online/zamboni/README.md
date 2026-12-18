# Vendored Zamboni game servers

ZamboniDedicated (Online Team Play / shootout game server),
ZamboniGameServerProvider (starts one per game) and ZamboniUltimateTeam (Hockey
Ultimate Team: the CardHouse component), from https://github.com/ZamboniDevelopment
at 34ae1a7, c16e00a and e0acdf3, MIT (see each LICENSE).

Kept here so RinkSide's fixes ship with the Blaze server (online/blazeserver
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
  game's resync loop. Why: the game's sync check (only on the host copy) compares
  every player's sync records and on any difference rewinds the whole lobby; the
  5th (gNumDesyncsBeforeDisconnect) disconnects everyone. A lagger's game
  re-simulates the ticks it missed and does not always land on the same state.
- Sync vote (SyncVote.cs): with 3+ players the game (online/client/netplay/sync_vote.cpp) no
  longer rewinds the lobby and the host sends its records too; the relay compares
  every player's records (the last 12 bytes of an input with bit 0x80 in its third
  byte, keyed by the game time in the last 4) and drops a player out of step with
  the majority twice in a row. Needs that game build: an older host still rewinds.
  NETSTATS lines (Info every 30 s) show each connection; silences of 300 ms+ in a
  match are logged. Test with NHL_DEDICATED_LAG (LagSim.cs: per-player profiles of
  delay, jitter, loss, burst loss and hitches, one direction or both, seeded, and
  can repeat the trouble every N s; never set in production; it also logs every
  input as INPUTDUMP), NHL_DEDICATED_LAGKICK=0 (no kicks) or =vote (only the sync
  vote). ZamboniSynth (RinkSide's own) plays synthetic matches against it for load
  and loss tests; see its README.
- Every other online game: Online Versus, the Online Shootout, HUT, Play a Friend
  (Dedicated.cs, the Blaze server's VersusOnGameServer, on by default; off, they are
  peer hosted; a matched pair whose direct path is faster is peer hosted anyway,
  PeerWhenFaster): with it on, head-to-head games play here too. Peer hosted, the host's game waited for the other game's input
  every tick, so either player's lag froze both; here the match runs at the server's
  pace and a lagging player falls behind on their own screen only. A Versus match that
  loses one of its two players ends (no more ticks or roster updates; the Blaze server
  ends the game for the other player): left alone in a match the game crashed. With no
  other players the combined input is the header alone (it used to carry a made-up
  Disconnected entry the game's roster did not name). PlayStarted (the first sync record
  of the match = the puck drop) times ranked forfeits on the Blaze server.
- Catch-up ticks (Dedicated.BuildAndSendCatchUpTick): a game that stalled (a PC hitch,
  loading, packets held up) keeps making inputs on its own clock, up to ~61 unused; the
  relay used one per tick, so that pile never shrank and the player's inputs reached
  everyone ~2 s late for the rest of the match (the other copy sat on "Please Wait" after
  the intro). Now, while a player has more than 4 waiting, every tick is followed by an
  extra one that carries only their next input (the others' entries Empty, as when an
  input is late): 61 waiting drain in ~2 s. No input is skipped: each player's game
  applies its own inputs from the consumed count, so dropping or folding one (tried)
  desyncs it from the others. NHL_DEDICATED_CATCHUP=0 turns it off.
- Tick clock (TickClock.cs, NHL_DEDICATED_TICKCLOCK=1, off by default): ticks 30.000 times
  a second from a thread above normal priority, sleeping until ~1 ms before each tick and
  spinning the rest. A tick that starts half a period or more late (the relay itself stalled) re-anchors
  the schedule and is logged, instead of running the missed ticks back to back as the
  Sleep(1) loop does. tools/tests/test_tick_clock.ps1 tests it; -Bench compares both clocks.
- The receive loop survives a reset (Windows reports a closed player's port as one; the
  unhandled exception took the whole Blaze server down).
- ZamboniUltimateTeam: a club's credits never drop below UltimateTeam.MinimumCredits
  (the server's HutMinimumCredits: unlimited coins); a player's own unfinished name
  reservation does not block their club name; empty text fields of a club are stored
  empty. Its Static card tables: the player, jersey and logo cards are made by
  tools/content/hut_cards.py from the roster (the NHL 12 originals are in Static/source).
