// Voice chat audio devices (online/client/social/voice_device.h) on WASAPI, shared mode, event driven.
// Each device runs on a thread of its own and converts between its mix format (any
// rate, channel count, float or integer samples) and 48 kHz mono float.
#include "online/client/social/voice_device.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <ksmedia.h>
#include <functiondiscoverykeys_devpkey.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include <rex/logging.h>

namespace nhl::voice {
namespace {

// NHL_MUTE=1 (test runs): playback hands the device silence; voice is mixed and timed as usual.
bool Muted() {
  static const bool muted = [] {
    const char* e = std::getenv("NHL_MUTE");
    return e && std::strcmp(e, "1") == 0;
  }();
  return muted;
}

template <typename T>
void Release(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

enum class SampleType { kFloat32, kInt16, kInt32, kInt24 };

struct Format {
  int rate = 0;
  int channels = 0;
  int block = 0;  // bytes per frame
  SampleType type = SampleType::kFloat32;
};

bool Describe(const WAVEFORMATEX* wf, Format* out) {
  out->rate = int(wf->nSamplesPerSec);
  out->channels = wf->nChannels;
  out->block = wf->nBlockAlign;
  bool is_float = wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
  bool is_pcm = wf->wFormatTag == WAVE_FORMAT_PCM;
  if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wf->cbSize >= 22) {
    const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf);
    is_float = IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != 0;
    is_pcm = IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) != 0;
  }
  const int bytes = out->channels ? out->block / out->channels : 0;
  if (is_float && bytes == 4) out->type = SampleType::kFloat32;
  else if (is_pcm && bytes == 2) out->type = SampleType::kInt16;
  else if (is_pcm && bytes == 4) out->type = SampleType::kInt32;
  else if (is_pcm && bytes == 3) out->type = SampleType::kInt24;
  else return false;
  return out->rate > 0 && out->channels > 0;
}

float ReadSample(const uint8_t* p, SampleType type) {
  switch (type) {
    case SampleType::kFloat32: {
      float f;
      std::memcpy(&f, p, 4);
      return f;
    }
    case SampleType::kInt16: {
      int16_t v;
      std::memcpy(&v, p, 2);
      return float(v) / 32768.0f;
    }
    case SampleType::kInt32: {
      int32_t v;
      std::memcpy(&v, p, 4);
      return float(double(v) / 2147483648.0);
    }
    case SampleType::kInt24: {
      const int32_t v = int32_t(uint32_t(p[0]) << 8 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 24) >> 8;
      return float(v) / 8388608.0f;
    }
  }
  return 0.0f;
}

void WriteSample(uint8_t* p, SampleType type, float f) {
  f = std::clamp(f, -1.0f, 1.0f);
  switch (type) {
    case SampleType::kFloat32:
      std::memcpy(p, &f, 4);
      break;
    case SampleType::kInt16: {
      const int16_t v = int16_t(std::lround(f * 32767.0f));
      std::memcpy(p, &v, 2);
      break;
    }
    case SampleType::kInt32: {
      const int32_t v = int32_t(std::llround(double(f) * 2147483647.0));
      std::memcpy(p, &v, 4);
      break;
    }
    case SampleType::kInt24: {
      const int32_t v = int32_t(std::lround(f * 8388607.0f));
      p[0] = uint8_t(v);
      p[1] = uint8_t(v >> 8);
      p[2] = uint8_t(v >> 16);
      break;
    }
  }
}

// Linear rate conversion of a mono stream, `from` -> `to` samples per second.
class Resampler {
 public:
  Resampler(int from, int to) : step_(double(from) / double(to)) {}
  // Converts `in`, appending to `out`.
  void Push(const float* in, size_t n, std::vector<float>* out) {
    if (step_ == 1.0) {
      out->insert(out->end(), in, in + n);
      return;
    }
    for (size_t i = 0; i < n; ++i) {
      const float cur = in[i];
      // Output samples between the previous input sample (pos 0) and this one (pos 1).
      while (pos_ <= 1.0) {
        out->push_back(float(prev_ + (cur - prev_) * pos_));
        pos_ += step_;
      }
      pos_ -= 1.0;
      prev_ = cur;
    }
  }

