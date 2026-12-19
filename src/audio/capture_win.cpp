// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "capture_win.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <wtsapi32.h>

#include <algorithm>
#include <memory>
#include <utility>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
using Microsoft::WRL::ComPtr;
constexpr int frameBytes = 2 * pcmMinSamples;

struct ComSession
{
  HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  ~ComSession() { if (SUCCEEDED(result)) CoUninitialize(); }
};

HRESULT openEndpoints(ComPtr<IMMDeviceEnumerator> &endpoints)
{
  return CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&endpoints));
}

HRESULT openInput(IMMDeviceEnumerator *endpoints, const QString &source, ComPtr<IMMDevice> &device)
{
  if (source.isEmpty())
    return endpoints->GetDefaultAudioEndpoint(eCapture, eCommunications, &device);
  const auto result = endpoints->GetDevice(reinterpret_cast<LPCWSTR>(source.utf16()), &device);
  if (FAILED(result))
    return result;
  ComPtr<IMMEndpoint> endpoint;
  EDataFlow flow = eAll;
  if (FAILED(device.As(&endpoint)) || FAILED(endpoint->GetDataFlow(&flow)) || flow != eCapture)
    return E_INVALIDARG;
  return S_OK;
}

AudioTime captureTime(UINT64 qpcAt, UINT32 frames, DWORD flags)
{
  const auto now = std::chrono::steady_clock::now();
  LARGE_INTEGER counter{}, frequency{};
  if (qpcAt && !(flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) && QueryPerformanceCounter(&counter) &&
      QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0) {
    const auto qpcNow = static_cast<UINT64>(counter.QuadPart * (10000000.0 / frequency.QuadPart));
    if (qpcNow >= qpcAt && qpcNow - qpcAt < 30'000'000)
      return now - std::chrono::nanoseconds((qpcNow - qpcAt) * 100);
  }
  return now - std::chrono::microseconds(static_cast<qint64>(frames) * 1'000'000 / pcmSampleRate);
}
}

WinCapture::WinCapture(QString source)
  : m_source(std::move(source)), m_worker([this](std::stop_token cancel) { run(cancel); })
{
}

QList<WinCapture::Source> WinCapture::sources()
{
  const ComSession com;
  // The GUI may already have initialized COM with another concurrency model.
  if (FAILED(com.result) && com.result != RPC_E_CHANGED_MODE)
    return {};

  ComPtr<IMMDeviceEnumerator> endpoints;
  ComPtr<IMMDeviceCollection> collection;
  UINT count = 0;
  if (FAILED(openEndpoints(endpoints)) || FAILED(endpoints->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection)) ||
      FAILED(collection->GetCount(&count)))
    return {};

  QList<Source> sources;
  for (UINT i = 0; i < count; ++i) {
    ComPtr<IMMDevice> device;
    ComPtr<IPropertyStore> properties;
    if (FAILED(collection->Item(i, &device)))
      continue;
    LPWSTR buffer = nullptr;
    if (FAILED(device->GetId(&buffer)) || !buffer)
      continue;
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> id(buffer, CoTaskMemFree);

    PROPVARIANT friendlyName{};
    QString name;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)) &&
        SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &friendlyName)) &&
        friendlyName.vt == VT_LPWSTR && friendlyName.pwszVal)
      name = QString::fromWCharArray(friendlyName.pwszVal);
    PropVariantClear(&friendlyName);
    if (!name.isEmpty())
      sources.push_back({QString::fromWCharArray(id.get()), std::move(name)});
  }
  return sources;
}

bool WinCapture::interactiveDesktop()
{
  wchar_t *response = nullptr;
  DWORD bytes = 0;
  if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSConnectState,
                                  &response, &bytes))
    return false;
  const bool connected = response && bytes >= sizeof(WTS_CONNECTSTATE_CLASS) &&
                         *reinterpret_cast<const WTS_CONNECTSTATE_CLASS *>(response) == WTSActive;
  WTSFreeMemory(response);
  if (!connected)
    return false;

  const auto desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
  if (!desktop)
    return false;
  wchar_t name[256]{};
  const bool active = GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), nullptr) &&
                      lstrcmpiW(name, L"Default") == 0;
  CloseDesktop(desktop);
  return active;
}

void WinCapture::enable(bool enabled)
{
  if (m_enabled == enabled)
    return;
  std::lock_guard lock(m_mutex);
  if (m_enabled.exchange(enabled) && !enabled) {
    ++m_generation;
    m_packets.clear();
  }
}

