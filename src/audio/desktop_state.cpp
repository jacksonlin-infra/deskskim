// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "desktop_state.h"

#include <QTimer>

#ifdef Q_OS_MAC
#include <CoreGraphics/CoreGraphics.h>
#elif defined(Q_OS_WIN)
#include "capture_win.h"
#elif defined(Q_OS_LINUX)
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#endif

namespace deskskim {
using namespace std::chrono_literals;

struct AudioDesktopState::State
{
  QTimer timer;
  AudioTime validUntil{};
  bool unlocked = false;

  State()
  {
#ifdef Q_OS_LINUX
    gnome = qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(':').contains(QStringLiteral("GNOME"), Qt::CaseInsensitive);
    if (!gnome) {
      const auto display = qEnvironmentVariable("WAYLAND_DISPLAY");
      // The Omarchy launcher isolates XDG_RUNTIME_DIR and passes an absolute display socket.
      const auto runtime = QDir::isAbsolutePath(display) ? QFileInfo(display).absolutePath()
                                                        : qEnvironmentVariable("XDG_RUNTIME_DIR");
      const auto instance = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
      if (!QDir::isAbsolutePath(runtime) || instance.isEmpty() || instance.contains('/') ||
          instance == "." || instance == "..")
        return;
      path = QDir(runtime).filePath("hypr/" + instance + "/.socket.sock");
      socket.setReadBufferSize(16);
      QObject::connect(&socket, &QLocalSocket::connected, [&] { socket.write("/locked"); });
      QObject::connect(&socket, &QLocalSocket::readyRead, [&] {
        reply.append(socket.readAll());
        const auto answer = reply.trimmed();
        if (answer == "true" || answer == "false" || reply.size() >= 16 || reply.endsWith('\n')) {
          unlocked = answer == "false";
          validUntil = std::chrono::steady_clock::now() + 250ms;
          socket.abort();
        }
      });
    }
#endif
    QObject::connect(&timer, &QTimer::timeout, [&] { refresh(); });
    timer.setTimerType(Qt::PreciseTimer);
    timer.start(100ms);
    refresh();
  }

  void refresh()
  {
#ifdef Q_OS_MAC
    unlocked = false;
    if (const auto info = CGSessionCopyCurrentDictionary()) {
      const auto value = [info](CFStringRef key) { return CFDictionaryGetValue(info, key); };
      unlocked = value(kCGSessionOnConsoleKey) == kCFBooleanTrue &&
                 value(kCGSessionLoginDoneKey) == kCFBooleanTrue &&
                 value(CFSTR("CGSSessionScreenIsLocked")) != kCFBooleanTrue;
      CFRelease(info);
    }
    validUntil = std::chrono::steady_clock::now() + 250ms;
#elif defined(Q_OS_WIN)
    unlocked = WinCapture::interactiveDesktop();
    validUntil = std::chrono::steady_clock::now() + 250ms;
#elif defined(Q_OS_LINUX)
    if (gnome) {
      if (queryPending)
        return;
      const auto request = QDBusMessage::createMethodCall(QStringLiteral("org.gnome.ScreenSaver"),
          QStringLiteral("/org/gnome/ScreenSaver"), QStringLiteral("org.gnome.ScreenSaver"), QStringLiteral("GetActive"));
      auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(request, 180), &timer);
      queryPending = true;
      QObject::connect(watcher, &QDBusPendingCallWatcher::finished, &timer, [this, watcher] {
        const QDBusPendingReply<bool> reply = *watcher;
        watcher->deleteLater();
        queryPending = false;
        unlocked = !reply.isError() && !reply.value();
        validUntil = std::chrono::steady_clock::now() + 250ms;
      });
      return;
    }
    socket.abort();
    reply.clear();
    socket.connectToServer(path);
#endif
  }

#ifdef Q_OS_LINUX
  QLocalSocket socket;
  QByteArray reply;
  QString path;
  bool gnome = false;
  bool queryPending = false;
#endif
};

AudioDesktopState::AudioDesktopState() : m_state(std::make_unique<State>()) {}
AudioDesktopState::~AudioDesktopState() = default;

bool AudioDesktopState::available(AudioTime now) const
{
  return m_state->unlocked && now < m_state->validUntil;
}

}
