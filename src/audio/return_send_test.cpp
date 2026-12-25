// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Runs deskskim-audio-sender itself, with this test in the place of the controller and of the program that starts it.
#include "net/AudioAssociation.h"
#include "net/ExtensionProtocol.h"
#include "net/SecureUtils.h"
#include "return_protocol.h"
#include "return_state.h"
#include "return_synthetic.h"

#include <QElapsedTimer>
#include <QLibraryInfo>
#include <QPointer>
#include <QProcess>
#include <QScopeGuard>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>

using namespace deskskim;
namespace ext = deskflow::extension;

namespace {
const QByteArray token(ext::TokenSize, 'T');

class Controller
{
public:
  explicit Controller(const QString &pem)
  {
    QFile file(pem);
    if (!file.open(QIODevice::ReadOnly))
      qFatal("no certificate");
    const auto content = file.readAll();
    const QSslCertificate certificate(content);
    m_fingerprint = certificate.digest(QCryptographicHash::Sha256);
    auto tls = QSslConfiguration::defaultConfiguration();
    tls.setLocalCertificate(certificate);
    tls.setPrivateKey(QSslKey(content, QSsl::Rsa));
    tls.setPeerVerifyMode(QSslSocket::QueryPeer);
    tls.setAllowedNextProtocols({ext::Alpn});
    m_server.setSslConfiguration(tls);
    QObject::connect(&m_server, &QSslServer::sslErrors, &m_server, [](QSslSocket *socket, const QList<QSslError> &errors) {
      socket->ignoreSslErrors(errors);
    });
    m_server.listen(QHostAddress::LocalHost);
  }

  quint16 port() const { return m_server.serverPort(); }
  QByteArray fingerprint() const { return m_fingerprint; }
  bool called() const { return m_server.hasPendingConnections(); }

  // The next connection, with its offer read and answered. Without a status it is closed instead.
  QSslSocket *answer(std::optional<ext::Status> status)
  {
    if (!QTest::qWaitFor([this] { return called(); }))
      return nullptr;
    auto *socket = qobject_cast<QSslSocket *>(m_server.nextPendingConnection());
    if (!QTest::qWaitFor([socket] { return socket->bytesAvailable() >= ext::OfferSize; }))
      return nullptr;
    offer = socket->read(ext::OfferSize);
    certificate = socket->peerCertificate();
    if (!status) {
      socket->disconnectFromHost();
      return socket;
    }
    socket->write(ext::reply(*status, status == ext::Status::Accepted ? QUuid::createUuid() : QUuid{}));
    return socket;
  }

  QByteArray offer;
  QSslCertificate certificate;

private:
  QSslServer m_server;
  QByteArray m_fingerprint;
};

class Sender
{
public:
  Sender(const QStringList &args, const QString &state, int synthetic = 1)
  {
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("QT_FORCE_STDERR_LOGGING", "1");
    environment.insert(returnStateVariable, state);
    environment.remove(returnSyntheticVariable);
    if (synthetic)
      environment.insert(returnSyntheticVariable, QString::number(synthetic));
    // The program looks for these next to itself, where they are only once it was packaged.
    environment.insert("QT_PLUGIN_PATH", QLibraryInfo::path(QLibraryInfo::PluginsPath));
#ifdef Q_OS_MACOS
    environment.insert("DYLD_FRAMEWORK_PATH", QLibraryInfo::path(QLibraryInfo::LibrariesPath));
#endif
    m_process.setProcessEnvironment(environment);
    m_process.setProcessChannelMode(QProcess::MergedChannels);
    m_process.start(QStringLiteral(DESKSKIM_SENDER_PROGRAM), args);
  }
  ~Sender()
  {
    if (m_process.state() != QProcess::NotRunning) {
      m_process.kill();
      m_process.waitForFinished();
    }
  }

  void give(const QByteArray &bytes) { m_process.write(bytes); }
  void leave() { m_process.closeWriteChannel(); }
  bool running() const { return m_process.state() == QProcess::Running; }
  int result(int timeout = 8000)
  {
    if (!QTest::qWaitFor([this] { return m_process.state() == QProcess::NotRunning; }, timeout))
      return -1;
    return m_process.exitStatus() == QProcess::NormalExit ? m_process.exitCode() : -2;
  }
  // The states it reported, in order.
  QStringList states()
  {
    m_output += m_process.readAll();
    QStringList names;
    for (const auto &line : m_output.split('\n')) {
      constexpr char mark[] = "DeskSkim event: return-";
      if (const auto at = line.indexOf(mark); at >= 0)
        names.append(QString::fromLatin1(line.sliced(at + qsizetype(sizeof(mark)) - 1).trimmed()));
    }
    return names;
  }
  QByteArray output()
  {
    states();
    return m_output;
  }

private:
  QProcess m_process;
  QByteArray m_output;
};

// Takes the complete frames that have arrived.
QList<ReturnFrame> frames(QSslSocket *socket)
{
  QList<ReturnFrame> result;
  constexpr auto size = returnPrefixBytes + returnFrameBytes;
  while (socket->bytesAvailable() >= size) {
    const auto bytes = socket->read(size);
    ReturnFrame frame;
    if (returnBodyLength(bytes) != returnFrameBytes ||
        !decodeReturnFrame(QByteArrayView(bytes).sliced(returnPrefixBytes), frame))
      qFatal("not a frame");
    result.append(frame);
  }
  return result;
}
}

