// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// What a controller has to provide to play the sound of the computer that has the mouse.
#pragma once

#include "return_buffer.h"

#include <memory>

namespace deskskim {

// Plays on the current default output device, next to the sound of other programs, and moves along when the default
// device changes or comes back. While no device is open nothing is pulled; the buffer catches up by itself.
//
// start(), stop() and state() are called from the thread that handles keyboard and mouse. They must return at once:
// opening and closing devices happens on a thread of the implementation.
class ReturnOutput
{
public:
  enum class State {
    Idle,        // not started, or stopped
    Opening,     // also while changing to another device
    Playing,
    NoDevice,    // keeps waiting for one
    Unavailable, // not possible in this session, for example without a signed-in user
    Failed,      // keeps trying, not in a tight loop
  };

  // Waits for its thread. Nothing is pulled after this.
  virtual ~ReturnOutput() = default;

  // Pulls from the buffer, which outlives this object, until stop(). Starting twice changes nothing.
  virtual void start(ReturnBuffer &buffer) = 0;

  // The buffer has faded out by the time this is called.
  virtual void stop() = 0;

  virtual State state() const = 0;
};

// Null when this system cannot play the sound of other computers. Creating it opens no device and starts no thread.
std::unique_ptr<ReturnOutput> makeReturnOutput();

}
