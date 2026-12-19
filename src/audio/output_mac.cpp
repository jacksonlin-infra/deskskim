// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "output.h"

#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
constexpr int chunkBytes = 2 * pcmMinSamples;
constexpr auto renderMargin = 40ms;

class MacOutput : public AudioOutput
{
public:
  ~MacOutput() override { stop(); }

  void start(Complete done) override
  {
    if (m_queue) {
      done(true);
      return;
    }
    const AudioStreamBasicDescription format{pcmSampleRate, kAudioFormatLinearPCM,
                                             kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked,
                                             2, 1, 2, 1, 16, 0};
    if (AudioQueueNewOutput(&format, render, this, nullptr, nullptr, 0, &m_queue) != noErr) {
      done(false);
      return;
    }
    const CFStringRef uid = CFSTR("BlackHole2ch_UID");
    if (AudioQueueSetProperty(m_queue, kAudioQueueProperty_CurrentDevice, &uid, sizeof(uid)) != noErr) {
      stop();
      done(false);
      return;
    }
    for (int i = 0; i < 2; ++i) {
      AudioQueueBufferRef buffer = nullptr;
      if (AudioQueueAllocateBuffer(m_queue, chunkBytes, &buffer) != noErr) {
        stop();
        done(false);
        return;
      }
      render(this, m_queue, buffer);
    }
    if (AudioQueueStart(m_queue, nullptr) != noErr) {
      stop();
      done(false);
      return;
    }
    done(true);
  }

  void stop(Complete done = {}) override
  {
    {
      std::lock_guard lock(m_mutex);
      m_count = 0;
      m_expiry = {};
    }
    if (m_queue) {
      AudioQueueStop(m_queue, true);
      AudioQueueDispose(m_queue, true);
      m_queue = nullptr;
    }
    if (done)
      done(true);
  }

  bool write(const AudioFrame &frame, AudioTime now) override
  {
    std::lock_guard lock(m_mutex);
    if (!m_queue || now + renderMargin >= m_expiry)
      return false;
    const auto size = static_cast<std::size_t>(frame.samples.size());
    if (size + m_count > sizeof(m_pcm))
      return false;
    std::memcpy(m_pcm + m_count, frame.samples.constData(), size);
    m_count += size;
    return true;
  }

  void extend(AudioTime expiry) override
  {
    std::lock_guard lock(m_mutex);
    m_expiry = expiry;
  }

private:
  static void render(void *context, AudioQueueRef queue, AudioQueueBufferRef buffer)
  {
    auto &out = *static_cast<MacOutput *>(context);
    std::memset(buffer->mAudioData, 0, chunkBytes);
    {
      std::unique_lock lock(out.m_mutex, std::try_to_lock);
      if (lock && std::chrono::steady_clock::now() + renderMargin < out.m_expiry) {
        const auto size = std::min<std::size_t>(out.m_count, chunkBytes);
        std::memcpy(buffer->mAudioData, out.m_pcm, size);
        out.m_count -= size;
        std::memmove(out.m_pcm, out.m_pcm + size, out.m_count);
      }
    }
    buffer->mAudioDataByteSize = chunkBytes;
    AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr);
  }

  AudioQueueRef m_queue = nullptr;
  std::mutex m_mutex;
  char m_pcm[chunkBytes * 4]{};
  std::size_t m_count = 0;
  AudioTime m_expiry;
};
}

bool blackHoleOutputAvailable()
{
  const CFStringRef uid = CFSTR("BlackHole2ch_UID");
  const AudioObjectPropertyAddress address{kAudioHardwarePropertyTranslateUIDToDevice,
                                           kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  AudioDeviceID id = kAudioObjectUnknown;
  UInt32 bytes = sizeof(id);
  return AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, sizeof(uid), &uid, &bytes, &id) == noErr &&
         id != kAudioObjectUnknown;
}

std::unique_ptr<AudioOutput> makeAudioOutput(const QString &device)
{
  if (device != QStringLiteral("BlackHole2ch_UID") || !blackHoleOutputAvailable())
    return {};
  return std::make_unique<MacOutput>();
}

}
