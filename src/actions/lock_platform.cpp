// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "net/LockAction.h"

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wtsapi32.h>
#elif defined(Q_OS_MAC)
#include <Carbon/Carbon.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#elif defined(Q_OS_LINUX)
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#endif

namespace deskskim {

#ifdef Q_OS_LINUX
namespace {
QProcessEnvironment graphicalEnvironment()
{
  auto env = QProcessEnvironment::systemEnvironment();
  const auto display = env.value("WAYLAND_DISPLAY");
  if (QDir::isAbsolutePath(display)) {
    env.insert("XDG_RUNTIME_DIR", QFileInfo(display).absolutePath());
    env.insert("WAYLAND_DISPLAY", QFileInfo(display).fileName());
  }
  if (!env.contains("OMARCHY_PATH"))
    env.insert("OMARCHY_PATH", "/usr/share/omarchy");
  return env;
}
}
#endif

std::optional<bool> desktopLocked()
{
#ifdef Q_OS_WIN
  wchar_t *buffer = nullptr;
  DWORD bytes = 0;
  if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, &buffer, &bytes))
    return {};
  std::optional<bool> locked;
  if (buffer && bytes >= sizeof(WTSINFOEXW)) {
    const auto &info = *reinterpret_cast<const WTSINFOEXW *>(buffer);
    if (info.Level == 1) {
      const auto flags = info.Data.WTSInfoExLevel1.SessionFlags;
      if (flags == WTS_SESSIONSTATE_LOCK || flags == WTS_SESSIONSTATE_UNLOCK)
        locked = flags == WTS_SESSIONSTATE_LOCK;
    }
  }
  WTSFreeMemory(buffer);
  return locked;
#elif defined(Q_OS_MAC)
  const auto state = CGSessionCopyCurrentDictionary();
  if (!state)
    return {};
  const bool locked = CFDictionaryGetValue(state, CFSTR("CGSSessionScreenIsLocked")) == kCFBooleanTrue;
  CFRelease(state);
  return locked;
#elif defined(Q_OS_LINUX)
  if (qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE"))
    return {};
  QProcess query;
  query.setProcessEnvironment(graphicalEnvironment());
  query.start(QStringLiteral("/usr/bin/hyprctl"), {QStringLiteral("locked")});
  if (!query.waitForFinished(80) || query.exitStatus() != QProcess::NormalExit || query.exitCode() != 0)
    return {};
  const auto answer = query.readAllStandardOutput().trimmed();
  return answer == "true" || answer == "false" ? std::optional{answer == "true"} : std::nullopt;
#else
  return {};
#endif
}

bool requestDesktopLock()
{
#ifdef Q_OS_WIN
  return LockWorkStation() != FALSE;
#elif defined(Q_OS_MAC)
  if (desktopLocked().value_or(false))
    return true;
  if (!CGPreflightPostEventAccess())
    return false;
  const auto press = CGEventCreateKeyboardEvent(nullptr, kVK_ANSI_Q, true);
  const auto release = CGEventCreateKeyboardEvent(nullptr, kVK_ANSI_Q, false);
  if (press && release) {
    CGEventSetFlags(press, kCGEventFlagMaskControl | kCGEventFlagMaskCommand);
    CGEventSetFlags(release, kCGEventFlagMaskControl | kCGEventFlagMaskCommand);
    CGEventPost(kCGHIDEventTap, press);
    CGEventPost(kCGHIDEventTap, release);
  }
  if (press)
    CFRelease(press);
  if (release)
    CFRelease(release);
  return press && release;
#elif defined(Q_OS_LINUX)
  const auto display = qEnvironmentVariable("WAYLAND_DISPLAY");
  if (display.isEmpty() || qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE"))
    return false;
  QProcess locker;
  locker.setProcessEnvironment(graphicalEnvironment());
  locker.setProgram(QStringLiteral("/usr/bin/omarchy-shell"));
  locker.setArguments({QStringLiteral("lock"), QStringLiteral("lock")});
  return locker.startDetached();
#else
  return false;
#endif
}

bool requestDisplayOn()
{
#ifdef Q_OS_WIN
  return SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) != 0;
#elif defined(Q_OS_MAC)
  // The same assertion is used again, so that repeated requests do not pile up.
  static IOPMAssertionID activity = kIOPMNullAssertionID;
  return IOPMAssertionDeclareUserActivity(CFSTR("DeskSkim controller asked for the display"), kIOPMUserActiveLocal,
                                          &activity) == kIOReturnSuccess;
#elif defined(Q_OS_LINUX)
  // GNOME offers nothing for this: its screen saver call also unlocks, and the one that resets the idle time is for tests.
  if (qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE"))
    return false;
  // Hyprland with a Lua configuration takes the first form, older versions the second one.
  for (const auto &arguments : {QStringList{QStringLiteral("dispatch"), QStringLiteral("hl.dsp.dpms({action=\"on\"})")},
                                QStringList{QStringLiteral("dispatch"), QStringLiteral("dpms"), QStringLiteral("on")}}) {
    QProcess request;
    request.setProcessEnvironment(graphicalEnvironment());
    request.start(QStringLiteral("/usr/bin/hyprctl"), arguments);
    // An old version answers an unknown dispatcher with text, not always with an exit code.
    if (request.waitForFinished(500) && request.exitStatus() == QProcess::NormalExit && request.exitCode() == 0 &&
        request.readAllStandardOutput().trimmed() == "ok")
      return true;
  }
  return false;
#else
  return false;
#endif
}

}
