# In-game voice chat

The players of an online match talk to each other, from loading to the end of the
match: Versus, Ranked, HUT, Online Team Play and EASHL alike. Voice is on by default
(open mic). The F1 menu's Voice page has the settings: on/off, open mic, push to talk or toggle to talk, the
input device (switches at once), voice and microphone volume sliders. In a match a Match page
appears with its players (your team, the other team), each with a Mute button: muting
silences their voice and hides their chat messages. The launcher's Settings > Voice chat has the switch and the input
device too. F7 mutes the microphone (a small crossed-out mic in the top-left corner
while muted). With voice off nothing is drawn and the microphone is never opened.

| Piece | File |
|---|---|
| Engine: settings, sending, jitter buffers, mixing | `online/client/social/voice.cpp`, `online/client/social/voice.h` |
| Microphone and output (WASAPI, shared mode) | `online/client/social/voice_wasapi.cpp`, `online/client/social/voice_device.h` |
| The game this console is in | `online/client/social/chat_hooks.cpp` (network pump, GameManager registry) |
| Transport | `online/client/network/online.cpp` (`VoiceSend`, tunnel kinds 11 and 13) |
| Relay | `online/matchserver/matchserver.py` (`Tunnel._voice_join`, `_voice_packet`) |
| Who is talking (left edge), F7 | `online/client/ui/nhl_chat_overlay.cpp` (`DrawVoice`) |
| Settings, input device | `shared/renderer/core/nhl_overlay.cpp` (F1 > Voice page, `DrawVoiceTab`) |
| The match's players, mute (voice and chat) | `shared/renderer/core/nhl_overlay.cpp` (F1 > Match page, only in a match, `DrawMatchTab`); `online/client/social/chat.cpp` hides muted players' lines |

## Why not the game's own voice chat

The game ships a voice stack: EA DirtySDK VoIP (the `VoipManager`, `SetUserMute`,
`GetInGameVoipUserList` strings, `voipHeadsetUpdateRate` in the Blaze util config)
over a thin wrapper of the Xbox 360 headset API at guest `0x830DD000-0x830E6000`
(`sub_830E2440` calls `XamVoiceCreate(user, 15, &handle)`; `sub_830E1FF0` and
`sub_830E5938` queue async packet records to `XamVoiceSubmitPacket(handle, 0|1, record)`,
records with a pending status 259 at +0, buffer at +8, size at +12; `sub_830E1620`
polls `XamVoiceHeadsetPresent` and `XamVoiceIsActiveProcess`). Turning it on would need:

