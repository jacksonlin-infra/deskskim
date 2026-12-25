// SPDX-FileCopyrightText: (C) 2021-2024 LinearMouse
// SPDX-FileCopyrightText: (C) 2026 DeskSkim contributors
// SPDX-License-Identifier: MIT
//
// C++ port of LinearMouse 0.14.0's SmoothedScrollingEngine.swift
// (https://github.com/linearmouse/linearmouse, tag v0.14.0,
// LinearMouse/EventTransformer/SmoothedScrollingEngine.swift).
//
// MIT License
//
// Copyright (c) 2021-2024 LinearMouse
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//
// Changes from the original:
// - Both axes are always smoothed with the same tuning. The passthrough axis and
//   the trackpad input kind are gone, because the input is always a mouse wheel.
// - The speed that ends the inertia is part of the tuning.
// - The event that ends the touch phase carries the movement of its tick, which
//   the original drops.
// - A wheel step that arrives during inertia can keep part of the current speed
//   (SmoothTuning::carry), and the curve is linear up to one step
//   (SmoothTuning::linearBelow). At 0 the original formulas apply.
// - Each axis has its own time of the last input, and only inertia is dropped
//   when the other axis turns. Touchpads report diagonal movement as separate
//   steps for each axis, which would cancel each other out.
#pragma once

#include "smooth_tuning.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace deskskim::scroll {

class SmoothEngine
{
public:
  enum class Phase
  {
    TouchBegan,
    TouchChanged,
    TouchEnded,
    MomentumBegan,
    MomentumChanged,
    MomentumEnded
  };

  struct Emission
  {
    double x = 0;
    double y = 0;
    Phase phase = Phase::TouchBegan;
  };

  explicit SmoothEngine(const SmoothTuning &tuning = {}) : m_tuning(tuning) {}

  bool running() const
  {
    return m_state != State::Idle || m_x.pending != 0 || m_y.pending != 0;
  }

  //! Drop everything without an event. The caller closes the open phase.
  void reset()
  {
    *this = SmoothEngine(m_tuning.values);
  }

  //! \a x and \a y are in points, \a now in seconds of any steady clock.
  void feed(double x, double y, double now)
  {
    // Turning only one axis ends the inertia of the other one.
    if (m_state == State::Momentum && (x != 0) != (y != 0))
      dropOtherAxis(x != 0 ? m_y : m_x, x != 0 ? m_x : m_y);

    if (m_state == State::Momentum) {
      cancelOpposingMomentum(x, m_x);
      cancelOpposingMomentum(y, m_y);
    }

    m_x.pending += x;
    m_y.pending += y;
    m_x.rate.add(x, now);
    m_y.rate.add(y, now);
    if (x != 0)
      m_x.lastInput = now;
    if (y != 0)
      m_y.lastInput = now;

    if (x != 0 || y != 0) {
      if (m_state == State::Idle) {
        m_lastTick = now;
      } else if (m_state == State::Momentum) {
        m_reengaged = true;
      }
      if (m_state != State::Touching) {
        m_state = State::Touching;
        m_touchBegan = false;
        m_momentumPending = false;
      }
    }

    if (!m_lastTick)
      m_lastTick = now;
  }

  std::optional<Emission> advance(double now)
  {
    const double dt = std::clamp(now - m_lastTick.value_or(now), 1.0 / 240, 1.0 / 24);
    m_lastTick = now;

    const bool fresh = m_x.fresh(now) || m_y.fresh(now);
    const bool blend = m_reengaged && (m_x.pending != 0 || m_y.pending != 0);
    const double x = advanceAxis(m_x, m_x.rate.projected(m_x.pending, now), m_x.fresh(now), blend, dt);
    const double y = advanceAxis(m_y, m_y.rate.projected(m_y.pending, now), m_y.fresh(now), blend, dt);
    m_reengaged = false;

    const bool moved = std::abs(x) >= 0.01 || std::abs(y) >= 0.01;
    const double stopSpeed = m_tuning.values.stopSpeed;
    const bool coasting = std::abs(m_x.velocity) > stopSpeed || std::abs(m_y.velocity) > stopSpeed;

    switch (m_state) {
    case State::Idle:
      break;

    case State::Touching:
      if (fresh) {
        if (!moved)
          break;
        const auto phase = m_touchBegan ? Phase::TouchChanged : Phase::TouchBegan;
        m_touchBegan = true;
        return Emission{x, y, phase};
      }
      if (coasting) {
        m_state = State::Momentum;
        m_momentumPending = true;
        m_touchBegan = false;
        m_x.rate.reset();
        m_y.rate.reset();
      } else {
        finish();
      }
      return Emission{x, y, Phase::TouchEnded};

    case State::Momentum:
      if (!coasting) {
        finish();
        return Emission{0, 0, Phase::MomentumEnded};
      }
      if (m_momentumPending) {
        m_momentumPending = false;
        return Emission{x, y, Phase::MomentumBegan};
      }
      return Emission{x, y, Phase::MomentumChanged};
    }
    return std::nullopt;
  }

