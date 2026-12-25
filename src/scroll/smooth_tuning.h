// SPDX-FileCopyrightText: (C) 2021-2024 LinearMouse
// SPDX-FileCopyrightText: (C) 2026 DeskSkim contributors
// SPDX-License-Identifier: MIT
//
// The curve values are LinearMouse 0.14.0's "Ease In Out" preset, from
// LinearMouse/Model/Configuration/Scheme/Scrolling/Smoothed.swift
// (https://github.com/linearmouse/linearmouse). The full license text is in
// src/fork/licenses/LinearMouse-MIT.txt.
#pragma once

namespace deskskim::scroll {

//! Points fed to the engine for one wheel step. The scroll speed setting is
//! applied to the result, so it stays proportional.
inline constexpr double kPointsPerWheelStep = 28;

// Everything that shapes how smooth scrolling feels is in this file.

//! Curve of the smoothing engine. The ranges are LinearMouse's own limits.
struct SmoothTuning
{
  // Preset profile.
  double profileResponse = 0.68;
  double inputExponent = 1.06;
  double accelerationGain = 0.10;
  double decay = 0.89;
  double velocityScale = 31;

  // Preset sliders.
  double response = 0.68;     // 0 to 2, how fast the speed follows the wheel
  double speed = 1.02;        // 0 to 8
  double acceleration = 1.10; // 0 to 8, 0 makes the distance proportional to the wheel
  double inertia = 0.74;      // 0 to 8, 0 stops as soon as the wheel stops

  // Share of the current speed that a new wheel step keeps, 0 to 1. LinearMouse
  // has no such term (0) and counts on macOS to accelerate the wheel. Steps from
  // another computer are not accelerated, and without this a steady turn would
  // cover half the distance of the same steps turned slowly.
  double carry = 0.8;

  // Inputs below this size use the gain of this size, in points. LinearMouse has
  // no such limit (0). Its curve slows small inputs down, which makes a wheel
  // that reports parts of a step scroll much less than one with full steps.
  double linearBelow = kPointsPerWheelStep;

  // Points per second below which the inertia ends. LinearMouse uses 0.5 and
  // drops the fractions of a point during inertia. Keeping them would make the
  // page creep at the end, so the inertia ends a little earlier instead.
  double stopSpeed = 8;
};

//! Raw wheel units in one step, and the smallest movement worth feeding.
//! Smaller pieces are added up to that amount first, so none of them is lost.
inline constexpr double kUnitsPerWheelStep = 120;
inline constexpr double kSmallestInput = 15;

//! Output rate of the scroll events.
inline constexpr double kTicksPerSecond = 120;

} // namespace deskskim::scroll
