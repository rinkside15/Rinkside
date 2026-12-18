# blazeserver

Blaze server for NHL Legacy's own EA online mode (Xbox 360 build, protocol
`NHL16`), run against the recomp's emulated Xbox Live (`NHL_ONLINE=1`, see
`online/client`). Adapted from [Zamboni3](https://github.com/ZamboniDevelopment/Zamboni14Legacy)
(MIT, ZamboniDevelopment), the PS3/RPCS3 server for NHL 14 Legacy:

- `xboxLogin` instead of the PS3 ticket login (no PSN dependency)
- redirector on 42124, plain TDF (the Xbox client reaches it over XLSP, no SSL)
- Xbox service names (`nhl-2016-xbl2`, platform `xenon`) in preAuth
- Ultimate Team left out

## Build

Needs the .NET 8 SDK and these clones next to this repo (`../` of the repo root):

- `BlazeSDK` (github.com/ZamboniDevelopment/BlazeSDK, branch `nhl14legacy-compatability`)
- `ZamboniCommonComponents`, `ZamboniGameServerProvider`, `ZProtocol`

```
dotnet build online/blazeserver
```

## Run (same-PC test)

From a run directory (e.g. `out/blazeserver`) with `zamboni-config.yml`:

```
CoreServerIp: 127.0.0.1
ZamboniTopology: PeerHosted
StartLocalGameServerProvider: false
```

then start `online/blazeserver/bin/Debug/net8.0/blazeserver.exe` and
`scripts/e2e/online_local.ps1`. PostgreSQL is optional (stats are not saved without it).