 private:
  double step_;
  double pos_ = 0.0;
  float prev_ = 0.0f;
};

// The active endpoint whose friendly name ("Microphone (USB Audio)") is `name`, ignoring case.
IMMDevice* FindByName(IMMDeviceEnumerator* enumerator, EDataFlow flow, const std::string& name) {
  const int wlen = MultiByteToWideChar(CP_UTF8, 0, name.c_str(), -1, nullptr, 0);
  std::wstring wanted(size_t(std::max(wlen, 1)), wchar_t(0));
  MultiByteToWideChar(CP_UTF8, 0, name.c_str(), -1, wanted.data(), wlen);
  wanted.resize(wcslen(wanted.c_str()));
  IMMDeviceCollection* all = nullptr;
  IMMDevice* found = nullptr;
  UINT count = 0;
  if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &all)) || FAILED(all->GetCount(&count))) {
    Release(all);
    return nullptr;
  }
  for (UINT i = 0; i < count && !found; ++i) {
    IMMDevice* device = nullptr;
    IPropertyStore* props = nullptr;
    if (SUCCEEDED(all->Item(i, &device)) && SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
      PROPVARIANT value;
      PropVariantInit(&value);
      if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR &&
          _wcsicmp(value.pwszVal, wanted.c_str()) == 0)
        std::swap(found, device);
      PropVariantClear(&value);
    }
    Release(props);
    Release(device);
  }
  Release(all);
  return found;
}

// Marks a stream on the default device failed when Windows makes another device the default
// for its flow: the old stream keeps working without a sound, and the voice service reopens a
// failed device on the new default within a few seconds. Lives inside its WasapiDevice, so it
// is not reference counted.
class DefaultWatch final : public IMMNotificationClient {
 public:
  DefaultWatch(EDataFlow flow, std::atomic<bool>* failed) : flow_(flow), failed_(failed) {}
  HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
    if (flow == flow_ && role == eConsole && !failed_->exchange(true))
      REXLOG_INFO("[voice] the default {} changed: reopening", flow_ == eCapture ? "microphone" : "output");
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IMMNotificationClient)) {
      *out = static_cast<IMMNotificationClient*>(this);
      return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
  ULONG STDMETHODCALLTYPE Release() override { return 1; }

 private:
  const EDataFlow flow_;
  std::atomic<bool>* const failed_;
};

// One WASAPI stream (capture or render) on its own thread.
class WasapiDevice : public Device {
 public:
  WasapiDevice(bool capture, std::function<void(const float*, size_t)> on_samples,
               std::function<void(float*, size_t)> fill, std::string name = {})
      : capture_(capture), name_(std::move(name)), on_samples_(std::move(on_samples)), fill_(std::move(fill)) {}

  ~WasapiDevice() override {
    stop_.store(true);
    if (event_) SetEvent(event_);
    if (thread_.joinable()) thread_.join();
    if (event_) CloseHandle(event_);
  }

  bool Failed() const override { return failed_.load(); }

