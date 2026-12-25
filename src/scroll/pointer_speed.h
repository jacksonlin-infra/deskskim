// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "remainder.h"

#include <utility>

namespace deskskim::scroll {

inline constexpr double kMinPointerSpeed = 0.5;
inline constexpr double kMaxPointerSpeed = 2.0;
inline constexpr double kDefaultPointerSpeed = 1.0;

inline double validPointerSpeed(double speed)
{
  return std::isfinite(speed) ? std::clamp(speed, kMinPointerSpeed, kMaxPointerSpeed) : kDefaultPointerSpeed;
}

class PointerSpeed
{
public:
  void set(double speed)
  {
    speed = validPointerSpeed(speed);
    if (speed != m_speed) {
      m_speed = speed;
      reset();
    }
  }

  void reset()
  {
    m_x.reset();
    m_y.reset();
  }

  std::pair<std::int32_t, std::int32_t> move(std::int32_t dx, std::int32_t dy)
  {
    if (m_speed == kDefaultPointerSpeed)
      return {dx, dy};
    return {m_x.add(dx * m_speed), m_y.add(dy * m_speed)};
  }

private:
  double m_speed = kDefaultPointerSpeed;
  Remainder m_x{false};
  Remainder m_y{false};
};

} // namespace deskskim::scroll
