// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_device.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>
#include <vector>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using Clock = std::chrono::steady_clock;

constexpr REFERENCE_TIME deviceBuffer = 200'000; // 20 ms, for wake-ups that come late. The network has its own buffer.
constexpr int fadeOutSamples = returnRate / 200;
constexpr auto stuckAfter = 500ms;               // a working device asks every 10 ms or so

std::wstring idOf(IMMDevice *device)
{
  LPWSTR text = nullptr;
  if (FAILED(device->GetId(&text)) || !text)
    return {};
  std::wstring id = text;
  CoTaskMemFree(text);
  return id;
}

// Told by Windows, on a thread of Windows.
class DefaultWatch final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IMMNotificationClient>
{
public:
  std::atomic_bool changed{false};

  STDMETHODIMP OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
  {
    if (flow == eRender && role == eConsole)
      changed = true;
    return S_OK;
  }
  STDMETHODIMP OnDeviceAdded(LPCWSTR) override { return S_OK; }
  STDMETHODIMP OnDeviceRemoved(LPCWSTR) override { return S_OK; }
  STDMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
  STDMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

class WinDevice final : public ReturnDevice
{
public:
  ~WinDevice() override
  {
    if (m_client)
      m_client->Stop();
    if (m_watching)
      m_devices->UnregisterEndpointNotificationCallback(m_watch.Get());
    if (m_boost)
      AvRevertMmThreadCharacteristics(m_boost);
    m_render.Reset();
    m_client.Reset();
    m_devices.Reset();
    if (m_ready)
      CloseHandle(m_ready);
    if (SUCCEEDED(m_com))
      CoUninitialize();
  }

  HRESULT open()
  {
    m_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    m_ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_watch = Make<DefaultWatch>();
    if (!m_ready || !m_watch)
      return E_OUTOFMEMORY;
    HRESULT result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_devices));
    // Before asking for the default, so that no change is missed in between.
    if (SUCCEEDED(result))
      result = m_devices->RegisterEndpointNotificationCallback(m_watch.Get());
    m_watching = SUCCEEDED(result);
    ComPtr<IMMDevice> device;
    if (SUCCEEDED(result))
      result = m_devices->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    if (SUCCEEDED(result)) {
      m_id = idOf(device.Get());
      result = device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                reinterpret_cast<void **>(m_client.GetAddressOf()));
    }
    constexpr WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 2, returnRate, returnRate * 8, 8, 32, 0};
    constexpr DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (SUCCEEDED(result))
      result = m_client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, deviceBuffer, 0, &format, nullptr);
    if (SUCCEEDED(result))
      result = m_client->SetEventHandle(m_ready);
    if (SUCCEEDED(result))
      result = m_client->GetBufferSize(&m_capacity);
    if (SUCCEEDED(result))
      result = m_client->GetService(IID_PPV_ARGS(&m_render));
    // Starting empty would make the first period a gap.
    BYTE *silence = nullptr;
    if (SUCCEEDED(result))
      result = m_render->GetBuffer(m_capacity, &silence);
    if (SUCCEEDED(result))
      result = m_render->ReleaseBuffer(m_capacity, AUDCLNT_BUFFERFLAGS_SILENT);
    if (SUCCEEDED(result))
      result = m_client->Start();
    if (SUCCEEDED(result)) {
      DWORD task = 0;
      m_boost = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
      m_asked = Clock::now();
      m_written.assign(std::size_t(m_capacity) * 2, 0);
    }
    return result;
  }

  int wait(std::chrono::milliseconds limit) override
  {
    if (m_broken)
      return lost;
    const bool asked = WaitForSingleObject(m_ready, DWORD(limit.count())) == WAIT_OBJECT_0;
    const auto now = Clock::now();
    if (asked)
      m_asked = now;
    else if (now - m_asked >= stuckAfter)
      return lost;
    if (m_watch->changed.exchange(false) && !stillDefault())
      return lost;
    UINT32 queued = 0;
    if (FAILED(m_client->GetCurrentPadding(&queued)) || queued > m_capacity)
      return lost;
    return int(m_capacity - queued);
  }

  bool write(const float *samples, int count) override
  {
    BYTE *room = nullptr;
    if (FAILED(m_render->GetBuffer(UINT32(count), &room)))
      return false;
    const auto values = std::size_t(count) * 2;
    std::memcpy(room, samples, values * sizeof(float));
    std::copy(m_written.begin() + std::ptrdiff_t(values), m_written.end(), m_written.begin());
    std::copy(samples, samples + values, m_written.end() - std::ptrdiff_t(values));
    return SUCCEEDED(m_render->ReleaseBuffer(UINT32(count), 0));
  }

  // Windows cannot change what it has, but it can forget it. It takes something every 10 ms, right before wait() returns,
  // so there is time to hand over the same again with a fade-out and nothing is missing in between.
  bool hush() override
  {
    UINT32 queued = 0;
    if (FAILED(m_client->Stop()))
      return false;
    m_broken = true;
    if (FAILED(m_client->GetCurrentPadding(&queued)) || queued > m_capacity || FAILED(m_client->Reset()))
      return true;
    if (queued) {
      std::vector<float> rest(m_written.end() - std::ptrdiff_t(queued) * 2, m_written.end());
      for (std::size_t i = 0; i < rest.size(); ++i)
        rest[i] *= std::max(0.f, 1 - float(i / 2) / fadeOutSamples);
      if (!write(rest.data(), int(queued)))
        return true;
    }
    m_broken = FAILED(m_client->Start());
    return true;
  }

private:
  bool stillDefault() const
  {
    ComPtr<IMMDevice> device;
    return SUCCEEDED(m_devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) && idOf(device.Get()) == m_id;
  }

  HRESULT m_com = E_FAIL;
  HANDLE m_ready = nullptr, m_boost = nullptr;
  ComPtr<DefaultWatch> m_watch;
  ComPtr<IMMDeviceEnumerator> m_devices;
  bool m_watching = false;
  std::wstring m_id;
  ComPtr<IAudioClient> m_client;
  ComPtr<IAudioRenderClient> m_render;
  UINT32 m_capacity = 0;
  std::vector<float> m_written; // the last of it, as much as the device can hold
  bool m_broken = false;
  Clock::time_point m_asked; // when the device last wanted something
};
}

ReturnOpen openWindowsReturnDevice()
{
  return [last = HRESULT(S_OK)]() mutable -> ReturnOpened {
    auto device = std::make_unique<WinDevice>();
    const auto result = device->open();
    // Once per reason, not once per attempt.
    if (FAILED(result) && result != last)
      qWarning("DeskSkim sound output is not available (0x%08lx)", static_cast<unsigned long>(result));
    last = result;
    if (SUCCEEDED(result))
      return {std::move(device)};
    if (result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
      return {nullptr, ReturnOutput::State::NoDevice};
    return {nullptr, result == E_ACCESSDENIED ? ReturnOutput::State::Unavailable : ReturnOutput::State::Failed};
  };
}

}