  // Opens the device on the device thread (COM lives there); false + `error` if it can't.
  bool Start(std::string* error) {
    event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event_) {
      *error = "no event";
      return false;
    }
    thread_ = std::thread([this] {
      SetThreadDescription(GetCurrentThread(), capture_ ? L"Voice Capture" : L"Voice Playback");
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
      const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      const bool ok = Open(&open_error_);
      ready_.store(ok ? 1 : -1);
      ready_.notify_all();
      if (ok) Run();
      Close();
      if (SUCCEEDED(co)) CoUninitialize();
    });
    ready_.wait(0);
    if (ready_.load() < 0) {
      *error = open_error_;
      thread_.join();
      return false;
    }
    return true;
  }

 private:
  bool Open(std::string* error) {
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                  reinterpret_cast<void**>(&enumerator_));
    if (FAILED(hr)) {
      *error = "audio system unavailable";
      return false;
    }
    // The device the settings name (launcher: voice_input_device), else the Windows default.
    if (!name_.empty() && !(device_ = FindByName(enumerator_, capture_ ? eCapture : eRender, name_)))
      REXLOG_WARN("[voice] \"{}\" isn't connected: using the default device", name_);
    const bool follows_default = !device_;
    if (!device_) hr = enumerator_->GetDefaultAudioEndpoint(capture_ ? eCapture : eRender, eConsole, &device_);
    if (FAILED(hr) || !device_) {
      *error = capture_ ? "No microphone found" : "No audio output found";
      return false;
    }
    hr = device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client_));
    if (FAILED(hr)) {
      *error = capture_ ? "The microphone can't be opened" : "The audio output can't be opened";
      return false;
    }
    if (FAILED(client_->GetMixFormat(&mix_)) || !Describe(mix_, &format_)) {
      *error = "unsupported audio format";
      return false;
    }
    // 40 ms of buffer: small enough for low latency, big enough not to starve.
    hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 400000, 0, mix_, nullptr);
    if (FAILED(hr)) {
      *error = capture_ ? "The microphone is in use or blocked (Windows privacy settings)"
                        : "The audio output can't be opened";
      return false;
    }
    if (FAILED(client_->SetEventHandle(event_)) || FAILED(client_->GetBufferSize(&buffer_frames_)) || !buffer_frames_) {
      *error = "audio stream setup failed";
      return false;
    }
    hr = capture_ ? client_->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&capture_client_))
                  : client_->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render_client_));
    if (FAILED(hr)) {
      *error = "audio service unavailable";
      return false;
    }
    if (capture_) {
      resampler_ = std::make_unique<Resampler>(format_.rate, kRate);
    } else {
      resampler_ = std::make_unique<Resampler>(kRate, format_.rate);
      // Start with silence in the buffer so the first period doesn't underrun.
      BYTE* data = nullptr;
      if (SUCCEEDED(render_client_->GetBuffer(buffer_frames_, &data)))
        render_client_->ReleaseBuffer(buffer_frames_, AUDCLNT_BUFFERFLAGS_SILENT);
    }
    if (FAILED(client_->Start())) {
      *error = "audio stream didn't start";
      return false;
    }
    if (follows_default) watching_ = SUCCEEDED(enumerator_->RegisterEndpointNotificationCallback(&watch_));
    REXLOG_INFO("[voice] {} open: {} Hz, {} channels", capture_ ? "microphone" : "output", format_.rate,
                format_.channels);
    return true;
  }

  void Close() {
    if (client_) client_->Stop();
    Release(capture_client_);
    Release(render_client_);
    Release(client_);
    Release(device_);
    if (watching_) enumerator_->UnregisterEndpointNotificationCallback(&watch_);
    watching_ = false;
    Release(enumerator_);
    if (mix_) CoTaskMemFree(mix_);
    mix_ = nullptr;
  }

  void Run() {
    while (!stop_.load()) {
      if (WaitForSingleObject(event_, 200) == WAIT_FAILED) break;
      if (stop_.load()) break;
      const HRESULT hr = capture_ ? Capture() : Render();
      if (FAILED(hr)) {
        REXLOG_WARN("[voice] {} lost ({:08X})", capture_ ? "microphone" : "output", uint32_t(hr));
        failed_.store(true);
        break;
      }
    }
  }

  HRESULT Capture() {
    for (;;) {
      UINT32 packet = 0;
      HRESULT hr = capture_client_->GetNextPacketSize(&packet);
      if (FAILED(hr)) return hr;
      if (packet == 0) return S_OK;
      BYTE* data = nullptr;
      UINT32 frames = 0;
      DWORD flags = 0;
      hr = capture_client_->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
      if (FAILED(hr)) return hr;
      mono_.resize(frames);
      const float inv = 1.0f / float(format_.channels);
      const int bytes = format_.block / format_.channels;
      for (UINT32 f = 0; f < frames; ++f) {
        float sum = 0.0f;
        if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT))
          for (int c = 0; c < format_.channels; ++c)
            sum += ReadSample(data + size_t(f) * format_.block + size_t(c) * bytes, format_.type);
        mono_[f] = sum * inv;
      }
      capture_client_->ReleaseBuffer(frames);
      converted_.clear();
      resampler_->Push(mono_.data(), mono_.size(), &converted_);
      if (!converted_.empty()) on_samples_(converted_.data(), converted_.size());
    }
  }

  HRESULT Render() {
    UINT32 padding = 0;
    HRESULT hr = client_->GetCurrentPadding(&padding);
    if (FAILED(hr)) return hr;
    const UINT32 frames = buffer_frames_ - padding;
    if (frames == 0) return S_OK;
    // Converted samples at the device rate, made from 10 ms blocks of 48 kHz.
    while (pending_.size() < frames) {
      source_.resize(kRate / 100);
      fill_(source_.data(), source_.size());
      resampler_->Push(source_.data(), source_.size(), &pending_);
    }
    BYTE* data = nullptr;
    hr = render_client_->GetBuffer(frames, &data);
    if (FAILED(hr)) return hr;
    const int bytes = format_.block / format_.channels;
    for (UINT32 f = 0; f < frames; ++f)
      for (int c = 0; c < format_.channels; ++c)
        WriteSample(data + size_t(f) * format_.block + size_t(c) * bytes, format_.type, pending_[f]);
    pending_.erase(pending_.begin(), pending_.begin() + frames);
    return render_client_->ReleaseBuffer(frames, Muted() ? AUDCLNT_BUFFERFLAGS_SILENT : 0);
  }

  const bool capture_;
  const std::string name_;
  std::function<void(const float*, size_t)> on_samples_;
  std::function<void(float*, size_t)> fill_;
  std::thread thread_;
  std::atomic<bool> stop_{false}, failed_{false};
  std::atomic<int> ready_{0};  // 1 opened, -1 failed (members: the thread outlives Start's frame)
  DefaultWatch watch_{capture_ ? eCapture : eRender, &failed_};
  bool watching_ = false;  // watch_ registered with enumerator_ (a stream on the default device)
  std::string open_error_;
  HANDLE event_ = nullptr;
  IMMDeviceEnumerator* enumerator_ = nullptr;
  IMMDevice* device_ = nullptr;
  IAudioClient* client_ = nullptr;
  IAudioCaptureClient* capture_client_ = nullptr;
  IAudioRenderClient* render_client_ = nullptr;
  WAVEFORMATEX* mix_ = nullptr;
  Format format_;
  UINT32 buffer_frames_ = 0;
  std::unique_ptr<Resampler> resampler_;
  std::vector<float> mono_, converted_, source_, pending_;
};

}  // namespace

