// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace deskskim::scroll {

class Remainder
{
public:
  explicit Remainder(bool resetOnReverse) : m_resetOnReverse(resetOnReverse) {}

  std::int32_t add(double amount)
  {
    if (!std::isfinite(amount))
      return 0;
    if (m_resetOnReverse && ((amount < 0 && m_fraction > 0) || (amount > 0 && m_fraction < 0)))
      reset();

    double total = m_fraction + amount;
    const double nearest = std::round(total);
    // The parentheses around max and min keep windows.h macros from expanding.
    const double tolerance = 4 * std::numeric_limits<double>::epsilon() * (std::max)(1.0, std::abs(total));
    // Snap near a nonzero integer without discarding tiny movements near zero.
    if (nearest != 0 && std::abs(total - nearest) <= tolerance)
      total = nearest;

    const double whole = std::trunc(total);
    m_fraction = total - whole;
    return static_cast<std::int32_t>(std::clamp(
        whole, static_cast<double>((std::numeric_limits<std::int32_t>::min)()),
        static_cast<double>((std::numeric_limits<std::int32_t>::max)())
    ));
  }

  void reset()
  {
    m_fraction = 0;
  }

private:
  double m_fraction = 0;
  bool m_resetOnReverse;
};

} // namespace deskskim::scroll
