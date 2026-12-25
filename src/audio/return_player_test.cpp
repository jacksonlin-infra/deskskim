// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_device.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

#include <QTest>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <set>
#include <thread>

using namespace deskskim;
using namespace std::chrono_literals;

namespace {
using Clock = std::chrono::steady_clock;
using State = ReturnOutput::State;
constexpr int recovery = 2000; // ms, however a device was lost

// The output devices of a computer, driven by the test.
struct Devices
{
  std::mutex lock;
  int current = 1; // the default device, 0 for none
  State problem = State::NoDevice;
  bool broken = false; // opens, but takes nothing
  bool stuck = false;  // opens, but never asks for anything
  bool hushes = true;
  std::vector<std::size_t> hushed; // from where on nothing of the old sound is heard
  std::chrono::milliseconds slow{0};
  int attempts = 0, opened = 0, open = 0;
  std::set<std::thread::id> threads;
  std::map<int, std::vector<float>> heard;

  class Device final : public ReturnDevice
  {
  public:
    Device(Devices &all, int id) : m_all(all), m_id(id) {}
    ~Device() override
    {
      {
        std::lock_guard guard(m_all.lock);
        --m_all.open;
        m_all.threads.insert(std::this_thread::get_id());
      }
      std::this_thread::sleep_for(10ms); // time enough to be started again before it is closed
    }
    int wait(std::chrono::milliseconds limit) override
    {
      bool stuck;
      {
        std::lock_guard guard(m_all.lock);
        if (m_all.current != m_id)
          return lost;
        stuck = m_all.stuck;
      }
      if (stuck) {
        std::this_thread::sleep_for(limit);
        return ++m_silent < 3 ? 0 : lost;
      }
      std::this_thread::sleep_until(m_next += 10ms);
      return returnFrameSamples;
    }
    bool write(const float *samples, int count) override
    {
      std::lock_guard guard(m_all.lock);
      if (m_all.broken)
        return false;
      auto &heard = m_all.heard[m_id];
      heard.insert(heard.end(), samples, samples + 2 * count);
      return true;
    }
    bool hush() override // one more period is waiting
    {
      std::lock_guard guard(m_all.lock);
      auto &heard = m_all.heard[m_id];
      m_all.hushed.push_back(heard.size() - std::min(heard.size(), std::size_t(returnFrameValues)));
      if (m_all.hushes)
        std::fill(heard.begin() + std::ptrdiff_t(m_all.hushed.back()), heard.end(), 0.f);
      return m_all.hushes;
    }

  private:
    Devices &m_all;
    const int m_id;
    int m_silent = 0;
    Clock::time_point m_next = Clock::now();
  };

  ReturnOpen opener()
  {
    return [this]() -> ReturnOpened {
      std::this_thread::sleep_for(slow);
      std::lock_guard guard(lock);
      ++attempts;
      threads.insert(std::this_thread::get_id());
      if (!current)
        return {nullptr, problem};
      ++opened;
      ++open;
      return {std::make_unique<Device>(*this, current)};
    };
  }
  template <typename Change> void set(Change change)
  {
    std::lock_guard guard(lock);
    change();
  }
  template <typename Value> Value get(Value Devices::*value)
  {
    std::lock_guard guard(lock);
    return this->*value;
  }
  float peak(int id)
  {
    std::lock_guard guard(lock);
    float result = 0;
    for (const float value : heard[id])
      result = std::max(result, std::abs(value));
    return result;
  }
};

// Another computer that keeps sending a square wave.
class Sender
{
public:
  Sender(ReturnBuffer &buffer, qint16 level) : m_buffer(buffer)
  {
    m_buffer.select(1);
    m_thread = std::thread([this, level] {
      ReturnFrame frame;
      frame.generation = 1;
      for (int i = 0; i < returnFrameValues; ++i)
        frame.pcm[i] = i / 2 % 48 < 24 ? level : qint16(-level);
      for (auto next = Clock::now(); !m_quit; next += 10ms) {
        std::this_thread::sleep_until(next);
        frame.captureNs = returnNanoseconds(next);
        m_buffer.offer(frame, returnNanoseconds(Clock::now()));
      }
    });
  }
  ~Sender()
  {
    m_quit = true;
    m_thread.join();
  }

private:
  ReturnBuffer &m_buffer;
  std::atomic_bool m_quit{false};
  std::thread m_thread;
};
}

class AudioPlaybackTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void nothingIsOpenedBeforeItIsNeeded()
  {
    Devices devices;
    ReturnBuffer buffer;
    const auto output = makeReturnPlayer(devices.opener());
    QCOMPARE(output->state(), State::Idle);
    output->stop();
    std::this_thread::sleep_for(50ms);
    QCOMPARE(devices.get(&Devices::attempts), 0);
    output->start(buffer);
    output->start(buffer);
    QTRY_COMPARE(output->state(), State::Playing);
    QCOMPARE(devices.get(&Devices::opened), 1);
    output->stop();
    QCOMPARE(output->state(), State::Idle);
    QTRY_COMPARE(devices.get(&Devices::open), 0);
    const auto heard = devices.get(&Devices::heard)[1].size();
    std::this_thread::sleep_for(50ms);
    QCOMPARE(devices.get(&Devices::heard)[1].size(), heard);
    QCOMPARE(devices.get(&Devices::attempts), 1);
  }

  // The caller also handles keyboard and mouse.
  void aSlowDeviceKeepsNobodyWaiting()
  {
    Devices devices;
    devices.slow = 400ms;
    ReturnBuffer buffer;
    const auto output = makeReturnPlayer(devices.opener());
    const auto begin = Clock::now();
    output->start(buffer);
    QCOMPARE(output->state(), State::Opening);
    output->stop();
    QCOMPARE(output->state(), State::Idle);
    output->start(buffer);
    QCOMPARE(output->state(), State::Opening);
    QVERIFY(Clock::now() - begin < 200ms);
    QTRY_COMPARE(output->state(), State::Playing);
  }

  void movesToTheNewDefaultDevice()
  {
    Devices devices;
    ReturnBuffer buffer;
    const Sender sender(buffer, 8192);
    const auto output = makeReturnPlayer(devices.opener());
    output->start(buffer);
    QTRY_VERIFY(devices.peak(1) > 0.2f);
    std::this_thread::sleep_for(1100ms);
    for (int id = 2; id < 5; ++id) {
      devices.set([&] { devices.current = id; });
      QTRY_VERIFY_WITH_TIMEOUT(devices.peak(id) > 0.2f, recovery);
      QCOMPARE(output->state(), State::Playing);
      QCOMPARE(devices.get(&Devices::open), 1);
      // The sound was in full swing, a device still starts without a click.
      std::lock_guard guard(devices.lock);
      QCOMPARE(devices.heard[id][0], 0.f);
      QVERIFY(std::abs(devices.heard[id][2]) < 0.02f);
    }
  }

  void comesBackWithTheDevice_data()
  {
    QTest::addColumn<State>("problem");
    QTest::newRow("unplugged") << State::NoDevice;
    QTest::newRow("in use by a program that shares it with nobody") << State::Failed;
    QTest::newRow("not allowed") << State::Unavailable;
  }
  void comesBackWithTheDevice()
  {
    QFETCH(State, problem);
    Devices devices;
    devices.problem = problem;
    ReturnBuffer buffer;
    const Sender sender(buffer, 8192);
    const auto output = makeReturnPlayer(devices.opener());
    output->start(buffer);
    QTRY_VERIFY(devices.peak(1) > 0.2f);
    devices.set([&] { devices.current = 0; });
    QTRY_COMPARE(output->state(), problem);
    std::this_thread::sleep_for(700ms);
    const int before = devices.get(&Devices::attempts);
    // One of them stays away for longer: the pauses between the attempts must not keep growing.
    const auto away = problem == State::NoDevice ? 2700ms : 1000ms;
    for (const auto end = Clock::now() + away; Clock::now() < end; std::this_thread::sleep_for(10ms))
      QCOMPARE(output->state(), problem); // it does not pretend to be opening one all the time
    const int attempts = devices.get(&Devices::attempts) - before;
    QVERIFY2(attempts >= 1 && attempts <= away / 400ms, qPrintable(QString::number(attempts)));
    devices.set([&] { devices.current = 2; });
    QTRY_VERIFY_WITH_TIMEOUT(devices.peak(2) > 0.2f, recovery);
    QCOMPARE(output->state(), State::Playing);
    // What came in meanwhile is not played late.
    QTRY_VERIFY(buffer.stats().playing && buffer.stats().levelMs < 200);
  }

  // The mouse leaves while the sound plays. What waits in the device must not be heard, and neither must a fade-out
  // that comes behind it.
  void whatWaitsInTheDeviceIsLeftOut()
  {
    Devices devices;
    ReturnBuffer buffer;
    const Sender sender(buffer, 8192);
    const auto output = makeReturnPlayer(devices.opener());
    output->start(buffer);
    for (int round = 1; round <= 3; ++round) {
      QTRY_VERIFY(buffer.stats().playing);
      std::this_thread::sleep_for(100ms);
      QCOMPARE(int(devices.get(&Devices::hushed).size()), round - 1); // not while it is wanted
      buffer.select(0);
      std::this_thread::sleep_for(60ms);
      QCOMPARE(int(devices.get(&Devices::hushed).size()), round);
      {
        std::lock_guard guard(devices.lock);
        const auto &heard = devices.heard[1];
        QVERIFY(std::any_of(heard.begin(), heard.begin() + std::ptrdiff_t(devices.hushed.back()), [](float v) { return v != 0; }));
        QVERIFY(std::all_of(heard.begin() + std::ptrdiff_t(devices.hushed.back()), heard.end(), [](float v) { return v == 0; }));
        devices.heard[1].clear();
      }
      buffer.select(1);
      QTRY_VERIFY(devices.peak(1) > 0.2f);
    }
  }

  // The next computer is heard from its very beginning, softly, also when it follows at once.
  void theNextSoundIsComplete_data()
  {
    QTest::addColumn<bool>("hushes");
    QTest::newRow("device can leave out what waits") << true;
    QTest::newRow("device cannot") << false;
  }
  void theNextSoundIsComplete()
  {
    QFETCH(bool, hushes);
    Devices devices;
    devices.hushes = hushes;
    ReturnBuffer buffer;
    const Sender sender(buffer, 8192);
    const auto output = makeReturnPlayer(devices.opener());
    output->start(buffer);
    QTRY_VERIFY(devices.peak(1) > 0.2f);
    std::this_thread::sleep_for(100ms);
    std::deque<std::pair<ReturnFrame, qint64>> recent;
    ReturnFrame frame;
    frame.generation = 2;
    for (int i = 0; i < returnFrameValues; ++i)
      frame.pcm[i] = 4096;
    const auto now = returnNanoseconds(Clock::now());
    for (int i = 10; i > 0; --i) {
      frame.captureNs = now - i * 10'000'000;
      recent.emplace_back(frame, frame.captureNs);
    }
    buffer.select(2, recent);
    std::this_thread::sleep_for(60ms);
    std::lock_guard guard(devices.lock);
    const auto &heard = devices.heard[1];
    QCOMPARE(int(devices.hushed.size()), 1);
    const auto from = heard.begin() + std::ptrdiff_t(devices.hushed[0]) + returnFrameValues; // written after that
    const auto fade = from + returnRate / 200 * 2;
    QCOMPARE(std::any_of(from, fade, [](float v) { return v != 0; }), !hushes); // the old one still fades out
    QCOMPARE(*fade, 0.f);
    QVERIFY(std::abs(fade[2 * 120] - 0.0625f) < 0.01f); // half way up
    QVERIFY(std::abs(fade[2 * 239] - 0.125f) < 0.01f);
  }

  // The mouse left while there was no device. Nothing of the old sound comes out of the next one.
  void nothingOldComesOutOfTheNextDevice()
  {
    Devices devices;
    ReturnBuffer buffer;
    const Sender sender(buffer, 8192);
    const auto output = makeReturnPlayer(devices.opener());
    output->start(buffer);
    QTRY_VERIFY(devices.peak(1) > 0.2f);
    devices.set([&] { devices.current = 0; });
    QTRY_COMPARE(output->state(), State::NoDevice);
    std::this_thread::sleep_for(60ms);
    buffer.select(0);
    devices.set([&] { devices.current = 2; });
    QTRY_COMPARE_WITH_TIMEOUT(output->state(), State::Playing, recovery);
    std::this_thread::sleep_for(100ms);
    QCOMPARE(devices.peak(2), 0.f);
    buffer.select(1); // and it is not stuck
    QTRY_VERIFY(devices.peak(2) > 0.2f);
  }

  void startsWithoutADevice()
  {
    Devices devices;
    devices.current = 0;
    ReturnBuffer buffer;
    const auto output = makeReturnPlayer(devices.opener());
    output->start(buffer);
    QTRY_COMPARE(output->state(), State::NoDevice);
    output->stop();
    QCOMPARE(output->state(), State::Idle);
    std::this_thread::sleep_for(50ms);
    const int attempts = devices.get(&Devices::attempts);
    std::this_thread::sleep_for(700ms);
    QCOMPARE(devices.get(&Devices::attempts), attempts); // nobody wants it
    devices.set([&] { devices.current = 1; });
    output->start(buffer);
    QTRY_COMPARE_WITH_TIMEOUT(output->state(), State::Playing, recovery);
  }

  void aUselessDeviceIsNotTriedInATightLoop_data()
  {
    QTest::addColumn<bool>("stuck");
    QTest::newRow("takes nothing") << false;
    QTest::newRow("never asks") << true;
  }
  void aUselessDeviceIsNotTriedInATightLoop()
  {
    QFETCH(bool, stuck);
    Devices devices;
    (stuck ? devices.stuck : devices.broken) = true;
    ReturnBuffer buffer;
    const auto output = makeReturnPlayer(devices.opener());
    output->start(buffer);
    QTRY_COMPARE(output->state(), State::Failed);
    for (int i = 0; i < 150; ++i) {
      QCOMPARE(output->state(), State::Failed);
      std::this_thread::sleep_for(10ms);
    }
    const int attempts = devices.get(&Devices::attempts);
    QVERIFY2(attempts >= 2 && attempts <= 7, qPrintable(QString::number(attempts)));
    devices.set([&] { devices.broken = devices.stuck = false; });
    QTRY_COMPARE_WITH_TIMEOUT(output->state(), State::Playing, recovery);
  }

  void loudSoundStaysWithinTheRange()
  {
    Devices devices;
    ReturnBuffer buffer;
    const Sender sender(buffer, 32767);
    const auto output = makeReturnPlayer(devices.opener());
    output->start(buffer);
    QTRY_VERIFY(devices.peak(1) > 0.9f);
    std::this_thread::sleep_for(200ms);
    QCOMPARE(devices.peak(1), 1.f); // resampling a square wave goes beyond that
  }

  void thirtyTimesOnAndOff()
  {
    Devices devices;
    ReturnBuffer buffer;
    auto output = makeReturnPlayer(devices.opener());
    for (int i = 0; i < 30; ++i) {
      output->start(buffer);
      QTRY_COMPARE_WITH_TIMEOUT(output->state(), State::Playing, recovery);
      output->stop();
      QTRY_COMPARE(devices.get(&Devices::open), 0);
    }
    QCOMPARE(devices.get(&Devices::opened), 30);
    QCOMPARE(int(devices.get(&Devices::threads).size()), 1);
    for (int i = 0; i < 100; ++i) { // without waiting for anything
      output->start(buffer);
      output->stop();
    }
    output->start(buffer);
    QTRY_COMPARE_WITH_TIMEOUT(output->state(), State::Playing, recovery);
    QCOMPARE(devices.get(&Devices::open), 1);
    output.reset(); // while it plays
    QCOMPARE(devices.get(&Devices::open), 0);
  }

  void endsWhileWaitingForADevice()
  {
    Devices devices;
    devices.current = 0;
    ReturnBuffer buffer;
    auto output = makeReturnPlayer(devices.opener());
    output->start(buffer);
    std::this_thread::sleep_for(800ms); // in the longest pause between two attempts
    const auto begin = Clock::now();
    output.reset();
    QVERIFY(Clock::now() - begin < 200ms);
  }

