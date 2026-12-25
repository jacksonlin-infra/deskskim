// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "controller_address.h"
#include "recovery.h"
#include "responder.h"

#include "peer_store.h"

#include <QElapsedTimer>
#include <QNetworkDatagram>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUdpSocket>

namespace deskskim::discovery {
namespace {
const auto kHere = QHostAddress(QHostAddress::LocalHost);
const auto kIdentity = QString(64, 'a');
const auto kOther = QString(64, 'b');

quint16 freePort()
{
  QUdpSocket socket;
  return socket.bind(kHere, 0) ? socket.localPort() : 0;
}

// This computer alone, with itself as the broadcast address.
QList<Network> loopback()
{
  return {{kHere, 8, 0, kHere}};
}

QByteArray hex(const QJsonValue &value)
{
  return QByteArray::fromHex(value.toString().toLatin1());
}
} // namespace

class DiscoveryTests : public QObject
{
  Q_OBJECT

private:
  QJsonObject m_samples;

  QList<QJsonObject> samples(const QString &kind) const
  {
    QList<QJsonObject> result;
    for (const auto &value : m_samples.value(kind).toArray())
      result.append(value.toObject());
    return result;
  }

  static Responder::Profile profile(const QString &identity = kIdentity, quint16 port = kPort)
  {
    return {"Studio Mac", "macOS", identity, port, {}};
  }

  static QByteArray answer(const Finder &finder, const QString &identity = kIdentity, const QString &name = "Studio Mac")
  {
    return answerPacket({finder.m_token, identity, "macOS", name, kPort});
  }

  // What comes back within a moment.
  static QList<QByteArray> exchange(quint16 port, const QList<QByteArray> &packets, int milliseconds = 300)
  {
    QUdpSocket socket;
    socket.bind(kHere, 0);
    for (const auto &packet : packets)
      socket.writeDatagram(packet, kHere, port);
    QList<QByteArray> answers;
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < milliseconds) {
      if (socket.waitForReadyRead(int(qMax(qint64(1), milliseconds - clock.elapsed()))))
        while (socket.hasPendingDatagrams()) {
          const auto datagram = socket.receiveDatagram();
          if (datagram.senderAddress().isEqual(kHere) && datagram.senderPort() == port)
            answers.append(datagram.data());
        }
    }
    return answers;
  }

private Q_SLOTS:
  void initTestCase()
  {
    QFile file(QStringLiteral(DESKSKIM_DISCOVERY_SAMPLES));
    QVERIFY(file.open(QIODevice::ReadOnly));
    m_samples = QJsonDocument::fromJson(file.readAll()).object();
    QVERIFY(samples("answers").size() > 3);
  }

  void readsAndWritesTheSamples()
  {
    for (const auto &value : samples("queries")) {
      const auto packet = hex(value["packet"]);
      QCOMPARE(queryPacket(hex(value["token"])), packet);
      QCOMPARE(parseQuery(packet), hex(value["token"]));
      QVERIFY(!parseAnswer(packet));
    }
    const auto check = [](const QJsonObject &value) {
      const auto parsed = parseAnswer(hex(value["packet"]));
      QVERIFY(parsed);
      QCOMPARE(parsed->token, hex(value["token"]));
      QCOMPARE(parsed->identity, value["identity"].toString());
      QCOMPARE(parsed->name, value["name"].toString());
      QCOMPARE(parsed->system, value["system"].toString());
      QCOMPARE(int(parsed->port), value["port"].toInt());
    };
    for (const auto &value : samples("answers")) {
      check(value);
      const auto sent = [&value](const char *given, const char *read) {
        return value.value(QLatin1String(value.contains(QLatin1String(given)) ? given : read)).toString();
      };
      const auto packet = answerPacket({hex(value["token"]), value["identity"].toString(), sent("sentSystem", "system"),
                                        sent("sentName", "name"), quint16(value["port"].toInt())});
      QCOMPARE(packet.toHex(), value["packet"].toString().toLatin1());
    }
    for (const auto &value : samples("received"))
      check(value);
    for (const auto &value : samples("notQueries"))
      QVERIFY2(!parseQuery(hex(value["packet"])), qPrintable(value["why"].toString()));
    for (const auto &value : samples("notAnswers"))
      QVERIFY2(!parseAnswer(hex(value["packet"])), qPrintable(value["why"].toString()));
    for (const auto &value : samples("identities"))
      QCOMPARE(peer::desktopIdentity(hex(value["fingerprint"])), value["identity"].toString());
  }

