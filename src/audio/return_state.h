// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Playing the sound of a controlled computer on the controller: the switch and the states shown for it.
#pragma once

#include <QString>

namespace deskskim {

// On the controlled computer, off unless the user turns it on. Omarchy passes the same choice in the environment.
inline const auto kReturnAudio = QStringLiteral("deskskimProduct/returnAudio");
inline constexpr char returnAudioVariable[] = "DESKSKIM_RETURN_AUDIO"; // "1" or "0", goes before the setting

// deskskim-audio-sender prints "DeskSkim event: return-<name>" whenever the state changes and keeps the name in the
// file given by this variable, if there is one. With the switch off nothing runs and neither is written.
inline constexpr char returnStateVariable[] = "DESKSKIM_RETURN_STATE";

inline QString returnStatePath(const QString &settingsFile)
{
  return settingsFile + QStringLiteral(".return-state");
}

// Next to it, once the system has let this version of DeskSkim capture the sound of this computer, see
// ReturnTap::trial(). Without it nothing is captured and the state is no-permission.
inline QString returnAllowedPath(const QString &statePath)
{
  return statePath.isEmpty() ? QString() : statePath + QStringLiteral(".allowed");
}

enum class ReturnState {
  Connecting,
  Standby,              // connected; nothing is captured and nothing is muted
  Playing,              // this computer is heard on the controller
  ControllerTooOld,     // the version there does not know about this
  ControllerCannotPlay, // it does, but not on that system
  Unsupported,          // this system cannot capture its own sound
  NoPermission,         // the user has not allowed it in the system settings
  Failed,
  Disconnected,
};

inline QString returnStateName(ReturnState state)
{
  switch (state) {
  case ReturnState::Connecting: return QStringLiteral("connecting");
  case ReturnState::Standby: return QStringLiteral("standby");
  case ReturnState::Playing: return QStringLiteral("playing");
  case ReturnState::ControllerTooOld: return QStringLiteral("controller-too-old");
  case ReturnState::ControllerCannotPlay: return QStringLiteral("controller-cannot-play");
  case ReturnState::Unsupported: return QStringLiteral("unsupported");
  case ReturnState::NoPermission: return QStringLiteral("no-permission");
  case ReturnState::Failed: return QStringLiteral("failed");
  case ReturnState::Disconnected: return QStringLiteral("disconnected");
  }
  return {};
}

// How deskskim-audio-sender ends. Nobody starts it again before the next input session.
enum ReturnExit : int {
  ReturnExitNormal = 0,
  ReturnExitUsage = 2,
  ReturnExitRefused = 3, // wrong identity, or not the partner of a live input session
  ReturnExitLost = 4,
  ReturnExitControllerTooOld = 5,
  ReturnExitControllerCannotPlay = 6,
  ReturnExitUnsupported = 7,
};

}