#ifdef Q_OS_WIN
  // The device of this computer. Nothing is sent, so nobody hears anything.
  void windowsLeavesNothingBehind()
  {
    if (openWindowsReturnDevice()().device == nullptr)
      QSKIP("No output device");
    ReturnBuffer buffer;
    const auto output = makeReturnOutput();
    QVERIFY(output);
    const auto once = [&] {
      output->start(buffer);
      QTRY_COMPARE_WITH_TIMEOUT(output->state(), State::Playing, recovery);
      std::this_thread::sleep_for(30ms);
      output->stop();
      std::this_thread::sleep_for(150ms); // it closes in the background
    };
    const auto handles = [] {
      DWORD count = 0;
      GetProcessHandleCount(GetCurrentProcess(), &count);
      return int(count);
    };
    const auto threads = [] {
      const auto all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
      THREADENTRY32 entry{};
      entry.dwSize = sizeof entry;
      int count = 0;
      for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry))
        count += entry.th32OwnerProcessID == GetCurrentProcessId();
      CloseHandle(all);
      return count;
    };
    for (int i = 0; i < 5; ++i) { // Windows keeps some for itself, and so does the first look at them
      once();
      handles();
      threads();
    }
    const int handlesBefore = handles(), threadsBefore = threads();
    for (int i = 0; i < 30; ++i)
      once();
    const int handlesAfter = handles(), threadsAfter = threads();
    const auto after = QStringLiteral("handles %1 to %2, threads %3 to %4")
                           .arg(handlesBefore).arg(handlesAfter).arg(threadsBefore).arg(threadsAfter);
    qInfo("%s", qPrintable(after));
    // One leaked per round would be 30.
    QVERIFY2(handlesAfter <= handlesBefore + 10 && threadsAfter <= threadsBefore + 3, qPrintable(after));
  }
#else
  void onlyWindowsPlaysSoFar()
  {
    QVERIFY(!makeReturnOutput());
  }
#endif
};

QTEST_GUILESS_MAIN(AudioPlaybackTests)
#include "return_player_test.moc"
