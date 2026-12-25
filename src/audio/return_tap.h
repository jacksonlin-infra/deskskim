// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Between the thread that captures the sound of this computer and the system it asks for it.
#pragma once

#include "return_capture.h"

#include <array>
#include <functional>

namespace deskskim {

// What the system does. Every function except supported() is called from one thread at a time, but see remember(), and
// may take as long as the system likes, for example until the user has answered a permission request.
class ReturnTap
{
public:
  enum class Heard {
    Sound,
    Silence, // everything worked, but nothing arrived: that is all the system says without the permission
    Nothing, // it could not be tried
  };

  virtual ~ReturnTap() = default;

  // Known from the beginning and without asking the system for anything.
  virtual bool supported() const = 0;

  // Whether the last trial() of this very program, as the system tells programs apart, heard something.
  virtual bool allowed() = 0;
  // False when it cannot be remembered. Does not ask the system for anything, and is called from another thread while
  // start() does not return.
  virtual bool remember(bool allowed) = 0;

  // Prepares to capture everything except DeskSkim. Nothing is read yet, and so nothing is muted.
  virtual bool open() = 0;
  // Reads, which keeps the sound from the local speakers. The sink is called until close().
  virtual bool start(ReturnCaptureSink &sink) = 0;
  // Called when changed() was, and now and then. False when it has to be opened again, for example for another device.
  virtual bool keep() = 0;
  // Gives the sound back to the speakers and removes everything. Also after open() or start() has failed.
  virtual void close() = 0;

  // Lets another process play a short quiet sound and captures only that.
  virtual Heard trial() = 0;

  // Set before the first open(). The system may call it from any thread between open() and close().
  std::function<void()> changed;
};

// Opens, reads and closes on a thread of its own, so that nobody waits for the system.
std::unique_ptr<ReturnCapture> makeReturnRecorder(std::unique_ptr<ReturnTap> tap);

// Cuts what a device delivers into frames. For the thread of the device: no locks and no memory.
class ReturnFramer
{
public:
  void reset(ReturnCaptureSink &sink)
  {
    m_sink = &sink;
    m_count = 0;
  }

  // Interleaved stereo at returnRate; ns is the time of the first sample.
  void add(const float *samples, int count, qint64 ns) noexcept;

private:
  ReturnCaptureSink *m_sink = nullptr;
  std::array<qint16, returnFrameValues> m_frame;
  int m_count = 0; // samples in m_frame
  qint64 m_next = 0;
};

#ifdef Q_OS_MACOS
// A process tap of Core Audio, there since macOS 14.2.
std::unique_ptr<ReturnTap> makeMacReturnTap();
// The other process of trial(): silent until it is told on stdin to play, ends when stdin closes.
inline constexpr char returnToneArgument[] = "--tone";
int playReturnTone();
#endif
#ifdef Q_OS_LINUX
// A virtual speaker of PipeWire.
std::unique_ptr<ReturnTap> makePipeWireReturnTap();
#endif

}