  void doesNotSendWhatCannotBeRead()
  {
    const QByteArray token(kTokenSize, 't');
    QVERIFY(!answerPacket({token, kIdentity, {}, "Mac", kPort}).isEmpty());
    QVERIFY(answerPacket({token, kIdentity, {}, "Mac", 0}).isEmpty());
    QVERIFY(answerPacket({token, kIdentity, {}, QStringLiteral("\u200b\n"), kPort}).isEmpty());
    QVERIFY(answerPacket({token, "abc", {}, "Mac", kPort}).isEmpty());
    QVERIFY(answerPacket({"short", kIdentity, {}, "Mac", kPort}).isEmpty());
    QVERIFY(queryPacket("short").isEmpty());
  }

  void limitsAnswers()
  {
    RateLimit limit;
    int allowed = 0;
    for (int i = 0; i < 100; ++i)
      allowed += limit.allow(1, 500);
    QCOMPARE(allowed, RateLimit::kPerAddress);
    for (quint32 address = 2; address < 200; ++address)
      allowed += limit.allow(address, 999);
    QCOMPARE(allowed, RateLimit::kTotal);
    QVERIFY(limit.allow(1, 1000));
  }

  void readsTheIdentityOfACertificateFile()
  {
    QTemporaryDir folder;
    const auto path = folder.filePath("certificate.pem");
    const QByteArray der = "not really a certificate, but the same bytes";
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("-----BEGIN OTHER-----\nc2VjcmV0\n-----END OTHER-----\n-----BEGIN CERTIFICATE-----\r\n" +
               der.toBase64().insert(20, "\r\n") + "\r\n-----END CERTIFICATE-----\n");
    file.close();
    QCOMPARE(certificateIdentity(path), peer::desktopIdentity(QCryptographicHash::hash(der, QCryptographicHash::Sha256)));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("-----BEGIN OTHER-----\nc2VjcmV0\n-----END OTHER-----\n");
    file.close();
    QVERIFY(certificateIdentity(path).isEmpty());
    QVERIFY(certificateIdentity(folder.filePath("missing")).isEmpty());
  }

  void choosesTheAddressThatWasAsked()
  {
    const QHostAddress wired("192.168.7.10"), wireless("192.168.7.20"), office("10.1.0.5"), sender("192.168.7.99");
    const QList<Network> networks{{wired, 24, 1, QHostAddress("192.168.7.255")},
                                  {wireless, 24, 2, QHostAddress("192.168.7.255")},
                                  {office, 16, 3, QHostAddress("10.1.255.255")}};
    QCOMPARE(answeringAddress(networks, sender, wireless, 1), wireless);
    // A broadcast: the adapter it came in on.
    QCOMPARE(answeringAddress(networks, sender, QHostAddress("192.168.7.255"), 2), wireless);
    QCOMPARE(answeringAddress(networks, sender, QHostAddress("192.168.7.255"), 9), wired);
    QCOMPARE(answeringAddress(networks, QHostAddress("10.1.200.1"), QHostAddress::Broadcast, 3), office);
    // Not from here: through a router, or a forged sender.
    QVERIFY(answeringAddress(networks, QHostAddress("192.168.8.1"), wired, 1).isNull());
    QVERIFY(answeringAddress(networks, QHostAddress("8.8.8.8"), office, 3).isNull());
  }

