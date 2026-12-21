// In-game voice chat: the players of an online match (from loading to the final horn,
// in every mode; not its lobby) talk to each other. RinkSide's own, beside the game: the game's voice stack
// (DirtySDK VoIP over the XHV headset API, guest 0x830DD000-0x830E6000) stays off.
//
//   capture   the default microphone (WASAPI shared mode, online/client/social/voice_wasapi.cpp),
//             48 kHz mono, 20 ms frames, sent while held or toggled on or, with open
//             mic, while the voice is louder than the sensitivity threshold
//   codec     Opus (VoIP mode, 24 kb/s, in-band FEC)
//   transport the match server's game tunnel (online/client/network/online.cpp and datagrams.cpp, kinds 10-13):
//             the server forwards a frame to the other players of the same Blaze game
//             who have voice on (online/matchserver Tunnel); it checks that sender and
//             listeners are players of that game
//   playback  one jitter buffer and decoder per talker, mixed into the default output
//
// Nothing is recorded, saved or logged; the microphone is only open while in a game
// with voice on.
//
// Settings (nhl_enhancements.ini, F1 > Voice chat): voice (1/0), voice_input_device (the
// microphone's Windows name, set in the launcher; empty = the default), voice_mode (open/hold/toggle),
// voice_ptt_key (a virtual-key code or pad binding), voice_sensitivity (0-2), voice_volume and
// voice_mic_volume (percent), voice_muted (comma-separated player names), voice_mic_muted
// (1/0). F7 mutes / unmutes the microphone; the choice is saved and kept after a restart.
//
// Env (testing):
//   NHL_VOICE=0             voice off
//   NHL_VOICE_TONE=<hz>     send a sine tone instead of the microphone (always on air)
//   NHL_VOICE_DUMP=<file>   write what is played to a .wav (16-bit, 48 kHz mono)
//   NHL_VOICE_STATS=1       log packet counts every 10 s
//   NHL_VOICE_SILENT=1      play nothing (with NHL_VOICE_DUMP: tests that don't make noise)
//   NHL_VOICE_LOOPBACK=1    offline: what is sent comes straight back from "Echo"
//   NHL_VOICE_MIC_MUTED=<1|profile name>  start with the microphone muted (all copies,
//                           or only the copy signed in as that profile)
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nhl::voice {

// The Blaze game this console is in (0: none), from the network pump (online/client/social/chat_hooks.cpp).
void SetGame(uint64_t game_id);
// This copy's side in the match (0 / 1; -1 unknown), from the match setup
// (online/client/spectating/observer.cpp). In an EASHL game voice is team only: it joins once the side
// is known, and the server forwards voice between players of the same side.
void SetSide(int side);

// A tunnel datagram of kind 11 (a frame from a talker) or 13 (the voice roster), whole.
void OnTunnelPacket(const char* data, int size);

struct Member {
  std::string name;
  uint64_t xuid = 0;
  bool talking = false;  // heard in the last moment
  bool muted = false;    // muted by this player (voice and chat messages)
  int side = -1;         // their side in the match (0 / 1; -1 not known)
  bool voice = false;    // they have voice chat on
};

enum class Mode { kOpenMic = 0, kPushToTalk = 1, kToggleToTalk = 2 };

struct Status {
  bool enabled = false;      // the setting
  bool in_match = false;     // in an online match (the F1 menu's Match page), voice on or off
  int side = -1;             // this player's side in it (0 / 1; -1 not known)
  bool team_only = false;    // EASHL: voice with teammates only
  bool active = false;       // in a match with voice on (microphone and output open)
  bool mic_ok = false;       // the microphone opened
  bool mic_muted = false;    // F7
  bool transmitting = false; // our voice is on the air now
  float level = 0.0f;        // microphone level 0..1 (for the settings meter)
  std::string problem;       // why voice isn't working, if it isn't ("No microphone found")
  std::vector<Member> members;  // the other players of the match, both sides
};
Status GetStatus();

// Settings (saved at once).
bool Enabled();
void SetEnabled(bool on);
Mode GetMode();
void SetMode(Mode mode);
// Existing bindings are Windows virtual keys. Pad bindings store the bit index
// of the XInput button, with bits 16 and 17 reserved for the two triggers.
inline constexpr int kPadBinding = 256;
int PushToTalkKey();
void UpdateTalkInput(unsigned buttons, bool blocked);
bool CapturingBinding();
void SetCapturingBinding(bool capturing);
void SetPushToTalkKey(int vk);
int Sensitivity();  // 0 low, 1 medium, 2 high
void SetSensitivity(int level);
int Volume();  // percent
// `save`: false while a slider is dragged (applied at once, saved when it's let go).
void SetVolume(int percent, bool save = true);
int MicVolume();  // percent
void SetMicVolume(int percent, bool save = true);
// The microphones on this PC (friendly names; refreshed every few seconds while asked for)
// and the one voice uses ("" = the Windows default). Changing it reopens the microphone.
std::vector<std::string> InputDevices();
std::string InputDevice();
void SetInputDevice(const std::string& name);
bool MicMuted();
void SetMicMuted(bool muted);
// Muting a player silences their voice and hides their chat messages (online/client/social/chat.cpp).
void SetMuted(const std::string& name, bool muted);
bool IsMuted(const std::string& name);

// The name of a virtual key for the settings ("V", "Caps Lock", "Mouse 4").
std::string KeyName(int vk);

}  // namespace nhl::voice
