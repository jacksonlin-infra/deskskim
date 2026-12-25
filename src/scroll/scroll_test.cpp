// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "scroll/pointer_speed.h"
#include "scroll/remainder.h"

#include <QTest>

using namespace deskskim::scroll;

class ScrollTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void accumulatesSmallScrolls()
  {
    Remainder clicks{true};
    Remainder lines{true};
    for (int step = 1; step <= 8; ++step) {
      QCOMPARE(clicks.add(15 * (1.0 / 120)), step == 8 ? 1 : 0);
      QCOMPARE(lines.add(15 * (3.0 / 120)), step % 3 == 0 || step == 8 ? 1 : 0);
    }
  }

  void fullStepsMatchPreviousConversions()
  {
    Remainder clicks{true};
    Remainder lines{true};
    Remainder discrete{true};
    for (int direction : {1, -1}) {
      for (int delta : {120, -120, 240, -240}) {
        const int adjusted = delta * direction;
        const int oldClickCount = (std::abs(adjusted) + 119) / 120;
        QCOMPARE(clicks.add(adjusted * (1.0 / 120)), adjusted > 0 ? oldClickCount : -oldClickCount);
        QCOMPARE(lines.add(adjusted * (3.0 / 120)), static_cast<int>(3.0 * delta / 120) * direction);
        QCOMPARE(discrete.add(adjusted), adjusted);
      }
    }
  }

  void retainsFractionAfterScaling()
  {
    Remainder lines{true};
    QCOMPARE(lines.add(120 * 0.5 * (3.0 / 120)), 1);
    QCOMPARE(lines.add(120 * 0.5 * (3.0 / 120)), 2);

    Remainder tenths{true};
    for (int step = 1; step <= 10; ++step)
      QCOMPARE(tenths.add(0.1), step == 10 ? 1 : 0);
    for (int step = 1; step <= 10; ++step)
      QCOMPARE(tenths.add(-0.1), step == 10 ? -1 : 0);
  }

  void keepsAxesIndependentAndClearsOnReversal()
  {
    Remainder x{true};
    Remainder y{true};
    QCOMPARE(x.add(0.75), 0);
    QCOMPARE(y.add(0.25), 0);
    QCOMPARE(x.add(-0.25), 0);
    QCOMPARE(y.add(0.75), 1);
    QCOMPARE(x.add(-0.75), -1);
    QCOMPARE(x.add(0.75), 0);
    x.reset();
    QCOMPARE(x.add(0.25), 0);
  }

  void ignoresNonfiniteAmountsAndSaturates()
  {
    Remainder steps{true};
    const auto infinity = std::numeric_limits<double>::infinity();
    QCOMPARE(steps.add(0.5), 0);
    QCOMPARE(steps.add(std::numeric_limits<double>::quiet_NaN()), 0);
    QCOMPARE(steps.add(infinity), 0);
    QCOMPARE(steps.add(-infinity), 0);
    QCOMPARE(steps.add(0.5), 1);
    QCOMPARE(steps.add(1e30), std::numeric_limits<std::int32_t>::max());
    QCOMPARE(steps.add(-1e30), std::numeric_limits<std::int32_t>::min());
    QCOMPARE(steps.add(1), 1);
  }

  void scalesPointerMovement()
  {
    using Delta = std::pair<std::int32_t, std::int32_t>;
    PointerSpeed pointer;
    QCOMPARE(pointer.move(-9, 7), Delta(-9, 7));
    QCOMPARE(pointer.move(std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max()),
             Delta(std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max()));

    pointer.set(0.5);
    QCOMPARE(pointer.move(1, -3), Delta(0, -1));
    pointer.set(0.5);
    QCOMPARE(pointer.move(1, -1), Delta(1, -1));
    pointer.set(2.0);
    QCOMPARE(pointer.move(1, -3), Delta(2, -6));
    QCOMPARE(pointer.move(1, -1), Delta(2, -2));
  }

  void pointerReversalsDoNotDrift()
  {
    using Delta = std::pair<std::int32_t, std::int32_t>;
    PointerSpeed pointer;
    pointer.set(0.5);
    QCOMPARE(pointer.move(1, -1), Delta(0, 0));
    QCOMPARE(pointer.move(-3, 3), Delta(-1, 1));
    QCOMPARE(pointer.move(2, -2), Delta(1, -1));
  }

  void clearsPointerRemaindersOnChangeOrReset()
  {
    using Delta = std::pair<std::int32_t, std::int32_t>;
    PointerSpeed pointer;
    pointer.set(0.5);
    QCOMPARE(pointer.move(1, -1), Delta(0, 0));
    pointer.set(1.5);
    QCOMPARE(pointer.move(1, -1), Delta(1, -1));
    pointer.reset();
    QCOMPARE(pointer.move(1, -1), Delta(1, -1));
  }

  void validatesPointerSpeeds()
  {
    const auto infinity = std::numeric_limits<double>::infinity();
    QCOMPARE(validPointerSpeed(infinity), 1.0);
    QCOMPARE(validPointerSpeed(-infinity), 1.0);
    QCOMPARE(validPointerSpeed(std::numeric_limits<double>::quiet_NaN()), 1.0);
    QCOMPARE(validPointerSpeed(-1.0), 0.5);
    QCOMPARE(validPointerSpeed(3.0), 2.0);
    QCOMPARE(validPointerSpeed(1.25), 1.25);
  }
};

QTEST_APPLESS_MAIN(ScrollTests)
#include "scroll_test.moc"
