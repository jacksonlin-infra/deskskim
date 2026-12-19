// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "SessionMonitor.h"

#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <type_traits>
#include <utility>

#ifdef Q_OS_WIN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <tlhelp32.h>
#include <wtsapi32.h>
#endif

namespace deskskim {

#ifdef Q_OS_WIN
namespace {

using ServiceHandle = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;
constexpr auto uuServiceName = L"GameViewerService";

QString uuInstallRoot()
{
  return qEnvironmentVariable("ProgramFiles") + "/Netease/GameViewer/";
}

UuState withoutUuWorker()
{
  // Running and stopped service states say nothing about current ownership of
  // the physical desktop. Treat an installed but unobservable endpoint as unknown.
  const ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
  if (!manager)
    return UuState::Unknown;
  const ServiceHandle service(OpenServiceW(manager.get(), uuServiceName, SERVICE_QUERY_STATUS), CloseServiceHandle);
  if (service || GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST)
    return UuState::Unknown;

  for (const auto *variable : {"ProgramFiles", "ProgramFiles(x86)", "ProgramW6432"}) {
    const auto directory = qEnvironmentVariable(variable);
    if (!directory.isEmpty() && QFileInfo::exists(directory + "/Netease/GameViewer/GameViewer.exe"))
      return UuState::Unknown;
  }
  return UuState::Idle;
}

std::optional<DWORD> uuWorker(DWORD session)
{
  WTS_PROCESS_INFOW *processes = nullptr;
  DWORD count = 0;
  if (!WTSEnumerateProcessesW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &processes, &count))
    return std::nullopt;
  std::optional<DWORD> result = 0;
  for (DWORD index = 0; index < count; ++index) {
    const auto &process = processes[index];
    if (process.SessionId != session || !process.pProcessName ||
        _wcsicmp(process.pProcessName, L"GameViewerServer.exe") != 0)
      continue;
    if (*result != 0) {
      result.reset();
      break;
    }
    result = process.ProcessId;
  }
  WTSFreeMemory(processes);
  return result;
}

DWORD parentProcessId(DWORD pid)
{
  const auto processes = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (processes == INVALID_HANDLE_VALUE)
    return 0;
  PROCESSENTRY32W process{};
  process.dwSize = sizeof(process);
  DWORD result = 0;
  for (auto more = Process32FirstW(processes, &process); more; more = Process32NextW(processes, &process)) {
    if (process.th32ProcessID == pid) {
      result = process.th32ParentProcessID;
      break;
    }
  }
  CloseHandle(processes);
  return result;
}

bool matchesUuService(DWORD parent)
{
  if (!parent)
    return false;
  const ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
  if (!manager)
    return false;
  const ServiceHandle service(
      OpenServiceW(manager.get(), uuServiceName, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG), CloseServiceHandle
  );
  if (!service)
    return false;
  SERVICE_STATUS_PROCESS status{};
  DWORD size = 0;
  if (!QueryServiceStatusEx(service.get(), SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE *>(&status), sizeof(status),
                           &size) ||
      status.dwCurrentState != SERVICE_RUNNING || status.dwProcessId != parent)
    return false;

  alignas(QUERY_SERVICE_CONFIGW) std::array<std::byte, 8192> configBuffer;
  auto *config = reinterpret_cast<QUERY_SERVICE_CONFIGW *>(configBuffer.data());
  if (!QueryServiceConfigW(service.get(), config, configBuffer.size(), &size))
    return false;
  const auto command = QString::fromWCharArray(config->lpBinaryPathName).trimmed();
  const auto expected = QStringLiteral("\"%1\" --service")
                            .arg(QDir::toNativeSeparators(uuInstallRoot() + "GameViewerService.exe"));
  return config->dwServiceType == SERVICE_WIN32_OWN_PROCESS &&
         QString::fromWCharArray(config->lpServiceStartName).compare("LocalSystem", Qt::CaseInsensitive) == 0 &&
         command.compare(expected, Qt::CaseInsensitive) == 0;
}

bool matchesUuImage(HANDLE process, const QString &expected)
{
  std::array<wchar_t, 1024> buffer{};
  DWORD size = buffer.size();
  if (!QueryFullProcessImageNameW(process, 0, buffer.data(), &size))
    return false;
  const QFileInfo image(QString::fromWCharArray(buffer.data(), size));
  return image.absoluteFilePath().compare(QFileInfo(expected).absoluteFilePath(), Qt::CaseInsensitive) == 0;
}

bool verifiedUuImage(const QString &path)
{
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
    return false;
  const auto digest = hash.result().toHex();
  return digest == "ad3fbb333cbca798b23722e5030b62dc5249b7b5a4851a3ccb642226f86c9276" || // 4.48.4.6020
         digest == "676f28fa7cbd8b2b916e05ae03b1d1cff91bab23a14ab172c37225a79b51ea7d";   // 4.49.0.6162
}

std::optional<bool> uuVirtualPrimary()
{
  DISPLAY_DEVICEW display{};
  display.cb = sizeof(display);
  for (DWORD index = 0; EnumDisplayDevicesW(nullptr, index, &display, 0); ++index) {
    if ((display.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) &&
        (display.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE))
      return _wcsicmp(display.DeviceString, L"GameViewer Virtual Display Adapter") == 0;
  }
  return std::nullopt;
}

template <class Table, class Read, class Match>
int countEndpoints(Read read, Match match)
{
  ULONG bytes = 0;
  if (read(nullptr, &bytes) != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(DWORD))
    return -1;
  // Tables can grow between calls. Retry once and report unknown on failure.
  for (int attempt = 0; attempt < 2; ++attempt) {
    const auto capacity = bytes;
    const auto storage = std::make_unique_for_overwrite<std::byte[]>(capacity);
    if (const auto result = read(storage.get(), &bytes); result == ERROR_INSUFFICIENT_BUFFER)
      continue;
    else if (result != NO_ERROR)
      return -1;
    const auto *table = reinterpret_cast<const Table *>(storage.get());
    const auto *rows = table->table;
    // Windows returns a trailing array sized by dwNumEntries.
    if (capacity < offsetof(Table, table) ||
        table->dwNumEntries > (capacity - offsetof(Table, table)) / sizeof(*rows))
      return -1;
    return static_cast<int>(std::count_if(rows, rows + table->dwNumEntries, match));
  }
  return -1;
}

class UuTransportMonitor
{
public:
  ~UuTransportMonitor()
  {
    if (m_handle)
      CloseHandle(m_handle);
  }

