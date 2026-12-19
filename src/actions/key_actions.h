// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QByteArray>
#include <QUuid>

#include <chrono>
#include <optional>
#include <vector>

namespace deskskim {

using KeyActionTime = std::chrono::steady_clock::time_point;

struct KeyActionTarget
{
  QUuid session;
  bool local = false;
  bool ime = false;
  bool voice = false;
  bool orderedVoice = false;

  bool sameDevice(const KeyActionTarget &other) const
  {
    return local == other.local && (local || session == other.session);
  }
};

inline constexpr quint32 keyActionIme = 1;
inline constexpr quint32 keyActionVoice = 2;
inline constexpr quint32 keyActionLock = 4;
inline constexpr quint32 keyActionOrderedVoice = 8;
inline constexpr quint32 keyActionCapabilitiesMask = keyActionIme | keyActionVoice | keyActionLock | keyActionOrderedVoice;
inline constexpr char orderedVoiceMessage[] = "DSKV%1i";

enum class KeyAction : quint8
{
  CapsDown = 16,
  CapsUp,
  ControlDown,
  ControlUp,
  ImeToggle,
  VoiceTap,
  VoiceStart,
  VoiceStop,
  VoiceRenew
};

struct KeyActionMessage
{
  KeyAction action;
  QUuid id;
  qint64 expires;
};

quint32 enabledKeyActions();
bool applyDesktopKeyAction(KeyAction action);
QByteArray encodeKeyAction(KeyAction action, qint64 now);
std::optional<KeyActionMessage> decodeKeyAction(QByteArrayView bytes);
std::optional<qint64> keyActionReplayDeadline(qint64 expires, qint64 now);

struct KeyActionEvent
{
  KeyAction action;
  KeyActionTarget target;
};

struct KeyActionResult
{
  bool consume = false;
  std::vector<KeyActionEvent> events;
};

// One instance belongs to the primary keyboard. Destinations are bound on press.
class KeyActionRouter
{
public:
  static constexpr auto voiceHold = std::chrono::milliseconds(220);
  static constexpr auto maximumVoiceHold = std::chrono::seconds(30);

  KeyActionResult capsDown(const KeyActionTarget &focus, bool modifiersHeld);
  KeyActionResult capsUp(const KeyActionTarget &focus);
  KeyActionResult rightControlDown(const KeyActionTarget &focus, bool modifiersHeld, KeyActionTime now);
  KeyActionResult rightControlUp(const KeyActionTarget &focus, KeyActionTime now);
  std::vector<KeyActionEvent> ordinaryKeyDown(const KeyActionTarget &focus);
  std::vector<KeyActionEvent> cancelCapsPress();
  std::vector<KeyActionEvent> cancelRightControlPress();
  std::vector<KeyActionEvent> focusChanged(const KeyActionTarget &focus);
  std::vector<KeyActionEvent> tick(const KeyActionTarget &focus, KeyActionTime now);

  bool hasCapsPress() const;
  bool hasRightControlPress() const;

private:
  enum class Press { Idle, Pending, Forwarded, Voice, Suppressed };
  Press m_caps = Press::Idle;
  Press m_control = Press::Idle;
  KeyActionTarget m_capsTarget;
  KeyActionTarget m_controlTarget;
  KeyActionTime m_controlDownAt{};
  KeyActionTime m_renewAt{};
  std::optional<KeyActionTarget> m_tapTarget;
  KeyActionTime m_tapDeadline{};
  KeyActionTime m_tapRenewAt{};
};

}
