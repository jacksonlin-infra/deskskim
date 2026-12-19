// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <chrono>
#include <optional>

namespace deskskim {

enum class SessionAction { None, StartSharing, StopSharing };
enum class SessionNotice { Disabled, Unsupported, Watching, LocalUnlock, RemoteUnlock, UuActive, UuIdle, UuUnknown };
enum class UuState { Unknown, Idle, Active, Draining };
enum class UnlockOrigin { Console, Remote, Unknown };

UuState classifyUuTransport(int udpEndpoints, int nonLoopbackListeners, std::optional<bool> virtualPrimary);

class UuTransportState
{
public:
  using Clock = std::chrono::steady_clock;

  UuState observe(int udpEndpoints, int nonLoopbackListeners, std::optional<bool> virtualPrimary,
                  Clock::time_point now = Clock::now());

private:
  bool m_wasActive = false;
  std::optional<Clock::time_point> m_standbySince;
};

struct SessionDecision
{
  SessionAction action = SessionAction::None;
  SessionNotice notice = SessionNotice::Disabled;
};

class SessionPolicy
{
public:
  SessionDecision configure(bool isHost, bool startOnUnlock, bool yieldToUu);
  SessionDecision observeUu(UuState state);
  SessionDecision unlocked(UnlockOrigin origin, bool allowAfterDrain = false);
  void cancelPendingUnlock() { m_resumeAfterDrain = false; }
  bool automaticStartAllowed() const;
  SessionNotice notice() const;
  bool watching() const;

private:
  UuState m_uu = UuState::Unknown;
  bool m_isHost = false;
  bool m_startOnUnlock = false;
  bool m_yieldToUu = false;
  bool m_uuWasActive = false;
  bool m_resumeAfterDrain = false;
};

}