class AudioSenderTests : public QObject
{
  Q_OBJECT

  QTemporaryDir m_folder;
  QString m_pem, m_own, m_state;

  QStringList arguments(const Controller &controller, const QByteArray &pin = {}) const
  {
    return {"127.0.0.1", QString::number(controller.port()), m_own,
            QString::fromLatin1((pin.isEmpty() ? controller.fingerprint() : pin).toHex())};
  }
  QByteArray stateFile() const
  {
    QFile file(m_state);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
  }

private Q_SLOTS:
  void initTestCase()
  {
    QVERIFY(QSslSocket::setActiveBackend("openssl"));
    m_pem = m_folder.filePath("controller.pem");
    m_own = m_folder.filePath("own.pem");
    m_state = m_folder.filePath("state");
    deskflow::generatePemSelfSignedCert(m_pem);
    deskflow::generatePemSelfSignedCert(m_own);
  }
  void init() { QFile::remove(m_state); }

  void capturesOnlyWhenAsked()
  {
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state);
    sender.give(token);
    const QPointer<QSslSocket> socket = controller.answer(ext::Status::Accepted);
    QVERIFY(socket);
    // The handshake of the other channels with its own name, credential and identity.
    auto expected = ext::offer(returnAssociation(token), 0, 0);
    expected.replace(0, 4, "DSAR");
    QCOMPARE(controller.offer, expected);
    QVERIFY(!controller.offer.contains(token));
    QFile own(m_own);
    QVERIFY(own.open(QIODevice::ReadOnly));
    QCOMPARE(controller.certificate, QSslCertificate(own.readAll()));

    QTRY_COMPARE(sender.states(), QStringList({"connecting", "standby"}));
    QCOMPARE(stateFile(), "standby");
    QTest::qWait(300);
    QCOMPARE(socket->bytesAvailable(), 0);

    socket->write(encodeReturnCommand({ReturnMessage::Start, 7}));
    QTRY_VERIFY(socket->bytesAvailable() >= 20 * (returnPrefixBytes + returnFrameBytes));
    const auto received = frames(socket);
    for (qsizetype i = 0; i < received.size(); ++i) {
      QCOMPARE(received[i].generation, quint64(7));
      if (i > 0)
        QCOMPARE(received[i].captureNs - received[i - 1].captureNs, 10'000'000);
    }
    QVERIFY(std::ranges::any_of(received.last().pcm, [](qint16 value) { return value > 4000; }));
    QTRY_COMPARE(sender.states().last(), "playing");
    QCOMPARE(stateFile(), "playing");

    socket->write(encodeReturnCommand({ReturnMessage::Stop, 7}));
    QTRY_COMPARE(sender.states().last(), "standby");
    QTest::qWait(100);
    frames(socket);
    // An old request does not start it again.
    socket->write(encodeReturnCommand({ReturnMessage::Start, 7}));
    QTest::qWait(300);
    QCOMPARE(socket->bytesAvailable(), 0);
    QCOMPARE(sender.states(), QStringList({"connecting", "standby", "playing", "standby"}));

    socket->write(encodeReturnCommand({ReturnMessage::Start, 8}));
    QTRY_VERIFY(socket->bytesAvailable() >= returnPrefixBytes + returnFrameBytes);
    QCOMPARE(frames(socket).first().generation, quint64(8));

