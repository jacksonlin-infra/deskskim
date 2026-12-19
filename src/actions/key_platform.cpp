// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "net/KeyAction.h"

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <imm.h>
#include <vector>
#elif defined(Q_OS_MAC)
#include <Carbon/Carbon.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hidsystem/IOHIDLib.h>
#include <IOKit/hidsystem/IOLLEvent.h>
#include <QCoreApplication>
#include <QTimer>
#include <os/log.h>
#elif defined(Q_OS_LINUX)
#include <QDir>
#include <QProcess>
#include <QProcessEnvironment>
#endif

namespace deskskim {
namespace {
#if defined(Q_OS_LINUX)
bool startDesktopCommand(const QString &program, const QString &argument)
{
  QProcess process;
  process.setProgram(program);
  process.setArguments({argument});
  const auto runtime = qEnvironmentVariable("DESKSKIM_DESKTOP_RUNTIME_DIR");
  if (!runtime.isEmpty()) {
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("XDG_RUNTIME_DIR"), runtime);
    process.setProcessEnvironment(environment);
  }
  return process.startDetached();
}
#elif defined(Q_OS_MAC)
bool selectEnabledInputSource(CFStringRef id)
{
  const void *keys[] = {kTISPropertyInputSourceID};
  const void *values[] = {id};
  const auto filter = CFDictionaryCreate(nullptr, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                                          &kCFTypeDictionaryValueCallBacks);
  const auto sources = TISCreateInputSourceList(filter, false);
  CFRelease(filter);
  if (!sources)
    return false;
  const bool selected = CFArrayGetCount(sources) != 0 &&
      TISSelectInputSource(static_cast<TISInputSourceRef>(const_cast<void *>(CFArrayGetValueAtIndex(sources, 0)))) == noErr;
  CFRelease(sources);
  return selected;
}

bool selectInputSource()
{
  const auto current = TISCopyCurrentKeyboardInputSource();
  if (!current)
    return false;
  const auto id = static_cast<CFStringRef>(TISGetInputSourceProperty(current, kTISPropertyInputSourceID));
  const auto pinyin = CFSTR("com.apple.inputmethod.SCIM.ITABC");
  const auto doubaoPinyin = CFSTR("com.bytedance.inputmethod.doubaoime.pinyin");
  static CFStringRef lastChinese = nullptr;
  const bool isDoubao = id && CFEqual(id, doubaoPinyin);
  const bool chinese = isDoubao || (id && CFEqual(id, pinyin));
  if (chinese)
    lastChinese = isDoubao ? doubaoPinyin : pinyin;
  CFRelease(current);

  if (chinese)
    return selectEnabledInputSource(CFSTR("com.apple.keylayout.ABC"));
  return (lastChinese && selectEnabledInputSource(lastChinese)) ||
         (qEnvironmentVariableIntValue("DESKSKIM_ENABLE_DOUBAO_RIGHT_CONTROL") == 1 &&
          selectEnabledInputSource(doubaoPinyin)) ||
         selectEnabledInputSource(pinyin) || selectEnabledInputSource(doubaoPinyin);
}

bool controlEdge(bool down)
{
  auto flags = CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState);
  flags &= ~CGEventFlags(NX_DEVICERCTLKEYMASK);
  if (down)
    flags |= kCGEventFlagMaskControl | NX_DEVICERCTLKEYMASK;
  else if (!(flags & NX_DEVICELCTLKEYMASK))
    flags &= ~kCGEventFlagMaskControl;

  // Post modifier changes through the same HID service as shared keyboard
  // events so the input method also sees the held modifier state.
  const auto service = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching(kIOHIDSystemClass));
  if (service) {
    io_connect_t driver = IO_OBJECT_NULL;
    const auto opened = IOServiceOpen(service, mach_task_self(), kIOHIDParamConnectType, &driver);
    IOObjectRelease(service);
    if (opened == KERN_SUCCESS) {
      NXEventData data{};
      data.key.keyCode = kVK_RightControl;
      const auto posted = IOHIDPostEvent(driver, NX_FLAGSCHANGED, {0, 0}, &data, kNXEventDataVersion,
                                         static_cast<IOOptionBits>(flags), true);
      IOServiceClose(driver);
      if (posted == KERN_SUCCESS) {
        os_log(OS_LOG_DEFAULT, "DeskSkim listening right Control %{public}s via HID", down ? "pressed" : "released");
        return true;
      }
    }
  }

  if (!CGPreflightPostEventAccess())
    return false;
  const auto source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
  if (!source)
    return false;
  const auto event = CGEventCreateKeyboardEvent(source, kVK_RightControl, down);
  CFRelease(source);
  if (!event)
    return false;
  CGEventSetType(event, kCGEventFlagsChanged);
  CGEventSetFlags(event, flags);
  CGEventPost(kCGHIDEventTap, event);
  CFRelease(event);
  os_log(OS_LOG_DEFAULT, "DeskSkim listening right Control %{public}s via Quartz", down ? "pressed" : "released");
  return true;
}

