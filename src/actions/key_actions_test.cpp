// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "net/KeyAction.h"
#include <QtTest>

using namespace deskskim;
using namespace std::chrono_literals;

class KeyActionTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void acceptsAuthenticatedActionsWithClockSkew()
  {
    constexpr qint64 senderNow = 10000;
    const auto message = decodeKeyAction(encodeKeyAction(KeyAction::VoiceStart, senderNow));
    QVERIFY(message);
    QVERIFY(keyActionReplayDeadline(message->expires, senderNow - 785));
    QVERIFY(keyActionReplayDeadline(message->expires, senderNow + 785));
    QVERIFY(!keyActionReplayDeadline(message->expires, senderNow - 2001));
    QVERIFY(!keyActionReplayDeadline(message->expires, message->expires + 2000));
  }

  void capsTapSuppressesRepeatAndRequiresSameFocus()
  {
    KeyActionRouter router;
    const KeyActionTarget mac{QUuid::createUuid(), false, true, true};
    const KeyActionTarget omarchy{QUuid::createUuid(), false, true, true};
    for (int i = 0; i < 20; ++i) {
      QVERIFY(router.capsDown(mac, false).consume);
      QVERIFY(router.capsDown(mac, false).events.empty());
      const auto result = router.capsUp(mac);
      QVERIFY(result.consume);
      QCOMPARE(result.events.size(), std::size_t(1));
      QCOMPARE(result.events.front().action, KeyAction::ImeToggle);
      QVERIFY(result.events.front().target.sameDevice(mac));
    }
    QVERIFY(!router.capsDown(mac, true).consume);
    QVERIFY(!router.capsUp(mac).consume);
    router.capsDown(mac, false);
    QVERIFY(router.focusChanged(omarchy).empty());
    const auto moved = router.capsUp(omarchy);
    QVERIFY(moved.consume);
    QVERIFY(moved.events.empty());
  }

  void rightControlTapHoldAndLateReleaseStayBoundToPress()
  {
    KeyActionRouter router;
    const KeyActionTarget mac{QUuid::createUuid(), false, true, true};
    const KeyActionTarget omarchy{QUuid::createUuid(), false, false, true};
    const KeyActionTime press{};
    QVERIFY(router.rightControlDown(mac, false, press).consume);
    QCOMPARE(router.rightControlUp(mac, press + 60ms).events.at(0).action, KeyAction::VoiceTap);
    const auto tapMoved = router.focusChanged(omarchy);
    QCOMPARE(tapMoved.at(0).action, KeyAction::VoiceStop);
    QVERIFY(tapMoved.at(0).target.sameDevice(mac));
    router.rightControlDown(mac, false, press);
    QVERIFY(router.rightControlDown(mac, false, press + 20ms).events.empty());
    QVERIFY(router.tick(mac, press + 200ms).empty());
    QCOMPARE(router.tick(mac, press + 221ms).at(0).action, KeyAction::VoiceStart);
    QVERIFY(router.tick(mac, press + 300ms).empty());
    const auto moved = router.focusChanged(omarchy);
    QCOMPARE(moved.size(), std::size_t(1));
    QCOMPARE(moved.front().action, KeyAction::VoiceStop);
    QVERIFY(moved.front().target.sameDevice(mac));
    QVERIFY(router.rightControlUp(omarchy, press + 600ms).events.empty());
    router.rightControlDown(omarchy, false, press);
    router.tick(omarchy, press + 300ms);
    QCOMPARE(router.tick(omarchy, press + 30s).at(0).action, KeyAction::VoiceStop);
    QVERIFY(router.rightControlUp(omarchy, press + 31s).events.empty());
  }

  void ordinaryCombinationsForwardAndReleaseOriginalModifier()
  {
    KeyActionRouter router;
    const KeyActionTarget target{QUuid::createUuid(), false, true, true};
    const KeyActionTarget other{QUuid::createUuid(), false, true, true};
    const KeyActionTime press{};
    QVERIFY(!router.rightControlDown(target, true, press).consume);
    QVERIFY(!router.rightControlUp(target, press).consume);
    router.rightControlDown(target, false, press);
    QCOMPARE(router.ordinaryKeyDown(target).at(0).action, KeyAction::ControlDown);
    QCOMPARE(router.rightControlUp(target, press + 100ms).events.at(0).action, KeyAction::ControlUp);
    router.rightControlDown(target, false, press);
    router.tick(target, press + 300ms);
    const auto chord = router.ordinaryKeyDown(target);
    QCOMPARE(chord.size(), std::size_t(2));
    QCOMPARE(chord[0].action, KeyAction::VoiceStop);
    QCOMPARE(chord[1].action, KeyAction::ControlDown);
    QCOMPARE(router.focusChanged(other).at(0).action, KeyAction::ControlUp);
    QVERIFY(router.rightControlUp(other, press + 350ms).events.empty());

    router.capsDown(target, false);
    QCOMPARE(router.ordinaryKeyDown(target).at(0).action, KeyAction::CapsDown);
    QCOMPARE(router.capsUp(target).events.at(0).action, KeyAction::CapsUp);
  }

  void nativeTapDoesNotCreateVoiceLeaseOrRetriggerOnLeave()
  {
    KeyActionRouter router;
    const KeyActionTarget mac{QUuid::createUuid(), false, true, true, true};
    const KeyActionTime press{};
    router.rightControlDown(mac, false, press);
    const auto tap = router.rightControlUp(mac, press + 60ms);
    QCOMPARE(tap.events.size(), std::size_t(1));
    QCOMPARE(tap.events.front().action, KeyAction::VoiceTap);
    QVERIFY(router.tick(mac, press + 1s).empty());
    QVERIFY(router.focusChanged({}).empty());

    router.rightControlDown(mac, false, press + 2s);
    QCOMPARE(router.tick(mac, press + 2300ms).front().action, KeyAction::VoiceStart);
    const auto stopped = router.focusChanged({});
    QCOMPARE(stopped.size(), std::size_t(1));
    QCOMPARE(stopped.front().action, KeyAction::VoiceStop);
    QVERIFY(router.rightControlUp({}, press + 2400ms).events.empty());
  }

  void recoveredReleaseCancelsGestureAndAllowsNextPress()
  {
    KeyActionRouter router;
    const KeyActionTarget mac{QUuid::createUuid(), false, true, true, true};
    const KeyActionTime press{};

    router.capsDown(mac, false);
    QVERIFY(router.cancelCapsPress().empty());
    QVERIFY(!router.hasCapsPress());
    router.capsDown(mac, false);
    QCOMPARE(router.ordinaryKeyDown(mac).front().action, KeyAction::CapsDown);
    QCOMPARE(router.cancelCapsPress().front().action, KeyAction::CapsUp);

    router.rightControlDown(mac, false, press);
    QVERIFY(router.cancelRightControlPress().empty());
    QVERIFY(!router.hasRightControlPress());
    router.rightControlDown(mac, false, press + 1s);
    QCOMPARE(router.tick(mac, press + 1300ms).front().action, KeyAction::VoiceStart);
    QCOMPARE(router.cancelRightControlPress().front().action, KeyAction::VoiceStop);
    QVERIFY(router.tick(mac, press + 2s).empty());

    router.rightControlDown(mac, false, press + 3s);
    router.focusChanged({});
    QVERIFY(router.rightControlDown(mac, false, press + 4s).consume);
    QCOMPARE(router.rightControlUp(mac, press + 4050ms).events.front().action, KeyAction::VoiceTap);
  }
};

QTEST_GUILESS_MAIN(KeyActionTests)
#include "key_actions_test.moc"