  UuState read(DWORD session)
  {
    const auto worker = uuWorker(session);
    if (!worker) {
      if (m_pid)
        setWorker(0);
      return UuState::Unknown;
    }
    if (*worker != m_pid || (m_handle && WaitForSingleObject(m_handle, 0) == WAIT_OBJECT_0))
      setWorker(*worker);
    if (!m_pid)
      return withoutUuWorker();
    if (!m_transport)
      return UuState::Unknown;

    const auto pid = m_pid;
    const auto owned = [pid](auto &&row) { return row.dwOwningPid == pid; };
    const auto tcp = [](ULONG family) {
      return [family](void *table, ULONG *size) {
        return GetExtendedTcpTable(table, size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
      };
    };
    const auto udp = [](ULONG family) {
      return [family](void *table, ULONG *size) {
        return GetExtendedUdpTable(table, size, FALSE, family, UDP_TABLE_OWNER_PID, 0);
      };
    };
    const auto tcp4 = countEndpoints<MIB_TCPTABLE_OWNER_PID>(tcp(AF_INET), [&](const auto &row) {
      return owned(row) && row.dwState == MIB_TCP_STATE_LISTEN &&
             !QHostAddress(qFromBigEndian(row.dwLocalAddr)).isLoopback();
    });
    const auto tcp6 = countEndpoints<MIB_TCP6TABLE_OWNER_PID>(tcp(AF_INET6), [&](const auto &row) {
      return owned(row) && row.dwState == MIB_TCP_STATE_LISTEN && !QHostAddress(row.ucLocalAddr).isLoopback();
    });
    const auto udp4 = countEndpoints<MIB_UDPTABLE_OWNER_PID>(udp(AF_INET), owned);
    const auto udp6 = countEndpoints<MIB_UDP6TABLE_OWNER_PID>(udp(AF_INET6), owned);
    const auto listeners = tcp4 < 0 || tcp6 < 0 ? -1 : tcp4 + tcp6;
    const auto udpEndpoints = udp4 < 0 || udp6 < 0 ? -1 : udp4 + udp6;
    return m_transport->observe(udpEndpoints, listeners, uuVirtualPrimary());
  }

private:
  void setWorker(DWORD pid)
  {
    if (m_handle)
      CloseHandle(m_handle);
    m_pid = pid;
    m_handle = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid) : nullptr;
    const auto error = m_handle || !pid ? ERROR_SUCCESS : GetLastError();
    const auto image = uuInstallRoot() + "bin/GameViewerServer.exe";
    // The LocalSystem worker can deny process queries to the desktop GUI. In that
    // case require its parent to be the registered, running UU service.
    const auto identified = m_handle ? matchesUuImage(m_handle, image)
                                     : error == ERROR_ACCESS_DENIED && matchesUuService(parentProcessId(pid));
    m_transport.reset();
    if (identified && verifiedUuImage(image))
      m_transport.emplace();
  }