  void walksOnlySmallNetworks()
  {
    const auto home = neighbours({QHostAddress("192.168.7.10"), 24, 1, {}}, {});
    QCOMPARE(home.size(), 253);
    QCOMPARE(home.first(), QHostAddress("192.168.7.1"));
    QCOMPARE(home.last(), QHostAddress("192.168.7.254"));
    QVERIFY(!home.contains(QHostAddress("192.168.7.10")));
    const Network office{QHostAddress("10.1.0.5"), 16, 1, {}};
    QVERIFY(neighbours(office, {}).isEmpty());
    QVERIFY(neighbours(office, QHostAddress("10.2.0.1")).isEmpty());
    const auto around = neighbours(office, QHostAddress("10.1.44.9"));
    QCOMPARE(around.size(), 256);
    QCOMPARE(around.first(), QHostAddress("10.1.44.0"));
  }

  void leavesOutTunnels()
  {
    for (const auto *name : {"utun4", "wg0", "docker0", "vethab12", "br-0123", "Tailscale", "WireGuard Tunnel", "Office VPN"})
      QVERIFY2(isTunnel(name), name);
    for (const auto *name : {"en0", "eth0", "enp3s0", "wlan0", "Wi-Fi", "以太网", "br0", "bridge0"})
      QVERIFY2(!isTunnel(name), name);
    for (const auto &network : attachedNetworks()) {
      QVERIFY(!network.address.isLoopback());
      QVERIFY(network.contains(network.broadcast));
      QVERIFY(network.address != network.broadcast);
    }
  }

  void answersWhileItExists()
  {
    const auto port = freePort();
    const QByteArray token(kTokenSize, 'q');
    const auto query = queryPacket(token);
    {
      Responder responder(profile(), loopback, port);
      QCOMPARE(responder.error(), QString());
      const auto answers = exchange(port, {query});
      QCOMPARE(answers.size(), 1);
      QVERIFY(answers.first().size() <= query.size());
      const auto parsed = parseAnswer(answers.first());
      QVERIFY(parsed);
      QCOMPARE(parsed->token, token);
      QCOMPARE(parsed->identity, kIdentity);
      QCOMPARE(parsed->name, "Studio Mac");
      // The port is taken: sharing goes on without a second one.
      QVERIFY(!Responder(profile(), loopback, port).error().isEmpty());
    }
    QVERIFY(exchange(port, {query}).isEmpty());
  }

  // The answer comes from the address that was asked, not from the one the system would choose.
  void answersFromTheAddressThatWasAsked()
  {
#ifdef Q_OS_MACOS
    QSKIP("macOS has only one loopback address");
#endif
    const auto port = freePort();
    const QHostAddress second("127.0.0.6");
    // Windows sends from such an address only while a socket has it.
    QUdpSocket holder;
    QVERIFY(holder.bind(second, 0));
    Responder responder(profile(), [second] {
      return QList<Network>{{kHere, 8, 0, kHere}, {second, 8, 0, kHere}};
    }, port);
    QUdpSocket socket;
    QVERIFY(socket.bind(kHere, 0));
    for (const auto &asked : {second, kHere}) {
      socket.writeDatagram(queryPacket(QByteArray(kTokenSize, 'q')), asked, port);
      QVERIFY(socket.waitForReadyRead(2000));
      const auto answer = socket.receiveDatagram();
      QCOMPARE(answer.senderAddress(), asked);
      QCOMPARE(answer.senderPort(), int(port));
    }
  }

  void ignoresOtherPackets()
  {
    const auto port = freePort();
    Responder responder(profile(), loopback, port);
    const auto query = queryPacket(QByteArray(kTokenSize, 'q'));
    QList<QByteArray> packets{QByteArray(1400, 'x'), QByteArray(8000, '\0'), query + query, query.first(100)};
    for (const auto &value : samples("notQueries"))
      packets.append(hex(value["packet"]));
    QVERIFY(exchange(port, packets).isEmpty());
    QCOMPARE(exchange(port, {query}).size(), 1);
  }

  void answersOnlyItsNetworks()
  {
    const auto port = freePort();
    const auto query = queryPacket(QByteArray(kTokenSize, 'q'));
    {
      Responder elsewhere(profile(), [] { return QList<Network>{{QHostAddress("192.0.2.1"), 24, 0, {}}}; }, port);
      QCOMPARE(elsewhere.error(), QString());
      QVERIFY(exchange(port, {query}).isEmpty());
    }
    auto bound = profile();
    bound.onlyOn = QHostAddress("192.0.2.1");
    {
      Responder responder(bound, loopback, port);
      QVERIFY(exchange(port, {query}).isEmpty());
    }
    bound.onlyOn = kHere;
    Responder responder(bound, loopback, port);
    QCOMPARE(exchange(port, {query}).size(), 1);
  }

