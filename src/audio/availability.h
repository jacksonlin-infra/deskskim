// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <chrono>
#include <optional>

namespace deskskim {

class AudioReceiverAvailability
{
public:
  using Time = std::chrono::steady_clock::time_point;

  bool suspended() const { return m_retryAt.has_value(); }
  bool canPrepare(Time now) const { return !m_retryAt || now >= *m_retryAt; }
  void suspend(Time now) { m_retryAt = now + std::chrono::seconds(1); }
  void retryNow(Time now)
  {
    if (suspended())
      m_retryAt = now;
  }
  void ready() { m_retryAt.reset(); }

private:
  std::optional<Time> m_retryAt;
};

}