  DWORD m_pid = 0;
  HANDLE m_handle = nullptr;
  std::optional<UuTransportState> m_transport;
};

UnlockOrigin unlockOrigin(DWORD session)
{
  LPWSTR payload = nullptr;
  DWORD size = 0;
  if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, WTSClientProtocolType, &payload, &size))
    return UnlockOrigin::Unknown;
  const auto protocol = size >= sizeof(USHORT) ? *reinterpret_cast<USHORT *>(payload) : USHORT{0xffff};
  WTSFreeMemory(payload);
  if (protocol == 2)
    return UnlockOrigin::Remote;
  return protocol == 0 && WTSGetActiveConsoleSessionId() == session ? UnlockOrigin::Console : UnlockOrigin::Unknown;
}

}
#endif

struct SessionMonitor::State : QAbstractNativeEventFilter
{
  explicit State(QWidget *widget, Handler sink) : window(widget), handler(std::move(sink))
  {
#ifdef Q_OS_WIN
    settle.setSingleShot(true);
    unlockWait.setSingleShot(true);
    QObject::connect(&unlockWait, &QTimer::timeout, [&] { policy.cancelPendingUnlock(); });
    QObject::connect(&settle, &QTimer::timeout, [&] {
      refresh();
      const auto origin = unlockOrigin(session);
      const auto waitForDrain = std::exchange(unlockDuringDrain, false) && lastReading == UuState::Draining &&
                                origin == UnlockOrigin::Console;
      if (waitForDrain)
        unlockWait.start(120000);
      publish(policy.unlocked(origin, waitForDrain));
    });
    QObject::connect(&poll, &QTimer::timeout, [&] {
      if (registerWindow())
        refresh();
      else {
        cancelUnlock();
        publish({SessionAction::None, SessionNotice::Unsupported});
      }
    });
    if (auto *app = QCoreApplication::instance())
      app->installNativeEventFilter(this);
#endif
  }

  ~State() override
  {
#ifdef Q_OS_WIN
    unregisterWindow();
    if (auto *app = QCoreApplication::instance())
      app->removeNativeEventFilter(this);
#endif
  }

  void configure(bool isHost, bool startOnUnlock, bool yieldToUu)
  {
#ifdef Q_OS_WIN
    const auto wasAllowed = policy.automaticStartAllowed();
    if (!isHost || !startOnUnlock)
      cancelUnlock();
#endif
    const auto decision = policy.configure(isHost, startOnUnlock, yieldToUu);
#ifdef Q_OS_WIN
    if (!policy.watching()) {
      cancelUnlock();
      poll.stop();
      unregisterWindow();
      publish(decision);
      return;
    }
    if (!poll.isActive())
      poll.start(250);
    if (!registerWindow()) {
      publish({decision.action, SessionNotice::Unsupported});
      return;
    }
    auto observation = SessionDecision{SessionAction::None, policy.notice()};
    const auto reading = uu.read(session);
    if (!observed || lastReading != reading) {
      observed = true;
      lastReading = reading;
      observation = policy.observeUu(reading);
    }
    if (wasAllowed && !policy.automaticStartAllowed())
      observation.action = SessionAction::StopSharing;
    publish(observation);
#else
    publish(policy.watching() ? SessionDecision{SessionAction::None, SessionNotice::Unsupported} : decision);
#endif
  }