    // The program that started it is gone.
    sender.leave();
    QCOMPARE(sender.result(), int(ReturnExitNormal));
    QTRY_VERIFY(!socket || socket->state() != QAbstractSocket::ConnectedState);
  }

  void stopsByItselfWithoutRenewals()
  {
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state);
    sender.give(token);
    auto *socket = controller.answer(ext::Status::Accepted);
    QVERIFY(socket);
    for (int i = 0; i < 6; ++i) {
      socket->write(encodeReturnCommand({ReturnMessage::Start, 1}));
      QTest::qWait(250);
    }
    QTRY_COMPARE(sender.states().last(), "playing");
    QElapsedTimer silence;
    silence.start();
    QTRY_COMPARE_WITH_TIMEOUT(sender.states().last(), "standby", 1500);
    QVERIFY(silence.elapsed() > 400);
    QTest::qWait(100);
    frames(socket);
    QTest::qWait(300);
    QCOMPARE(socket->bytesAvailable(), 0);
    QVERIFY(sender.running());
  }

  // The user has gone on without an answer to the question of the system.
  void doesNotWaitForTheUser_data()
  {
    QTest::addColumn<QString>("end");
    QTest::newRow("told to stop") << "stop";
    QTest::newRow("no renewals") << "silence";
    QTest::newRow("connection lost") << "connection";
    QTest::newRow("parent gone") << "parent";
  }
  void doesNotWaitForTheUser()
  {
    QFETCH(QString, end);
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state, 2);
    sender.give(token);
    auto *socket = controller.answer(ext::Status::Accepted);
    QVERIFY(socket);
    // Leaving for a moment does not end it.
    for (int i = 0; i < 2; ++i) {
      socket->write(encodeReturnCommand({ReturnMessage::Start, quint64(1 + i)}));
      QTest::qWait(200);
      if (i == 0) {
        socket->write(encodeReturnCommand({ReturnMessage::Stop, 1}));
        QTest::qWait(300);
      }
    }
    for (int i = 0; i < 4; ++i) {
      socket->write(encodeReturnCommand({ReturnMessage::Start, 2}));
      QTest::qWait(250);
    }
    QVERIFY(sender.running());
    QCOMPARE(sender.states(), QStringList({"connecting", "standby"}));

    QElapsedTimer timer;
    timer.start();
    if (end == "stop")
      socket->write(encodeReturnCommand({ReturnMessage::Stop, 2}));
    else if (end == "connection")
      socket->abort();
    else if (end == "parent")
      sender.leave();
    QCOMPARE(sender.result(3000), int(end == "parent" ? ReturnExitNormal : ReturnExitLost));
    QVERIFY2(timer.elapsed() < (end == "silence" ? 2200 : 1200), qPrintable(QString::number(timer.elapsed())));
    if (end == "stop" || end == "silence")
      QCOMPARE(sender.states().last(), "no-permission");
    else
      QCOMPARE(sender.states().last(), end == "parent" ? "standby" : "disconnected");
  }

  void endsWithItsConnection()
  {
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state);
    sender.give(token);
    auto *socket = controller.answer(ext::Status::Accepted);
    QVERIFY(socket);
    socket->write(encodeReturnCommand({ReturnMessage::Start, 1}));
    QTRY_COMPARE(sender.states().last(), "playing");
    socket->abort();
    QCOMPARE(sender.result(2000), int(ReturnExitLost));
    QCOMPARE(sender.states().last(), "disconnected");
  }

#ifdef Q_OS_MACOS
  void aMacCapturesNothingBeforeItWasAllowed_data()
  {
    QTest::addColumn<QByteArray>("remembered");
    QTest::newRow("never") << QByteArray();
    QTest::newRow("another version") << QByteArray("cdhash H\"0000000000000000000000000000000000000000\"");
  }
  // The real one, so it must not get as far as asking the system.
  void aMacCapturesNothingBeforeItWasAllowed()
  {
    QFETCH(QByteArray, remembered);
    QFile file(returnAllowedPath(m_state));
    QVERIFY(!file.exists());
    const auto end = qScopeGuard([&file] { file.remove(); });
    if (!remembered.isEmpty()) {
      QVERIFY(file.open(QIODevice::WriteOnly));
      QCOMPARE(file.write(remembered), remembered.size());
      file.close();
    }
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state, 0);
    sender.give(token);
    QTRY_VERIFY(!sender.states().isEmpty());
    if (sender.states().first() == "unsupported") {
      // Before macOS 14.2.
      QCOMPARE(sender.result(), int(ReturnExitUnsupported));
      return;
    }
    auto *socket = controller.answer(ext::Status::Accepted);
    QVERIFY(socket);
    QTRY_COMPARE(sender.states().last(), "standby");
    socket->write(encodeReturnCommand({ReturnMessage::Start, 1}));
    QTRY_COMPARE(sender.states().last(), "no-permission");
    QCOMPARE(stateFile(), "no-permission");
    QTest::qWait(200);
    QCOMPARE(socket->bytesAvailable(), 0);
    sender.leave();
    QCOMPARE(sender.result(), int(ReturnExitNormal));
  }
