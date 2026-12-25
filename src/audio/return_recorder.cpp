// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_tap.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr auto lookEvery = 500ms;
constexpr auto silentFor = 1s; // a device that delivers nothing, not even silence, does not work any more
constexpr auto retryAfter = 250ms;
constexpr auto giveUpAfter = 5s; // long enough for headphones that take over
constexpr quint64 workingFrames = 100; // 1 s

class Recorder final : public ReturnCapture
{
public:
  explicit Recorder(std::unique_ptr<ReturnTap> tap) : m_tap(std::move(tap)), m_supported(m_tap->supported())
  {
    m_problem = m_supported ? ReturnProblem::None : ReturnProblem::Unsupported;
    m_tap->changed = [this] {
      {
        std::lock_guard lock(m_lock);
        m_look = true;
      }
      m_changed.notify_one();
    };
  }

  ~Recorder() override
  {
    {
      std::lock_guard lock(m_lock);
      m_quit = true;
      m_on = false;
    }
    m_changed.notify_one();
    if (m_thread.joinable())
      m_thread.join();
  }

  void start(ReturnCaptureSink &sink) override
  {
    if (!m_supported)
      return;
    {
      std::lock_guard lock(m_lock);
      m_on = true;
      m_idle = false;
      m_problem = ReturnProblem::None;
      ++m_turn;
      m_sink = &sink;
      if (!m_thread.joinable())
        m_thread = std::thread([this] { run(); });
    }
    m_changed.notify_one();
  }

  void stop() override
  {
    {
      std::lock_guard lock(m_lock);
      m_on = false;
    }
    m_changed.notify_one();
  }

  bool idle() const override { return m_idle; }
  ReturnProblem problem() const override { return m_problem; }

  ReturnProblem abandon() override
  {
    {
      std::lock_guard lock(m_lock);
      if (!m_starting)
        return ReturnProblem::Failed;
    }
    // Reading is what the user has to allow, so the system is asking again. Nobody will be here to see whether the
    // answer was yes, and after a no this computer would only be muted.
    m_tap->remember(false);
    return ReturnProblem::NoPermission;
  }

  ReturnProblem check() override
  {
    if (!m_supported)
      return ReturnProblem::Unsupported;
    // The system may have noticed the answer of the user only after the first trial was set up.
    auto heard = ReturnTap::Heard::Nothing;
    for (int i = 0; i < 2 && heard != ReturnTap::Heard::Sound; ++i)
      heard = m_tap->trial();
    if (heard == ReturnTap::Heard::Nothing)
      return ReturnProblem::Failed;
    if (!m_tap->remember(heard == ReturnTap::Heard::Sound))
      return ReturnProblem::Failed;
    return heard == ReturnTap::Heard::Sound ? ReturnProblem::None : ReturnProblem::NoPermission;
  }

private:
  // Counts, to notice a device that has stopped.
  struct Counter final : ReturnCaptureSink
  {
    void captured(const qint16 *pcm, qint64 captureNs) noexcept override
    {
      frames.fetch_add(1, std::memory_order_relaxed);
      sink.load(std::memory_order_relaxed)->captured(pcm, captureNs);
    }
    std::atomic<ReturnCaptureSink *> sink{nullptr};
    std::atomic<quint64> frames{0};
  };

  void run()
  {
    std::unique_lock lock(m_lock);
    while (!m_quit) {
      if (!m_on) {
        m_idle = true;
        m_changed.wait(lock, [this] { return m_on || m_quit; });
        continue;
      }
      const auto turn = m_turn;
      const auto problem = record(lock, *m_sink);
      if (problem == ReturnProblem::None || turn != m_turn)
        continue;
      m_problem = problem;
      m_changed.wait(lock, [this, turn] { return !m_on || m_quit || turn != m_turn; });
    }
    m_idle = true;
  }

  // Until nobody wants it any more or it does not work. Holds the lock, except while the system does something.
  ReturnProblem record(std::unique_lock<std::mutex> &lock, ReturnCaptureSink &sink)
  {
    const auto unwanted = [this, &sink] { return !m_on || m_sink != &sink; };
    const auto system = [&lock](auto call) {
      lock.unlock();
      const auto result = call();
      lock.lock();
      return result;
    };
    // Otherwise neither this computer nor the controller would be heard, and nobody would know why.
    if (!system([this] { return m_tap->allowed(); }))
      return ReturnProblem::NoPermission;
    m_counter.sink = &sink;
    auto fine = Clock::now();
    while (!unwanted()) {
      const auto before = m_counter.frames.load();
      m_look = false;
      bool works = system([this] { return m_tap->open(); });
      // Between the two, so that a request that was withdrawn meanwhile mutes nothing.
      if (works && !unwanted()) {
        m_starting = true;
        works = system([this] { return m_tap->start(m_counter); });
        m_starting = false;
      }
      auto seen = m_counter.frames.load();
      auto since = Clock::now();
      while (works && !unwanted()) {
        m_changed.wait_for(lock, lookEvery, [&] { return m_look || unwanted(); });
        if (unwanted())
          break;
        m_look = false;
        works = system([this] { return m_tap->keep(); });
        const auto now = Clock::now();
        if (const auto frames = m_counter.frames.load(); frames != seen) {
          seen = frames;
          since = now;
        } else if (now - since >= silentFor) {
          works = false;
        }
      }
      system([this] {
        m_tap->close();
        return true;
      });
      if (unwanted())
        break;
      // One that was fine until now is replaced at once. One that keeps failing is not tried in a tight loop.
      if (m_counter.frames - before >= workingFrames) {
        fine = Clock::now();
        continue;
      }
      if (Clock::now() - fine >= giveUpAfter)
        return ReturnProblem::Failed;
      m_changed.wait_for(lock, retryAfter, unwanted);
    }
    return ReturnProblem::None;
  }

  const std::unique_ptr<ReturnTap> m_tap;
  const bool m_supported;
  Counter m_counter;
  std::mutex m_lock; // never held while the system does something
  std::condition_variable m_changed;
  bool m_on = false, m_quit = false, m_look = false, m_starting = false;
  quint64 m_turn = 0;
  ReturnCaptureSink *m_sink = nullptr;
  std::atomic_bool m_idle{true};
  std::atomic<ReturnProblem> m_problem;
  std::thread m_thread;
};
}

std::unique_ptr<ReturnCapture> makeReturnRecorder(std::unique_ptr<ReturnTap> tap)
{
  return std::make_unique<Recorder>(std::move(tap));
}

void ReturnFramer::add(const float *samples, int count, qint64 ns) noexcept
{
  constexpr qint64 second = 1'000'000'000;
  constexpr qint64 jump = 3'000'000;
  if (m_count > 0 && std::llabs(ns - m_next) > jump)
    m_count = 0;
  m_next = ns + count * second / returnRate;
  // The time always follows the device, whose clock is not quite the one of the computer.
  qint64 begin = ns - m_count * second / returnRate;
  for (int i = 0; i < count; ++i) {
    for (int channel = 0; channel < 2; ++channel) {
      const float value = samples[2 * i + channel];
      m_frame[2 * m_count + channel] = std::isfinite(value) ? qint16(std::lrint(std::clamp(value, -1.f, 1.f) * 32767)) : 0;
    }
    if (++m_count == returnFrameSamples) {
      m_sink->captured(m_frame.data(), begin);
      begin += returnFrameSamples * second / returnRate;
      m_count = 0;
    }
  }
}

}