std::unique_ptr<Device> OpenCapture(const std::string& name, std::function<void(const float*, size_t)> on_samples,
                                    std::string* error) {
  auto device = std::make_unique<WasapiDevice>(true, std::move(on_samples), nullptr, name);
  if (!device->Start(error)) return nullptr;
  return device;
}

std::unique_ptr<Device> OpenPlayback(std::function<void(float*, size_t)> fill, std::string* error) {
  auto device = std::make_unique<WasapiDevice>(false, nullptr, std::move(fill));
  if (!device->Start(error)) return nullptr;
  return device;
}

}  // namespace nhl::voice

namespace nhl::voice {

// The active microphones' friendly names (the calling thread must have COM initialised).
std::vector<std::string> ListCaptureDevices() {
  std::vector<std::string> names;
  IMMDeviceEnumerator* enumerator = nullptr;
  IMMDeviceCollection* all = nullptr;
  UINT count = 0;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                              reinterpret_cast<void**>(&enumerator))) ||
      FAILED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &all)) || FAILED(all->GetCount(&count))) {
    Release(all);
    Release(enumerator);
    return names;
  }
  for (UINT i = 0; i < count; ++i) {
    IMMDevice* device = nullptr;
    IPropertyStore* props = nullptr;
    if (SUCCEEDED(all->Item(i, &device)) && SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
      PROPVARIANT value;
      PropVariantInit(&value);
      if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR) {
        const int len = WideCharToMultiByte(CP_UTF8, 0, value.pwszVal, -1, nullptr, 0, nullptr, nullptr);
        if (len > 1) {
          std::string name(size_t(len - 1), ' ');
          WideCharToMultiByte(CP_UTF8, 0, value.pwszVal, -1, name.data(), len, nullptr, nullptr);
          names.push_back(std::move(name));
        }
      }
      PropVariantClear(&value);
    }
    Release(props);
    Release(device);
  }
  Release(all);
  Release(enumerator);
  return names;
}

}  // namespace nhl::voice
