// Host side of online play by streaming (see stream_protocol.h). The host plays
// with its own controller as player 1; one remote guest watches the encoded
// video and plays as player 2.
//
// Env (off unless NHL_STREAM is set):
//   NHL_STREAM=host              accept a guest on NHL_STREAM_PORT (default 47710)
//   NHL_STREAM_ENCODER=<name>    force an ffmpeg encoder (default: first that works of
//                                h264_nvenc, h264_amf, h264_qsv, h264_mf, libopenh264)
//   NHL_STREAM_KBPS=<n>          video bitrate (default 6000)
//   NHL_STREAM_FFMPEG=<path>     ffmpeg.exe (default: next to nhllegacy.exe)

#pragma once

#include <cstdint>

#include <rex/input/input.h>

namespace nhl::stream {

void Init();
bool Active();

// Frame boundary (guest VdSwap): captures the presented image for the encoder.
void OnFrame();

// Guest pad for XamInputGetState / capabilities: handles user 1 while a guest
// is connected (returns false otherwise, caller falls back).
bool GetRemoteState(uint32_t user_index, rex::input::X_INPUT_STATE* out, uint32_t* result);
bool IsRemoteUser(uint32_t user_index);

// Guest audio frame (r4 of XAudioSubmitRenderDriverFrame) for the stream.
void OnAudioFrame(const uint8_t* base, uint32_t samples_ptr);

}  // namespace nhl::stream
