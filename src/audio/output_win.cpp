// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "output.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <QTimer>
#include <algorithm>
#include <cstring>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
using Microsoft::WRL::ComPtr;
constexpr qsizetype maxQueuedBytes = 4 * pcmMaxSamples * sizeof(qint16);

struct ComScope
{
  HRESULT status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  ~ComScope() { if (SUCCEEDED(status)) CoUninitialize(); }
  bool available() const { return SUCCEEDED(status) || status == RPC_E_CHANGED_MODE; }
};

QString property(IPropertyStore *store, const PROPERTYKEY &key)
{
  PROPVARIANT value{};
  QString result;
  if (SUCCEEDED(store->GetValue(key, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
    result = QString::fromWCharArray(value.pwszVal);
  PropVariantClear(&value);
  return result;
}

ComPtr<IMMDevice> cableEndpoint(IMMDeviceEnumerator *devices, EDataFlow flow)
{
  ComPtr<IMMDeviceCollection> collection;
  UINT count{};
  if (FAILED(devices->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection)) ||
      FAILED(collection->GetCount(&count)))
    return {};
  for (UINT i = 0; i < count; ++i) {
    ComPtr<IMMDevice> device;
    ComPtr<IPropertyStore> properties;
    if (FAILED(collection->Item(i, &device)) || FAILED(device->OpenPropertyStore(STGM_READ, &properties)))
      continue;
    const auto driver = property(properties.Get(), PKEY_DeviceInterface_FriendlyName);
    const auto name = property(properties.Get(), PKEY_Device_FriendlyName);
    const auto label = flow == eRender ? QStringLiteral("CABLE Input") : QStringLiteral("CABLE Output");
    const auto vendor = QStringLiteral("VB-Audio Virtual Cable");
    const bool standardEndpoint = name.compare(label, Qt::CaseInsensitive) == 0 ||
                                  name.startsWith(label + QStringLiteral(" ("), Qt::CaseInsensitive);
    if (standardEndpoint && (driver.compare(vendor, Qt::CaseInsensitive) == 0 ||
                             name.endsWith(QStringLiteral(" (") + vendor + ')', Qt::CaseInsensitive)))
      return device;
  }
  return {};
}

ComPtr<IMMDevice> cableOutput()
{
  ComPtr<IMMDeviceEnumerator> devices;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devices))) ||
      !cableEndpoint(devices.Get(), eCapture))
    return {};
  return cableEndpoint(devices.Get(), eRender);
}

class WinOutput final : public AudioOutput
{
public:
  WinOutput()
  {
    m_timer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&m_timer, &QTimer::timeout, [&] { render(); });
  }

  ~WinOutput() override { stop(); }

  void start(Complete done) override
  {
    stop();
    const auto device = m_com.available() ? cableOutput() : ComPtr<IMMDevice>{};
    const WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, pcmSampleRate, pcmSampleRate * sizeof(qint16),
                              sizeof(qint16), 16, 0};
    constexpr DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (!device || FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, &m_client)) ||
        FAILED(m_client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 200000, 0, &format, nullptr)) ||
        FAILED(m_client->GetBufferSize(&m_capacity)) || FAILED(m_client->GetService(IID_PPV_ARGS(&m_render))) ||
        FAILED(m_client->Start())) {
      stop();
      done(false);
      return;
    }
    m_timer.start(5ms);
    done(true);
  }

  void stop(Complete done = {}) override
  {
    m_timer.stop();
    m_samples.clear();
    m_expiry = {};
    bool quiet = true;
    if (m_client) {
      const auto stopped = m_client->Stop();
      const auto reset = m_client->Reset();
      quiet = SUCCEEDED(stopped) && SUCCEEDED(reset);
    }
    m_render.Reset();
    m_client.Reset();
    if (done)
      done(quiet);
  }

  bool write(const AudioFrame &frame, AudioTime now) override
  {
    if (!m_render || now + 25ms >= m_expiry || frame.samples.size() > maxQueuedBytes - m_samples.size())
      return false;
    m_samples.append(frame.samples);
    return true;
  }

  void extend(AudioTime expiry) override { m_expiry = expiry; }

private:
  void render()
  {
    if (std::chrono::steady_clock::now() >= m_expiry && m_expiry != AudioTime{}) {
      stop();
      return;
    }
    if (m_samples.isEmpty() || std::chrono::steady_clock::now() + 25ms >= m_expiry)
      return;
    UINT32 padding{};
    if (FAILED(m_client->GetCurrentPadding(&padding)) || padding > m_capacity)
      return;
    const auto frames = std::min(m_capacity - padding, static_cast<UINT32>(m_samples.size() / sizeof(qint16)));
    BYTE *buffer = nullptr;
    if (!frames || FAILED(m_render->GetBuffer(frames, &buffer)))
      return;
    const auto bytes = frames * sizeof(qint16);
    std::memcpy(buffer, m_samples.constData(), bytes);
    m_render->ReleaseBuffer(frames, 0);
    m_samples.remove(0, bytes);
  }

  ComScope m_com;
  ComPtr<IAudioClient> m_client;
  ComPtr<IAudioRenderClient> m_render;
  QTimer m_timer;
  QByteArray m_samples;
  UINT32 m_capacity{};
  AudioTime m_expiry{};
};
}

bool virtualCableAvailable()
{
  const ComScope com;
  return com.available() && bool(cableOutput());
}

std::unique_ptr<AudioOutput> makeAudioOutput(const QString &device)
{
  if (device != QStringLiteral("vb-cable") || !virtualCableAvailable())
    return {};
  return std::make_unique<WinOutput>();
}
}
