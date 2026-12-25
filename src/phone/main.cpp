// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "desktop.h"
#include "peer_store.h"
#include "service.h"

#include <QCoreApplication>
#include <csignal>
#include <cstdio>
#include <thread>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

using namespace deskskim;

namespace {
[[noreturn]] void run(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  app.setApplicationName("DeskSkim Phone");
  phone::Settings settings;
  settings.root = peer::storageRoot();
  settings.networks = phone::localNetworks;
  settings.locked = phone::desktopIsLocked;
  // Only for tests on one computer: other devices cannot connect.
  if (app.arguments().contains("--loopback"))
    settings.networks = [] {
      return QList<phone::Network>{{"loopback", "Loopback", QHostAddress(QHostAddress::LocalHost)}};
    };

  phone::Service service(std::move(settings), [&app](const QJsonObject &event) {
    const auto line = QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n';
    std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
    std::fflush(stdout);
    // The port is closed by now. Pages still waiting get a moment to receive the news.
    if (event["op"] == "ended")
      QTimer::singleShot(500, &app, &QCoreApplication::quit);
  });
  std::thread([&app, &service] {
    std::vector<char> buffer(phone::maxLine + 1);
    while (std::fgets(buffer.data(), int(buffer.size()), stdin)) {
      const QByteArray line(buffer.data());
      if (!line.endsWith('\n'))
        break;
      const auto message = QJsonDocument::fromJson(line).object();
      QMetaObject::invokeMethod(&service, [&service, message] { service.command(message); }, Qt::QueuedConnection);
    }
    // The window is gone.
    QMetaObject::invokeMethod(
        &service,
        [&app, &service] {
          service.end("disconnected");
          app.quit();
        },
        Qt::QueuedConnection
    );
  }).detach();
  const int code = app.exec();
  // The reader thread may still be blocked on standard input and refers to the service. Leave without unwinding either:
  // end() has already closed the port and removed unfinished uploads.
  std::_Exit(code);
}
} // namespace

int main(int argc, char **argv)
{
#ifdef Q_OS_WIN
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#else
  // Writing to a window that is gone must not kill the service before it has removed unfinished uploads.
  std::signal(SIGPIPE, SIG_IGN);
#endif
  run(argc, argv);
}
