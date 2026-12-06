# Moderation: bans, hardware bans, chat and voice mutes

Summary: an admin bans an account (optionally by its hardware) or mutes its chat, its voice or both, from the admin
dashboard's Players tab. Each lasts for a set time (1 hour, 1 day, 7 days, 30 days) or until lifted, and is kept in
the history. Everything is enforced on the servers; the game and launcher only send the hardware ID and show what the
servers say.

| Sanction | Where it is enforced | Effect |
|---|---|---|
| Ban | match server (`Moderation.admit`, sign-ins and `/api/game-ticket`; `/api/server/verify`), Blaze (sign-out), tunnel (voice) | sessions and game tickets end at once; new sign-ins, game tickets and Blaze sign-ins are refused with the reason and end; muted in chat and voice; signed out of Blaze once out of a game (the match in progress is left alone, so the opponent's game is not disturbed) |
| Hardware ban | as a ban, plus the machine | every other account seen on the same machine is banned with it ("linked"); a sign-up from the machine is refused; an account that later signs in from it is banned too (`admin` "RinkSide", `linked_to` the first ban) |
| Chat mute | match server `/api/chat` (menus' chat, 403), Blaze `sendMessage` (game chat `'gcht'`) | the line goes to no one; the player is told ("You are muted in chat until ...", or a RinkSide line in the game room) |
| Voice mute | tunnel (`Tunnel._voice_packet`) | the player's voice packets go to no one; the others' players list shows them with voice off |

## Where is ...

| Concept | File and symbol |
|---|---|
| Sanctions, hardware matching, gates | `tools/matchserver/matchserver.py` `Moderation`, `parse_hwid`, `HWID_*`, `SANCTION_*`; Rust `tools/rinkside-rs/crates/matchserver/src/moderation.rs` |
| Sign-in gate | `make_handler` `_admit` (register, login, Discord poll, staging `auth/main`), `Moderation.check_machine` (before an account is made) |
| Admin routes | `AdminDashboard.route` / `_moderate`: `players/<name>/moderation` (GET), `ban`, `unban`, `mute`, `unmute` (POST) |
| Admin page | `tools/matchserver/web/admin.html`: Status column, "Banned or muted" filter, Moderate dialog |
| Game chat mute, banned sign-out | Blaze: `Presence.cs` (presence reply `chat_muted`, `banned`), `MessagingComponent.cs`; Rust `crates/blazeserver` (see [../servers/blaze.md](../servers/blaze.md)) |
| Voice mute | `Tunnel.voice_muted` (account ids), set by `Moderation.listeners` (`--role all`) or the presence pull (`tunnelsplit.py` `TunnelServer.pull`, `voice_muted` in the `presence` op) |
| Hardware ID | `rinkside-launcher/crates/core/src/hwid.rs`; sent by `rinkside-launcher/crates/core/src/http.rs` `send` for `hwid::wants_hwid` paths |
| Ban reason in the launcher | `rinkside-launcher/crates/launcher/src/app.rs` `notice` (30 s toast) for a 403 from a sign-in or the game ticket (`LaunchPrep.refused`: not started online) |
| Mute reason in the game | `src/account.cpp` `SendGlobalChat` returns the server's refusal; `src/chat.cpp` shows "Message not sent: ..." |

## The hardware ID

Sent as `X-RinkSide-Hwid: v1;tpm=<h>;smb=<h>;dsk=<h>;mac=<h>` with `/api/register`, `/api/login`,
`/api/discord/poll`, `/api/auth/main` and `/api/game-ticket` only, never to another host. Each `<h>` is
`SHA-256("rinkside-hwid-v1" 0 kind 0 canonical-bytes)` cut to 128 bits (32 hex digits), so raw serials never leave
the machine. Parts a machine lacks are left out; the header is not sent when no part could be read.

| Part | Read from (Windows) | Canonical bytes | Weight |
|---|---|---|---|
| `tpm` | TPM endorsement key: `NCryptGetProperty(PCP_EKPUB)` on the Platform Crypto Provider, else `TPM2_ReadPublic(0x81010001)` through TBS | RSA modulus, or ECC X then Y (both paths give the same bytes; checked with the example below) | 3 |
| `smb` | `GetSystemFirmwareTable('RSMB')`, the raw SMBIOS table | type 1 UUID, type 1 serial, type 2 serial, each dropped when a placeholder | 2 |
| `dsk` | boot volume -> `IOCTL_STORAGE_GET_DEVICE_NUMBER` -> `\\.\PhysicalDriveN` `IOCTL_STORAGE_QUERY_PROPERTY` | `MODEL\|SERIAL`; a hex-encoded serial is decoded, then the smaller of it and its pair-swapped form | 2 |
| `mac` | `GetIfTable2` `PermanentPhysicalAddress` (NDIS burned-in address; the registry `NetworkAddress` override changes only the current one) | the lowest usable address of a hardware Ethernet or Wi-Fi interface | 1 |

On Linux the launcher reads `smb` from `/sys/class/dmi/id` (usually root-only, so often absent), `dsk` from
`/sys/block/*/device/serial`, `mac` from `/sys/class/net/*/address` with `addr_assign_type` 0; no `tpm`.

Server side (`Moderation`): two machines are one when the weights of the parts they share reach `HWID_MATCH` (3).
So the TPM alone, or any two of SMBIOS, disk and MAC, identify a machine; a changed or spoofed MAC, or a new disk,
does not get round a hardware ban. A part hash recorded on more than `HWID_SHARED_MAX` (8) accounts is a generic value
and never counts. Parts are recorded (`hwids`) at every admitted sign-in and game ticket, before the ban check, so a
banned player's hardware is known from their next attempt even if they had none on record.

### Failure modes, written down before the code (AGENTS.md)

1. No TPM, TPM off, or no Platform Crypto Provider: the part is left out, never an error. TBS refused for a standard
   user: the PCP path is tried first (works at medium integrity, checked on the dev PC).
2. SMBIOS absent (some VMs), truncated, or malformed (structure length < 4, no double-NUL end): the parser checks every
   bound and stops; no panic.
3. OEM placeholders ("To be filled by O.E.M.", "Default string", "System Serial Number", all-zero or all-FF UUIDs, the
   `03000200-0400-0500-0006-000700080009` default): dropped, else strangers would share a machine.
4. Cloned VM images and mass-produced boards that share a value: the server's `HWID_SHARED_MAX`.
5. Disk: the system volume spans several disks (RAID, Storage Spaces) so it has no one disk number: part left out.
   Serial given as hex or with byte pairs swapped by another driver version: canonicalized to one form.
6. MAC: registry override (read the permanent address instead); virtual adapters (VPN, Hyper-V vEthernet, VMware,
   VirtualBox; locally administered or virtual-machine OUIs, NDIS filter interfaces): skipped; a USB adapter plugged in
   later may change the lowest address, which is why the MAC weighs only 1.
7. Slow reads (a TPM call can take 100 ms or more): read once per process (`OnceLock`), on the request's own thread.
8. Privacy: only truncated, domain-separated hashes leave the machine, and only to the match server's sign-in paths.
9. Spoofing: a kernel-mode spoofer or a patched launcher can fake any user-mode value. The weights raise the bar
   (TPM plus two firmware or disk values), they do not make a ban unbeatable. Account bans still apply regardless.
10. Shared computers: a hardware ban bans siblings or LAN-party guests on the same PC. The dialog says so, the linked
    accounts are listed first, and lifting the ban lifts the linked bans with it.

Check on a machine: `cargo run -p rinkside-core --example hwid -- out.json` prints each part, its source and both TPM
paths' hashes, and writes the JSON artifact; two runs (and a run after a reboot) must give identical files.

## Rollout

1. Deploy the servers (match server, Blaze). Older launchers keep working: no header, no hardware record; account
   bans and mutes apply to everyone at once.
2. Ship the launcher release that sends the header.
3. Once players have updated, start the match server with `--require-hwid`: a sign-in or game ticket without the
   header is then refused ("Update RinkSide to sign in").

## Data

Tables (created by `Moderation`, same in Python and Rust):

```sql
CREATE TABLE IF NOT EXISTS sanctions (
    id INTEGER PRIMARY KEY,
    user_id INTEGER NOT NULL REFERENCES users(id),
    kind TEXT NOT NULL,            -- 'ban', 'chat', 'voice'
    hwid INTEGER NOT NULL DEFAULT 0,
    reason TEXT NOT NULL DEFAULT '',
    created REAL NOT NULL,
    until REAL,                    -- NULL: until lifted
    admin TEXT NOT NULL,
    linked_to INTEGER,             -- the ban this one followed from (same computer)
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
```

A new ban or mute of a kind lifts the one in force of that kind (`lifted_by` = the admin). In memory, `Moderation`
keeps the sanctions in force by kind and reloads them after each change and when the next one runs out (checked on
use and every `SAMPLE_EVERY`).
