// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "SessionPolicy.h"

#include <cstdlib>
#include <iostream>

namespace {
void require(bool result, const char *message)
{
  if (!result) {
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}
}

int main()
{
  using namespace deskskim;
  require(classifyUuTransport(1, 0, false) == UuState::Idle, "one UDP endpoint and a physical display are local");
  require(classifyUuTransport(4, 0, false) == UuState::Idle, "small background UDP fluctuations are local");
  require(classifyUuTransport(4, 3, false) == UuState::Active, "direct remote sessions have external listeners");
  require(classifyUuTransport(154, 3, false) == UuState::Active, "high-volume remote session is detected");
  require(classifyUuTransport(10, 0, false) == UuState::Active, "media threshold detects sessions without listeners");
  require(classifyUuTransport(1, 0, true) == UuState::Active, "UU virtual primary indicates remote activity");
  require(classifyUuTransport(-1, 0, false) == UuState::Unknown, "failed table read cannot confirm idle");
  require(classifyUuTransport(1, 0, std::nullopt) == UuState::Unknown, "missing primary display cannot confirm idle");
  require(classifyUuTransport(1, 1, std::nullopt) == UuState::Active, "external listener still detects UU during display changes");

  using namespace std::chrono_literals;
  const auto start = UuTransportState::Clock::time_point{};
  UuTransportState transport;
  require(transport.observe(1, 0, false, start) == UuState::Unknown, "initial standby must settle");
  require(transport.observe(1, 0, false, start + 3s) == UuState::Idle, "initial standby confirms");
  require(transport.observe(154, 3, false, start + 15s) == UuState::Active, "observed high-volume UU session starts");
  require(transport.observe(4, 3, false, start + 25s) == UuState::Active, "listeners also detect low-volume sessions");
  require(transport.observe(1, 0, false, start + 30s) == UuState::Draining, "standby starts the disconnect grace");
  require(transport.observe(2, 0, false, start + 32s) == UuState::Draining, "low background UDP persists during drain");
  require(transport.observe(2, 0, false, start + 33s) == UuState::Idle, "standby resumes after three seconds");
  require(transport.observe(4, 0, false, start + 64s) == UuState::Idle, "background activity does not re-trigger yield");
  require(transport.observe(4, 2, false, start + 65s) == UuState::Active, "new session immediately yields");
  require(transport.observe(1, 0, false, start + 66s) == UuState::Draining, "brief disconnect starts a grace period");
  require(transport.observe(4, 2, false, start + 68s) == UuState::Active, "a returning session cancels standby");
  require(transport.observe(1, 0, false, start + 88s) == UuState::Draining, "the final disconnect starts a fresh grace period");
  require(transport.observe(1, 0, false, start + 91s) == UuState::Idle, "standby confirms after the final disconnect");
  SessionPolicy policy;
  require(policy.automaticStartAllowed(), "default does not restrict app startup");
  require(policy.unlocked(UnlockOrigin::Console).action == SessionAction::None, "default ignores local unlock");

  policy.configure(false, true, true);
  require(policy.observeUu(UuState::Active).action == SessionAction::None, "client is never responsible for sharing");
  require(policy.automaticStartAllowed(), "UU does not restrict client startup");
  require(policy.configure(true, true, true).action == SessionAction::StopSharing, "enabling yield while UU is active stops sharing");
  require(!policy.automaticStartAllowed(), "an active UU session blocks automatic startup");
  require(policy.observeUu(UuState::Active).action == SessionAction::None, "repeated observations do not stop again");
  require(policy.unlocked(UnlockOrigin::Console).action == SessionAction::None, "UU is prioritized over a console unlock");
  require(policy.observeUu(UuState::Unknown).action == SessionAction::None, "observer failure does not replay stop");
  require(!policy.automaticStartAllowed(), "observer failure keeps automatic startup paused");
  require(policy.unlocked(UnlockOrigin::Console).action == SessionAction::None, "unverified UU does not allow auto start");
  require(policy.observeUu(UuState::Active).action == SessionAction::None, "regaining the same UU observation preserves manual sharing");
  require(policy.observeUu(UuState::Draining).action == SessionAction::None, "UU drain preserves manual sharing");
  require(policy.observeUu(UuState::Idle).notice == SessionNotice::UuIdle, "confirmed UU disconnect is shown");
  require(policy.automaticStartAllowed(), "confirmed standby permits automatic startup");
  require(policy.observeUu(UuState::Idle).action == SessionAction::None, "UU disconnect alone does not start sharing");
  require(policy.unlocked(UnlockOrigin::Unknown).action == SessionAction::None, "unknown unlock does not start sharing");
  require(policy.unlocked(UnlockOrigin::Remote).action == SessionAction::None, "RDP does not start sharing");
  require(policy.unlocked(UnlockOrigin::Console).action == SessionAction::StartSharing, "confirmed local unlock starts sharing");
  require(policy.observeUu(UuState::Active).action == SessionAction::StopSharing, "UU starts after an existing local session");

  policy.configure(true, true, false);
  require(policy.automaticStartAllowed(), "disabling yield removes the app startup restriction");
  require(policy.unlocked(UnlockOrigin::Console).action == SessionAction::None, "known active UU is not a local unlock");
  policy.observeUu(UuState::Idle);
  require(policy.unlocked(UnlockOrigin::Console).action == SessionAction::StartSharing, "unlock and yield are independent options");
  policy.configure(true, false, true);
  require(policy.unlocked(UnlockOrigin::Console).action == SessionAction::None, "yield-only does not enable auto start");
  require(policy.observeUu(UuState::Active).action == SessionAction::StopSharing, "yield-only still stops active sharing");

  SessionPolicy resume;
  resume.configure(true, true, true);
  resume.observeUu(UuState::Active);
  require(resume.unlocked(UnlockOrigin::Console, true).action == SessionAction::None, "a UU unlock while active cannot queue a start");
  resume.observeUu(UuState::Draining);
  require(resume.observeUu(UuState::Idle).action == SessionAction::None, "UU disconnect alone never restores sharing");
  resume.observeUu(UuState::Active);
  resume.observeUu(UuState::Draining);
  require(!resume.automaticStartAllowed(), "automatic startup stays blocked until UU standby is confirmed");
  require(resume.unlocked(UnlockOrigin::Console, true).action == SessionAction::None, "local unlock during drain waits");
  require(resume.observeUu(UuState::Idle).action == SessionAction::StartSharing, "confirmed standby completes the local unlock");
  require(resume.observeUu(UuState::Idle).action == SessionAction::None, "the deferred unlock is consumed once");
  for (const auto interruption : {UuState::Active, UuState::Unknown}) {
    resume.observeUu(UuState::Draining);
    resume.unlocked(UnlockOrigin::Console, true);
    resume.observeUu(interruption);
    require(resume.observeUu(UuState::Idle).action == SessionAction::None, "reconnect or failed observation cancels a queued unlock");
  }
  resume.observeUu(UuState::Draining);
  resume.unlocked(UnlockOrigin::Console, true);
  resume.cancelPendingUnlock();
  require(resume.observeUu(UuState::Idle).action == SessionAction::None, "relock or timeout cancels a queued unlock");
  resume.observeUu(UuState::Draining);
  resume.unlocked(UnlockOrigin::Remote, true);
  require(resume.observeUu(UuState::Idle).action == SessionAction::None, "RDP unlock never queues a start");
  std::cout << "SessionPolicy passed\n";
}
