// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Runs the process of the paired connection itself, once in the place of the controller and once in that of a controlled
// computer, with this test as its core, its window and the other side of the connection.
#include "net/ExtensionProtocol.h"
#include "net/SecureUtils.h"
#include "peer_protocol.h"
#include "peer_store.h"

#include <QLibraryInfo>
#include <QLocalSocket>
#include <QPointer>
#include <QProcess>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QTest>

using namespace deskskim::peer;
namespace ext = deskflow::extension;

namespace {
const auto kFirst = QStringLiteral("11111111-1111-1111-1111-111111111111");
const auto kSecond = QStringLiteral("22222222-2222-2222-2222-222222222222");

QByteArray fingerprint(char digit)
{
  return QByteArray::fromHex(QByteArray(64, digit));
}

QString identity(char digit)
{
  return desktopIdentity(fingerprint(digit));
}

class Worker
{
public:
  explicit Worker(const QTemporaryDir &folder)
  {
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("DESKSKIM_PEER_DIR", folder.path());
#ifdef Q_OS_WIN
    m_socket = "deskskim-peer-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
#else
    m_socket = folder.filePath("s");
#endif
    environment.insert("DESKSKIM_PEER_SOCKET", m_socket);
    environment.insert("QT_QPA_PLATFORM", "offscreen");
    environment.insert("QT_FORCE_STDERR_LOGGING", "1");
    // The program looks for these next to itself, where they are only once it was packaged.
    environment.insert("QT_PLUGIN_PATH", QLibraryInfo::path(QLibraryInfo::PluginsPath));
#ifdef Q_OS_MACOS
    environment.insert("DYLD_FRAMEWORK_PATH", QLibraryInfo::path(QLibraryInfo::LibrariesPath));
#endif
    m_process.setProcessEnvironment(environment);
    m_process.start(QStringLiteral(DESKSKIM_PEER_PROGRAM), {"--desktop-peer"});
    m_process.waitForStarted();
  }

  ~Worker()
  {
    m_process.closeWriteChannel();
    if (!m_process.waitForFinished(5000))
      m_process.kill();
    m_process.waitForFinished();
  }

  void send(const QJsonObject &message)
  {
    m_process.write(line(message));
    m_process.waitForBytesWritten(1000);
  }

  // Everything it told its core so far.
  QList<QJsonObject> output()
  {
    while (m_process.canReadLine())
      m_output.append(QJsonDocument::fromJson(m_process.readLine()).object());
    return m_output;
  }

  int sent(const QString &to, const QString &op)
  {
    int count = 0;
    for (const auto &message : output())
      count += message["to"] == to && message["body"].toObject()["op"] == op;
    return count;
  }

  int logged(const char *text)
  {
    m_errors += m_process.readAllStandardError();
    return int(m_errors.count(text));
  }

  QJsonObject ask(const QJsonObject &request = {{"op", "state"}})
  {
    QLocalSocket socket;
    for (int i = 0; i < 100 && socket.state() != QLocalSocket::ConnectedState; ++i) {
      if (m_process.state() != QProcess::Running)
        qFatal("the process did not start: %s", m_process.readAllStandardError().constData());
      socket.connectToServer(m_socket);
      if (!socket.waitForConnected(100))
        QTest::qWait(50);
    }
    socket.write(line(request));
    for (int i = 0; i < 50 && !socket.canReadLine(); ++i)
      socket.waitForReadyRead(100);
    return QJsonDocument::fromJson(socket.readLine()).object();
  }

private:
  QProcess m_process;
  QString m_socket;
  QByteArray m_errors;
  QList<QJsonObject> m_output;
};
} // namespace

class PeerWorkerTests : public QObject
{
  Q_OBJECT

  static bool pair(const QTemporaryDir &folder, const QByteArray &digits)
  {
    QFile file(folder.filePath("trusted"));
    if (!file.open(QIODevice::WriteOnly))
      return false;
    for (const char digit : digits)
      file.write("v2:sha256:" + fingerprint(digit).toHex() + '\n');
    return true;
  }

  static void controller(Worker &worker, const QTemporaryDir &folder)
  {
    worker.send({{"op", "init"}, {"host", true}, {"name", "studio"}, {"identity", identity('0')},
                 {"trust", folder.filePath("trusted")}});
  }

  static void connectPeer(Worker &worker, const QString &id, char digit, const QString &name, int caps = sendFiles)
  {
    worker.send({{"op", "peerUp"}, {"peer", id}, {"name", name}, {"caps", caps}, {"identity", identity(digit)}});
  }

private Q_SLOTS:
  void initTestCase()
  {
#ifdef Q_OS_MACOS
    // Where Qt looks for OpenSSL, here and in the processes started below.
    qputenv("DYLD_LIBRARY_PATH", DESKSKIM_OPENSSL_LIBRARIES);
#endif
    QVERIFY(QSslSocket::setActiveBackend("openssl"));
  }