  //! The curve itself, separate from the state so tests can check it.
  class Tuning
  {
  public:
    Tuning(const SmoothTuning &tuning)
        : values(tuning),
          m_response(std::clamp(tuning.response, 0.0, 2.0)),
          m_speed(std::clamp(tuning.speed, 0.0, 8.0)),
          m_acceleration(std::clamp(tuning.acceleration, 0.0, 8.0)),
          m_inertia(std::clamp(tuning.inertia, 0.0, 8.0))
    {
    }

    double desiredVelocity(double input) const
    {
      if (input == 0)
        return 0;
      double magnitude = std::abs(input);
      double boost = 1;
      // Without acceleration every wheel step travels the same distance.
      if (m_acceleration != 0) {
        const double shaped = std::max(magnitude, values.linearBelow);
        magnitude *= std::pow(shaped / (shaped + 24), values.inputExponent);
        boost = 1 + m_acceleration * values.accelerationGain;
      }
      return std::copysign(magnitude * values.velocityScale * (0.85 + m_speed * 0.4) * boost, input);
    }

    double reengagedVelocity(double input, double current) const
    {
      const double wanted = desiredVelocity(input);
      if (current == 0)
        return wanted;

      if (std::signbit(wanted) == std::signbit(current)) {
        if (values.carry > 0)
          return wanted + current * std::min(values.carry, 1.0);
        const double carry = std::clamp(0.06 + m_response * 0.06 + m_acceleration * 0.01, 0.06, 0.16);
        const double ceiling = std::clamp(1.01 + values.profileResponse * 0.08 + m_response * 0.06, 1.02, 1.12);
        const double carried = std::min(
            std::abs(current) + std::abs(wanted) * carry, std::max(std::abs(current), std::abs(wanted)) * ceiling
        );
        const double recovery = std::pow(tailRecovery(wanted, current), 0.8);
        return std::copysign(carried + (std::abs(wanted) - carried) * recovery, current);
      }

      const double braking = std::clamp(0.50 + m_response * 0.20, 0.50, 0.82);
      return current + (wanted - current) * braking;
    }

    double residualInput(double input, double current) const
    {
      const double wanted = std::abs(desiredVelocity(input));
      if (wanted <= std::abs(current))
        return 0;
      return input * std::clamp((wanted - std::abs(current)) / wanted, 0.0, 1.0);
    }

    double blendFactor(double dt) const
    {
      return std::clamp((values.profileResponse * 0.75 + m_response * 0.8) * dt * 60, 0.0, 1.0);
    }

    double reengagedBlendFactor(double dt, double wanted, double current) const
    {
      const double base = blendFactor(dt);
      const double softened = std::clamp(base * (0.10 + m_response * 0.08), 0.0, 0.12);
      const double recovery = std::pow(tailRecovery(wanted, current), 0.55);
      return std::clamp(softened + (base - softened) * recovery, std::min(softened, base), std::max(softened, base));
    }

    double reengagedKick(double wanted, double current) const
    {
      if (wanted == 0 || current == 0 || std::signbit(wanted) != std::signbit(current))
        return 0;
      const double recovery = std::pow(tailRecovery(wanted, current), 0.8);
      const double base = std::clamp(0.04 + m_response * 0.04, 0.04, 0.08);
      const double tail = std::clamp(0.14 + m_response * 0.05 + m_acceleration * 0.02, 0.14, 0.28);
      return std::clamp(base + tail * recovery, 0.04, 0.24);
    }

    double momentumDecay(double dt) const
    {
      // Without inertia the movement ends with the wheel.
      if (m_inertia == 0)
        return 0;
      const double usual = std::clamp((std::min(m_inertia, kUsualInertia) - 0.65) * 0.05, -0.08, 0.10);
      const double extended = std::max(m_inertia - kUsualInertia, 0.0) * 0.01;
      const double decay = std::clamp(values.decay + usual + extended, 0.72, m_inertia > kUsualInertia ? 0.99 : 0.98);
      return std::pow(decay, std::max(dt * 60, 0.25));
    }

    SmoothTuning values;

  private:
    static constexpr double kUsualInertia = 3;

    static double tailRecovery(double wanted, double current)
    {
      double dominance = 0;
      if (wanted != 0 && current != 0)
        dominance = std::clamp(std::abs(current) / std::abs(wanted), 0.0, 1.0);
      return std::clamp((0.75 - dominance) / 0.75, 0.0, 1.0);
    }

    double m_response;
    double m_speed;
    double m_acceleration;
    double m_inertia;
  };

private:
  enum class State
  {
    Idle,
    Touching,
    Momentum
  };

