// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_synthetic.h"

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// Calls a function every 10 ms while started. Starting and stopping never wait for the thread.
class Ticker
{
public:
  explicit Ticker(std::function<void(ReturnTime)> tick) : m_tick(std::move(tick)) {}

  ~Ticker()
  {
    {
      std::lock_guard lock(m_lock);
      m_quit = true;
    }
    m_changed.notify_one();
    if (m_thread.joinable())
      m_thread.join();
  }

  void set(bool on)
  {
    {
      std::lock_guard lock(m_lock);
      m_on = on;
      if (on) {
        m_running = true;
        if (!m_thread.joinable())
          m_thread = std::thread([this] { run(); });
      }
    }
    m_changed.notify_one();
  }

  bool running() const { return m_running; }

private:
  void run()
  {
    std::unique_lock lock(m_lock);
    auto next = Clock::now();
    while (!m_quit) {
      if (!m_on) {
        m_running = false;
        m_changed.wait(lock, [this] { return m_on || m_quit; });
        m_running = m_on;
        next = Clock::now();
        continue;
      }
      if (m_changed.wait_until(lock, next, [this] { return !m_on || m_quit; }))
        continue;
      lock.unlock();
      m_tick(next);
      next += 10ms;
      lock.lock();
    }
    m_running = false;
  }

  const std::function<void(ReturnTime)> m_tick;
  std::mutex m_lock;
  std::condition_variable m_changed;
  bool m_on = false, m_quit = false;
  std::atomic_bool m_running{false};
  std::thread m_thread;
};

class SyntheticCapture final : public ReturnCapture
{
public:
  void start(ReturnCaptureSink &sink) override
  {
    m_sink = &sink;
    m_ticker.set(true);
  }
  void stop() override { m_ticker.set(false); }
  bool idle() const override { return !m_ticker.running(); }
  ReturnProblem problem() const override { return ReturnProblem::None; }

private:
  void tick(ReturnTime now)
  {
    qint16 pcm[returnFrameValues];
    for (int i = 0; i < returnFrameSamples; ++i, ++m_sample) {
      const auto value = 8192 * std::sin(2 * 3.14159265358979 * returnToneHz * double(m_sample % returnRate) / returnRate);
      pcm[2 * i] = pcm[2 * i + 1] = qint16(std::lround(value));
    }
    m_sink.load()->captured(pcm, returnNanoseconds(now));
  }

  std::atomic<ReturnCaptureSink *> m_sink{nullptr};
  quint64 m_sample = 0;
  Ticker m_ticker{[this](ReturnTime now) { tick(now); }};
};

class StuckCapture final : public ReturnCapture
{
public:
  void start(ReturnCaptureSink &) override { m_idle = false; }
  void stop() override {}
  bool idle() const override { return m_idle; }
  ReturnProblem problem() const override { return ReturnProblem::None; }
  ReturnProblem abandon() override { return ReturnProblem::NoPermission; }

private:
  bool m_idle = true;
};

class SilentOutput final : public ReturnOutput
{
public:
  explicit SilentOutput(std::function<void(const float *, int)> observer) : m_observer(std::move(observer)) {}

  void start(ReturnBuffer &buffer) override
  {
    m_buffer = &buffer;
    m_ticker.set(true);
  }
  void stop() override { m_ticker.set(false); }
  State state() const override { return m_ticker.running() ? State::Playing : State::Idle; }

private:
  void tick()
  {
    float out[returnFrameValues];
    m_buffer.load()->pull(out, returnFrameSamples, returnNanoseconds(Clock::now()));
    if (m_observer)
      m_observer(out, returnFrameSamples);
  }

  const std::function<void(const float *, int)> m_observer;
  std::atomic<ReturnBuffer *> m_buffer{nullptr};
  Ticker m_ticker{[this](ReturnTime) { tick(); }};
};
}

std::unique_ptr<ReturnCapture> makeSyntheticReturnCapture()
{
  return std::make_unique<SyntheticCapture>();
}

std::unique_ptr<ReturnCapture> makeStuckReturnCapture()
{
  return std::make_unique<StuckCapture>();
}

std::unique_ptr<ReturnOutput> makeSilentReturnOutput(std::function<void(const float *, int)> observer)
{
  return std::make_unique<SilentOutput>(std::move(observer));
}

}
