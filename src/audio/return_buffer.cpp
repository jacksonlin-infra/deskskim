// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_buffer.h"

#include <algorithm>

namespace deskskim {
namespace {
constexpr std::size_t maximumSlots = 128; // 1.28 s, more than the buffer behind it would keep
constexpr qint64 nobodyListened = 50'000'000; // without a pull, in ns. An open device pulls every 10 ms or so.
}

ReturnBuffer::ReturnBuffer() : m_slots(maximumSlots) {}

void ReturnBuffer::select(quint64 generation, const std::deque<std::pair<ReturnFrame, qint64>> &recent)
{
  std::lock_guard lock(m_lock);
  m_generation = generation;
  ++m_selection;
  m_count = 0;
  m_stats.playing = false;
  for (const auto &[frame, arrivalNs] : recent) {
    if (generation && frame.generation == generation)
      append(frame, arrivalNs);
  }
}

void ReturnBuffer::append(const ReturnFrame &frame, qint64 arrivalNs)
{
  if (m_count == maximumSlots) { // no output device right now
    m_first = (m_first + 1) % maximumSlots;
    --m_count;
  }
  m_slots[(m_first + m_count++) % maximumSlots] = {frame, arrivalNs};
}

bool ReturnBuffer::offer(const ReturnFrame &frame, qint64 arrivalNs)
{
  std::lock_guard lock(m_lock);
  if (!m_generation || frame.generation != m_generation)
    return false;
  append(frame, arrivalNs);
  return true;
}

bool ReturnBuffer::take(Slot &slot)
{
  std::lock_guard lock(m_lock);
  if (!m_count || m_selection != m_seen)
    return false;
  slot = m_slots[m_first];
  m_first = (m_first + 1) % maximumSlots;
  --m_count;
  return true;
}

bool ReturnBuffer::pull(float *out, int samples, qint64 nowNs)
{
  quint64 selection, generation;
  {
    std::lock_guard lock(m_lock);
    selection = m_selection;
    generation = m_generation;
  }
  bool over = false;
  if (selection != m_seen) {
    if (nowNs - m_pulledNs > nobodyListened)
      m_playout.cut();
    else
      over = m_playout.stats().playing;
    if (const auto until = m_playout.finish()) {
      auto known = std::ranges::find(m_heard, m_playing, &Heard::generation);
      if (known == m_heard.end())
        known = m_heard.begin() + std::ptrdiff_t(m_heardAt++ % m_heard.size());
      *known = {m_playing, *until};
    }
    m_seen = selection;
    m_playing = generation;
    if (const auto known = std::ranges::find(m_heard, generation, &Heard::generation);
        generation && known != m_heard.end())
      m_playout.resume(known->untilNs);
  }
  m_pulledNs = nowNs;
  while (take(m_next))
    m_playout.push(m_next.frame.pcm.data(), returnFrameSamples, m_next.frame.generation, m_next.frame.captureNs,
                   m_next.arrivalNs);
  m_playout.pull(out, samples, nowNs);
  std::lock_guard lock(m_lock);
  m_stats = m_playout.stats();
  // Until the next call this is still the sound of the one before.
  m_stats.playing = m_stats.playing && m_selection == m_seen;
  return over;
}

ReturnPlayout::Stats ReturnBuffer::stats() const
{
  std::lock_guard lock(m_lock);
  return m_stats;
}

}