  //! Estimates the distance of a short wheel gesture that arrives in pieces,
  //! without exceeding the input that was really received.
  class InputRate
  {
  public:
    void add(double delta, double now)
    {
      if (delta == 0)
        return;
      advance(now);
      const int direction = delta > 0 ? 1 : -1;
      if (m_direction != 0 && direction != m_direction) {
        m_adjusted = 0;
        m_recent.clear();
      }
      m_direction = direction;
      m_adjusted += delta * kGesture / kSmoothing;
      m_recent.push_back({delta, now});
    }

    double projected(double pending, double now)
    {
      advance(now);
      if (pending == 0)
        return 0;

      double input = pending;
      if (m_adjusted != 0 && std::signbit(m_adjusted) == std::signbit(pending) &&
          std::abs(m_adjusted) > std::abs(input))
        input = m_adjusted;

      double recent = 0;
      for (const auto &sample : m_recent)
        recent += sample.delta;
      if (recent == 0 || std::signbit(recent) != std::signbit(input))
        return input;
      if (std::abs(input) > std::abs(recent))
        input = std::copysign(std::max(std::abs(pending), std::abs(recent)), input);
      return input;
    }

    void reset()
    {
      m_adjusted = 0;
      m_direction = 0;
      m_last.reset();
      m_recent.clear();
    }

  private:
    struct Sample
    {
      double delta;
      double time;
    };

    static constexpr double kGap = 1.0 / 25;
    static constexpr double kSmoothing = 1.0 / 20;
    static constexpr double kGesture = 1.0 / 15;
    static constexpr double kRecent = kGap * 4;

    void advance(double now)
    {
      if (!m_last) {
        m_last = now;
        return;
      }
      const double dt = std::max(now - *m_last, 0.0);
      m_last = now;
      if (dt > kGap) {
        m_adjusted = 0;
        m_direction = 0;
        m_recent.clear();
        return;
      }
      m_adjusted *= std::exp(-dt / kSmoothing);
      if (std::abs(m_adjusted) < 0.001)
        m_adjusted = 0;
      std::erase_if(m_recent, [now](const Sample &sample) { return now - sample.time > kRecent; });
    }

    double m_adjusted = 0;
    int m_direction = 0;
    std::optional<double> m_last;
    std::vector<Sample> m_recent;
  };

  static constexpr double kInputGrace = 1.0 / 25;

  struct Axis
  {
    double pending = 0;
    double wanted = 0;
    double velocity = 0;
    InputRate rate;
    std::optional<double> lastInput;

    bool fresh(double now) const
    {
      return lastInput && now - *lastInput <= kInputGrace;
    }

    bool active() const
    {
      return std::abs(pending) >= 0.01 || std::abs(wanted) >= 0.01 || std::abs(velocity) >= 0.01;
    }

    void stop()
    {
      pending = 0;
      wanted = 0;
      velocity = 0;
      rate.reset();
    }
  };

  static bool opposes(double input, double velocity)
  {
    return input != 0 && velocity != 0 && std::signbit(input) != std::signbit(velocity);
  }

  void cancelOpposingMomentum(double &input, Axis &axis) const
  {
    if (!opposes(input, axis.velocity))
      return;
    input = m_tuning.residualInput(input, axis.velocity);
    axis.wanted = 0;
    axis.velocity = 0;
  }

  void dropOtherAxis(Axis &other, const Axis &incoming)
  {
    if (!other.active() || incoming.active())
      return;
    other.stop();
    m_reengaged = false;
    if (m_state == State::Momentum) {
      m_momentumPending = false;
      m_state = State::Idle;
      m_touchBegan = false;
    }
  }

  void finish()
  {
    m_x.stop();
    m_y.stop();
    m_state = State::Idle;
    m_touchBegan = false;
    m_momentumPending = false;
  }

  double advanceAxis(Axis &axis, double input, bool fresh, bool reengaged, double dt) const
  {
    const bool driven = fresh || axis.pending != 0;
    if (axis.pending != 0) {
      axis.wanted = reengaged ? m_tuning.reengagedVelocity(input, axis.velocity) : m_tuning.desiredVelocity(input);
      if (reengaged)
        axis.velocity += (axis.wanted - axis.velocity) * m_tuning.reengagedKick(axis.wanted, axis.velocity);
      axis.pending = 0;
    }
    if (driven) {
      axis.velocity += (axis.wanted - axis.velocity) *
                       (reengaged && m_tuning.values.carry <= 0
                            ? m_tuning.reengagedBlendFactor(dt, axis.wanted, axis.velocity)
                            : m_tuning.blendFactor(dt));
    } else {
      axis.velocity *= m_tuning.momentumDecay(dt);
    }
    return axis.velocity * dt;
  }

  Tuning m_tuning;
  State m_state = State::Idle;
  Axis m_x;
  Axis m_y;
  std::optional<double> m_lastTick;
  bool m_touchBegan = false;
  bool m_momentumPending = false;
  bool m_reengaged = false;
};

} // namespace deskskim::scroll
