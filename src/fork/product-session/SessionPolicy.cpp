// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "SessionPolicy.h"

namespace deskskim {

UuState classifyUuTransport(int udpEndpoints, int nonLoopbackListeners, std::optional<bool> virtualPrimary)
{
  if (udpEndpoints >= 10 || nonLoopbackListeners > 0 || virtualPrimary.value_or(false))
    return UuState::Active;
  return udpEndpoints >= 0 && nonLoopbackListeners >= 0 && virtualPrimary.has_value() ? UuState::Idle : UuState::Unknown;
}

UuState UuTransportState::observe(int udpEndpoints, int nonLoopbackListeners, std::optional<bool> virtualPrimary,
                               Clock::time_point now)
{
  const auto state = classifyUuTransport(udpEndpoints, nonLoopbackListeners, virtualPrimary);
  if (state != UuState::Idle) {
    m_standbySince.reset();
    if (state == UuState::Active)
      m_wasActive = true;
    return state;
  }
  if (!m_standbySince)
    m_standbySince = now;
  if (now - *m_standbySince < std::chrono::seconds(3))
    return m_wasActive ? UuState::Draining : UuState::Unknown;
  m_wasActive = false;
  return UuState::Idle;
}

SessionDecision SessionPolicy::configure(bool isHost, bool startOnUnlock, bool yieldToUu)
{
  const auto wasAllowed = automaticStartAllowed();
  m_isHost = isHost;
  m_startOnUnlock = startOnUnlock;
  m_yieldToUu = yieldToUu;
  if (!m_isHost || !m_startOnUnlock)
    cancelPendingUnlock();
  return {wasAllowed && !automaticStartAllowed() ? SessionAction::StopSharing : SessionAction::None, notice()};
}

SessionDecision SessionPolicy::observeUu(UuState state)
{
  const auto wasAllowed = automaticStartAllowed();
  const auto ended = m_uuWasActive && state == UuState::Idle;
  const auto resume = m_resumeAfterDrain && state == UuState::Idle;
  if (state != UuState::Draining)
    cancelPendingUnlock();
  m_uu = state;
  if (state == UuState::Active || state == UuState::Draining)
    m_uuWasActive = true;
  else if (state == UuState::Idle)
    m_uuWasActive = false;
  if (resume)
    return {SessionAction::StartSharing, SessionNotice::LocalUnlock};
  return {wasAllowed && !automaticStartAllowed() ? SessionAction::StopSharing : SessionAction::None,
          ended && watching() ? SessionNotice::UuIdle : notice()};
}

SessionDecision SessionPolicy::unlocked(UnlockOrigin origin, bool allowAfterDrain)
{
  cancelPendingUnlock();
  if (!m_isHost || !m_startOnUnlock)
    return {SessionAction::None, notice()};
  if (origin == UnlockOrigin::Remote)
    return {SessionAction::None, SessionNotice::RemoteUnlock};
  if (origin == UnlockOrigin::Console && allowAfterDrain && m_uu == UuState::Draining)
    m_resumeAfterDrain = true;
  if (m_uu == UuState::Active || m_uu == UuState::Draining)
    return {SessionAction::None, SessionNotice::UuActive};
  if (origin != UnlockOrigin::Console || m_uu != UuState::Idle)
    return {SessionAction::None, SessionNotice::UuUnknown};
  return {SessionAction::StartSharing, SessionNotice::LocalUnlock};
}

bool SessionPolicy::automaticStartAllowed() const
{
  // Keep automatic starts paused until standby is confirmed, even if the
  // observer temporarily loses the remote session signal.
  return !m_isHost || !m_yieldToUu || !m_uuWasActive;
}

SessionNotice SessionPolicy::notice() const
{
  if (!watching())
    return SessionNotice::Disabled;
  if (m_uu == UuState::Active || m_uu == UuState::Draining)
    return SessionNotice::UuActive;
  if (m_uu == UuState::Unknown)
    return SessionNotice::UuUnknown;
  return SessionNotice::Watching;
}

bool SessionPolicy::watching() const
{
  return m_isHost && (m_startOnUnlock || m_yieldToUu);
}

}
