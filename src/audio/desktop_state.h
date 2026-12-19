// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "route.h"

#include <memory>

namespace deskskim {

class AudioDesktopState
{
public:
  AudioDesktopState();
  ~AudioDesktopState();

  bool available(AudioTime now) const;

private:
  struct State;
  std::unique_ptr<State> m_state;
};

}