bool WinCapture::selectSource(QString source)
{
  std::lock_guard lock(m_mutex);
  if (m_source == source)
    return false;
  m_source = std::move(source);
  ++m_generation;
  m_packets.clear();
  return true;
}

std::deque<WinCapture::Packet> WinCapture::take()
{
  std::lock_guard lock(m_mutex);
  return std::exchange(m_packets, {});
}

void WinCapture::enqueue(QByteArray samples, AudioTime capturedAt, quint64 generation)
{
  std::lock_guard lock(m_mutex);
  if (!m_enabled || m_generation != generation)
    return;
  if (m_packets.size() == 12)
    m_packets.pop_front();
  m_packets.push_back({std::move(samples), capturedAt});
}

void WinCapture::run(std::stop_token cancel)
{
  const ComSession com;
  if (FAILED(com.result)) {
    qWarning("DeskSkim microphone COM initialization failed (0x%08lx)", static_cast<unsigned long>(com.result));
    return;
  }
  while (!cancel.stop_requested()) {
    const auto generation = m_generation.load();
    if (m_enabled && !capture(cancel) && m_enabled && !cancel.stop_requested()) {
      // Back off before re-opening an unavailable or stalled device.
      for (int i = 0; i < 40 && m_enabled && m_generation == generation && !cancel.stop_requested(); ++i)
        std::this_thread::sleep_for(25ms);
    } else {
      std::this_thread::sleep_for(25ms);
    }
  }
}

bool WinCapture::capture(std::stop_token cancel)
{
  QString source;
  quint64 generation;
  {
    std::lock_guard lock(m_mutex);
    source = m_source;
    generation = m_generation;
  }
  const auto current = [this, generation] { return m_enabled && m_generation == generation; };
  if (!current())
    return true;

  ComPtr<IMMDeviceEnumerator> endpoints;
  ComPtr<IMMDevice> endpoint;
  ComPtr<IAudioClient> client;
  ComPtr<IAudioCaptureClient> input;
  HRESULT result = openEndpoints(endpoints);
  if (SUCCEEDED(result))
    result = openInput(endpoints.Get(), source, endpoint);
  if (SUCCEEDED(result))
    result = endpoint->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                reinterpret_cast<void **>(client.GetAddressOf()));
  constexpr WAVEFORMATEX pcm{WAVE_FORMAT_PCM, 1, pcmSampleRate, pcmSampleRate * 2, 2, 16, 0};
  if (SUCCEEDED(result))
    result = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 0, 0, &pcm, nullptr);
  if (SUCCEEDED(result))
    result = client->GetService(IID_PPV_ARGS(&input));
  if (SUCCEEDED(result)) {
    if (!current() || cancel.stop_requested())
      return true;
    result = client->Start();
  }
  if (FAILED(result)) {
    qWarning("DeskSkim microphone unavailable (0x%08lx)", static_cast<unsigned long>(result));
    return false;
  }

  QByteArray pending;
  AudioTime firstSample;
  const auto opened = std::chrono::steady_clock::now();
  auto last = opened;
  while (!cancel.stop_requested() && current() && SUCCEEDED(result)) {
    UINT32 available = 0;
    result = input->GetNextPacketSize(&available);
    if (FAILED(result))
      break;
    const auto now = std::chrono::steady_clock::now();
    if (!available) {
      if (now - last >= (last == opened ? 12s : 3s))
        break;
      std::this_thread::sleep_for(3ms);
      continue;
    }
    BYTE *buffer = nullptr;
    UINT32 count = 0;
    DWORD flags = 0;
    UINT64 qpc = 0;
    result = input->GetBuffer(&buffer, &count, &flags, nullptr, &qpc);
    if (FAILED(result) || !count)
      continue;
    if ((flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) || now - last >= 120ms)
      pending.clear();
    last = now;
    const auto time = captureTime(qpc, count, flags);
    for (UINT32 offset = 0; offset < count;) {
      if (pending.isEmpty())
        firstSample = time + std::chrono::microseconds(static_cast<qint64>(offset) * 1'000'000 / pcmSampleRate);
      const auto frames = std::min(count - offset, static_cast<UINT32>((frameBytes - pending.size()) / 2));
      if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !buffer)
        pending.append(frames * 2, '\0');
      else
        pending.append(reinterpret_cast<const char *>(buffer + offset * 2), frames * 2);
      offset += frames;
      if (pending.size() == frameBytes)
        enqueue(std::exchange(pending, {}), firstSample, generation);
    }
    result = input->ReleaseBuffer(count);
  }
  client->Stop();
  return !current() || cancel.stop_requested();
}

}