  void answersAFloodSlowly()
  {
    const auto port = freePort();
    Responder responder(profile(), loopback, port);
    const auto count = exchange(port, QList<QByteArray>(60, queryPacket(QByteArray(kTokenSize, 'q')))).size();
    QVERIFY(count >= RateLimit::kPerAddress);
    QVERIFY(count <= 2 * RateLimit::kPerAddress); // a second can begin in between
  }

  void findsAController()
  {
    const auto port = freePort();
    Responder responder(profile(), loopback, port);
    Finder finder({loopback, port, 60});
    QSignalSpy found(&finder, &Finder::found), changed(&finder, &Finder::changed), finished(&finder, &Finder::finished);
    finder.start();
    QVERIFY(finder.isSearching());
    QVERIFY(finished.wait());
    QVERIFY(!finder.isSearching());
    QCOMPARE(found.size(), 1);
    QCOMPARE(changed.size(), 0);
    const auto controller = finder.controllers().value(0);
    QCOMPARE(controller.name, "Studio Mac");
    QCOMPARE(controller.system, "macOS");
    QCOMPARE(controller.identity, kIdentity);
    QCOMPARE(controller.addresses, QStringList("127.0.0.1"));
    QCOMPARE(controller.port, kPort);
    // A search begins empty, and nothing follows a stop.
    finder.start();
    QVERIFY(finder.controllers().isEmpty());
    finder.stop();
    QVERIFY(!finished.wait(500));
    QCOMPARE(found.size(), 1);
  }

  void finishesWithoutAnyone()
  {
    for (const auto &networks : {NetworkSource(loopback), NetworkSource([] { return QList<Network>(); })}) {
      Finder finder({networks, freePort(), 20});
      QSignalSpy finished(&finder, &Finder::finished);
      finder.start();
      QVERIFY(finished.wait());
      QVERIFY(finder.controllers().isEmpty());
    }
  }

  // A firewall that drops the answers to a broadcast lets the answer to a direct question through.
  void asksEveryAddress()
  {
#ifdef Q_OS_MACOS
    QSKIP("macOS has only one loopback address");
#endif
    const auto port = freePort();
    const QHostAddress there("127.0.0.6");
    QUdpSocket holder;
    QVERIFY(holder.bind(there, 0));
    Responder responder(profile(), [there] { return QList<Network>{{there, 8, 0, there}}; }, port);
    Finder finder({[] { return QList<Network>{{kHere, 28, 0, QHostAddress("192.0.2.255")}}; }, port, 200});
    QSignalSpy found(&finder, &Finder::found);
    finder.start();
    QVERIFY(found.wait());
    QCOMPARE(finder.controllers().value(0).addresses, QStringList("127.0.0.6"));
  }

  void countsAControllerOnce()
  {
    const Network wired{QHostAddress("192.168.7.10"), 24, 1, {}}, wireless{QHostAddress("10.1.0.5"), 16, 2, {}};
    Finder finder({[] { return QList<Network>(); }, kPort, 1000});
    QSignalSpy found(&finder, &Finder::found), changed(&finder, &Finder::changed);
    finder.start();
    finder.take(wired, answer(finder), QHostAddress("192.168.7.2"), kPort);
    finder.take(wired, answer(finder), QHostAddress("192.168.7.2"), kPort);
    finder.take(wireless, answer(finder, kIdentity, "Someone else"), QHostAddress("10.1.3.4"), kPort);
    finder.take(wired, answer(finder, kOther, "Studio Mac"), QHostAddress("192.168.7.3"), kPort);
    QCOMPARE(found.size(), 2);
    QCOMPARE(changed.size(), 1);
    QCOMPARE(finder.controllers().size(), 2);
    QCOMPARE(finder.controllers().at(0).addresses, QStringList({"192.168.7.2", "10.1.3.4"}));
    QCOMPARE(finder.controllers().at(0).name, "Studio Mac");
  }

