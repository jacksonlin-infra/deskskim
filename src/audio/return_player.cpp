// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_device.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace deskskim {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr auto noticeWithin = 100ms; // how long a silent device can hide that nobody wants it any more
constexpr auto firstRetry = 100ms, lastRetry = 500ms;
constexpr auto workingAfter = 1s;
constexpr int fadeInSamples = returnRate / 200; // the sound may be in full swing when a device is opened
constexpr int fadeOutSamples = returnRate / 200; // what the buffer still hands out of a sound that is over

class Player final : public ReturnOutput
{
public:
  explicit Player(ReturnOpen open) : m_open(std::move(open)) {}

  ~Player() override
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

  void start(ReturnBuffer &buffer) override
  {
    {
      std::lock_guard lock(m_lock);
      m_buffer = &buffer;
      m_on = true;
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

  State state() const override { return m_on ? m_state.load() : State::Idle; }

private:
  void run()
  {
    auto retry = 0ms;
    std::unique_lock lock(m_lock);
    while (!m_quit) {
      if (!m_on) {
        m_state = State::Opening;
        retry = 0ms;
        m_changed.wait(lock, [this] { return m_on || m_quit; });
        continue;
      }
      lock.unlock();
      const bool worked = play();
      lock.lock();
      // A device that was fine until now is replaced at once. One that keeps failing is not tried in a tight loop.
      retry = worked ? 0ms : std::clamp(2 * retry, firstRetry, lastRetry);
      m_changed.wait_for(lock, retry, [this] { return !m_on; });
    }
  }

  // Until the device is lost or nobody wants it any more. False if it was of no use.
  bool play()
  {
    auto opened = m_open();
    if (!opened.device) {
      m_state = opened.problem;
      return false;
    }
    const auto since = Clock::now();
    int fadeIn = 0, skip = 0;
    bool fed = false;
    while (m_on) {
      const int wanted = opened.device->wait(noticeWithin);
      if (wanted < 0)
        break;
      if (!wanted || !m_on)
        continue;
      m_samples.resize(std::size_t(wanted) * 2);
      // When the mouse has left, a fade-out behind everything that waits in the device would be heard too late.
      if (m_buffer.load()->pull(m_samples.data(), wanted, returnNanoseconds(Clock::now())) && opened.device->hush())
        skip = fadeOutSamples;
      for (int i = 0; i < wanted; ++i) {
        float gain = fadeIn < fadeInSamples ? float(fadeIn++) / fadeInSamples : 1;
        if (skip > 0) {
          --skip;
          gain = 0;
        }
        for (int channel = 0; channel < 2; ++channel) {
          auto &sample = m_samples[std::size_t(i) * 2 + channel];
          sample = std::clamp(sample * gain, -1.f, 1.f);
        }
      }
      if (!opened.device->write(m_samples.data(), wanted))
        break;
      fed = true;
      m_state = State::Playing;
    }
    const bool stopped = !m_on;
    // Before the device is closed: it may be started again in the meantime, and then nothing is playing yet.
    m_state = fed || stopped ? State::Opening : State::Failed;
    opened.device.reset();
    return stopped || Clock::now() - since >= workingAfter;
  }

  const ReturnOpen m_open;
  std::mutex m_lock; // never held while a device is used
  std::condition_variable m_changed;
  std::atomic_bool m_on{false};
  bool m_quit = false;
  std::atomic<State> m_state{State::Opening};
  std::atomic<ReturnBuffer *> m_buffer{nullptr};
  std::vector<float> m_samples; // thread of the output only
  std::thread m_thread;
};
}

std::unique_ptr<ReturnOutput> makeReturnPlayer(ReturnOpen open)
{
  return std::make_unique<Player>(std::move(open));
}

}