bool listeningControl(KeyAction action)
{
  static quint64 generation = 0;
  static bool pressed = false;
  const auto current = ++generation;
  if (pressed) {
    if (!controlEdge(false))
      return false;
    pressed = false;
  }
  if (action == KeyAction::VoiceStop)
    return true;

  auto *app = QCoreApplication::instance();
  if (!app || !controlEdge(true))
    return false;
  pressed = true;
  if (action == KeyAction::VoiceTap) {
    QTimer::singleShot(60, app, [current] {
      if (current == generation && controlEdge(false))
        pressed = false;
    });
  }
  return true;
}
#elif defined(Q_OS_WIN)
bool selectInputSource()
{
  const auto foreground = GetForegroundWindow();
  const auto thread = GetWindowThreadProcessId(foreground, nullptr);
  if (!thread)
    return false;

  const auto language = [](HKL layout) { return PRIMARYLANGID(LOWORD(reinterpret_cast<ULONG_PTR>(layout))); };
  const auto current = GetKeyboardLayout(thread);
  const auto targetLanguage = language(current) == LANG_CHINESE ? LANG_ENGLISH : LANG_CHINESE;
  const auto capacity = GetKeyboardLayoutList(0, nullptr);
  if (capacity > 0) {
    std::vector<HKL> layouts(capacity);
    const auto count = GetKeyboardLayoutList(capacity, layouts.data());
    for (int i = 0; i < count; ++i) {
      if (language(layouts[i]) != targetLanguage)
        continue;
      GUITHREADINFO gui{sizeof(GUITHREADINFO)};
      const auto target = GetGUIThreadInfo(thread, &gui) && gui.hwndFocus ? gui.hwndFocus : foreground;
      return PostMessageW(target, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(layouts[i])) ||
             (target != foreground &&
              PostMessageW(foreground, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(layouts[i])));
    }
  }

  if (language(current) != LANG_CHINESE || !ImmIsIME(current))
    return false;
  // With only a Chinese IME installed, switch its internal mode with Shift.
  INPUT shift[2]{};
  shift[0].type = shift[1].type = INPUT_KEYBOARD;
  shift[0].ki.wVk = shift[1].ki.wVk = VK_LSHIFT;
  shift[1].ki.dwFlags = KEYEVENTF_KEYUP;
  return SendInput(2, shift, sizeof(INPUT)) == 2;
}

bool controlEdge(bool down)
{
  INPUT input{};
  input.type = INPUT_KEYBOARD;
  input.ki.wVk = VK_RCONTROL;
  input.ki.dwFlags = KEYEVENTF_EXTENDEDKEY | (down ? 0 : KEYEVENTF_KEYUP);
  return SendInput(1, &input, sizeof(input)) == 1;
}

bool listeningControl(KeyAction action)
{
  static bool pressed = false;
  if (pressed) {
    if (!controlEdge(false))
      return false;
    pressed = false;
  }
  if (action == KeyAction::VoiceStop)
    return true;
  if (!controlEdge(true))
    return false;
  pressed = true;
  if (action == KeyAction::VoiceTap)
    pressed = !controlEdge(false);
  return action != KeyAction::VoiceTap || !pressed;
}
#endif
}

quint32 enabledKeyActions()
{
  quint32 capabilities = 0;
  if (qEnvironmentVariableIntValue("DESKSKIM_ENABLE_IME_TOGGLE") == 1)
    capabilities |= keyActionIme;
#ifdef Q_OS_LINUX
  if (qEnvironmentVariableIntValue("DESKSKIM_ENABLE_OMARCHY_DOUBAO") == 1)
    capabilities |= keyActionVoice;
#else
  if (qEnvironmentVariableIntValue("DESKSKIM_ENABLE_DOUBAO_RIGHT_CONTROL") == 1)
    capabilities |= keyActionVoice;
#endif
  return capabilities;
}

bool applyDesktopKeyAction(KeyAction action)
{
  if (action == KeyAction::ImeToggle) {
#ifdef Q_OS_LINUX
    return startDesktopCommand(QStringLiteral("/usr/bin/fcitx5-remote"), QStringLiteral("-t"));
#elif defined(Q_OS_MAC) || defined(Q_OS_WIN)
    return selectInputSource();
#else
    return false;
#endif
  }
#ifdef Q_OS_LINUX
  const auto program = QDir::home().filePath(QStringLiteral(".local/bin/doubao-dictate"));
  if (action == KeyAction::VoiceTap)
    return startDesktopCommand(program, QStringLiteral("toggle"));
  if (action == KeyAction::VoiceStart)
    return startDesktopCommand(program, QStringLiteral("start"));
  if (action == KeyAction::VoiceStop)
    return startDesktopCommand(program, QStringLiteral("stop"));
#elif defined(Q_OS_MAC) || defined(Q_OS_WIN)
  if (action == KeyAction::VoiceTap || action == KeyAction::VoiceStart || action == KeyAction::VoiceStop)
    return listeningControl(action);
#endif
  return false;
}

}
