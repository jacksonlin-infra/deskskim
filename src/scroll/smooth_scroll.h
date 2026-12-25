// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "remainder.h"
#include "smooth_engine.h"

#include <cstdint>
#include <cstdlib>
#include <utility>

namespace deskskim::scroll {

//! One scroll event for the system, in whole points.
struct SmoothStep
{
  std::int32_t x = 0;
  std::int32_t y = 0;
  SmoothEngine::Phase phase = SmoothEngine::Phase::TouchBegan;
  std::uint64_t flags = 0;
};

//! The platform side of smooth scrolling.
class ISmoothScrollHost
{
public:
  virtual ~ISmoothScrollHost() = default;
  virtual void postScroll(const SmoothStep &step) = 0;
  virtual bool sessionLocked() = 0;
};

//! Modifier keys that are down with the wheel.
struct ScrollModifiers
{
  std::uint64_t flags = 0; // passed through to the events
  bool shift = false;      // turns the wheel sideways
  bool command = false;    // Command, Control or Option: zoom and shortcuts, never smoothed
};

//! Turns wheel steps into a stream of small scroll events and decides when it ends.
/*!
Not thread safe. The host calls everything from one queue and passes the time in,
in seconds of a steady clock.

Every sequence the applications see is complete: a touch series is Began, Changed
and Ended, an inertia series follows a finished touch series, and stop() closes
whatever is open.
*/
class SmoothScroll
{
public:
  explicit SmoothScroll(ISmoothScrollHost &host, const SmoothTuning &tuning = {}) : m_host(host), m_engine(tuning) {}

  //! Feed raw wheel units. The scales hold the direction and the scroll speed.
  /*!
  Returns false when the caller should send the wheel step the plain way: with
  Command, Control or Option down, where inertia would keep zooming, and while the
  session is locked. Movement that is still running ends first.
  */
  bool wheel(
      std::int32_t rawX, std::int32_t rawY, double scaleX, double scaleY, const ScrollModifiers &modifiers, double now
  )
  {
    double x = rawX * (scaleX < 0 ? -1.0 : 1.0);
    double y = rawY * (scaleY < 0 ? -1.0 : 1.0);
    scaleX = std::abs(scaleX);
    scaleY = std::abs(scaleY);
    // Shift turns the wheel sideways. macOS only does this by itself for events that count in lines.
    if (modifiers.shift && y != 0) {
      x = std::exchange(y, 0);
      scaleX = scaleY;
    }

    if (modifiers.shift != m_modifiers.shift || opposes(x, m_x) || opposes(y, m_y))
      stop();
    if (modifiers.command || (!running() && m_host.sessionLocked())) {
      stop();
      return false;
    }

    m_modifiers = modifiers;
    m_x.scale = scaleX;
    m_y.scale = scaleY;
    const double inputX = m_x.take(x);
    const double inputY = m_y.take(y);
    if (inputX != 0 || inputY != 0)
      m_engine.feed(inputX, inputY, now);
    return true;
  }

  //! Send what is due at \a now. Returns whether more ticks are needed.
  bool tick(double now)
  {
    if (!running())
      return false;
    // Every tick, so that no movement follows the lock.
    if (m_host.sessionLocked()) {
      stop();
      return false;
    }

    if (const auto emission = m_engine.advance(now))
      deliver(*emission);
    if (!running())
      close();
    return running();
  }

  //! End the movement at once: a click, leaving or entering this computer, a lost connection, a locked session.
  void stop()
  {
    close();
    m_engine.reset();
    m_x.reset();
    m_y.reset();
    m_touched = false;
  }

  //! A held Command, Control or Option would turn running inertia into a zoom.
  void modifiersChanged(const ScrollModifiers &modifiers)
  {
    if (modifiers.command)
      stop();
  }

  bool running() const
  {
    return m_engine.running();
  }

private:
  using Phase = SmoothEngine::Phase;

  enum class Series
  {
    None,
    Touch,
    Momentum
  };

  struct Axis
  {
    double scale = 1;
    double held = 0;    // raw units that are still too few to feed
    int direction = 0;  // of the last wheel movement
    Remainder fraction{true};

    double take(double units)
    {
      if (units == 0)
        return 0;
      direction = units > 0 ? 1 : -1;
      held += units;
      if (std::abs(held) < kSmallestInput)
        return 0;
      return std::exchange(held, 0) * kPointsPerWheelStep / kUnitsPerWheelStep;
    }

    void reset()
    {
      held = 0;
      direction = 0;
      fraction.reset();
    }
  };

  static bool opposes(double units, const Axis &axis)
  {
    return (units > 0 && axis.direction < 0) || (units < 0 && axis.direction > 0);
  }

  void deliver(const SmoothEngine::Emission &emission)
  {
    switch (emission.phase) {
    case Phase::TouchBegan:
      close();
      m_touched = false;
      move(emission, Series::Touch);
      break;
    case Phase::TouchChanged:
      move(emission, Series::Touch);
      break;
    case Phase::TouchEnded:
      move(emission, Series::Touch);
      close();
      break;
    case Phase::MomentumBegan:
    case Phase::MomentumChanged:
      // Inertia without a touch series before it would look broken to applications.
      move(emission, m_touched ? Series::Momentum : Series::Touch);
      break;
    case Phase::MomentumEnded:
      close();
      break;
    }
  }

  void move(const SmoothEngine::Emission &emission, Series series)
  {
    const auto x = m_x.fraction.add(emission.x * m_x.scale);
    const auto y = m_y.fraction.add(emission.y * m_y.scale);
    if (x == 0 && y == 0)
      return;

    const bool first = m_open == Series::None;
    m_open = series;
    if (series == Series::Touch)
      post(x, y, first ? Phase::TouchBegan : Phase::TouchChanged);
    else
      post(x, y, first ? Phase::MomentumBegan : Phase::MomentumChanged);
  }

  void close()
  {
    const auto series = std::exchange(m_open, Series::None);
    if (series == Series::Touch) {
      m_touched = true;
      post(0, 0, Phase::TouchEnded);
    } else if (series == Series::Momentum) {
      post(0, 0, Phase::MomentumEnded);
    }
  }

  void post(std::int32_t x, std::int32_t y, Phase phase)
  {
    m_host.postScroll({x, y, phase, m_modifiers.flags});
  }

  ISmoothScrollHost &m_host;
  SmoothEngine m_engine;
  ScrollModifiers m_modifiers;
  Axis m_x;
  Axis m_y;
  Series m_open = Series::None;
  bool m_touched = false;
};

} // namespace deskskim::scroll
