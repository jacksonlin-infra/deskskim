#include "peer_files.h"
#include "peer_protocol.h"
#include "peer_store.h"
#include <QApplication>
#include <QDesktopServices>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

using namespace deskskim::peer;
class PeerFileTests : public QObject
{
  Q_OBJECT
  QTemporaryDir testCache;
  QString openedPath;
  Q_INVOKABLE void openedFile(const QUrl &url)
  {
    openedPath = url.toLocalFile();
  }

private Q_SLOTS:
  void initTestCase()
  {
    QVERIFY(testCache.isValid());
    QStandardPaths::setTestModeEnabled(true);
    qputenv("DESKSKIM_FILES", "1");
  }

  void save_data()
  {
    QTest::addColumn<QByteArray>("content");
    QTest::addColumn<bool>("damage");
    QTest::newRow("empty") << QByteArray() << false;
    QTest::newRow("multiple chunks") << QByteArray(2 * chunkSize + 3, 'q') << false;
    QTest::newRow("corrupt digest") << QByteArray("content") << true;
  }
  void usesCompactFileSizes()
  {
    QCOMPARE(fileSizeLabel(0), QStringLiteral("0 B"));
    QCOMPARE(fileSizeLabel(1023), QStringLiteral("1023 B"));
    QCOMPARE(fileSizeLabel(73728), QStringLiteral("72 KB"));
    QCOMPARE(fileSizeLabel(65843472), QStringLiteral("62.8 MB"));
    QCOMPARE(fileSizeLabel(1610612736), QStringLiteral("1.5 GB"));
  }
  void save()
  {
    QFETCH(QByteArray, content);
    QFETCH(bool, damage);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString result;
    const QString source = dir.filePath("源.txt"), target = dir.filePath("inbox/源.txt");
    QVERIFY(writeObject(policyPath(testCache.path()), {{"directory", dir.filePath("inbox")}}));
    QFile seed(source);
    QVERIFY(seed.open(QIODevice::WriteOnly));
    QCOMPARE(seed.write(content), content.size());
    seed.close();
    Files *recipient = nullptr;
    int chunks = 0;
    Files sender(
        [&](QString to, QJsonObject msg) {
          QCOMPARE(to, QString("target"));
          if (msg["op"] == "chunk")
            ++chunks;
          if (damage && msg["op"] == "end")
            msg["sha"] = "bad";
          QTimer::singleShot(0, this, [&, msg] { recipient->receive("source", "test source", msg); });
        },
        [&](QString status) { result = status; }, [] { return false; }, testCache.path()
    );
    Files receiver(
        [&](QString to, QJsonObject msg) {
          QCOMPARE(to, QString("source"));
          QTimer::singleShot(0, this, [&, msg] { sender.receive("target", "test target", msg); });
        },
        [](QString) {}, [] { return false; }, testCache.path()
    );
    recipient = &receiver;
    sender.offer("target", source);
    QTRY_COMPARE(receiver.receiptState()["stage"].toString(), QString("waiting"));
    QVERIFY(QApplication::topLevelWidgets().isEmpty());
    QCOMPARE(chunks, 0);
    QVERIFY(!QFileInfo::exists(target));
    receiver.respond(receiver.receiptState()["id"].toString(), "receive");
    QTRY_VERIFY(!sender.busy() && !receiver.busy());
    QCOMPARE(receiver.receiptState()["stage"].toString(), damage ? QString("failed") : QString("saved"));
    QCOMPARE(chunks, (content.size() + chunkSize - 1) / chunkSize);
    QCOMPARE(QFileInfo::exists(target), !damage);
    if (!damage) {
      QFile saved(target);
      QVERIFY(saved.open(QIODevice::ReadOnly));
      QCOMPARE(saved.readAll(), content);
    }
    QVERIFY(QDir(dir.filePath("inbox")).entryList({".deskskim-*"}, QDir::Files | QDir::Hidden).isEmpty());
  }
  void openOnlyAfterVerifiedCompletion()
  {
    openedPath.clear();
    QDesktopServices::setUrlHandler("file", this, "openedFile");
    auto cleanup = qScopeGuard([this] {
      QDesktopServices::unsetUrlHandler("file");
      if (!openedPath.isEmpty()) {
        QFileInfo file(openedPath);
        QFile::remove(openedPath);
        QDir().rmdir(file.absolutePath());
      }
    });
    QJsonObject last;
    QTemporaryDir dir;
    QVERIFY(writeObject(policyPath(testCache.path()), {{"directory", dir.path()}}));
    Files receiver([&](QString, QJsonObject msg) { last = msg; }, [](QString) {}, [] { return false; }, testCache.path());
    const auto id = uuid();
    receiver.receive("a", "source", {{"op", "offer"}, {"id", id}, {"name", "demo.txt"}, {"size", 5}});
    QCOMPARE(receiver.receiptState()["stage"].toString(), QString("waiting"));
    receiver.respond(uuid(), "receiveAndOpen");
    QVERIFY(last.isEmpty());
    receiver.respond(id, "receiveAndOpen");
    QCOMPARE(last["op"].toString(), QString("accept"));
    receiver.receive("a", "source", {{"op", "chunk"}, {"id", id}, {"offset", 0}, {"data", "aGVsbG8="}});
    QVERIFY(openedPath.isEmpty());
    const auto hash = QString::fromLatin1(QCryptographicHash::hash("hello", QCryptographicHash::Sha256).toHex());
    receiver.receive("a", "source", {{"op", "end"}, {"id", id}, {"sha", hash}});
    QCOMPARE(last["op"].toString(), QString("complete"));
    QFile saved(openedPath);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QCOMPARE(saved.readAll(), QByteArray("hello"));
  }

