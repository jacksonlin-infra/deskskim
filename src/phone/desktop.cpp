// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "desktop.h"

#include "net/LockAction.h"

#ifdef Q_OS_LINUX
#include <QProcess>
#endif

namespace deskskim::phone {
bool desktopIsLocked()
{
  if (const auto locked = desktopLocked())
    return *locked;
#ifdef Q_OS_LINUX
  // desktopLocked() answers for Hyprland. Other desktops, GNOME included, tell logind.
  QProcess login;
  login.start(QStringLiteral("/usr/bin/loginctl"),
              {"show-session", "--no-pager", "--property=Active", "--property=Type", "--property=LockedHint", "auto"});
  if (login.waitForFinished(300) && login.exitStatus() == QProcess::NormalExit && login.exitCode() == 0) {
    const auto values = login.readAllStandardOutput().split('\n');
    if (values.contains("Type=wayland") || values.contains("Type=x11"))
      return values.contains("LockedHint=yes") || values.contains("Active=no");
  }
#endif
  return false;
}
} // namespace deskskim::phone
