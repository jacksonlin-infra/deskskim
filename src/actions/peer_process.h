#pragma once
#include "peer_protocol.h"
#include <QCoreApplication>
#include <QProcess>
#ifdef Q_OS_LINUX
#include <QLocalSocket>
#include <memory>
#endif

namespace deskskim {
class PeerProcess
{
public:
  bool running() const
  {
    return process.state() == QProcess::Running;
  }
  void start(const QJsonObject &bootstrap)
  {
#ifdef Q_OS_LINUX
    const auto broker = qEnvironmentVariable("DESKSKIM_PEER_BRIDGE");
    if (!broker.isEmpty() && !bootstrap["host"].toBool()) {
      bridge = std::make_unique<QLocalSocket>();
      bridge->connectToServer(broker);
      if (bridge->waitForConnected(400))
        send(bootstrap);
      return;
    }
#endif
    auto executable = QCoreApplication::applicationDirPath() + "/deskskim-clipboard";
#ifdef Q_OS_WIN
    executable += ".exe";
#endif
    process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    process.start(executable, {"--desktop-peer"});
    if (process.waitForStarted(1500))
      send(bootstrap);
  }
  void startClient(QString address, int port, QString cert, const QByteArray &pin, const QByteArray &association)
  {
    start(
        {{"op", "init"},
         {"host", false},
         {"address", address},
         {"port", port},
         {"cert", cert},
         {"pin", QString::fromLatin1(pin.toHex())},
         {"controlKey", QString::fromLatin1(peer::credential(association, false).toHex())},
         {"dataKey", QString::fromLatin1(peer::credential(association, true).toHex())}}
    );
  }
  bool send(const QJsonObject &message)
  {
#ifdef Q_OS_LINUX
    if (bridge) {
      const auto bytes = peer::line(message);
      if (bridge->state() != QLocalSocket::ConnectedState || bridge->bytesToWrite() > peer::maxFrame)
        return false;
      if (bridge->write(bytes) != bytes.size())
        return false;
      bridge->flush();
      return true;
    }
#endif
    constexpr auto backlog = (peer::maxFileRoutes * peer::fileWindowChunks + 4) * peer::maxFrame;
    if (process.state() == QProcess::NotRunning || process.bytesToWrite() > backlog)
      return false;
    const auto frame = peer::line(message);
    if (process.write(frame) != frame.size())
      return false;
    process.waitForBytesWritten(0);
    return true;
  }
  template <class Reader> void drain(Reader consume)
  {
    if (process.state() != QProcess::Running)
      return;
    process.waitForReadyRead(0);
    for (int i = 0; i < 24 && process.canReadLine(); ++i) {
      const auto frame = process.readLine(peer::maxFrame + 1);
      if (!frame.endsWith('\n')) {
        process.kill();
        return;
      }
      const auto json = QJsonDocument::fromJson(frame);
      if (json.isObject())
        consume(json.object());
    }
  }
  ~PeerProcess()
  {
    if (process.state() == QProcess::NotRunning)
      return;
    process.closeWriteChannel();
    if (process.state() != QProcess::NotRunning && !process.waitForFinished(300)) {
      process.kill();
      process.waitForFinished(500);
    }
  }

private:
#ifdef Q_OS_LINUX
  std::unique_ptr<QLocalSocket> bridge;
#endif
  QProcess process;
};
} // namespace deskskim
