// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "FileSharingShortcut.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QWidget>

#ifdef Q_OS_LINUX
#include "GnomeFileSharingShortcut.h"
#endif

#ifdef Q_OS_WIN
#include <windows.h>

namespace {
constexpr int firstId = 0x534b;
constexpr int secondId = 0x534c;

UINT virtualKey(QKeyCombination combination, UINT &modifiers)
{
  const auto key = combination.key();
  if (combination.keyboardModifiers().testFlag(Qt::KeypadModifier)) {
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
      return VK_NUMPAD0 + key - Qt::Key_0;
    switch (key) {
    case Qt::Key_Plus: return VK_ADD;
    case Qt::Key_Minus: return VK_SUBTRACT;
    case Qt::Key_Asterisk: return VK_MULTIPLY;
    case Qt::Key_Slash: return VK_DIVIDE;
    case Qt::Key_Period: return VK_DECIMAL;
    default: break;
    }
  }

  if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9))
    return key;
  if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
    return VK_F1 + key - Qt::Key_F1;
  if (key >= Qt::Key_Space && key <= 0xffff) {
    const auto mapped = VkKeyScanW(static_cast<WCHAR>(key));
    if (mapped == -1 || (HIBYTE(mapped) & ~1))
      return 0;
    if (HIBYTE(mapped) & 1)
      modifiers |= MOD_SHIFT;
    return LOBYTE(mapped);
  }

  switch (key) {
  case Qt::Key_Tab: return VK_TAB;
  case Qt::Key_Backtab:
    modifiers |= MOD_SHIFT;
    return VK_TAB;
  case Qt::Key_Return:
  case Qt::Key_Enter: return VK_RETURN;
  case Qt::Key_Backspace: return VK_BACK;
  case Qt::Key_Escape: return VK_ESCAPE;
  case Qt::Key_Insert: return VK_INSERT;
  case Qt::Key_Delete: return VK_DELETE;
  case Qt::Key_Home: return VK_HOME;
  case Qt::Key_End: return VK_END;
  case Qt::Key_PageUp: return VK_PRIOR;
  case Qt::Key_PageDown: return VK_NEXT;
  case Qt::Key_Left: return VK_LEFT;
  case Qt::Key_Up: return VK_UP;
  case Qt::Key_Right: return VK_RIGHT;
  case Qt::Key_Down: return VK_DOWN;
  default: return 0;
  }
}
} // namespace
#elif defined(Q_OS_MACOS)
#include <array>
#include <optional>

namespace {
constexpr OSType shortcutSignature = 0x44534b46; // DSKF

std::optional<UInt32> macKeyCode(Qt::Key key)
{
  static constexpr std::array functionKeys{
    kVK_F1, kVK_F2, kVK_F3, kVK_F4, kVK_F5, kVK_F6, kVK_F7, kVK_F8, kVK_F9, kVK_F10,
    kVK_F11, kVK_F12, kVK_F13, kVK_F14, kVK_F15, kVK_F16, kVK_F17, kVK_F18, kVK_F19, kVK_F20
  };
  if (key >= Qt::Key_F1 && key < Qt::Key_F1 + static_cast<int>(functionKeys.size()))
    return functionKeys[key - Qt::Key_F1];
  switch (key) {
  case Qt::Key_Tab:
  case Qt::Key_Backtab: return kVK_Tab;
  case Qt::Key_Return: return kVK_Return;
  case Qt::Key_Enter: return kVK_ANSI_KeypadEnter;
  case Qt::Key_Backspace: return kVK_Delete;
  case Qt::Key_Delete: return kVK_ForwardDelete;
  case Qt::Key_Escape: return kVK_Escape;
  case Qt::Key_Home: return kVK_Home;
  case Qt::Key_End: return kVK_End;
  case Qt::Key_PageUp: return kVK_PageUp;
  case Qt::Key_PageDown: return kVK_PageDown;
  case Qt::Key_Left: return kVK_LeftArrow;
  case Qt::Key_Up: return kVK_UpArrow;
  case Qt::Key_Right: return kVK_RightArrow;
  case Qt::Key_Down: return kVK_DownArrow;
  default: break;
  }
  if (key < Qt::Key_Space || key > 0xffff)
    return {};
  const auto inputSource = TISCopyCurrentASCIICapableKeyboardLayoutInputSource();
  if (!inputSource)
    return {};
  const auto layout = static_cast<CFDataRef>(TISGetInputSourceProperty(inputSource, kTISPropertyUnicodeKeyLayoutData));
  std::optional<UInt32> result;
  if (layout) {
    const auto unicodeLayout = reinterpret_cast<const UCKeyboardLayout *>(CFDataGetBytePtr(layout));
    for (UInt16 code = 0; code < 128; ++code) {
      UInt32 deadKey = 0;
      UniChar characters[4];
      UniCharCount count = 0;
      if (UCKeyTranslate(unicodeLayout, code, kUCKeyActionDown, 0, LMGetKbdType(), kUCKeyTranslateNoDeadKeysMask,
                         &deadKey, std::size(characters), &count, characters) == noErr &&
          count == 1 && QChar(characters[0]).toUpper().unicode() == key) {
        result = code;
        break;
      }
    }
  }
  CFRelease(inputSource);
  return result;
}
} // namespace
#endif

