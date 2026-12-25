// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// What a system has to provide so that its sound can be heard on the controller.
#pragma once

#include <QtTypes>
#include <memory>

namespace deskskim {

inline constexpr int returnRate = 48000;
inline constexpr int returnFrameSamples = returnRate / 100; // 10 ms
inline constexpr int returnFrameValues = 2 * returnFrameSamples;

enum class ReturnProblem {
  None,
  Unsupported,  // this system can never do it
  NoPermission, // the user has to allow it in the system settings
  Failed,
};

class ReturnCaptureSink
{
public:
  // One frame: 10 ms, interleaved stereo, returnFrameValues values. captureNs is the time of its first sample on
  // std::chrono::steady_clock. Safe to call from a real-time thread, but only from one thread at a time.
  virtual void captured(const qint16 *pcm, qint64 captureNs) noexcept = 0;

protected:
  ~ReturnCaptureSink() = default;
};

// Captures everything this computer plays, except DeskSkim itself, and keeps it from the local speakers meanwhile.
//
// All functions are called from one thread and return at once: a system call that may take long, or that waits for the
// user to answer a permission request, runs on a thread of the implementation.
class ReturnCapture
{
public:
  // Must leave nothing behind. Not called while idle() is false: if that lasts too long the process ends without it,
  // so whatever is muted or created has to go away with the process as well.
  virtual ~ReturnCapture() = default;

  // Starts capturing. The sink outlives this object. May be called before idle() is true again after a stop().
  virtual void start(ReturnCaptureSink &sink) = 0;

  // Stops capturing and gives the sound back to the local speakers. A start() that is still waiting for the system must
  // end without capturing or muting. The sink ignores frames that arrive after this.
  virtual void stop() = 0;

  // True when nothing is captured, muted or about to be.
  virtual bool idle() const = 0;

  // Why there is no sound. Reset by start(), except for Unsupported, which is known from the beginning. After a problem
  // the caller stops, and tries again when the user comes back to this computer.
  virtual ReturnProblem problem() const = 0;

  // The process ends in a moment because idle() did not become true in time. Says what it was probably waiting for, and
  // may keep what the next one has to know. Returns at once as well.
  virtual ReturnProblem abandon() { return ReturnProblem::Failed; }

  // For `deskskim-audio-sender --check`, when the user turns the switch on. The only one that may block for some
  // seconds, make the system ask for permission or play a short sound.
  virtual ReturnProblem check() { return problem(); }
};

// Null when this system is not supported.
std::unique_ptr<ReturnCapture> makeReturnCapture();

}
