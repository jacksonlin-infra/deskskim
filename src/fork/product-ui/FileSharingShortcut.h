// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QShortcut>

#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
#elif defined(Q_OS_MACOS)
#include <Carbon/Carbon.h>
#endif

class FileSharingShortcut final : public QShortcut
#ifdef Q_OS_WIN
    , private QAbstractNativeEventFilter
#endif
{
public:
  enum class Result { Applied, Invalid, Unavailable };

  explicit FileSharingShortcut(QWidget *window);
  ~FileSharingShortcut() override;
  Result setSequence(const QKeySequence &sequence);

private:
#ifdef Q_OS_WIN
  bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;
  quintptr m_nativeWindow = 0;
  int m_nativeId = 0;
#elif defined(Q_OS_MACOS)
  static OSStatus hotkeyPressed(EventHandlerCallRef handler, EventRef event, void *context);
  EventHandlerRef m_eventHandler = nullptr;
  EventHotKeyRef m_nativeShortcut = nullptr;
  UInt32 m_nativeId = 0;
#elif defined(Q_OS_LINUX)
  bool m_gnome = false;
#endif
  QKeySequence m_sequence;
};