  void directReceivePersistsBeforeAutomaticOpening()
  {
    QTemporaryDir dir;
    const QString identity(64, QChar('a'));
    QVERIFY(writeObject(policyPath(testCache.path()), {{"directory", dir.path()}, {"directReceive", true},
                        {"autoOpen", true}, {"directSources", QJsonArray{identity}}}));
    openedPath.clear();
    QDesktopServices::setUrlHandler("file", this, "openedFile");
    auto cleanup = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
    QJsonObject last;
    Files receiver([&](QString, QJsonObject msg) { last = msg; }, [](QString) {}, [] { return false; }, testCache.path());
    const auto id = uuid();
    receiver.receive("a", "verified source", {{"op", "offer"}, {"id", id}, {"name", "demo.txt"}, {"size", 5}}, identity);
    QCOMPARE(last["op"], QJsonValue("accept"));
    QCOMPARE(receiver.receiptState()["stage"].toString(), QString("receiving"));
    receiver.receive("a", "verified source", {{"op", "chunk"}, {"id", id}, {"offset", 0}, {"data", "aGVsbG8="}});
    QCOMPARE(receiver.state()["bytes"].toInt(), 5);
    QVERIFY(openedPath.isEmpty());
    const auto hash = QString::fromLatin1(QCryptographicHash::hash("hello", QCryptographicHash::Sha256).toHex());
    receiver.receive("a", "verified source", {{"op", "end"}, {"id", id}, {"sha", hash}});
    QCOMPARE(last["op"], QJsonValue("complete"));
    QCOMPARE(openedPath, dir.filePath("demo.txt"));
    QCOMPARE(receiver.receiptState()["stage"].toString(), QString("opened"));
    QCOMPARE(receiver.receiptState()["path"].toString(), openedPath);
    auto row = readObject(testCache.filePath("history/" + id + "-in.json"));
    QCOMPARE(row["peer"], QJsonValue("verified source"));
    QCOMPARE(row["path"].toString(), openedPath);
    QCOMPARE(row["status"], QJsonValue("已保存并打开"));
  }

  void globalFileSwitchOverridesLegacyLists()
  {
    QTemporaryDir folder;
    const QString oldSender(64, QChar('a')), newSender(64, QChar('b'));
    QJsonObject policy{{"directory", folder.path()}, {"receiveFiles", true}, {"restrictFileSources", true},
                       {"fileSources", QJsonArray{oldSender}}, {"directReceive", false},
                       {"directSources", QJsonArray{oldSender}}, {"linkSources", QJsonArray{oldSender}}};
    QVERIFY(writeObject(policyPath(testCache.path()), policy));
    QJsonObject last;
    Files receiver([&](QString, QJsonObject msg) { last = msg; }, [](QString) {}, [] { return false; }, testCache.path());
    const auto id = uuid();
    const QJsonObject offer{{"op", "offer"}, {"id", id}, {"name", "test.txt"}, {"size", 3}};
    receiver.receive("mac", "MacBook", offer, newSender);
    QCOMPARE(receiver.receiptState()["stage"], QJsonValue("waiting"));
    QVERIFY(last.isEmpty());
    policy["receiveFiles"] = false;
    QVERIFY(writeObject(policyPath(testCache.path()), policy));
    receiver.respond(id, "receive");
    QCOMPARE(last["op"], QJsonValue("cancel"));
    QVERIFY(QDir(folder.path()).isEmpty());
    removeLegacySharingLists(policy);
    QCOMPARE(policy.keys().size(), 3);
    QVERIFY(!receivesLinks(policy));
    policy["receiveLinks"] = true;
    QVERIFY(receivesLinks(policy));
  }

