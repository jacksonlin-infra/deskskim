// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "scroll/smooth_scroll.h"

#include <QTest>

#include <vector>

using namespace deskskim::scroll;
using Phase = SmoothEngine::Phase;

namespace {

constexpr double kTick = 1 / kTicksPerSecond;
constexpr int kStep = 120;

struct Host : ISmoothScrollHost
{
  void postScroll(const SmoothStep &step) override
  {
    steps.push_back(step);
  }

  bool sessionLocked() override
  {
    return locked;
  }

  bool locked = false;
  std::vector<SmoothStep> steps;
};

//! Drives SmoothScroll with a clock of its own.
struct Mouse
{
  bool wheel(int x, int y, const ScrollModifiers &modifiers = {})
  {
    return scroll.wheel(x, y, scaleX, scaleY, modifiers, now);
  }

  void wait(double seconds)
  {
    // The wheel turns between the ticks, as it does in reality.
    for (now += seconds; nextTick <= now; nextTick += kTick) {
      if (scroll.running())
        scroll.tick(nextTick);
    }
  }

  void finish()
  {
    for (int tick = 0; scroll.running() && tick < 2000; ++tick)
      wait(kTick);
  }

  //! Turn until the inertia of a quick turn is running.
  void coast(int direction = 1)
  {
    for (int step = 0; step < 4; ++step) {
      wheel(0, direction * kStep);
      wait(0.03);
    }
    wait(0.05);
  }

  Phase last() const
  {
    return host.steps.back().phase;
  }

  std::pair<int, int> total(size_t from = 0) const
  {
    std::pair<int, int> sum;
    for (size_t index = from; index < host.steps.size(); ++index) {
      sum.first += host.steps[index].x;
      sum.second += host.steps[index].y;
    }
    return sum;
  }

  //! Whether every series is complete and in order.
  bool ordered() const
  {
    enum
    {
      Closed,
      Touch,
      Touched,
      Momentum
    } state = Closed;
    for (const auto &step : host.steps) {
      const bool moved = step.x != 0 || step.y != 0;
      switch (step.phase) {
      case Phase::TouchBegan:
        if (!moved || state == Touch || state == Momentum)
          return false;
        state = Touch;
        break;
      case Phase::TouchChanged:
        if (!moved || state != Touch)
          return false;
        break;
      case Phase::TouchEnded:
        if (moved || state != Touch)
          return false;
        state = Touched;
        break;
      case Phase::MomentumBegan:
        if (!moved || state != Touched)
          return false;
        state = Momentum;
        break;
      case Phase::MomentumChanged:
        if (!moved || state != Momentum)
          return false;
        break;
      case Phase::MomentumEnded:
        if (moved || state != Momentum)
          return false;
        state = Closed;
        break;
      }
    }
    return state == Closed || state == Touched;
  }

  double scaleX = 1;
  double scaleY = 1;
  double now = 100;
  double nextTick = now + kTick;
  Host host;
  SmoothScroll scroll{host};
};

// Distance per step for a steady turn.
double distance(int raw, int count, double interval, double scale = 1)
{
  Mouse mouse;
  mouse.scaleY = scale;
  for (int step = 0; step < count; ++step) {
    mouse.wheel(0, raw);
    mouse.wait(interval);
  }
  mouse.finish();
  return static_cast<double>(mouse.total().second) * kStep / (raw * count);
}

} // namespace

class SmoothScrollTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  //! Values printed by the original Swift code for the same input.
  void engineMatchesLinearMouse()
  {
    struct Expected
    {
      Phase phase;
      double x;
      double y;
    };
    const Expected expected[] = {
        {Phase::TouchBegan, 0, 3.98233241693},     {Phase::TouchChanged, 0, 5.86597565115},
        {Phase::TouchChanged, 0, 6.75693889971},   {Phase::TouchChanged, 0, 7.17836451663},
        {Phase::TouchEnded, 0, 0},                 {Phase::MomentumBegan, 0, 6.42104706011},
        {Phase::MomentumChanged, 0, 6.07289853893}, {Phase::MomentumChanged, 0, 5.74362659595},
        {Phase::MomentumChanged, 0, 5.43220774306}, {Phase::MomentumChanged, 0, 5.13767398948},
        {Phase::MomentumChanged, 0, 4.85910982674}, {Phase::MomentumChanged, 0, 4.59564938358},
        {Phase::TouchBegan, 0, 4.79644879982},     {Phase::TouchChanged, 0, 5.43011519834},
        {Phase::TouchChanged, 0, 5.72983940382},   {Phase::TouchChanged, 0, -1.2721183788},
        {Phase::TouchChanged, 0, -4.58404441107},  {Phase::TouchChanged, 0, -6.1505854232},
        {Phase::TouchChanged, 0, -6.89155932223},  {Phase::TouchEnded, 0, 0},
        {Phase::MomentumBegan, 0, -6.16449981372}, {Phase::MomentumChanged, 0, -5.83026125825},
        {Phase::MomentumChanged, 0, -5.51414508402}, {Phase::TouchBegan, 0, -5.64458441476},
        {Phase::TouchChanged, 1.64837734433, -1.02151108397}, {Phase::TouchChanged, 2.42805982862, 1.165202602},
    };

    SmoothTuning original;
    original.carry = 0;
    original.linearBelow = 0;
    original.stopSpeed = 0.5;
    SmoothEngine engine(original);
    engine.feed(0, 36, 0);
    int tick = 0;
    for (const auto &value : expected) {
      switch (++tick) {
      case 13:
        engine.feed(0, 36, 12.5 / 120);
        break;
      case 16:
        engine.feed(0, -36, 15.2 / 120);
        break;
      case 24:
        engine.feed(0, -36, 23.5 / 120);
        break;
      case 25:
        engine.feed(20, 20, 24.0 / 120 + .0001);
        break;
      default:
        break;
      }
      const auto emission = engine.advance(tick / 120.0);
      QVERIFY(emission);
      QCOMPARE(emission->phase, value.phase);
      // The port keeps the movement that the original drops here.
      if (value.phase == Phase::TouchEnded)
        continue;
      QVERIFY2(std::abs(emission->x - value.x) < 1e-9, qPrintable(QString::number(tick)));
      QVERIFY2(std::abs(emission->y - value.y) < 1e-9, qPrintable(QString::number(tick)));
    }
  }

  void engineHonorsDisabledAccelerationAndInertia()
  {
    SmoothTuning values;
    values.acceleration = 0;
    values.inertia = 0;
    const SmoothEngine::Tuning tuning(values);
    QVERIFY(std::abs(tuning.desiredVelocity(100) - 4 * tuning.desiredVelocity(25)) < 1e-6);
    QCOMPARE(tuning.desiredVelocity(-100), -tuning.desiredVelocity(100));
    QCOMPARE(tuning.momentumDecay(kTick), 0.0);
  }

  void oneStepRunsThroughAllPhases()
  {
    Mouse mouse;
    QVERIFY(mouse.wheel(0, kStep));
    QVERIFY(mouse.host.steps.empty());
    mouse.finish();
    QVERIFY(mouse.ordered());
    QCOMPARE(mouse.host.steps.front().phase, Phase::TouchBegan);
    QCOMPARE(mouse.last(), Phase::MomentumEnded);
    QVERIFY(mouse.total().second > 90 && mouse.total().second < 130);
    QCOMPARE(mouse.total().first, 0);
    QVERIFY(mouse.host.steps.size() > 30);
  }

  void steadyTurnsKeepTheirDistance()
  {
    const double single = distance(kStep, 1, 1);
    for (const double interval : {0.5, 0.2, 0.1, 0.06, 0.03, 0.015}) {
      const double steady = distance(kStep, 12, interval);
      QVERIFY2(steady > single * 0.75 && steady < single * 1.35,
               qPrintable(QStringLiteral("%1 s: %2 against %3").arg(interval).arg(steady).arg(single)));
    }
  }

  void partsOfAStepAreNotLost()
  {
    const double whole = distance(kStep, 1, 1);
    for (const int raw : {60, 40, 15, 8, 1}) {
      const double parts = distance(raw, 8 * kStep / raw, 0.5 * raw / kStep);
      QVERIFY2(parts > whole * 0.4 && parts < whole * 1.35, qPrintable(QStringLiteral("%1: %2").arg(raw).arg(parts)));
    }
    // Slow enough to be separate movements, and still nothing disappears.
    for (const int raw : {15, 5, 1})
      QVERIFY(distance(raw, 4 * kStep / raw, 0.2) > whole * 0.75);
  }

  void speedAndDirectionScaleTheDistance()
  {
    const double normal = distance(kStep, 6, 0.1);
    for (const double scale : {0.1, 0.5, 2.0, 10.0}) {
      QVERIFY(std::abs(distance(kStep, 6, 0.1, scale) / scale - normal) < 2);
      QCOMPARE(distance(kStep, 6, 0.1, -scale), -distance(kStep, 6, 0.1, scale));
    }
    Mouse inverted;
    inverted.scaleY = -1;
    inverted.coast();
    for (const auto &step : inverted.host.steps)
      QVERIFY(step.y <= 0);
  }

  void reversingStopsTheOldDirectionAtOnce_data()
  {
    QTest::addColumn<double>("pause");
    QTest::addColumn<int>("reversed");
    QTest::newRow("while turning") << 0.0 << -kStep;
    QTest::newRow("during inertia") << 0.1 << -kStep;
    QTest::newRow("small movement during inertia") << 0.1 << -1;
  }

  void reversingStopsTheOldDirectionAtOnce()
  {
    QFETCH(double, pause);
    QFETCH(int, reversed);
    Mouse mouse;
    for (int step = 0; step < 4; ++step) {
      mouse.wheel(0, kStep);
      mouse.wait(0.03);
    }
    mouse.wait(pause);
    QVERIFY(mouse.scroll.running());

    const auto before = mouse.host.steps.size();
    mouse.wheel(0, reversed);
    QCOMPARE(mouse.host.steps.size(), before + 1);
    QCOMPARE(mouse.last(), pause > 0 ? Phase::MomentumEnded : Phase::TouchEnded);
    mouse.finish();
    for (size_t index = before; index < mouse.host.steps.size(); ++index)
      QVERIFY(mouse.host.steps[index].y <= 0);
    if (reversed == -kStep)
      QVERIFY(mouse.total(before).second < -90);
    QVERIFY(mouse.ordered());
  }

  //! A click, entering, leaving and a lost connection all end in stop().
  void stopEndsTheOpenSeries_data()
  {
    QTest::addColumn<double>("pause");
    QTest::newRow("while turning") << 0.0;
    QTest::newRow("during inertia") << 0.1;
  }

  void stopEndsTheOpenSeries()
  {
    QFETCH(double, pause);
    Mouse mouse;
    mouse.wheel(0, kStep);
    mouse.wait(0.03 + pause);
    const auto before = mouse.host.steps.size();
    mouse.scroll.stop();
    QCOMPARE(mouse.host.steps.size(), before + 1);
    QCOMPARE(mouse.last(), pause > 0 ? Phase::MomentumEnded : Phase::TouchEnded);
    QVERIFY(!mouse.scroll.running());
    QVERIFY(!mouse.scroll.tick(mouse.now + kTick));
    mouse.scroll.stop();
    QCOMPARE(mouse.host.steps.size(), before + 1);
    QVERIFY(mouse.ordered());

    // The next movement starts from nothing.
    Mouse fresh;
    mouse.wait(0.1);
    fresh.now = mouse.now;
    fresh.nextTick = mouse.nextTick;
    for (auto *each : {&mouse, &fresh}) {
      each->wheel(0, kStep);
      each->finish();
    }
    QCOMPARE(mouse.total(before), fresh.total());
    QVERIFY(mouse.ordered());
  }

  void lockingEndsTheMovement_data()
  {
    stopEndsTheOpenSeries_data();
  }

  //! However the session gets locked, the first tick after it only closes the series.
  void lockingEndsTheMovement()
  {
    QFETCH(double, pause);
    Mouse mouse;
    mouse.wheel(0, kStep);
    mouse.wait(0.03 + pause);
    QVERIFY(mouse.scroll.running());
    const auto moving = mouse.host.steps.size();
    mouse.host.locked = true;
    mouse.wait(kTick);
    QCOMPARE(mouse.host.steps.size(), moving + 1);
    QVERIFY(!mouse.scroll.running());
    QCOMPARE(mouse.last(), pause > 0 ? Phase::MomentumEnded : Phase::TouchEnded);
    QVERIFY(mouse.ordered());

    const auto before = mouse.host.steps.size();
    QVERIFY(!mouse.wheel(0, kStep));
    mouse.wait(0.5);
    QCOMPARE(mouse.host.steps.size(), before);
    mouse.host.locked = false;
    QVERIFY(mouse.wheel(0, kStep));
  }

  void commandKeysAreNeverSmoothed()
  {
    Mouse mouse;
    QVERIFY(!mouse.wheel(0, kStep, {.flags = 1, .command = true}));
    mouse.wait(0.5);
    QVERIFY(mouse.host.steps.empty());

    // Pressing the key ends the inertia even before the wheel turns again.
    mouse.coast();
    mouse.scroll.modifiersChanged({.flags = 2, .shift = true});
    QVERIFY(mouse.scroll.running());
    mouse.scroll.modifiersChanged({.flags = 1, .command = true});
    QVERIFY(!mouse.scroll.running());
    QCOMPARE(mouse.last(), Phase::MomentumEnded);

    mouse.coast();
    QVERIFY(!mouse.wheel(0, kStep, {.flags = 1, .command = true}));
    QVERIFY(!mouse.scroll.running());
    QVERIFY(mouse.ordered());
    for (const auto &step : mouse.host.steps)
      QCOMPARE(step.flags, 0u);
  }

  void shiftTurnsTheWheelSideways()
  {
    const ScrollModifiers shift{.flags = 2, .shift = true};
    Mouse mouse;
    mouse.scaleX = 5;
    mouse.coast();
    const auto before = mouse.host.steps.size();
    mouse.wheel(0, kStep, shift);
    QCOMPARE(mouse.last(), Phase::MomentumEnded);
    mouse.finish();
    QCOMPARE(mouse.total(before).second, 0);
    // The scroll speed belongs to the wheel that turned.
    QVERIFY(mouse.total(before).first > 90 && mouse.total(before).first < 130);
    QCOMPARE(mouse.host.steps.back().flags, 2u);
    QVERIFY(mouse.ordered());

    Mouse tilted;
    tilted.wheel(kStep, 0, shift);
    tilted.finish();
    QVERIFY(tilted.total().first > 90);
    QCOMPARE(tilted.total().second, 0);
  }

  void changingTheAxisEndsTheOtherOne()
  {
    Mouse mouse;
    mouse.coast();
    const auto before = mouse.host.steps.size();
    mouse.wheel(kStep, 0);
    mouse.finish();
    QCOMPARE(mouse.total(before).second, 0);
    QVERIFY(mouse.total(before).first > 90);
    QVERIFY(mouse.ordered());
  }

  void alternatingAxesDoNotCancelEachOther()
  {
    // A touchpad reports diagonal movement as separate steps, often between two ticks.
    Mouse diagonal;
    Mouse straight;
    for (int step = 0; step < 40; ++step) {
      diagonal.wheel(0, 30);
      diagonal.wait(0.002);
      diagonal.wheel(30, 0);
      diagonal.wait(0.010);
      straight.wheel(0, 30);
      straight.wait(0.012);
    }
    diagonal.finish();
    straight.finish();
    const auto [x, y] = diagonal.total();
    const int expected = straight.total().second;
    QVERIFY2(std::abs(y - expected) < expected / 10, qPrintable(QStringLiteral("%1 against %2").arg(y).arg(expected)));
    QVERIFY2(std::abs(x - expected) < expected / 10, qPrintable(QStringLiteral("%1 against %2").arg(x).arg(expected)));

    // An axis that is no longer turned slows down while the other one goes on.
    Mouse turned;
    turned.wheel(0, 2 * kStep);
    size_t late = 0;
    for (int step = 0; step < 100; ++step) {
      turned.wheel(30, 0);
      turned.wait(0.01);
      if (step == 80)
        late = turned.host.steps.size();
    }
    // One point can be left of the tail.
    QVERIFY(turned.total(late).second <= 1);
    QVERIFY(turned.total(late).first > 0);
  }

  void phasesStayInOrderForMixedInput()
  {
    Mouse mouse;
    unsigned seed = 1;
    const auto next = [&seed](unsigned limit) {
      seed = seed * 1103515245 + 12345;
      return (seed >> 16) % limit;
    };
    const int raws[] = {120, -120, 240, 15, -15, 1, -1, 40};
    for (int event = 0; event < 5000; ++event) {
      mouse.wheel(next(5) == 0 ? raws[next(8)] : 0, next(4) == 0 ? 0 : raws[next(8)], {.shift = next(20) == 0});
      if (next(25) == 0)
        mouse.scroll.stop();
      mouse.wait(next(3) == 0 ? 0.2 : 0.01 * next(6));
    }
    mouse.finish();
    QVERIFY(mouse.host.steps.size() > 1000);
    QVERIFY(mouse.ordered());
  }
};

QTEST_APPLESS_MAIN(SmoothScrollTests)
#include "smooth_scroll_test.moc"