#endif

  void anOlderControllerIsAskedOnce()
  {
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state);
    sender.give(token);
    QVERIFY(controller.answer(ext::Status::Invalid));
    QCOMPARE(sender.result(), int(ReturnExitControllerTooOld));
    QCOMPARE(sender.states(), QStringList({"connecting", "controller-too-old"}));
    QCOMPARE(stateFile(), "controller-too-old");
    QTest::qWait(1200);
    QVERIFY(!controller.called());
  }

  void anOlderControllerMayCloseWithoutAnAnswer()
  {
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state);
    sender.give(token);
    for (int i = 0; i < 2; ++i)
      QVERIFY(controller.answer(std::nullopt));
    QCOMPARE(sender.result(), int(ReturnExitControllerTooOld));
    QCOMPARE(sender.states(), QStringList({"connecting", "controller-too-old"}));
    QVERIFY(!controller.called());
  }

  void aControllerThatCannotPlayIsAskedOnce()
  {
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state);
    sender.give(token);
    QVERIFY(controller.answer(ext::Status::Incompatible));
    QCOMPARE(sender.result(), int(ReturnExitControllerCannotPlay));
    QCOMPARE(sender.states().last(), "controller-cannot-play");
    QVERIFY(!controller.called());
  }

  void triesAgainOnlyBeforeItIsAdmitted()
  {
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state);
    sender.give(token);
    // The controller may see this connection before the input session it belongs to.
    QVERIFY(controller.answer(ext::Status::Unauthorized));
    auto *socket = controller.answer(ext::Status::Accepted);
    QVERIFY(socket);
    QTRY_COMPARE(sender.states().last(), "standby");
    // The credential works once, so there is no second connection.
    socket->disconnectFromHost();
    QCOMPARE(sender.result(), int(ReturnExitLost));
    QCOMPARE(sender.states().last(), "disconnected");
    QVERIFY(!controller.called());
  }

  void givesUpWhenItIsNotAuthorized()
  {
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state);
    sender.give(token);
    for (int i = 0; i < 6; ++i)
      QVERIFY(controller.answer(ext::Status::Unauthorized));
    QCOMPARE(sender.result(), int(ReturnExitRefused));
    QCOMPARE(sender.states().last(), "failed");
    QVERIFY(!controller.called());
  }

  void anotherIdentityGetsNothing()
  {
    // Whoever answers at that address has no use for the credential, but does not see it either.
    Controller controller(m_pem);
    Sender sender(arguments(controller, QByteArray(32, 'x')), m_state);
    sender.give(token);
    const auto result = sender.result(20000);
    QVERIFY(result == ReturnExitRefused || result == ReturnExitLost);
    QCOMPARE(sender.states().last(), "failed");
    QVERIFY(!controller.called());
  }

  void aWrongMessageEndsIt()
  {
    Controller controller(m_pem);
    Sender sender(arguments(controller), m_state);
    sender.give(token);
    auto *socket = controller.answer(ext::Status::Accepted);
    QVERIFY(socket);
    socket->write(QByteArray(11, '\x05'));
    QCOMPARE(sender.result(), int(ReturnExitRefused));
    QCOMPARE(sender.states(), QStringList({"connecting", "standby", "failed"}));
  }

  void saysWhenTheSystemCannotDoIt()
  {
    // Whether this system can is up to its own code, so only the answers of the stand-in are fixed.
    Sender check({"--check"}, m_state);
    QCOMPARE(check.result(), 0);
    QCOMPARE(check.states(), QStringList({"standby"}));
    Sender usage({"127.0.0.1"}, m_state);
    QCOMPARE(usage.result(), int(ReturnExitUsage));
    Sender credential({"127.0.0.1", "1", m_own, QString(64, '0')}, m_state);
    credential.give(token + 'x');
    QCOMPARE(credential.result(), int(ReturnExitUsage));
  }

#ifdef Q_OS_LINUX
  void withoutPipeWireItIsNotSupported()
  {
    // Whatever runs here is out of reach: the folder has no socket.
    const auto remote = qgetenv("PIPEWIRE_REMOTE"), folder = qgetenv("PIPEWIRE_RUNTIME_DIR");
    const auto restore = qScopeGuard([&] {
      remote.isNull() || qputenv("PIPEWIRE_REMOTE", remote);
      folder.isNull() ? qunsetenv("PIPEWIRE_RUNTIME_DIR") : qputenv("PIPEWIRE_RUNTIME_DIR", folder);
    });
    qunsetenv("PIPEWIRE_REMOTE");
    qputenv("PIPEWIRE_RUNTIME_DIR", m_folder.path().toLocal8Bit());
    for (const QStringList &args : {QStringList{"--check"}, QStringList{"127.0.0.1", "1", m_own, QString(64, '0')}}) {
      Sender sender(args, m_state, 0);
      QCOMPARE(sender.result(), int(ReturnExitUnsupported));
      QCOMPARE(sender.states(), QStringList({"unsupported"}));
    }
  }
#endif
};

QTEST_GUILESS_MAIN(AudioSenderTests)
#include "return_send_test.moc"