  void oneConfirmationTransfersEveryFileInTheManifest()
  {
    QTemporaryDir dir;
    const auto inbox = dir.filePath("inbox");
    QVERIFY(writeObject(policyPath(testCache.path()), {{"directory", inbox}}));
    QStringList paths;
    for (const auto &name : {"first.txt", "second.txt"}) {
      QFile file(dir.filePath(name));
      QVERIFY(file.open(QIODevice::WriteOnly));
      QCOMPARE(file.write(name), qint64(qstrlen(name)));
      paths.append(file.fileName());
    }
    Files *recipient = nullptr;
    QStringList completed;
    Files sender([&](QString, QJsonObject message) {
      QTimer::singleShot(0, this, [&, message] { recipient->receive("source", "sender", message); });
    }, [](QString) {}, [] { return false; }, testCache.path());
    Files receiver([&](QString, QJsonObject message) {
      if (message["op"] == "complete")
        completed.append(message["id"].toString());
      QTimer::singleShot(0, this, [&, message] { sender.receive("target", "receiver", message); });
    }, [](QString) {}, [] { return false; }, testCache.path());
    recipient = &receiver;
    sender.offerMany("target", paths, "receiver", {});
    QTRY_COMPARE(receiver.receiptState()["stage"].toString(), QString("waiting"));
    const auto first = receiver.receiptState();
    QCOMPARE(first["members"].toArray().size(), 2);
    receiver.respond(first["id"].toString(), "receive");
    QTRY_COMPARE(completed.size(), 2);
    QCOMPARE(receiver.receiptState()["key"], first["key"]);
    QCOMPARE(receiver.receiptState()["stage"].toString(), QString("saved"));
    QTRY_VERIFY(!sender.busy() && !receiver.busy());
    for (const auto &name : {"first.txt", "second.txt"}) {
      QFile file(QDir(inbox).filePath(name));
      QVERIFY(file.open(QIODevice::ReadOnly));
      QCOMPARE(file.readAll(), QByteArray(name));
    }
  }

  void rejectsNonWebClipboardValues()
  {
    QVERIFY(!website(" https://example.test/path?q=1#section ").isEmpty());
    for (const auto &invalid : {"file:///tmp/x", "https://name@example.test", "https://@example.test",
                                "https://one.test\nhttps://two.test", "https://one.test\\path"})
      QVERIFY2(website(invalid).isEmpty(), invalid);
  }

  void refusedOfferAndDisconnect()
  {
    QJsonObject last;
    bool locked = true;
    Files receiver([&](QString, QJsonObject msg) { last = msg; }, [](QString) {}, [&] { return locked; }, testCache.path());
    QJsonObject msg{{"op", "offer"}, {"id", uuid()}, {"name", "item.txt"}, {"size", 123}};
    receiver.receive("a", "source", msg);
    QCOMPARE(last["op"].toString(), QString("cancel"));
    QVERIFY(!receiver.busy());
    locked = false;
    msg["name"] = "../elsewhere";
    last = {};
    receiver.receive("a", "source", msg);
    QCOMPARE(last["op"].toString(), QString("cancel"));
    msg["name"] = "item.txt";
    receiver.receive("a", "source", msg);
    QVERIFY(receiver.busy());
    receiver.lost("other");
    QVERIFY(receiver.busy());
    receiver.lost("a");
    QVERIFY(!receiver.busy());
    QCOMPARE(receiver.receiptState()["stage"].toString(), QString("failed"));
  }
};
QTEST_MAIN(PeerFileTests)
#include "peer_files_test.moc"