FileSharingShortcut::FileSharingShortcut(QWidget *window) : QShortcut(window)
{
  setAutoRepeat(false);
#ifdef Q_OS_WIN
  QCoreApplication::instance()->installNativeEventFilter(this);
#elif defined(Q_OS_MACOS)
  if (QGuiApplication::platformName() == QStringLiteral("cocoa")) {
    const EventTypeSpec type{kEventClassKeyboard, kEventHotKeyPressed};
    InstallApplicationEventHandler(hotkeyPressed, 1, &type, this, &m_eventHandler);
  }
#elif defined(Q_OS_LINUX)
  m_gnome = QGuiApplication::platformName() != QStringLiteral("offscreen") &&
            deskskim::product::GnomeFileSharingShortcut::supported();
#endif
}

FileSharingShortcut::~FileSharingShortcut()
{
#ifdef Q_OS_WIN
  if (m_nativeId)
    UnregisterHotKey(reinterpret_cast<HWND>(m_nativeWindow), m_nativeId);
  QCoreApplication::instance()->removeNativeEventFilter(this);
#elif defined(Q_OS_MACOS)
  if (m_nativeShortcut)
    UnregisterEventHotKey(m_nativeShortcut);
  if (m_eventHandler)
    RemoveEventHandler(m_eventHandler);
#elif defined(Q_OS_LINUX)
  if (m_gnome && !m_sequence.isEmpty())
    deskskim::product::GnomeFileSharingShortcut::setSequence({});
#endif
}

FileSharingShortcut::Result FileSharingShortcut::setSequence(const QKeySequence &sequence)
{
  if (sequence == m_sequence)
    return Result::Applied;
  if (!sequence.isEmpty()) {
    const auto chord = sequence[0];
    const auto modifiers = chord.keyboardModifiers();
    if (sequence.count() != 1 || !(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
      return Result::Invalid;
  }

#ifdef Q_OS_WIN
  if (QGuiApplication::platformName() == QStringLiteral("windows")) {
    if (!m_nativeWindow)
      m_nativeWindow = static_cast<QWidget *>(parent())->winId();
    const auto window = reinterpret_cast<HWND>(m_nativeWindow);
    int newId = 0;
    if (!sequence.isEmpty()) {
      const auto chord = sequence[0];
      const auto mods = chord.keyboardModifiers();
      UINT modifiers = MOD_NOREPEAT |
                       (mods.testFlag(Qt::ControlModifier) ? MOD_CONTROL : 0) |
                       (mods.testFlag(Qt::AltModifier) ? MOD_ALT : 0) |
                       (mods.testFlag(Qt::ShiftModifier) ? MOD_SHIFT : 0) |
                       (mods.testFlag(Qt::MetaModifier) ? MOD_WIN : 0);
      const auto key = virtualKey(chord, modifiers);
      if (!key)
        return Result::Invalid;
      newId = m_nativeId == firstId ? secondId : firstId;
      if (!RegisterHotKey(window, newId, modifiers, key))
        return Result::Unavailable;
    }
    if (m_nativeId)
      UnregisterHotKey(window, m_nativeId);
    m_nativeId = newId;
  } else
#elif defined(Q_OS_MACOS)
  if (m_eventHandler) {
    EventHotKeyRef newShortcut = nullptr;
    if (!sequence.isEmpty()) {
      const auto chord = sequence[0];
      const auto key = macKeyCode(chord.key());
      if (!key)
        return Result::Invalid;
      const auto mods = chord.keyboardModifiers();
      const UInt32 modifiers = (mods.testFlag(Qt::ControlModifier) ? cmdKey : 0) |
                               (mods.testFlag(Qt::AltModifier) ? optionKey : 0) |
                               (mods.testFlag(Qt::ShiftModifier) ? shiftKey : 0) |
                               (mods.testFlag(Qt::MetaModifier) ? controlKey : 0);
      const EventHotKeyID id{shortcutSignature, m_nativeId == 1 ? 2u : 1u};
      if (RegisterEventHotKey(*key, modifiers, id, GetApplicationEventTarget(), 0, &newShortcut) != noErr)
        return Result::Unavailable;
      m_nativeId = id.id;
    }
    if (m_nativeShortcut)
      UnregisterEventHotKey(m_nativeShortcut);
    m_nativeShortcut = newShortcut;
  } else
#elif defined(Q_OS_LINUX)
  if (m_gnome) {
    using GnomeShortcut = deskskim::product::GnomeFileSharingShortcut;
    const auto result = GnomeShortcut::setSequence(sequence);
    if (result == GnomeShortcut::Result::Invalid)
      return Result::Invalid;
    if (result == GnomeShortcut::Result::Unavailable)
      return Result::Unavailable;
  } else
#endif
  {
    setKey(sequence);
  }
  m_sequence = sequence;
  return Result::Applied;
}

#ifdef Q_OS_WIN
bool FileSharingShortcut::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result)
{
  if (eventType != "windows_generic_MSG" || !m_nativeId)
    return false;
  const auto &event = *static_cast<MSG *>(message);
  if (event.hwnd != reinterpret_cast<HWND>(m_nativeWindow) || event.message != WM_HOTKEY ||
      event.wParam != static_cast<WPARAM>(m_nativeId))
    return false;
  if (result)
    *result = 0;
  Q_EMIT activated();
  return true;
}
#elif defined(Q_OS_MACOS)
OSStatus FileSharingShortcut::hotkeyPressed(EventHandlerCallRef, EventRef event, void *context)
{
  auto &self = *static_cast<FileSharingShortcut *>(context);
  EventHotKeyID id{};
  if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(id), nullptr, &id) != noErr ||
      id.signature != shortcutSignature || id.id != self.m_nativeId || !self.m_nativeShortcut)
    return eventNotHandledErr;
  Q_EMIT self.activated();
  return noErr;
}
#endif