- the headset packet protocol and its audio format (not recoverable from the call sites
  alone; Codex's static pass could not pin capture vs playback or the frame format),
- the Blaze server to stop forcing `VOIP_DISABLED` on every game,
- and a path for DirtySDK's VoIP traffic: it is peer to peer (`VOIP_PEER_TO_PEER`) or
  through a voice server (`VOIP_DEDICATED_SERVER`). Online Team Play and EASHL games run
  on the dedicated relay, where players have no peer path at all.

RinkSide's own voice runs beside the game instead: it works the same in every mode,
through the game tunnel every RinkSide player already has.

## How it works

- **Which game.** The network pump (`sub_82E972E8`, `online/client/social/chat_hooks.cpp`) reads the Blaze
  game id from the SDK GameManager's registry (16-byte `{u64 id, game*}` entries) and
  hands it to `nhl::voice::SetGame`, 0 when there is none.
- **Joining.** Every 2 s in a game, the voice thread sends tunnel kind 12 (JOIN, the game
  id). The match server answers kind 13 (ROSTER): joined, or refused because the
  endpoint has no verified account (status 1) or the account isn't a player of that
  game (status 2: the Blaze server's presence push, every 5 s, names the players of each
  game), or because the match isn't on (status 4): voice is for the match only, in every
  mode, from the moment Blaze has the game in progress (loading) to its end, never in the
  lobby before it. **EASHL is team only:** the game reads its own side from the match setup
  (the PlayerSetup list built by `sub_83216400`, local side at `+0x48`, each player's at
  `+0x54`; hooked in `online/client/spectating/observer.cpp`), joins with it, and the server forwards
  voice only between players who joined with the same side. Should the player's game list
  put another game first, the server joins
  them to the game they are in and names it in the answer. A joined endpoint stays in
  the game's voice for 6 s without a JOIN; leaving the game sends a JOIN with the leaving
  flag. The microphone is opened only once joined and closed when the game is left.
- **Sending.** The microphone (default device, any format) is converted to 48 kHz mono.
  Every 20 ms frame uses the selected mode. Hold the talk button for push to talk,
  or press once to start and again to stop for toggle to talk. Both close on focus
  loss, chat input, settings, mute or a match change. Open mic uses voice detection (20 ms level above -30 / -38 / -46 dBFS
  for low / medium / high sensitivity, held 400 ms after the voice drops). Frames on the
  air are Opus-encoded (VoIP mode, 24 kb/s, in-band FEC, ~60 bytes) and sent as tunnel
  kind 10: game id, sequence number, flags (bit 0: the last frame of a spurt). The
  server forwards a frame as kind 11 (with the sender's XUID and name) to the other
  joined players of that game who are still its players; never back to the sender.
  It allows 60 frames a second per player (burst 20) of at most 400 bytes.
- **Playing.** Each talker has a jitter buffer and an Opus decoder. Playing starts with
  60 ms buffered (or after 100 ms), a missing frame is rebuilt from the next frame's FEC
  or concealed (up to 5 frames), more than 200 ms waiting drops the oldest. The talkers
  are mixed, soft-clipped and played on the default output (the game's own audio is
  untouched).

Tunnel kinds (all little-endian, after `"NHLT", kind, 0, 0, 0`):

| Kind | Direction | Body |
|---|---|---|
| 10 VOICE | game → server | u64 game, u16 seq, u8 flags, u8 0, Opus frame (1-400 bytes) |
| 11 VOICE | server → game | u64 game, u64 sender XUID, char name[16], u16 seq, u8 flags, u8 0, Opus frame |
| 12 JOIN | game → server | u64 game, u8 flags (bit 0 leaving, bit 1 voice off: players list only, bit 2 teammates only: EASHL), u8 side (0 / 1; 255 not known). Sent in every match, voice on or off |
| 13 ROSTER | server → game | u64 game, u8 status (0 joined, 1 not verified, 2 not a player, 3 left, 4 the match isn't on yet: lobby), u8 n, n × (u64 XUID, char name[16], u8 side, u8 voice on): the other players of the match, both sides |

Old servers ignore kinds 10 and 12; the game then says "The server doesn't answer
voice chat" in F1 > Voice chat and keeps the microphone closed.

## Privacy

Voice is never recorded, saved or logged (the logs say only when voice turns on or
off, and how many frames went each way with `NHL_VOICE_STATS=1`). Only the players of
the same game hear it; the server checks that both sender and listener are players
of that game. Muted players (saved by name in `voice_muted`) are dropped on arrival.

## Settings

`nhl_enhancements.ini`: `voice` (1/0), `voice_mode` (0 open mic, 1 push to talk, 2 toggle to talk),
`voice_ptt_key` (Windows virtual key or 256 plus the XInput bit index,
including 16 and 17 for LT and RT), `voice_sensitivity` (0-2), `voice_volume`, `voice_mic_volume`
(percent), `voice_muted` (names), `voice_mic_muted` (1/0: F7 or the F1 toggle, kept
across restarts). Open mic with speakers instead of a headset lets
the others hear themselves back (there is no echo cancellation): use push to talk then.

Select **Talk button** on the Voice page, release the selection button, then
press a keyboard key, mouse button or controller button. Waiting ten seconds
keeps the previous binding. The binding is shared by hold and toggle modes.
The microphone starts closed in toggle mode. F1, Guide and F7 yield their
usual shortcuts when assigned to talk. Other gameplay actions can still fire.

## Testing

- `tools\e2e\mic_mute_persist_test.ps1 -GameRoot <game> -Dir <run dir>`: boots twice, presses
  F7, checks the mute is saved and restored (writes `<run dir>\result.txt`).
- `NHL_VOICE_LOOPBACK=1`: offline, in any game or menu, what is sent comes back from
  "Echo" (talk and hear yourself, about 80 ms late).
- `NHL_VOICE_TONE=<hz>` sends a sine tone instead of the microphone, always on the air;
  `NHL_VOICE_DUMP=<file.wav>` records what is played (16-bit, 48 kHz mono);
  `NHL_VOICE_STATS=1` logs frame counts every 10 s.
- Two copies: `tools\e2e\otp_match.ps1 -Tunnel -Lock "" -Exe out\build\win-amd64-vk-ffx\nhllegacy.exe
  -Env NHL_VOICE_TONE=440,NHL_VOICE_DUMP=voice.wav,NHL_VOICE_STATS=1` (add `-ClassicMenu` for
  game files from before the menu revamp) plays a Team Play match with both copies sending
  a tone; each copy's `out\online-local\p<N>\voice.wav` must hold the other's tone.
  2026-11-09 on one laptop: ~6000 frames each way over the lobby, loading and 60 s of play,
  0.6-1.6% concealed, the 440 Hz tone continuous in both copies.
- Server: `py -m unittest tools.matchserver.test_matchserver.MatchServerTest.test_tunnel_voice`.
