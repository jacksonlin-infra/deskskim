// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "pcm.h"

#include <QString>
#include <functional>
#include <memory>

namespace deskskim {

class AudioOutput
{
public:
  using Complete = std::function<void(bool)>;
  virtual ~AudioOutput() = default;
  virtual void start(Complete done) = 0;
  virtual void stop(Complete done = {}) = 0;
  virtual bool write(const AudioFrame &frame, AudioTime now) = 0;
  virtual void extend(AudioTime expiry) = 0;
};

std::unique_ptr<AudioOutput> makeAudioOutput(const QString &device);
#ifdef Q_OS_MACOS
bool blackHoleOutputAvailable();
#elif defined(Q_OS_WIN)
bool virtualCableAvailable();
#elif defined(Q_OS_LINUX)
bool pipeWireToolsAvailable();
#endif

}