  void believesOnlyAnswersToItsQuestion()
  {
    const Network network{QHostAddress("192.168.7.10"), 24, 1, {}};
    const QHostAddress there("192.168.7.2");
    Finder finder({[] { return QList<Network>(); }, kPort, 1000});
    finder.start();
    const auto good = answer(finder);
    finder.take(network, answerPacket({QByteArray(kTokenSize, 'x'), kIdentity, {}, "Mac", kPort}), there, kPort);
    finder.take(network, good, there, kPort + 1);
    finder.take(network, good, QHostAddress("192.168.8.2"), kPort);
    finder.take(network, good + '\0', there, kPort);
    finder.take(network, good.chopped(1), there, kPort);
    finder.take(network, QByteArray(9000, 'x'), there, kPort);
    QVERIFY(finder.controllers().isEmpty());
    for (int i = 0; i < 200; ++i)
      finder.take(network, answer(finder, QStringLiteral("%1").arg(i, 64, 16, QLatin1Char('0'))), there, kPort);
    QCOMPARE(finder.controllers().size(), 64);
  }

  void recoversOnlyThePairedController()
  {
    const auto port = freePort();
    Recovery recovery({loopback, port, 20}, {{40, 40}, 60'000});
    QSignalSpy proposed(&recovery, &Recovery::proposed);
    {
      Responder stranger(profile(kOther), loopback, port);
      recovery.update({kIdentity, {"192.0.2.7"}, kPort});
      QVERIFY(!proposed.wait(400));
    }
    {
      Responder otherPort(profile(kIdentity, 24999), loopback, port);
      QVERIFY(!proposed.wait(400));
    }
    Responder responder(profile(), loopback, port);
    QVERIFY(proposed.wait());
    QCOMPARE(proposed.first().first().toString(), "127.0.0.1");
    QVERIFY(recovery.isTrying());
    // Nothing else is proposed while the core tries it.
    recovery.update({kIdentity, {"127.0.0.1", "192.0.2.7"}, kPort});
    QVERIFY(!proposed.wait(300));
    recovery.update({});
    QVERIFY(!recovery.isTrying());
    QVERIFY(!proposed.wait(300));
  }

  void doesNotLookWhileThereIsNoNeed()
  {
    const auto port = freePort();
    Responder responder(profile(), loopback, port);
    Recovery recovery({loopback, port, 20}, {{150}, 60'000});
    QSignalSpy proposed(&recovery, &Recovery::proposed);
    recovery.update({{}, {"192.0.2.7"}, kPort});
    QVERIFY(!proposed.wait(300));
    // Reachable again before the time is up.
    recovery.update({kIdentity, {"192.0.2.7"}, kPort});
    QTest::qWait(50);
    recovery.update({});
    QVERIFY(!proposed.wait(300));
    // The controller answers from the address that is already being tried.
    recovery.update({kIdentity, {"127.0.0.1"}, kPort});
    QVERIFY(!proposed.wait(500));
  }

  void givesUpAnAddress()
  {
    const auto port = freePort();
    Responder responder(profile(), loopback, port);
    Recovery recovery({loopback, port, 20}, {{20, 20}, 100});
    QSignalSpy proposed(&recovery, &Recovery::proposed), abandoned(&recovery, &Recovery::abandoned);
    recovery.update({kIdentity, {"192.0.2.7"}, kPort});
    QVERIFY(abandoned.wait());
    QCOMPARE(proposed.size(), 1);
    QVERIFY(!recovery.isTrying());
    // One whole search without it, then it gets another chance.
    QVERIFY(proposed.wait());
    recovery.refused();
    QVERIFY(!recovery.isTrying());
    QCOMPARE(abandoned.size(), 1);
  }

  void keepsTheChosenAddress()
  {
    QTemporaryDir folder;
    Settings::setSettingsFile(folder.filePath("DeskSkim.conf"));
    Settings::setStateFile(folder.filePath("DeskSkim.state"));
    const auto choose = [](const QString &host) { Settings::setValue(Settings::Client::RemoteHost, host); };
    QVERIFY(serverAddresses().isEmpty());
    choose("192.168.7.2, studio.local,");
    QCOMPARE(serverAddresses(), QStringList({"192.168.7.2", "studio.local"}));
    choose("studio.local");
    setFoundAddress({"192.168.7.9", kIdentity, false});
    QCOMPARE(serverAddresses(), QStringList({"192.168.7.9", "studio.local"}));
    setFoundAddress({"192.168.7.9", kIdentity, true});
    QCOMPARE(serverAddresses(), QStringList({"studio.local", "192.168.7.9"}));
    // Without certificates nobody could tell.
    Settings::setValue(Settings::Security::TlsEnabled, false);
    QCOMPARE(serverAddresses(), QStringList("studio.local"));
    Settings::setValue(Settings::Security::TlsEnabled, true);
    // It belongs to the address it was found for.
    choose("other.local");
    QCOMPARE(serverAddresses(), QStringList("other.local"));
    QVERIFY(foundAddress().address.isEmpty());
    choose("studio.local");
    clearFoundAddress();
    QCOMPARE(serverAddresses(), QStringList("studio.local"));

    // A port in the address goes before the one in the settings.
    Settings::setValue(Settings::Core::Port, 24881);
    const auto chosen = [&choose](const QString &address) {
      choose(address);
      const auto [host, port] = chosenController();
      return host + u' ' + QString::number(port);
    };
    QCOMPARE(chosen("studio.local"), QStringLiteral("studio.local 24881"));
    QCOMPARE(chosen("studio.local:24900, 192.168.7.2"), QStringLiteral("studio.local 24900"));
    QCOMPARE(chosen("fd00::7"), QStringLiteral("fd00::7 24881"));
    QCOMPARE(chosen("[fd00::7]:24900"), QStringLiteral("fd00::7 24900"));
    choose("studio.local:24900");
    setFoundAddress({"192.168.7.9:24900", kIdentity, true});
    QCOMPARE(serverAddresses(), QStringList({"studio.local:24900", "192.168.7.9:24900"}));
  }

  void prefersTheControllerThatWasFound()
  {
    using Answer = Admission::Answer;
    QTemporaryDir folder;
    Settings::setSettingsFile(folder.filePath("DeskSkim.conf"));
    Settings::setStateFile(folder.filePath("DeskSkim.state"));
    Settings::setValue(Settings::Security::TlsEnabled, true);
    Settings::setValue(Settings::Client::RemoteHost, QStringLiteral("studio.local"));
    Admission admission;
    // Without a found address every trusted controller is as good as before.
    QCOMPARE(admission.ask("studio.local", kOther), Answer::Yes);
    setFoundAddress({"192.168.7.9:24900", kIdentity, true});
    QCOMPARE(admission.ask("studio.local", kIdentity), Answer::Yes);
    // The name leads to another one, maybe under several addresses: the found address has to be tried first.
    for (int i = 0; i < 3; ++i) {
      admission.trying("studio.local");
      QCOMPARE(admission.ask("studio.local", kOther), Answer::Later);
    }
    admission.trying("192.168.7.9");
    admission.trying("studio.local");
    QCOMPARE(admission.ask("studio.local", kOther), Answer::Yes);
    // And again the next time.
    QCOMPARE(admission.ask("studio.local", kOther), Answer::Later);
    admission.trying("192.168.7.9");
    QCOMPARE(admission.ask("192.168.7.9", kIdentity), Answer::Yes);
    QCOMPARE(admission.ask("studio.local", kOther), Answer::Later);
    // The found address is for one controller, whoever else this computer trusts.
    QCOMPARE(admission.ask("192.168.7.9", kOther), Answer::No);
    // During an attempt the core comes from the found address already.
    setFoundAddress({"192.168.7.9", kIdentity, false});
    QCOMPARE(Admission().ask("studio.local", kOther), Answer::Yes);
  }
};
} // namespace deskskim::discovery

QTEST_GUILESS_MAIN(deskskim::discovery::DiscoveryTests)
#include "discovery_test.moc"
