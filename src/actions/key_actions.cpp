// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "net/KeyAction.h"

#include <QtEndian>

#include <utility>

namespace deskskim {

namespace {
constexpr qint64 keyActionLifetimeMs = 750;
constexpr qint64 clockToleranceMs = 2000;
}

QByteArray encodeKeyAction(KeyAction action, qint64 now)
{
  if (action < KeyAction::ImeToggle || action > KeyAction::VoiceRenew)
    return {};
  QByteArray bytes(1, static_cast<char>(action));
  bytes.append(QUuid::createUuid().toRfc4122());
  bytes.resize(25);
  qToBigEndian(now + keyActionLifetimeMs, bytes.data() + 17);
  return bytes;
}

std::optional<KeyActionMessage> decodeKeyAction(QByteArrayView bytes)
{
  if (bytes.size() != 25)
    return {};
  KeyActionMessage value{static_cast<KeyAction>(bytes[0]), QUuid::fromRfc4122(bytes.sliced(1, 16)),
                         qFromBigEndian<qint64>(bytes.data() + 17)};
  if (value.action < KeyAction::ImeToggle || value.action > KeyAction::VoiceRenew || value.id.isNull())
    return {};
  return value;
}

std::optional<qint64> keyActionReplayDeadline(qint64 expires, qint64 now)
{
  if (expires <= now - clockToleranceMs || expires > now + keyActionLifetimeMs + clockToleranceMs)
    return {};
  return expires + clockToleranceMs;
}

bool KeyActionRouter::hasCapsPress() const { return m_caps != Press::Idle; }
bool KeyActionRouter::hasRightControlPress() const { return m_control != Press::Idle; }

KeyActionResult KeyActionRouter::capsDown(const KeyActionTarget &focus, bool modifiersHeld)
{
  if (m_caps == Press::Suppressed)
    m_caps = Press::Idle;
  if (hasCapsPress())
    return {true, {}};
  if (!focus.ime || modifiersHeld)
    return {};
  m_caps = Press::Pending;
  m_capsTarget = focus;
  return {true, {}};
}

KeyActionResult KeyActionRouter::capsUp(const KeyActionTarget &focus)
{
  const auto state = std::exchange(m_caps, Press::Idle);
  if (state == Press::Forwarded && m_capsTarget.sameDevice(focus))
    return {true, {{KeyAction::CapsUp, m_capsTarget}}};
  if (state == Press::Pending && m_capsTarget.sameDevice(focus))
    return {true, {{KeyAction::ImeToggle, m_capsTarget}}};
  return {state != Press::Idle, {}};
}

KeyActionResult KeyActionRouter::rightControlDown(const KeyActionTarget &focus, bool modifiersHeld, KeyActionTime now)
{
  if (m_control == Press::Suppressed)
    m_control = Press::Idle;
  if (hasRightControlPress())
    return {true, {}};
  if (!focus.voice || modifiersHeld)
    return {};
  m_control = Press::Pending;
  m_controlTarget = focus;
  m_controlDownAt = now;
  return {true, {}};
}

KeyActionResult KeyActionRouter::rightControlUp(const KeyActionTarget &focus, KeyActionTime now)
{
  auto events = focusChanged(focus);
  const auto state = std::exchange(m_control, Press::Idle);
  if (state == Press::Forwarded) {
    events.push_back({KeyAction::ControlUp, m_controlTarget});
  } else if (state == Press::Voice) {
    events.push_back({KeyAction::VoiceStop, m_controlTarget});
  } else if (state == Press::Pending && now - m_controlDownAt < voiceHold) {
    events.push_back({KeyAction::VoiceTap, m_controlTarget});
    if (!m_controlTarget.orderedVoice) {
      if (m_tapTarget) {
        m_tapTarget.reset();
      } else {
        m_tapTarget = m_controlTarget;
        m_tapDeadline = now + maximumVoiceHold;
        m_tapRenewAt = now + std::chrono::milliseconds(250);
      }
    }
  }
  return {state != Press::Idle, std::move(events)};
}

std::vector<KeyActionEvent> KeyActionRouter::ordinaryKeyDown(const KeyActionTarget &focus)
{
  auto events = focusChanged(focus);
  if (m_control == Press::Voice) {
    events.push_back({KeyAction::VoiceStop, m_controlTarget});
    m_control = Press::Pending;
  }
  if (m_control == Press::Pending) {
    events.push_back({KeyAction::ControlDown, m_controlTarget});
    m_control = Press::Forwarded;
  }
  if (m_caps == Press::Pending) {
    events.push_back({KeyAction::CapsDown, m_capsTarget});
    m_caps = Press::Forwarded;
  }
  return events;
}

std::vector<KeyActionEvent> KeyActionRouter::cancelCapsPress()
{
  if (std::exchange(m_caps, Press::Idle) == Press::Forwarded)
    return {{KeyAction::CapsUp, m_capsTarget}};
  return {};
}

std::vector<KeyActionEvent> KeyActionRouter::cancelRightControlPress()
{
  const auto state = std::exchange(m_control, Press::Idle);
  if (state == Press::Voice)
    return {{KeyAction::VoiceStop, m_controlTarget}};
  if (state == Press::Forwarded)
    return {{KeyAction::ControlUp, m_controlTarget}};
  return {};
}

std::vector<KeyActionEvent> KeyActionRouter::focusChanged(const KeyActionTarget &focus)
{
  std::vector<KeyActionEvent> events;
  if (m_tapTarget && (!focus.voice || !m_tapTarget->sameDevice(focus))) {
    events.push_back({KeyAction::VoiceStop, *m_tapTarget});
    m_tapTarget.reset();
  }
  if (hasRightControlPress() && (!focus.voice || !m_controlTarget.sameDevice(focus))) {
    auto cancelled = cancelRightControlPress();
    events.insert(events.end(), cancelled.begin(), cancelled.end());
    m_control = Press::Suppressed;
  }
  if (hasCapsPress() && (!focus.ime || !m_capsTarget.sameDevice(focus))) {
    auto cancelled = cancelCapsPress();
    events.insert(events.end(), cancelled.begin(), cancelled.end());
    m_caps = Press::Suppressed;
  }
  return events;
}

std::vector<KeyActionEvent> KeyActionRouter::tick(const KeyActionTarget &focus, KeyActionTime now)
{
  auto events = focusChanged(focus);
  if (m_tapTarget && now >= m_tapDeadline) {
    events.push_back({KeyAction::VoiceStop, *m_tapTarget});
    m_tapTarget.reset();
  } else if (m_tapTarget && now >= m_tapRenewAt) {
    events.push_back({KeyAction::VoiceRenew, *m_tapTarget});
    m_tapRenewAt = now + std::chrono::milliseconds(250);
  }
  const auto duration = now - m_controlDownAt;
  if (m_control == Press::Voice && duration >= maximumVoiceHold) {
    events.push_back({KeyAction::VoiceStop, m_controlTarget});
    m_control = Press::Suppressed;
  } else if (m_control == Press::Pending && duration >= voiceHold) {
    if (m_tapTarget) {
      events.push_back({KeyAction::VoiceStop, *m_tapTarget});
      m_tapTarget.reset();
    }
    events.push_back({KeyAction::VoiceStart, m_controlTarget});
    m_control = Press::Voice;
    m_renewAt = now + std::chrono::milliseconds(250);
  } else if (m_control == Press::Voice && now >= m_renewAt) {
    events.push_back({KeyAction::VoiceRenew, m_controlTarget});
    m_renewAt = now + std::chrono::milliseconds(250);
  }
  return events;
}

}
