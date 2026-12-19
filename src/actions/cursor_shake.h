// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>

namespace deskskim {

class CursorShake
{
public:
  using Clock = std::chrono::steady_clock;

  bool move(int dx, int dy, Clock::time_point now)
  {
    using namespace std::chrono_literals;
    if ((dx == 0 && dy == 0) || now < m_cooldown)
      return false;

    if (now - m_previous > 160ms || now - m_started > 750ms)
      reset();
    if (m_started == Clock::time_point{})
      m_started = now;
    m_previous = now;

    m_horizontal += std::abs(std::int64_t{dx});
    m_vertical += std::abs(std::int64_t{dy});
    constexpr int strokeDistance = 56;
    if (m_strokes == 0) {
      m_progress += dx;
      if (std::abs(m_progress) >= strokeDistance) {
        m_direction = m_progress > 0 ? 1 : -1;
        m_strokes = 1;
        m_progress = 0;
      }
      return false;
    }

    // Only travel in the opposite direction can complete the next stroke.
    m_progress = std::max(std::int64_t{0}, m_progress - std::int64_t{dx} * m_direction);
    if (m_progress < strokeDistance)
      return false;
    m_direction = -m_direction;
    m_progress = 0;
    if (++m_strokes < 5)
      return false;

    const bool shake = m_vertical * 3 <= m_horizontal * 2;
    reset();
    if (shake)
      m_cooldown = now + 900ms;
    return shake;
  }

  void reset()
  {
    m_started = {};
    m_previous = {};
    m_horizontal = 0;
    m_vertical = 0;
    m_progress = 0;
    m_direction = 0;
    m_strokes = 0;
  }

private:
  Clock::time_point m_started;
  Clock::time_point m_previous;
  Clock::time_point m_cooldown;
  std::int64_t m_horizontal = 0;
  std::int64_t m_vertical = 0;
  std::int64_t m_progress = 0;
  int m_direction = 0;
  int m_strokes = 0;
};

} // namespace deskskim
