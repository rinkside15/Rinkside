// Audio devices for voice chat (online/client/social/voice.h): the default microphone and output,
// both converted to 48 kHz mono float. Windows WASAPI, shared mode (online/client/social/voice_wasapi.cpp).
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace nhl::voice {

constexpr int kRate = 48000;

class Device {
 public:
  virtual ~Device() = default;
  // The device went away (unplugged, disabled): reopen to use the new default.
  virtual bool Failed() const = 0;
};

// Calls `on_samples` from a thread of its own with each block of microphone samples
// (48 kHz mono, -1..1). Null with `error` set when there is no usable microphone.
// `name`: the friendly name of the microphone to use ("" or not connected: the default).
std::unique_ptr<Device> OpenCapture(const std::string& name, std::function<void(const float*, size_t)> on_samples,
                                    std::string* error);

// The active microphones' friendly names (call with COM initialised on the thread).
std::vector<std::string> ListCaptureDevices();

// Calls `fill` from a thread of its own for each block the output needs (48 kHz mono);
// `fill` writes exactly `count` samples.
std::unique_ptr<Device> OpenPlayback(std::function<void(float*, size_t)> fill, std::string* error);

}  // namespace nhl::voice
