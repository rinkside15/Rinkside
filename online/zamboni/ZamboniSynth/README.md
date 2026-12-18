# ZamboniSynth

Synthetic relay load for the test rig (documentation/archive/netcode-plan-detail.md, Phase 0 track 0A). It
plays M matches of N fake players against ZamboniDedicated with the relay's own Protocol
classes, and joins the way a game does: connect, wait for the full roster, Ready, then one
input every 33.3 ms. Every 5th input is Guaranteed and carries a sync record that is the
same on every copy of a match, so the relay's SyncVote has something to judge. It reports
the tick intervals the clients saw (p50/p99/max), back-to-back ticks, and resend requests.

Build (Debug output under `bin/Debug/net8.0`):

    dotnet build online/zamboni/ZamboniSynth/ZamboniSynth.csproj -c Debug

Load test, relays in the same process as in the Blaze server (one per match, ports 6767+i):

    dotnet online/zamboni/ZamboniSynth/bin/Debug/net8.0/ZamboniSynth.dll --host --matches 5 --players 4 --seconds 30 --out out/rig/load5

Loss test: LagSim (NHL_DEDICATED_LAG, syntax in ZamboniDedicated/LagSim.cs) on client 0 of
match 0. Client k of match i sends from 127.0.0.1:(client-port + i*players + k), default 40000.

    $env:NHL_DEDICATED_LAG = "127.0.0.1:40000,dir=down,loss=0.02,seed=1"
    dotnet online/zamboni/ZamboniSynth/bin/Debug/net8.0/ZamboniSynth.dll --host --seconds 30 --out run/loss2

Against relays already running (no `--host`), e.g. a standalone relay (args: tick rate, max
players, port, log level 0-6, standalone). It stops when its last player leaves.

    dotnet online/zamboni/ZamboniSynth/bin/Debug/net8.0/ZamboniDedicated.dll 30 4 6800 2 true
    dotnet online/zamboni/ZamboniSynth/bin/Debug/net8.0/ZamboniSynth.dll --relay-port 6800 --seconds 10 --out run/ext

Other options: `--relay-ip`, `--client-port`, `--desync MATCH:SLOT` (that client's sync
state differs from game time 20 on: checks the vote and the run report).

Output in `--out`: `synth.txt` (the summary printed), `clients.csv` (per client) and, with
`--host`, `relay.log` (the relays' Info log, all matches in one file). Exit code 1 if a match
never started. Then pass/fail per scenario folder:

    python tools/analysis/rig_report.py run
