// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "return_playout.h"
#include "return_protocol.h"

#include <array>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

namespace deskskim {

// Between the connection and the output device. The thread that handles keyboard and mouse only leaves frames here;
// buffering, resampling and fading run on the thread of the output.
class ReturnBuffer
{
public:
  ReturnBuffer();

  // Only frames of this generation are played from now on, 0 for none. What was heard so far fades out. For a generation
  // that was selected a moment ago, recent holds its last frames with their arrival: the sound goes on behind what has
  // been heard of it.
  void select(quint64 generation, const std::deque<std::pair<ReturnFrame, qint64>> &recent = {});
  // False if the frame is not of the selected generation.
  bool offer(const ReturnFrame &frame, qint64 arrivalNs);

  // Output thread only. Interleaved stereo at returnRate, silence when there is nothing to play. Peaks can go slightly
  // beyond 1. nowNs is the time of the call on std::chrono::steady_clock, the same clock as arrivalNs.
  // True if the sound of the calls before is over because something else was selected. It fades out in the first 5 ms.
  bool pull(float *out, int samples, qint64 nowNs);

  ReturnPlayout::Stats stats() const;

private:
  struct Slot
  {
    ReturnFrame frame;
    qint64 arrivalNs;
  };
  struct Heard
  {
    quint64 generation = 0;
    qint64 untilNs = 0;
  };
  bool take(Slot &slot);
  void append(const ReturnFrame &frame, qint64 arrivalNs);

  mutable std::mutex m_lock; // held for a copy at most
  std::vector<Slot> m_slots;
  std::size_t m_first = 0, m_count = 0;
  quint64 m_generation = 0;
  quint64 m_selection = 0; // counts select() calls: leaving and coming back between two pulls is a break as well
  ReturnPlayout::Stats m_stats;

  // Output thread only.
  ReturnPlayout m_playout;
  Slot m_next;
  quint64 m_seen = 0, m_playing = 0;
  qint64 m_pulledNs = 0;
  std::array<Heard, 8> m_heard; // of the last generations, more than anyone visits within the time a device lingers
  std::size_t m_heardAt = 0;
};

}