  void publish(SessionDecision decision)
  {
#ifdef Q_OS_WIN
    if (decision.action == SessionAction::StartSharing && unlockOrigin(session) != UnlockOrigin::Console)
      decision = {SessionAction::None, policy.notice()};
#endif
    const auto changed = current != decision.notice;
    current = decision.notice;
    if (changed || decision.action != SessionAction::None)
      qInfo("DeskSkim session decision: notice=%d action=%d", static_cast<int>(decision.notice),
            static_cast<int>(decision.action));
    if ((changed || decision.action != SessionAction::None) && handler)
      handler(decision);
  }

  bool nativeEventFilter(const QByteArray &type, void *message, qintptr *) override
  {
#ifdef Q_OS_WIN
    if (type != "windows_generic_MSG" || !handle)
      return false;
    const auto *event = static_cast<MSG *>(message);
    if (event->message != WM_WTSSESSION_CHANGE || event->hwnd != handle || static_cast<DWORD>(event->lParam) != session)
      return false;
    switch (event->wParam) {
    case WTS_SESSION_UNLOCK: {
      cancelUnlock();
      const auto origin = unlockOrigin(session);
      if (origin != UnlockOrigin::Console) {
        publish(policy.unlocked(origin));
        break;
      }
      // UU unlocks also report WTS console. Read the transport at the event
      // before allowing a later idle observation to start sharing.
      refresh();
      if (lastReading == UuState::Active) {
        publish(policy.unlocked(origin));
        break;
      }
      unlockDuringDrain = lastReading == UuState::Draining;
      settle.start(1500);
      break;
    }
    case WTS_SESSION_LOCK:
    case WTS_CONSOLE_DISCONNECT:
    case WTS_REMOTE_CONNECT:
    case WTS_REMOTE_DISCONNECT:
    case WTS_SESSION_LOGOFF:
      cancelUnlock();
      break;
    default:
      break;
    }
#else
    Q_UNUSED(type);
    Q_UNUSED(message);
#endif
    return false;
  }

#ifdef Q_OS_WIN
  void cancelUnlock()
  {
    settle.stop();
    unlockWait.stop();
    unlockDuringDrain = false;
    policy.cancelPendingUnlock();
  }

  bool registerWindow()
  {
    if (!window || !ProcessIdToSessionId(GetCurrentProcessId(), &session))
      return false;
    const auto native = reinterpret_cast<HWND>(window->winId());
    if (handle && handle != native) {
      cancelUnlock();
      unregisterWindow();
    }
    if (handle)
      return true;
    if (!WTSRegisterSessionNotification(native, NOTIFY_FOR_THIS_SESSION))
      return false;
    handle = native;
    return true;
  }

  void unregisterWindow()
  {
    if (handle)
      WTSUnRegisterSessionNotification(std::exchange(handle, nullptr));
  }

  void refresh()
  {
    const auto state = uu.read(session);
    if (observed && lastReading == state) {
      if (current == SessionNotice::Unsupported)
        publish({SessionAction::None, policy.notice()});
      return;
    }
    observed = true;
    lastReading = state;
    if (state == UuState::Active || (state == UuState::Unknown && unlockDuringDrain))
      cancelUnlock();
    publish(policy.observeUu(state));
  }

  HWND handle = nullptr;
  DWORD session = 0;
  QTimer poll;
  QTimer settle;
  QTimer unlockWait;
  UuTransportMonitor uu;
  UuState lastReading = UuState::Unknown;
  bool observed = false;
  bool unlockDuringDrain = false;
#endif
  SessionPolicy policy;
  QPointer<QWidget> window;
  Handler handler;
  SessionNotice current = SessionNotice::Disabled;
};

SessionMonitor::SessionMonitor(QWidget *window, Handler handler) : m_state(std::make_unique<State>(window, std::move(handler)))
{
}
SessionMonitor::~SessionMonitor() = default;

void SessionMonitor::configure(bool isHost, bool startOnUnlock, bool yieldToUu)
{
  m_state->configure(isHost, startOnUnlock, yieldToUu);
}

bool SessionMonitor::automaticStartAllowed() const
{
  return m_state->policy.automaticStartAllowed();
}

SessionNotice SessionMonitor::notice() const
{
  return m_state->current;
}

}
