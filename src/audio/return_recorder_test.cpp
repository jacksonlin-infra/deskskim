// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_tap.h"

#include <QElapsedTimer>
#include <QTest>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

using namespace deskskim;
using namespace std::chrono_literals;

namespace {
using Heard = ReturnTap::Heard;

// A system driven by the test.
struct System
{
  std::mutex lock;
  std::condition_variable changed;
  bool supported = true, allowed = true, remembers = true;
  bool opens = true, starts = true, keeps = true;
  bool delivers = true; // not even silence otherwise
  bool asking = false;     // open() and start() wait for the user
  bool startAsks = false;  // only start() does
  bool waiting = false;
  bool prepared = false, muted = false;
  int opened = 0, started = 0, closed = 0, kept = 0, trials = 0;
  std::vector<Heard> hears;
  std::vector<bool> remembered;
  std::set<std::thread::id> threads;
  std::function<void()> *notify = nullptr;

  template <typename Change> auto with(Change change)
  {
    std::unique_lock guard(lock);
    if constexpr (std::is_void_v<decltype(change())>) {
      change();
      guard.unlock();
      changed.notify_all();
    } else {
      return change();
    }
  }
  bool isMuted()
  {
    return with([this] { return muted; });
  }
  int count(int System::*value)
  {
    return with([this, value] { return this->*value; });
  }
};

class Tap final : public ReturnTap
{
public:
  explicit Tap(System &system) : m_system(system) { m_system.notify = &changed; }
  ~Tap() override { stopDevice(); }

  bool supported() const override { return m_system.supported; }
  bool allowed() override
  {
    return m_system.with([this] { return m_system.allowed; });
  }
  bool remember(bool allowed) override
  {
    m_system.remembered.push_back(allowed);
    return m_system.remembers;
  }
  bool open() override
  {
    std::unique_lock guard(m_system.lock);
    ++m_system.opened;
    m_system.threads.insert(std::this_thread::get_id());
    ask(guard, m_system.asking);
    m_system.prepared = m_system.opens;
    return m_system.opens;
  }
  bool start(ReturnCaptureSink &sink) override
  {
    std::unique_lock guard(m_system.lock);
    ++m_system.started;
    ask(guard, m_system.startAsks);
    ask(guard, m_system.asking);
    if (!m_system.starts)
      return false;
    m_system.muted = true;
    m_reading = true;
    m_device = std::thread([this, &sink] {
      const qint16 pcm[returnFrameValues]{};
      auto next = std::chrono::steady_clock::now();
      while (m_reading) {
        if (m_system.with([this] { return m_system.delivers; }))
          sink.captured(pcm, 0);
        std::this_thread::sleep_until(next += 10ms);
      }
    });
    return true;
  }
  bool keep() override
  {
    return m_system.with([this] {
      ++m_system.kept;
      return m_system.keeps;
    });
  }
  void close() override
  {
    stopDevice();
    m_system.with([this] {
      ++m_system.closed;
      m_system.muted = m_system.prepared = false;
    });
  }
  Heard trial() override
  {
    const auto turn = std::size_t(m_system.trials++);
    return turn < m_system.hears.size() ? m_system.hears[turn] : Heard::Nothing;
  }

private:
  void ask(std::unique_lock<std::mutex> &guard, const bool &asking)
  {
    m_system.waiting = asking;
    m_system.changed.wait(guard, [&asking] { return !asking; });
    m_system.waiting = false;
  }
  void stopDevice()
  {
    m_reading = false;
    if (m_device.joinable())
      m_device.join();
  }

  System &m_system;
  std::atomic_bool m_reading{false};
  std::thread m_device;
};

struct Sink final : ReturnCaptureSink
{
  void captured(const qint16 *, qint64) noexcept override { ++frames; }
  std::atomic_int frames{0};
};

struct Frames final : ReturnCaptureSink
{
  void captured(const qint16 *pcm, qint64 ns) noexcept override
  {
    times.push_back(ns);
    samples.insert(samples.end(), pcm, pcm + returnFrameValues);
  }
  std::vector<qint64> times;
  std::vector<qint16> samples;
};

std::unique_ptr<ReturnCapture> recorder(System &system)
{
  return makeReturnRecorder(std::make_unique<Tap>(system));
}
}

class AudioCaptureTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void nothingHappensBeforeItIsAsked()
  {
    System system;
    {
      const auto capture = recorder(system);
      QVERIFY(capture->idle());
      QCOMPARE(capture->problem(), ReturnProblem::None);
      capture->stop();
      QTest::qWait(50);
    }
    QCOMPARE(system.opened, 0);
    QCOMPARE(system.closed, 0);
  }

  void everyStartHasItsStop()
  {
    System system;
    Sink sink;
    const auto capture = recorder(system);
    for (int i = 1; i <= 30; ++i) {
      capture->start(sink);
      QVERIFY(!capture->idle());
      const int before = sink.frames;
      QTRY_VERIFY(sink.frames > before);
      QVERIFY(system.isMuted());
      capture->stop();
      QTRY_VERIFY_WITH_TIMEOUT(capture->idle(), 700);
      QVERIFY(!system.isMuted());
      QCOMPARE(system.count(&System::opened), i);
      QCOMPARE(system.count(&System::closed), i);
      const int after = sink.frames;
      QTest::qWait(20);
      QCOMPARE(sink.frames, after);
    }
    QCOMPARE(capture->problem(), ReturnProblem::None);
    QCOMPARE(system.threads.size(), std::size_t(1));
    QVERIFY(!system.threads.contains(std::this_thread::get_id()));
  }

  void comingBackAtOnceIsNotLost()
  {
    System system;
    Sink sink;
    const auto capture = recorder(system);
    for (int i = 0; i < 200; ++i) {
      capture->start(sink);
      if (i % 3 == 0)
        std::this_thread::sleep_for(std::chrono::microseconds(100 * (i % 11)));
      capture->stop();
    }
    capture->start(sink);
    const int before = sink.frames;
    QTRY_VERIFY(sink.frames > before + 5);
    QVERIFY(!capture->idle());
    capture->stop();
    QTRY_VERIFY(capture->idle());
    QVERIFY(!system.isMuted());
    QCOMPARE(system.opened, system.closed);
  }

  // The question of the system is open and nobody answers it.
  void nobodyWaitsForTheUser_data()
  {
    QTest::addColumn<bool>("reads");
    QTest::newRow("while it prepares") << false;
    QTest::newRow("when it reads") << true;
  }
  void nobodyWaitsForTheUser()
  {
    QFETCH(bool, reads);
    System system;
    Sink sink;
    const auto capture = recorder(system);
    const auto question = reads ? &System::startAsks : &System::asking;
    system.*question = true;
    QElapsedTimer timer;
    timer.start();
    capture->start(sink);
    QTRY_VERIFY(system.with([&] { return system.waiting; }));
    capture->stop();
    capture->start(sink);
    capture->stop();
    QVERIFY(timer.elapsed() < 1000);
    // The program ends without it: this is what it goes by.
    QTest::qWait(100);
    QVERIFY(!capture->idle());
    const int started = system.count(&System::started);
    QCOMPARE(started, reads ? 1 : 0);
    const int frames = sink.frames;
    // The next program must not trust the old answer when the system asks for a new one.
    QCOMPARE(capture->abandon(), reads ? ReturnProblem::NoPermission : ReturnProblem::Failed);
    QCOMPARE(system.remembered, reads ? std::vector<bool>{false} : std::vector<bool>{});
    // Allowed at last, but the mouse is somewhere else.
    system.with([&] { system.*question = false; });
    QTRY_VERIFY(capture->idle());
    QCOMPARE(system.count(&System::started), started);
    // Once it reads it cannot be taken back before start() returns. That is why the program does not wait for this.
    if (!reads)
      QCOMPARE(sink.frames, frames);
    QVERIFY(!system.isMuted());
    QCOMPARE(system.opened, system.closed);
    // And back.
    capture->start(sink);
    QTRY_VERIFY(sink.frames > frames);
    capture->stop();
    QTRY_VERIFY(capture->idle());
  }

  void nothingIsMutedWithoutThePermission()
  {
    System system;
    system.allowed = false;
    Sink sink;
    const auto capture = recorder(system);
    capture->start(sink);
    QTRY_COMPARE(capture->problem(), ReturnProblem::NoPermission);
    QCOMPARE(system.count(&System::opened), 0);
    capture->stop();
    QTRY_VERIFY(capture->idle());
    // Allowed in the meantime: the next visit of the mouse is enough.
    system.with([&] { system.allowed = true; });
    capture->start(sink);
    QTRY_VERIFY(sink.frames > 0);
    QCOMPARE(capture->problem(), ReturnProblem::None);
    capture->stop();
    QTRY_VERIFY(capture->idle());
  }

  void silenceInTheTrialMeansNoPermission_data()
  {
    QTest::addColumn<QList<int>>("hears");
    QTest::addColumn<bool>("remembers");
    QTest::addColumn<int>("problem");
    QTest::addColumn<QList<bool>>("remembered");
    const int sound = int(Heard::Sound), silence = int(Heard::Silence), nothing = int(Heard::Nothing);
    const int fine = int(ReturnProblem::None), refused = int(ReturnProblem::NoPermission), failed = int(ReturnProblem::Failed);
    QTest::newRow("allowed") << QList<int>{sound} << true << fine << QList<bool>{true};
    QTest::newRow("allowed just now") << QList<int>{silence, sound} << true << fine << QList<bool>{true};
    QTest::newRow("refused") << QList<int>{silence, silence, sound} << true << refused << QList<bool>{false};
    QTest::newRow("no output") << QList<int>{nothing, nothing} << true << failed << QList<bool>{};
    QTest::newRow("cannot remember") << QList<int>{sound} << false << failed << QList<bool>{true};
  }
  void silenceInTheTrialMeansNoPermission()
  {
    QFETCH(QList<int>, hears);
    QFETCH(bool, remembers);
    QFETCH(int, problem);
    QFETCH(QList<bool>, remembered);
    System system;
    for (const int heard : hears)
      system.hears.push_back(Heard(heard));
    system.remembers = remembers;
    QCOMPARE(int(recorder(system)->check()), problem);
    QCOMPARE(QList<bool>(system.remembered.begin(), system.remembered.end()), remembered);
    // The sound of the whole computer is not touched for it.
    QCOMPARE(system.opened, 0);
  }

  void anOlderSystemIsNotAsked()
  {
    System system;
    system.supported = false;
    Sink sink;
    const auto capture = recorder(system);
    QCOMPARE(capture->problem(), ReturnProblem::Unsupported);
    QCOMPARE(capture->check(), ReturnProblem::Unsupported);
    capture->start(sink);
    QTest::qWait(50);
    QCOMPARE(capture->problem(), ReturnProblem::Unsupported);
    QVERIFY(capture->idle());
    QCOMPARE(system.opened + system.trials, 0);
  }

  void followsAnotherOutputDevice()
  {
    System system;
    Sink sink;
    const auto capture = recorder(system);
    capture->start(sink);
    QTRY_VERIFY(sink.frames > 110); // more than a second
    system.with([&] { system.keeps = false; });
    (*system.notify)();
    QTRY_VERIFY_WITH_TIMEOUT(system.count(&System::closed) == 1, 200);
    system.with([&] { system.keeps = true; });
    const int before = sink.frames;
    QTRY_VERIFY_WITH_TIMEOUT(sink.frames > before, 1000);
    QCOMPARE(capture->problem(), ReturnProblem::None);
    capture->stop();
    QTRY_VERIFY(capture->idle());
    QCOMPARE(system.opened, system.closed);
  }

  void noticesADeviceThatStopped()
  {
    System system;
    Sink sink;
    const auto capture = recorder(system);
    capture->start(sink);
    QTRY_VERIFY(sink.frames > 0);
    system.with([&] { system.delivers = false; });
    QTRY_VERIFY_WITH_TIMEOUT(system.count(&System::opened) == 2, 2500);
    system.with([&] { system.delivers = true; });
    const int before = sink.frames;
    QTRY_VERIFY(sink.frames > before);
    capture->stop();
    QTRY_VERIFY(capture->idle());
  }

  void tellsWhenItDoesNotWork_data()
  {
    QTest::addColumn<bool>("opens");
    QTest::newRow("nothing to read") << false;
    QTest::newRow("not readable") << true;
  }
  void tellsWhenItDoesNotWork()
  {
    QFETCH(bool, opens);
    System system;
    system.opens = opens;
    system.starts = false;
    Sink sink;
    const auto capture = recorder(system);
    capture->start(sink);
    QTRY_COMPARE_WITH_TIMEOUT(capture->problem(), ReturnProblem::Failed, 8000);
    QVERIFY(system.count(&System::opened) < 30);
    const int opened = system.count(&System::opened);
    QTest::qWait(600);
    QCOMPARE(system.count(&System::opened), opened);
    QCOMPARE(system.count(&System::closed), opened);
    capture->stop();
    QTRY_VERIFY(capture->idle());
    system.with([&] { system.opens = system.starts = true; });
    capture->start(sink);
    QCOMPARE(capture->problem(), ReturnProblem::None);
    QTRY_VERIFY(sink.frames > 0);
    capture->stop();
    QTRY_VERIFY(capture->idle());
  }

  void canBeDestroyedWhileCapturing()
  {
    System system;
    Sink sink;
    {
      const auto capture = recorder(system);
      capture->start(sink);
      QTRY_VERIFY(sink.frames > 0);
    }
    QVERIFY(!system.muted);
    QCOMPARE(system.opened, system.closed);
  }

  void framesHaveTheTimeOfTheirFirstSample()
  {
    // A device with odd buffers and a clock that is 0.2 per mille slow.
    ReturnFramer framer;
    Frames frames;
    framer.reset(frames);
    constexpr int step = 441, count = 2000;
    int sample = 0;
    for (int i = 0; i < count; ++i) {
      std::vector<float> samples;
      for (int k = 0; k < step; ++k, ++sample) {
        samples.push_back(float(sample % 1000) / 32767);
        samples.push_back(-float(sample % 1000) / 32767);
      }
      framer.add(samples.data(), step, qint64(1e9 + double(i) * step / returnRate * 1.0002e9));
    }
    QCOMPARE(frames.times.size(), std::size_t(step * count / returnFrameSamples));
    for (std::size_t i = 0; i < frames.times.size(); ++i) {
      const auto expected = 1e9 + double(i) * 1.0002e7;
      QVERIFY2(std::abs(double(frames.times[i]) - expected) < 10'000, qPrintable(QString::number(i)));
    }
    for (std::size_t i = 0; i < frames.samples.size(); ++i) {
      const int value = int(i / 2) % 1000;
      QCOMPARE(int(frames.samples[i]), i % 2 ? -value : value);
    }
  }

  void aGapStartsANewFrame()
  {
    ReturnFramer framer;
    Frames frames;
    framer.reset(frames);
    const std::vector<float> loud(std::size_t(2 * 300), 0.5f), quiet(std::size_t(2 * 480), 0.f);
    framer.add(loud.data(), 300, 1'000'000'000);
    framer.add(quiet.data(), 480, 2'000'000'000);
    QCOMPARE(frames.times, std::vector<qint64>{2'000'000'000});
    QVERIFY(std::ranges::all_of(frames.samples, [](qint16 value) { return value == 0; }));
  }

  void tooLoudIsLimited()
  {
    ReturnFramer framer;
    Frames frames;
    framer.reset(frames);
    std::vector<float> samples(std::size_t(returnFrameValues), 3.f);
    samples[1] = -3.f;
    samples[2] = std::numeric_limits<float>::quiet_NaN();
    framer.add(samples.data(), returnFrameSamples, 0);
    QCOMPARE(int(frames.samples[0]), 32767);
    QCOMPARE(int(frames.samples[1]), -32767);
    QCOMPARE(int(frames.samples[2]), 0);
  }
};

QTEST_GUILESS_MAIN(AudioCaptureTests)
#include "return_recorder_test.moc"
