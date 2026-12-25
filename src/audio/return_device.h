// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Between the thread that plays the sound of other computers and the system it plays on.
#pragma once

#include "return_output.h"

#include <chrono>
#include <functional>

namespace deskskim {

// The default output device, open and running. Used and destroyed on the thread that opened it.
class ReturnDevice
{
public:
  static constexpr int lost = -1;

  virtual ~ReturnDevice() = default;

  // Waits until the device wants more, but no longer than the limit. Returns how many samples it has room for, or lost
  // when it has to be opened again: it is gone, it stopped working, or another device is the default now.
  virtual int wait(std::chrono::milliseconds limit) = 0;

  // Interleaved stereo at returnRate within -1 and 1, at most what wait() returned. False when the device is lost.
  virtual bool write(const float *samples, int count) = 0;

  // What was written and is still waiting to be played is not wanted any more: it fades out at once. What is written from
  // now on is played as usual. False if the device has to play all of it.
  virtual bool hush() { return false; }
};

struct ReturnOpened
{
  std::unique_ptr<ReturnDevice> device;
  ReturnOutput::State problem = ReturnOutput::State::Failed; // without a device: NoDevice, Unavailable or Failed
};

// Opens whatever is the default output device at that moment. May take its time.
using ReturnOpen = std::function<ReturnOpened()>;

// Opens, plays, and opens again after a device was lost, all on a thread of its own.
std::unique_ptr<ReturnOutput> makeReturnPlayer(ReturnOpen open);

#ifdef Q_OS_WIN
ReturnOpen openWindowsReturnDevice();
#endif

}
