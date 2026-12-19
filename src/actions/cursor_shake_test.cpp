// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "server/CursorShake.h"

#include <QTest>

using namespace std::chrono_literals;

class CursorShakeTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void recognizesRapidStrokesAndWaitsAfterRecentring()
  {
    deskskim::CursorShake shake;
    auto time = deskskim::CursorShake::Clock::time_point{} + 1s;
    auto move = [&](int dx) { return shake.move(dx, 3, time += 42ms); };
    for (int direction : {1, -1, 1, -1}) {
      QVERIFY(!move(direction * 32));
      QVERIFY(!move(direction * 32));
    }
    QVERIFY(!move(32));
    QVERIFY(move(32));
    for (int direction : {-1, 1, -1, 1, -1})
      QVERIFY(!move(direction * 75));
    time += 1s;
    for (int direction : {-1, 1, -1, 1})
      QVERIFY(!move(direction * 75));
    QVERIFY(move(-75));
  }

  void ignoresNormalMovementJitterAndSlowReversals()
  {
    deskskim::CursorShake shake;
    auto time = deskskim::CursorShake::Clock::time_point{} + 1s;
    for (int i = 0; i < 30; ++i)
      QVERIFY(!shake.move(65, 4, time += 15ms));
    for (int i = 0; i < 30; ++i)
      QVERIFY(!shake.move(i % 2 ? -7 : 7, 2, time += 13ms));
    for (int i = 0; i < 10; ++i)
      QVERIFY(!shake.move(i % 2 ? -75 : 75, 0, time += 180ms));
    for (int i = 0; i < 10; ++i)
      QVERIFY(!shake.move(i % 2 ? -75 : 75, 95, time += 55ms));
  }

  void discardsStrokesWhenTrackingIsInterrupted()
  {
    deskskim::CursorShake shake;
    auto time = deskskim::CursorShake::Clock::time_point{} + 1s;
    for (int direction : {1, -1, 1, -1})
      QVERIFY(!shake.move(direction * 75, 0, time += 45ms));
    shake.reset();
    QVERIFY(!shake.move(75, 0, time += 20ms));
  }
};

QTEST_GUILESS_MAIN(CursorShakeTests)
#include "cursor_shake_test.moc"
