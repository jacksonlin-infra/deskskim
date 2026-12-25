// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "deskflow/ISecondaryComputer.h"
#include "gui/product/ProductSettings.h"
#include "platform/OSXSmoothScroll.h"

#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <mutex>
#include <vector>

namespace {

struct Posted
{
  int64_t continuous;
  int64_t x;
  int64_t y;
  int64_t touch;
  int64_t momentum;
  CGEventFlags flags;
};

//! Collects the events instead of posting them to the desktop.
struct Sink
{
  void add(CGEventRef event)
  {
    const auto field = [event](CGEventField name) { return CGEventGetIntegerValueField(event, name); };
    const std::lock_guard lock(mutex);
    events.push_back(
        {field(kCGScrollWheelEventIsContinuous), field(kCGScrollWheelEventPointDeltaAxis2),
         field(kCGScrollWheelEventPointDeltaAxis1), field(kCGScrollWheelEventScrollPhase),
         field(kCGScrollWheelEventMomentumPhase), CGEventGetFlags(event)}
    );
  }

  std::vector<Posted> copy()
  {
    const std::lock_guard lock(mutex);
    return events;
  }

  std::mutex mutex;
  std::vector<Posted> events;
};

//! Shows what the plain wheel path computes from the settings.
struct PlainComputer : ISecondaryComputer
{
  void fakeMouseButton(ButtonID, bool) override {}
  void fakeMouseMove(int32_t, int32_t) override {}
  void fakeMouseRelativeMove(int32_t, int32_t) const override {}
  void fakeMouseWheel(ScrollDelta) const override {}
};

} // namespace

class OSXSmoothScrollTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase()
  {
    QVERIFY(m_profile.isValid());
    Settings::setSettingsFile(m_profile.filePath("profile.ini"));
    Settings::setStateFile(m_profile.filePath("state.ini"));
    // The first event of a process can take 40 ms, as long as a wheel step lasts, and would cut its distance in half.
    const auto event = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitPixel, 1, 0);
    QVERIFY(event != nullptr);
    CFRelease(event);
  }

  void settingTurnsItOff()
  {
    using namespace deskskim::product;
    QVERIFY(smoothScrollingEnabled());
    QVERIFY(OSXSmoothScroll::createIfEnabled());
    Settings::setValue(Settings::Core::CoreMode, Settings::CoreMode::Client);
    const auto before = coreSettings();

    Settings::setValue(kSmoothScrolling, false);
    QVERIFY(!smoothScrollingEnabled());
    QVERIFY(!OSXSmoothScroll::createIfEnabled());
    // The core reads the setting at its start, so the change has to restart it.
    QVERIFY(coreSettings() != before);
    Settings::setValue(kSmoothScrolling, QVariant());
  }

  void plainWheelKeepsItsOwnFractions()
  {
    Settings::setValue(Settings::Client::InvertYScroll, true);
    Settings::setValue(Settings::Client::YScrollScale, 0.5);
    const PlainComputer computer;
    Settings::setValue(Settings::Client::InvertYScroll, false);
    Settings::setValue(Settings::Client::YScrollScale, 1.0);

    const std::pair expected{1.0, -0.5};
    const auto first = computer.applyScrollModifier({0, 120}, 3.0 / 120);
    QCOMPARE(computer.scrollScales(), expected);
    const auto second = computer.applyScrollModifier({0, 120}, 3.0 / 120);
    QCOMPARE(first.y, -1);
    QCOMPARE(second.y, -2);
  }

  void postsPixelEventsWithPhases()
  {
    Sink sink;
    OSXSmoothScroll scroll([&sink](CGEventRef event) { sink.add(event); }, [] { return false; });
    QVERIFY(scroll.wheel(0, 120, 1, 1, kCGEventFlagMaskAlphaShift));
    QTRY_VERIFY_WITH_TIMEOUT(
        !sink.copy().empty() && sink.copy().back().momentum == kCGMomentumScrollPhaseEnd, 5000
    );

    const auto events = sink.copy();
    QCOMPARE(events.front().touch, static_cast<int64_t>(kCGScrollPhaseBegan));
    int64_t total = 0;
    int began = 0;
    int ended = 0;
    int momentum = 0;
    for (const auto &event : events) {
      QCOMPARE(event.continuous, 1);
      QCOMPARE(event.x, 0);
      QVERIFY(event.y >= 0);
      QVERIFY((event.touch == 0) != (event.momentum == 0));
      QVERIFY(event.flags & kCGEventFlagMaskAlphaShift);
      total += event.y;
      began += event.touch == kCGScrollPhaseBegan;
      ended += event.touch == kCGScrollPhaseEnded;
      momentum += event.momentum == kCGMomentumScrollPhaseBegin;
    }
    QCOMPARE(began, 1);
    QCOMPARE(ended, 1);
    QCOMPARE(momentum, 1);
    // A busy machine may skip ticks, so the distance is not exact.
    QVERIFY(total > 60 && total < 180);
  }

  void nothingFollowsAStop()
  {
    Sink sink;
    OSXSmoothScroll scroll([&sink](CGEventRef event) { sink.add(event); }, [] { return false; });
    for (int round = 0; round < 20; ++round) {
      scroll.wheel(0, 1200, 1, 1, 0);
      QTest::qSleep(12 + round * 7);
      scroll.stop();
      const auto stopped = sink.copy();
      if (!stopped.empty())
        QVERIFY(stopped.back().touch == kCGScrollPhaseEnded || stopped.back().momentum == kCGMomentumScrollPhaseEnd);
      QTest::qSleep(20);
      QCOMPARE(sink.copy().size(), stopped.size());
    }
    QVERIFY(!sink.copy().empty());
  }

  void lockedSessionsAndCommandKeysUseThePlainWheel()
  {
    Sink sink;
    std::atomic locked = true;
    OSXSmoothScroll scroll([&sink](CGEventRef event) { sink.add(event); }, [&locked] { return locked.load(); });
    QVERIFY(!scroll.wheel(0, 120, 1, 1, 0));
    locked = false;
    for (const auto flag : {kCGEventFlagMaskCommand, kCGEventFlagMaskControl, kCGEventFlagMaskAlternate})
      QVERIFY(!scroll.wheel(0, 120, 1, 1, flag));
    QTest::qSleep(50);
    QVERIFY(sink.copy().empty());

    QVERIFY(scroll.wheel(0, 1200, 1, 1, 0));
    QTRY_VERIFY(!sink.copy().empty());
    scroll.modifiersChanged(kCGEventFlagMaskCommand);
    const auto count = sink.copy().size();
    QTest::qSleep(50);
    QCOMPARE(sink.copy().size(), count);
  }

  void destroyingItWhileMovingIsSafe()
  {
    Sink sink;
    for (int round = 0; round < 50; ++round) {
      OSXSmoothScroll scroll([&sink](CGEventRef event) { sink.add(event); }, [] { return false; });
      scroll.wheel(0, 1200, 1, 1, 0);
      QTest::qSleep(round % 12);
    }
    const auto count = sink.copy().size();
    QTest::qSleep(50);
    QCOMPARE(sink.copy().size(), count);
  }

private:
  QTemporaryDir m_profile;
};

QTEST_GUILESS_MAIN(OSXSmoothScrollTests)
#include "osx_smooth_scroll_test.moc"