  void theShortcutLightsAllConnectedComputers()
  {
    QTemporaryDir folder;
    QVERIFY(pair(folder, "123"));
    Worker worker(folder);
    controller(worker, folder);
    worker.send({{"op", "lightScreens"}});
    // Which files it receives has nothing to do with it, and neither has an older version that reports nothing.
    const auto third = QStringLiteral("33333333-3333-3333-3333-333333333333");
    connectPeer(worker, kFirst, '1', "mac", 0);
    connectPeer(worker, kSecond, '2', "ubuntu", sendFiles | receiveFiles);
    connectPeer(worker, third, '3', "away");
    worker.send({{"op", "peerDown"}, {"peer", third}});
    worker.send({{"op", "lightScreens"}});
    QTRY_COMPARE(worker.sent(kFirst, "lightScreen"), 1);
    QTRY_COMPARE(worker.sent(kSecond, "lightScreen"), 1);
    QCOMPARE(worker.sent(third, "lightScreen"), 0);
    // Pressed again.
    worker.send({{"op", "lightScreens"}});
    QTRY_COMPARE(worker.sent(kFirst, "lightScreen"), 2);
    QTRY_COMPARE(worker.sent(kSecond, "lightScreen"), 2);
    // Its own display is up to its core.
    QCOMPARE(worker.logged("asked to light up"), 0);
  }

  void aConnectedComputerCannotLightAnother()
  {
    QTemporaryDir folder;
    QVERIFY(pair(folder, "12"));
    Worker worker(folder);
    controller(worker, folder);
    connectPeer(worker, kFirst, '1', "mac");
    connectPeer(worker, kSecond, '2', "ubuntu");
    const auto host = worker.ask()["self"].toString();
    for (const auto &to : {kFirst, host}) {
      worker.send({{"op", "wire"}, {"from", kSecond}, {"to", to}, {"body", QJsonObject{{"op", "lightScreen"}}}});
      worker.send({{"op", "wire"}, {"from", kSecond}, {"to", to}, {"body", QJsonObject{{"op", "lightScreens"}}}});
    }
    QTest::qWait(300);
    QCOMPARE(worker.sent(kFirst, "lightScreen"), 0);
    QCOMPARE(worker.logged("asked to light up"), 0);
  }

  void onlyItsControllerLightsTheDisplay()
  {
    QTemporaryDir folder;
    const auto pem = folder.filePath("identity.pem");
    deskflow::generatePemSelfSignedCert(pem);
    QFile file(pem);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto content = file.readAll();
    const QSslCertificate certificate(content);
    auto tls = QSslConfiguration::defaultConfiguration();
    tls.setLocalCertificate(certificate);
    tls.setPrivateKey(QSslKey(content, QSsl::Rsa));
    tls.setPeerVerifyMode(QSslSocket::VerifyNone);
    tls.setAllowedNextProtocols({ext::Alpn});
    QSslServer server;
    server.setSslConfiguration(tls);
    QVERIFY(server.listen(QHostAddress::LocalHost));

    Worker worker(folder);
    worker.send({{"op", "init"}, {"host", false}, {"address", "127.0.0.1"}, {"port", server.serverPort()}, {"cert", pem},
                 {"pin", QString::fromLatin1(certificate.digest(QCryptographicHash::Sha256).toHex())},
                 {"controlKey", QString(64, '7')}, {"dataKey", QString(64, '8')}});
    const QUuid session(kFirst);
    QPointer<QTcpSocket> control;
    // The connection for messages comes first, then the one for files.
    for (int i = 0; i < 2; ++i) {
      QTRY_VERIFY(server.hasPendingConnections());
      auto *socket = server.nextPendingConnection();
      QTRY_VERIFY(socket->bytesAvailable() >= ext::OfferSize);
      const auto offer = socket->read(ext::OfferSize);
      QCOMPARE(offer.first(4), QByteArray(i == 0 ? "DSKP" : "DSKF"));
      socket->write(ext::reply(ext::Status::Accepted, session));
      if (i == 0)
        control = socket;
    }
    const auto say = [&control](const QString &from, const QJsonObject &body) {
      control->write(line({{"from", from}, {"body", body}}));
      control->flush();
    };
    const auto host = uuid();
    const QJsonObject light{{"op", "lightScreen"}};
    // Before it knows its controller, and in the name of another computer.
    say(host, light);
    say({}, light);
    say(host, {{"op", "roster"}, {"host", host}, {"desktopFeatures", 1},
               {"devices", QJsonObject{{host, QJsonObject{{"name", "studio"}}}, {kSecond, QJsonObject{{"name", "ubuntu"}}}}}});
    say(kSecond, light);
    say(kFirst, light);
    QTRY_VERIFY(control->canReadLine());
    const auto features = QJsonDocument::fromJson(control->readLine()).object()["body"].toObject();
    QCOMPARE(features["op"].toString(), QStringLiteral("desktopFeatures"));
    // It is not a controller itself, whatever its core asks.
    worker.send({{"op", "lightScreens"}});
    QTest::qWait(300);
    QCOMPARE(worker.logged("asked to light up"), 0);
    say(host, light);
    QTRY_COMPARE(worker.logged("asked to light up: none"), 1);
  }
};

QTEST_GUILESS_MAIN(PeerWorkerTests)
#include "peer_worker_test.moc"
