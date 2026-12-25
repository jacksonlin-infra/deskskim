// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "identity.h"
#include "peer_store.h"
#include "service.h"

#include <QLibraryInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>
#ifdef Q_OS_WIN
#include <windows.h>
#include <aclapi.h>
#endif

using namespace deskskim;
using namespace deskskim::phone;
using namespace std::chrono_literals;

namespace {
struct Reply
{
  int status = 0;
  QByteArray head, body;
  QByteArray header(const QByteArray &name) const
  {
    for (const auto &line : head.split('\n'))
      if (line.toLower().startsWith(name.toLower() + ':'))
        return line.mid(name.size() + 1).trimmed();
    return {};
  }
  QJsonObject json() const
  {
    return QJsonDocument::fromJson(body).object();
  }
};

// Reads one response. A connection that closes without one leaves status 0.
Reply readReply(QTcpSocket &socket, int timeout = 5000, bool headOnly = false)
{
  QByteArray data;
  QDeadlineTimer deadline(timeout);
  while (!deadline.hasExpired()) {
    data += socket.readAll();
    const auto end = data.indexOf("\r\n\r\n");
    if (end >= 0) {
      Reply reply;
      reply.head = data.left(end);
      reply.status = reply.head.split(' ').value(1).toInt();
      reply.body = data.mid(end + 4);
      if (headOnly || reply.body.size() >= reply.header("Content-Length").toLongLong())
        return reply;
    }
    if (socket.state() == QAbstractSocket::UnconnectedState && socket.bytesAvailable() == 0)
      break;
    QTest::qWait(1);
  }
  return {};
}

struct Fixture
{
  QTemporaryDir directory;
  QList<QJsonObject> events;
  QList<Network> networks{{"test", "Test", QHostAddress(QHostAddress::LocalHost)}};
  bool locked = false;
  Settings settings;
  std::unique_ptr<Service> service;
  QByteArray cookie;

  Fixture()
  {
    settings.root = directory.filePath("sharing");
    settings.computer = "Office";
    settings.networks = [this] { return networks; };
    settings.locked = [this] { return locked; };
    settings.port = 0;
    settings.guess = 0ms;
    settings.check = 20ms;
    peer::writeObject(peer::policyPath(settings.root), {{"directory", inbox()}});
  }
  QString inbox() const
  {
    return directory.filePath("inbox");
  }
  void start(QJsonObject options = {})
  {
    options["op"] = "start";
    service = std::make_unique<Service>(settings, [this](const QJsonObject &event) { events.append(event); });
    service->command(options);
  }
  QList<QJsonObject> all(const char *op) const
  {
    QList<QJsonObject> result;
    for (const auto &event : events)
      if (event["op"] == op)
        result.append(event);
    return result;
  }
  QJsonObject last(const char *op) const
  {
    const auto found = all(op);
    return found.isEmpty() ? QJsonObject{} : found.last();
  }
  QString reason() const
  {
    return last("ended")["reason"].toString();
  }
  QString code() const
  {
    return last("qr")["url"].toString().section('#', 1);
  }
  quint16 port() const
  {
    return quint16(last("qr")["port"].toInt());
  }
  QByteArray host() const
  {
    return "127.0.0.1:" + QByteArray::number(port());
  }
  QByteArray origin() const
  {
    return (last("qr")["encrypted"].toBool() ? "https://" : "http://") + host();
  }
  std::unique_ptr<QTcpSocket> connect(bool secure = false) const
  {
    std::unique_ptr<QTcpSocket> socket(secure ? new QSslSocket : new QTcpSocket);
    if (secure)
      static_cast<QSslSocket *>(socket.get())->setPeerVerifyMode(QSslSocket::VerifyNone);
    socket->connectToHost(QHostAddress::LocalHost, port());
    QDeadlineTimer deadline(3000);
    while (socket->state() != QAbstractSocket::ConnectedState && socket->state() != QAbstractSocket::UnconnectedState &&
           !deadline.hasExpired())
      QTest::qWait(1);
    if (secure && socket->state() == QAbstractSocket::ConnectedState)
      static_cast<QSslSocket *>(socket.get())->startClientEncryption();
    return socket;
  }
  QByteArray head(const QByteArray &method, const QByteArray &path, qint64 length, const QByteArray &extra = {}) const
  {
    QByteArray result = method + ' ' + path + " HTTP/1.1\r\nHost: " + host() + "\r\n";
    if (method != "GET" && method != "HEAD")
      result += "Origin: " + origin() + "\r\nContent-Length: " + QByteArray::number(length) + "\r\n";
    if (!cookie.isEmpty())
      result += "Cookie: " + cookie + "\r\n";
    return result + extra + "\r\n";
  }
  Reply send(const QByteArray &method, const QByteArray &path, const QByteArray &body = {}, const QByteArray &extra = {})
  {
    return raw(head(method, path, body.size(), extra) + body, method == "HEAD");
  }
  Reply raw(const QByteArray &bytes, bool headOnly = false) const
  {
    const auto socket = connect(last("qr")["encrypted"].toBool());
    socket->write(bytes);
    return readReply(*socket, 5000, headOnly);
  }
  Reply claim(const QString &guess, const QByteArray &agent = "Mozilla/5.0 (iPhone; CPU iPhone OS 26_1 like Mac OS X)",
              bool touch = true)
  {
    const auto body = QJsonDocument(QJsonObject{{"code", guess}, {"touch", touch}}).toJson(QJsonDocument::Compact);
    return send("POST", "/api/claim?page=tab&turn=1", body, "User-Agent: " + agent + "\r\n");
  }
  bool join()
  {
    const auto reply = claim(code());
    cookie = reply.header("Set-Cookie").split(';').first();
    return reply.status == 204 && !cookie.isEmpty();
  }
  QString add(const QString &name, const QByteArray &content)
  {
    const auto path = directory.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
      return {};
    file.close();
    service->command({{"op", "add"}, {"paths", QJsonArray{path}}});
    return last("added")["file"].toObject()["id"].toString();
  }
  Reply upload(const QByteArray &name, const QByteArray &content, const QByteArray &key = "k1")
  {
    return send("POST", "/api/upload?key=" + key + "&name=" + name.toPercentEncoding(), content);
  }
  // Short times for the tests of the phone's presence.
  void quick()
  {
    settings.hold = 500ms;
    settings.look = 20ms;
    settings.silence = 200ms;
    settings.settle = 60ms;
    settings.comeback = 350ms;
  }
  QString presence() const
  {
    const auto found = all("presence");
    return found.isEmpty() ? QString() : found.last()["present"].toBool() ? "here" : "away";
  }
  Reply report(int turn, const QByteArray &state)
  {
    return send("POST", "/api/presence?page=tab&turn=" + QByteArray::number(turn) + "&state=" + state, "{}");
  }
  Reply ask(int turn, const QByteArray &extra = {})
  {
    return send("GET", "/api/state?page=tab&turn=" + QByteArray::number(turn) + extra);
  }
  std::unique_ptr<QTcpSocket> wait(int turn, qint64 revision) const
  {
    auto socket = connect();
    socket->write(head("GET", "/api/state?page=tab&turn=" + QByteArray::number(turn) + "&after=" + QByteArray::number(revision), 0));
    socket->flush();
    return socket;
  }
  QStringList saved() const
  {
    return QDir(inbox()).entryList(QDir::Files | QDir::Hidden | QDir::System, QDir::Name);
  }
  bool portOpen() const
  {
    // Taking the port tells the same as connecting, and Windows would retry a refused connection for seconds.
    return !QTcpServer().listen(QHostAddress::LocalHost, port());
  }
};

QByteArray readFile(const QString &path)
{
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("unreadable");
}
} // namespace

class PhoneServiceTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase()
  {
    QStandardPaths::setTestModeEnabled(true);
    // Before any other use of TLS in this process, the way the service itself does it.
    QVERIFY(QSslSocket::setActiveBackend("openssl"));
  }

  void showsAddressAndCode()
  {
    Fixture test;
    test.start();
    const auto qr = test.last("qr");
    QCOMPARE(qr["address"].toString(), QStringLiteral("127.0.0.1"));
    QCOMPARE(qr["url"].toString(), QString("http://%1/#%2").arg(QString::fromLatin1(test.host()), test.code()));
    QVERIFY(QRegularExpression("^[2-9a-hjkmnp-z]{6}$").match(test.code()).hasMatch());
    QCOMPARE(qr["encrypted"].toBool(true), false);
    const auto rows = qr["rows"].toArray();
    QCOMPARE(rows.size(), qr["size"].toInt());
    QVERIFY(rows[0].toString().startsWith("11111110"));
    for (const auto &row : rows)
      QCOMPARE(row.toString().size(), rows.size());
    QCOMPARE(test.last("networks")["selected"].toString(), QStringLiteral("test"));
    QCOMPARE(test.send("GET", "/").status, 200);
  }

  void codeWorksOnce()
  {
    Fixture test;
    test.start();
    const auto code = test.code();
    QVERIFY(test.join());
    QCOMPARE(test.last("phone")["name"].toString(), QStringLiteral("iPhone"));
    QCOMPARE(test.last("phone")["type"].toString(), QStringLiteral("iphone"));
    const auto mine = std::exchange(test.cookie, {});
    QCOMPARE(test.claim(code).status, 410);
    QCOMPARE(test.claim("").status, 410);
    QCOMPARE(test.all("phone").size(), 1);
    // The page keeps its access after a reload.
    test.cookie = mine;
    QCOMPARE(test.send("GET", "/api/state").status, 200);
  }

  void recognizesPhones_data()
  {
    QTest::addColumn<QByteArray>("agent");
    QTest::addColumn<bool>("touch");
    QTest::addColumn<QString>("type");
    QTest::newRow("android") << QByteArray("Mozilla/5.0 (Linux; Android 16; K) Chrome/140 Mobile") << true << "android";
    QTest::newRow("ipad") << QByteArray("Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) Safari/605") << true << "ipad";
    QTest::newRow("mac") << QByteArray("Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) Safari/605") << false << "other";
  }
  void recognizesPhones()
  {
    QFETCH(QByteArray, agent);
    QFETCH(bool, touch);
    QFETCH(QString, type);
    Fixture test;
    test.start();
    QCOMPARE(test.claim(test.code(), agent, touch).status, 204);
    QCOMPARE(test.last("phone")["type"].toString(), type);
  }

  void replacesCodeAfterTenWrongGuesses()
  {
    Fixture test;
    test.start();
    const auto first = test.code();
    for (int i = 0; i < maxGuesses - 1; ++i)
      QCOMPARE(test.claim("wrong1").status, 403);
    QCOMPARE(test.code(), first);
    QCOMPARE(test.claim("wrong1").status, 403);
    const auto second = test.code();
    QVERIFY(second != first);
    QCOMPARE(test.claim(first).status, 403);
    QCOMPARE(test.claim(second).status, 204);
  }

  void requiresCredential()
  {
    Fixture test;
    test.start();
    const auto id = test.add("secret.pdf", "content");
    const QList<std::pair<QByteArray, QByteArray>> requests{
        {"GET", "/api/state"}, {"GET", "/api/files/" + id.toLatin1()}, {"HEAD", "/api/files/" + id.toLatin1()},
        {"POST", "/api/upload?key=a&name=a.txt"}, {"POST", "/api/cancel?key=a"}, {"POST", "/api/cancel?file=" + id.toLatin1()},
        {"POST", "/api/leave"}, {"POST", "/api/presence?state=closed"}, {"GET", "/api/other"}};
    const auto refused = [&] {
      for (const auto &[method, path] : requests)
        if (test.send(method, path, method == "POST" ? "body" : "").status != 401)
          return false;
      return test.reason().isEmpty() && test.all("transfer").isEmpty();
    };
    // Nobody is connected: no credential, an empty one, a made-up one.
    QVERIFY(refused());
    test.cookie = "deskskim_phone=";
    QVERIFY(refused());
    test.cookie = "deskskim_phone=" + QByteArray(64, 'a');
    QVERIFY(refused());
    test.cookie.clear();
    QVERIFY(test.join());
    const auto mine = test.cookie;
    // A phone is connected, and somebody else tries.
    test.cookie = "deskskim_phone=" + QByteArray(64, 'a');
    QVERIFY(refused());
    test.cookie = mine.chopped(1);
    QVERIFY(refused());
    test.cookie.clear();
    QVERIFY(refused());
    test.cookie = mine;
    QCOMPARE(test.send("GET", "/api/files/" + id.toLatin1()).body, QByteArray("content"));
    QVERIFY(test.saved().isEmpty());
  }

  void credentialEndsWithTheConnection()
  {
    Fixture test;
    test.start();
    QVERIFY(test.join());
    test.service->command({{"op", "disconnect"}});
    QCOMPARE(test.reason(), QStringLiteral("disconnected"));
    QVERIFY(!test.portOpen());
    // The next QR window does not accept it either.
    test.events.clear();
    test.start();
    QCOMPARE(test.send("GET", "/api/state").status, 401);
    QCOMPARE(test.upload("a.txt", "a").status, 401);
  }

  void checksHostAndOrigin()
  {
    Fixture test;
    test.start();
    QVERIFY(test.join());
    const auto request = [&](const QByteArray &method, const QByteArray &path, const QByteArray &headers) {
      return test.raw(method + ' ' + path + " HTTP/1.1\r\nCookie: " + test.cookie + "\r\n" + headers + "\r\n").status;
    };
    const auto host = "Host: " + test.host() + "\r\n";
    QCOMPARE(request("GET", "/api/state", host), 200);
    QCOMPARE(request("GET", "/api/state", "Host: evil.example\r\n"), 421);
    QCOMPARE(request("GET", "/", "Host: evil.example:" + QByteArray::number(test.port()) + "\r\n"), 421);
    QCOMPARE(request("GET", "/api/state", "Host: 127.0.0.1\r\n"), 421);
    QCOMPARE(request("GET", "/api/state", ""), 421);
    QCOMPARE(request("GET", "/api/state", host + host), 400);
    QCOMPARE(request("GET", "/api/state", host + "Origin: http://evil.example\r\n"), 403);
    QCOMPARE(request("GET", "/api/state", host + "Sec-Fetch-Site: cross-site\r\n"), 403);
    QCOMPARE(request("GET", "/api/state", host + "Sec-Fetch-Site: same-origin\r\n"), 200);
    for (const QByteArray origin : {"http://evil.example", "null", "https://127.0.0.1"})
      QCOMPARE(request("POST", "/api/leave", host + "Origin: " + origin + "\r\nContent-Length: 0\r\n"), 403);
    QCOMPARE(request("POST", "/api/leave", host + "Content-Length: 0\r\n"), 403);
    QCOMPARE(request("POST", "/api/claim", host + "Origin: http://evil.example\r\nContent-Length: 0\r\n"), 403);
    // No answer to a preflight request, so other sites cannot send files either.
    QCOMPARE(request("OPTIONS", "/api/upload", host + "Origin: http://evil.example\r\n"), 403);
    QVERIFY(test.reason().isEmpty());
  }

  void refusesMalformedRequests()
  {
    Fixture test;
    test.start();
    const auto host = "Host: " + test.host() + "\r\n";
    for (const QByteArray &request :
         {QByteArray("nonsense\r\n\r\n"), "GET / HTTP/2\r\n" + host + "\r\n", "GET http://other/ HTTP/1.1\r\n" + host + "\r\n",
          "POST /api/claim HTTP/1.1\r\n" + host + "Transfer-Encoding: chunked\r\n\r\n",
          "POST /api/claim HTTP/1.1\r\n" + host + "Content-Length: -1\r\n\r\n",
          "POST /api/claim HTTP/1.1\r\n" + host + "Content-Length: 1\r\nContent-Length: 2\r\n\r\n",
          "GET / HTTP/1.1\r\nX: " + QByteArray(20000, 'a')})
      QCOMPARE(test.raw(request).status, 400);
    QCOMPARE(test.raw("POST /api/claim HTTP/1.1\r\n" + host + "Content-Length: 5000\r\n\r\n").status, 413);
    QCOMPARE(test.send("GET", "/../../etc/passwd").status, 404);
    QCOMPARE(test.send("GET", "/app.js").status, 200);
    QCOMPARE(test.send("GET", "/logo.png").header("Content-Type"), QByteArray("image/png"));
    QCOMPARE(test.send("GET", "/phone_web.qrc").status, 404);
  }

  void keepsConnectionForSeveralRequests()
  {
    Fixture test;
    test.start();
    QVERIFY(test.join());
    const auto socket = test.connect();
    // Two at once, then one more after an upload.
    socket->write(test.head("GET", "/app.css", 0) + test.head("GET", "/api/state", 0));
    QTRY_COMPARE(socket->peek(1 << 20).count("HTTP/1.1 200"), 2);
    socket->readAll();
    socket->write(test.head("POST", "/api/upload?key=k&name=a.txt", 3) + "abc" + test.head("GET", "/app.js", 0));
    QTRY_COMPARE(socket->peek(1 << 20).count("HTTP/1.1 20"), 2);
    QCOMPARE(readFile(test.inbox() + "/a.txt"), QByteArray("abc"));
  }

  void downloadsOnlyListedFiles()
  {
    Fixture test;
    test.start();
    const QByteArray content(3 * 1024 * 1024 + 7, 'p');
    const auto id = test.add(QStringLiteral("报价单 12月.pdf"), content);
    QFile hidden(test.directory.filePath("hidden.txt"));
    QVERIFY(hidden.open(QIODevice::WriteOnly) && hidden.write("hidden") == 6);
    hidden.close();
    QVERIFY(test.join());

    const auto listed = test.send("GET", "/api/state").json()["files"].toArray();
    QCOMPARE(listed.size(), 1);
    QCOMPARE(listed[0].toObject()["name"].toString(), QStringLiteral("报价单 12月.pdf"));
    QVERIFY(!listed[0].toObject().contains("path"));

    const auto reply = test.send("GET", "/api/files/" + id.toLatin1());
    QCOMPARE(reply.status, 200);
    QCOMPARE(reply.body, content);
    QCOMPARE(reply.header("Content-Type"), QByteArray("application/pdf"));
    QCOMPARE(reply.header("Content-Disposition"),
             "attachment; filename*=UTF-8''" + QStringLiteral("报价单 12月.pdf").toUtf8().toPercentEncoding());
    QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("done"));
    QCOMPARE(test.last("transfer")["file"].toString(), id);
    QCOMPARE(test.last("transfer")["bytes"].toInteger(), content.size());

    for (const QByteArray other : {"0", "2", "-1", "", "1/", "01", "../hidden.txt", "%2e%2e%2fhidden.txt", "hidden.txt", "1%00"})
      QCOMPARE(test.send("GET", "/api/files/" + other).status, 404);
    QCOMPARE(test.send("GET", "/api/files/" + QUrl::toPercentEncoding(hidden.fileName())).status, 404);
    for (const QByteArray method : {"DELETE", "PUT", "PATCH", "POST"})
      QCOMPARE(test.send(method, "/api/files/" + id.toLatin1()).status, 404);
    QCOMPARE(readFile(test.directory.filePath(QStringLiteral("报价单 12月.pdf"))), content);

    test.service->command({{"op", "remove"}, {"id", id}});
    QCOMPARE(test.last("removed")["id"].toString(), id);
    QCOMPARE(test.send("GET", "/api/files/" + id.toLatin1()).status, 404);
    // A number is never given to another file.
    QVERIFY(test.add("next.txt", "next") != id);
  }

  void showsOnlyPicturesInTheBrowser()
  {
    Fixture test;
    test.start();
    const auto picture = test.add("photo.JPG", "jpeg").toLatin1();
    const auto script = test.add("drawing.svg", "<svg/>").toLatin1();
    const auto page = test.add("page.html", "<script>").toLatin1();
    QVERIFY(test.join());
    auto reply = test.send("GET", "/api/files/" + picture + "?view=1");
    QCOMPARE(reply.header("Content-Type"), QByteArray("image/jpeg"));
    QVERIFY(reply.header("Content-Disposition").startsWith("inline"));
    QVERIFY(test.send("GET", "/api/files/" + picture).header("Content-Disposition").startsWith("attachment"));
    for (const auto &id : {script, page}) {
      reply = test.send("GET", "/api/files/" + id + "?view=1");
      QVERIFY(reply.header("Content-Disposition").startsWith("attachment"));
      QCOMPARE(reply.header("X-Content-Type-Options"), QByteArray("nosniff"));
    }
    const auto before = test.all("transfer").size();
    reply = test.send("HEAD", "/api/files/" + picture);
    QCOMPARE(reply.header("Content-Length"), QByteArray("4"));
    QCOMPARE(reply.body, QByteArray());
    QCOMPARE(test.all("transfer").size(), before);
  }

  void rejectsUnsuitableOffers()
  {
    Fixture test;
    test.start();
    const auto reason = [&](const QString &path) {
      test.service->command({{"op", "add"}, {"paths", QJsonArray{path}}});
      return test.last("rejected")["reason"].toString();
    };
    QCOMPARE(reason(test.directory.filePath("none.txt")), QStringLiteral("missing"));
    QCOMPARE(reason("relative.txt"), QStringLiteral("missing"));
    QCOMPARE(reason(test.directory.path()), QStringLiteral("notFile"));
    QFile large(test.directory.filePath("large.bin"));
    QVERIFY(large.open(QIODevice::WriteOnly) && large.resize(fileLimit + 1));
    large.close();
    QCOMPARE(reason(large.fileName()), QStringLiteral("tooLarge"));
    QVERIFY(large.resize(fileLimit));
    const auto count = test.all("added").size();
    test.service->command({{"op", "add"}, {"paths", QJsonArray{large.fileName()}}});
    QCOMPARE(test.all("added").size(), count + 1);
    test.add("small.txt", "small");
    const auto smallFile = test.directory.filePath("small.txt");
    while (test.all("added").size() < maxFiles)
      test.service->command({{"op", "add"}, {"paths", QJsonArray{smallFile}}});
    QCOMPARE(reason(smallFile), QStringLiteral("tooMany"));
  }

  void offersFilesWithLongPaths()
  {
    Fixture test;
    test.start();
    const auto folder = QStringLiteral("a folder with a long name ").repeated(4).trimmed();
    const auto path = folder + '/' + folder + '/' + folder + "/report.txt";
    QVERIFY(QDir(test.directory.path()).mkpath(QFileInfo(path).path()));
    const auto id = test.add(path, "far down").toLatin1();
    QVERIFY(test.join());
    QCOMPARE(test.send("GET", "/api/files/" + id).body, QByteArray("far down"));
  }

  void refusesReplacedSource_data()
  {
    QTest::addColumn<QString>("how");
    QTest::newRow("another file, same size") << "replaced";
    QTest::newRow("another file, same size and times") << "twin";
    QTest::newRow("edited, same size") << "edited";
    QTest::newRow("longer") << "longer";
    QTest::newRow("link to another file") << "link";
    QTest::newRow("gone") << "gone";
  }
  void refusesReplacedSource()
  {
    QFETCH(QString, how);
    Fixture test;
    test.start();
    const auto path = test.directory.filePath("photo.png"), other = test.directory.filePath("private.png");
    const auto written = QDateTime::fromMSecsSinceEpoch(1797930131180);
    const auto stamp = [&](const QString &name) {
      QFile file(name);
      return file.open(QIODevice::ReadWrite) && file.setFileTime(written, QFileDevice::FileModificationTime);
    };
    test.add("photo.png", "chosen");
    QVERIFY(stamp(path));
    test.service->command({{"op", "add"}, {"paths", QJsonArray{path}}});
    const auto id = test.last("added")["file"].toObject()["id"].toString().toLatin1();
    QVERIFY(test.join());
    QCOMPARE(test.send("GET", "/api/files/" + id).body, QByteArray("chosen"));
    if (how != "twin")
      QTest::qSleep(20);
    const auto write = [](const QString &name, const QByteArray &content) {
      QFile file(name);
      return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
    };
    QVERIFY(write(other, "secret"));
    if (how == "twin") {
      QVERIFY(stamp(other));
      QCOMPARE(QFileInfo(other).lastModified(), QFileInfo(path).lastModified());
    }
    if (how == "edited" || how == "longer") {
      QVERIFY(write(path, how == "edited" ? "secret" : "secret and longer"));
    } else {
      QVERIFY(QFile::remove(path));
      if (how == "replaced" || how == "twin")
        QVERIFY(QFile::rename(other, path));
      if (how == "link" && !QFile::link(other, path))
        QSKIP("Links need extra rights here.");
    }
    for (const auto &target : {"/api/files/" + id, "/api/files/" + id + "?view=1"}) {
      const auto reply = test.send("GET", target);
      QCOMPARE(reply.status, 409);
      QVERIFY(!reply.body.contains("secret"));
      QCOMPARE(test.last("transfer")["state"].toString(), QStringLiteral("failed"));
      QCOMPARE(test.last("transfer")["error"].toString(), QStringLiteral("source"));
    }
    QCOMPARE(test.send("HEAD", "/api/files/" + id).status, 409);
    if (how == "gone")
      return;
    // Adding it again is the user's choice of the new file.
    if (how != "link") {
      test.service->command({{"op", "add"}, {"paths", QJsonArray{path}}});
      const auto again = test.last("added")["file"].toObject()["id"].toString().toLatin1();
      QVERIFY(again != id);
      QVERIFY(test.send("GET", "/api/files/" + again).body.startsWith("secret"));
    }
  }

  void savesUploadsWithoutReplacing()
  {
    Fixture test;
    test.start();
    QVERIFY(test.join());
    const QByteArray content(2 * 1024 * 1024 + 3, 'v');
    auto reply = test.upload(QStringLiteral("照片 +1.jpg").toUtf8(), content);
    QCOMPARE(reply.status, 201);
    QCOMPARE(reply.json()["name"].toString(), QStringLiteral("照片 +1.jpg"));
    QCOMPARE(test.upload(QStringLiteral("照片 +1.jpg").toUtf8(), "second").json()["name"].toString(), QStringLiteral("照片 +1 (2).jpg"));
    QCOMPARE(test.upload("empty.txt", "").status, 201);
    QCOMPARE(test.saved().size(), 3);
    QCOMPARE(readFile(test.inbox() + QStringLiteral("/照片 +1.jpg")), content);
    QCOMPARE(readFile(test.inbox() + QStringLiteral("/照片 +1 (2).jpg")), QByteArray("second"));

    // The recent files read the same records as for transfers between computers.
    const QDir history(test.settings.root + "/history");
    bool recorded = false;
    QStringList names;
    for (const auto &name : history.entryList({"*-in.json"})) {
      const auto row = peer::readObject(history.filePath(name));
      names.append(row["name"].toString());
      QCOMPARE(names.last(), QFileInfo(row["path"].toString()).fileName());
      recorded |= row["peer"] == "iPhone" && row["direction"] == "in" && row["total"].toInteger() == content.size() &&
                  row["path"].toString() == test.inbox() + QStringLiteral("/照片 +1.jpg");
    }
    QVERIFY(recorded);
    // A second photo of the same name is listed under the name it was saved with.
    QVERIFY(names.contains(QStringLiteral("照片 +1 (2).jpg")));
#ifndef Q_OS_WIN
    const auto others = QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther;
    QVERIFY(!(QFile::permissions(test.inbox() + QStringLiteral("/照片 +1.jpg")) & others));
#endif
    QVERIFY(!QDir(test.settings.root + "/activity").entryList({"file-*-in-requested.json"}).isEmpty());
  }

  void cleansNames_data()
  {
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("cleaned");
    QTest::newRow("plain") << "IMG_4021.jpg" << "IMG_4021.jpg";
    QTest::newRow("parent") << "../../.ssh/authorized_keys" << "authorized_keys";
    QTest::newRow("windows path") << "C:\\Windows\\evil.dll" << "evil.dll";
    QTest::newRow("dots") << ".." << "file";
    QTest::newRow("slash") << "folder/" << "file";
    QTest::newRow("empty") << "" << "file";
    QTest::newRow("spaces") << " . " << "file";
    QTest::newRow("hidden") << ".bashrc" << "_bashrc";
    QTest::newRow("stream") << "a.txt:evil.exe" << "a.txt_evil.exe";
    QTest::newRow("device") << "con.txt" << "_con.txt";
    QTest::newRow("device with space") << "NUL .txt" << "_NUL .txt";
    QTest::newRow("trailing") << "evil.exe. ." << "evil.exe";
    QTest::newRow("reversed") << QStringLiteral("a\u202Egpj.exe") << "a_gpj.exe";
    QTest::newRow("control") << QStringLiteral("a\r\nb\x7f.txt") << "a__b_.txt";
    QTest::newRow("wildcards") << "a*b?c<d>e|f\"g.txt" << "a_b_c_d_e_f_g.txt";
    QTest::newRow("decomposed") << QStringLiteral("e\u0301.txt") << QStringLiteral("\u00e9.txt");
    QTest::newRow("long") << QString(400, u'图') + ".jpeg" << QString(65, u'图') + ".jpeg";
  }
  void cleansNames()
  {
    QFETCH(QString, name);
    QFETCH(QString, cleaned);
    QCOMPARE(cleanFileName(name), cleaned);
    Fixture test;
    test.start();
    QVERIFY(test.join());
    QCOMPARE(test.upload(name.toUtf8(), "content").status, 201);
    QCOMPARE(test.saved(), QStringList{cleaned});
    // Only the inbox and the records were written.
    QCOMPARE(QDir(test.directory.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name),
             QStringList({"inbox", "sharing"}));
  }

  void limitsUploadSize()
  {
    Fixture test;
    test.start();
    QVERIFY(test.join());
    const auto socket = test.connect();
    socket->write(test.head("POST", "/api/upload?key=big&name=big.mov", fileLimit + 1));
    QCOMPARE(readReply(*socket).status, 413);
    QVERIFY(test.all("transfer").isEmpty());
    QVERIFY(test.saved().isEmpty());
    // Exactly 1 GB starts normally, as long as the disk has room.
    if (QStorageInfo(test.directory.path()).bytesAvailable() > 2 * fileLimit) {
      const auto allowed = test.connect();
      allowed->write(test.head("POST", "/api/upload?key=full&name=full.mov", fileLimit) + "start");
      QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("running"));
      QCOMPARE(test.last("transfer")["total"].toInteger(), fileLimit);
      allowed->abort();
      QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("failed"));
    }
    QCOMPARE(test.send("POST", "/api/upload?key=../x&name=a", "a").status, 400);
    QCOMPARE(test.raw("POST /api/upload?key=a&name=a HTTP/1.1\r\nHost: " + test.host() + "\r\nOrigin: " + test.origin() +
                      "\r\nCookie: " + test.cookie + "\r\n\r\n").status, 400);
  }

  void removesBrokenUpload()
  {
    Fixture test;
    test.settings.stall = 300ms;
    test.start();
    QVERIFY(test.join());
    for (const bool hangUp : {true, false}) {
      const auto socket = test.connect();
      socket->write(test.head("POST", "/api/upload?key=broken&name=video.mov", 1000) + QByteArray(400, 'v'));
      QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("running"));
      QTRY_VERIFY(!test.saved().isEmpty());
      QVERIFY(!test.saved().contains("video.mov"));
      if (hangUp)
        socket->abort();
      QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("failed"));
      QCOMPARE(test.last("transfer")["error"].toString(), QStringLiteral("connection"));
      QCOMPARE(test.saved(), QStringList());
      const auto results = test.send("GET", "/api/state").json()["uploads"].toObject();
      QCOMPARE(results["broken"].toObject()["state"].toString(), QStringLiteral("failed"));
    }
  }

  void removesAbandonedUploads()
  {
    Fixture test;
    QVERIFY(QDir().mkpath(test.inbox()));
    const auto place = [&](const QString &name) {
      QFile file(test.inbox() + '/' + name);
      return file.open(QIODevice::WriteOnly);
    };
    QVERIFY(place(".deskskim-phone-old.part") && place(".deskskim-phone-active.part") && place("keep.part"));
    QLockFile active(test.inbox() + "/.deskskim-phone-active.part.lock");
    QVERIFY(active.tryLock(0));
    test.start();
    QCOMPARE(test.saved(), QStringList({".deskskim-phone-active.part", ".deskskim-phone-active.part.lock", "keep.part"}));
  }

  void cancelsOneTransfer()
  {
    Fixture test;
    test.start();
    const auto id = test.add("large.bin", QByteArray(40 * 1024 * 1024, 'd')).toLatin1();
    QVERIFY(test.join());
    const auto upload = test.connect();
    upload->write(test.head("POST", "/api/upload?key=up&name=up.bin", 100) + "part");
    QTRY_COMPARE(test.last("transfer")["name"].toString(), QStringLiteral("up.bin"));
    const auto uploadId = test.last("transfer")["id"].toString();
    // Reads nothing, so that the download stays in progress.
    const auto download = test.connect();
    download->setReadBufferSize(1024);
    download->write(test.head("GET", "/api/files/" + id, 0));
    QTRY_COMPARE(test.last("transfer")["direction"].toString(), QStringLiteral("out"));
    const auto downloadId = test.last("transfer")["id"].toString();

    test.service->command({{"op", "cancel"}, {"id", uploadId}});
    QCOMPARE(test.last("transfer")["state"].toString(), QStringLiteral("cancelled"));
    QCOMPARE(readReply(*upload).json()["error"].toString(), QStringLiteral("cancelled"));
    QCOMPARE(test.saved(), QStringList());
    QCOMPARE(download->state(), QAbstractSocket::ConnectedState);
    test.service->command({{"op", "cancel"}, {"id", downloadId}});
    QCOMPARE(test.last("transfer")["id"].toString(), downloadId);
    QCOMPARE(test.last("transfer")["state"].toString(), QStringLiteral("cancelled"));
    download->setReadBufferSize(0);
    qsizetype received = 0;
    QTRY_VERIFY((received += download->readAll().size(), download->state() == QAbstractSocket::UnconnectedState));
    QVERIFY(received < 40 * 1024 * 1024);
    QCOMPARE(test.upload("next.txt", "next").status, 201);
  }

  void phoneCancelsItsOwnTransfers()
  {
    Fixture test;
    test.start();
    const auto id = test.add("large.bin", QByteArray(40 * 1024 * 1024, 'd')).toLatin1();
    const auto other = test.add("other.bin", QByteArray(40 * 1024 * 1024, 'o')).toLatin1();
    QVERIFY(test.join());
    const auto begin = [&](const QByteArray &file) {
      auto socket = test.connect();
      socket->setReadBufferSize(1024);
      socket->write(test.head("GET", "/api/files/" + file, 0));
      return socket;
    };
    const auto first = begin(id), second = begin(other);
    const auto upload = test.connect(), next = test.connect();
    upload->write(test.head("POST", "/api/upload?key=up&name=up.bin", 100) + "part");
    next->write(test.head("POST", "/api/upload?key=next&name=next.bin", 100) + "part");
    const auto states = [&] {
      QMap<QString, QString> result;
      for (const auto &event : test.all("transfer"))
        result[event["name"].toString()] = event["state"].toString();
      return result;
    };
    QTRY_COMPARE(states().size(), 4);

    // Nothing is chosen by a request without a match.
    for (const QByteArray query : {"", "?key=", "?file=", "?key=other", "?file=99", "?id=1"})
      QCOMPARE(test.send("POST", "/api/cancel" + query).status, 204);
    QCOMPARE(states().values(), QStringList(4, "running"));
    QCOMPARE(test.send("GET", "/api/cancel?key=up").status, 404);

    QCOMPARE(test.send("POST", "/api/cancel?key=up").status, 204);
    QCOMPARE(readReply(*upload).json()["error"].toString(), QStringLiteral("cancelled"));
    QCOMPARE(states()["up.bin"], QStringLiteral("cancelled"));
    QCOMPARE(test.send("POST", "/api/cancel?file=" + id).status, 204);
    QCOMPARE(states()["large.bin"], QStringLiteral("cancelled"));
    QCOMPARE(states()["next.bin"], QStringLiteral("running"));
    QCOMPARE(states()["other.bin"], QStringLiteral("running"));
    const auto rows = test.send("GET", "/api/state").json()["files"].toArray();
    QCOMPARE(rows[0].toObject()["download"].toObject()["state"].toString(), QStringLiteral("cancelled"));
    QCOMPARE(rows[1].toObject()["download"].toObject()["state"].toString(), QStringLiteral("running"));
    // The files stay on the list.
    QCOMPARE(rows.size(), 2);

    // Cancelling the download of a picture leaves the one on the screen alone.
    const auto picture = test.add("photo.png", QByteArray(40 * 1024 * 1024, 'p')).toLatin1();
    const auto shown = begin(picture + "?view=1"), saved = begin(picture + "?key=save");
    const auto running = [&] {
      QMap<QString, QString> rows;
      for (const auto &event : test.all("transfer"))
        if (event["name"].toString() == "photo.png")
          rows[event["id"].toString()] = event["state"].toString();
      return rows.values().count("running");
    };
    QTRY_COMPARE(running(), 2);
    QCOMPARE(test.send("POST", "/api/cancel?file=" + picture).status, 204);
    QCOMPARE(running(), 1);
    const auto row = test.send("GET", "/api/state").json()["files"].toArray()[2].toObject();
    QCOMPARE(row["download"].toObject()["state"].toString(), QStringLiteral("cancelled"));
  }

  void cancelledDownloadStaysCancelled()
  {
    Fixture test;
    test.start();
    const auto id = test.add("large.bin", QByteArray(40 * 1024 * 1024, 'd')).toLatin1();
    QVERIFY(test.join());
    const auto begin = [&](const QByteArray &key) {
      auto socket = test.connect();
      socket->setReadBufferSize(1024);
      socket->write(test.head("GET", "/api/files/" + id + "?key=" + key, 0));
      return socket;
    };
    // Lost on the way: the browser may try again by itself.
    auto download = begin("one");
    QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("running"));
    download->abort();
    QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("failed"));
    for (const bool phone : {true, false}) {
      const QByteArray key = phone ? "one" : "two";
      download = begin(key);
      QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("running"));
      if (phone)
        QCOMPARE(test.send("POST", "/api/cancel?file=" + id).status, 204);
      else
        test.service->command({{"op", "cancel"}, {"id", test.last("transfer")["id"]}});
      QCOMPARE(test.last("transfer")["state"].toString(), QStringLiteral("cancelled"));
      const auto before = test.all("transfer").size();
      QCOMPARE(test.send("GET", "/api/files/" + id + "?key=" + key).status, 404);
      QCOMPARE(test.all("transfer").size(), before);
    }
    // Asked for again by the user.
    QCOMPARE(test.send("GET", "/api/files/" + id + "?key=three").body.size(), 40 * 1024 * 1024);
  }

  void tellsPageAboutDownloads()
  {
    Fixture test;
    test.start();
    const auto id = test.add("photo.png", "picture").toLatin1();
    QVERIFY(test.join());
    const auto download = [&] {
      return test.send("GET", "/api/state").json()["files"].toArray()[0].toObject()["download"].toObject();
    };
    const auto revision = test.send("GET", "/api/state").json()["revision"].toInteger();
    // Looking at a picture is not a download.
    QCOMPARE(test.send("GET", "/api/files/" + id + "?view=1").status, 200);
    QVERIFY(download().isEmpty());
    const auto waiting = test.connect();
    waiting->write(test.head("GET", "/api/state?after=" + QByteArray::number(revision), 0));
    QCOMPARE(test.send("GET", "/api/files/" + id).status, 200);
    QCOMPARE(readReply(*waiting).status, 200);
    QTRY_COMPARE(download()["state"].toString(), QStringLiteral("done"));
    QCOMPARE(download()["bytes"].toInteger(), 7);

    QFile source(test.directory.filePath("photo.png"));
    QVERIFY(source.open(QIODevice::WriteOnly) && source.write("another") == 7);
    source.close();
    QVERIFY(source.remove());
    QCOMPARE(test.send("GET", "/api/files/" + id).status, 409);
    QCOMPARE(download()["state"].toString(), QStringLiteral("failed"));
    QCOMPARE(download()["error"].toString(), QStringLiteral("source"));
  }

  void namesTheFolderWithoutItsPath()
  {
    const auto downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    Fixture test;
    test.start();
    QVERIFY(test.join());
    const auto folder = [&](const QString &path) {
      peer::writeObject(peer::policyPath(test.settings.root), {{"directory", path}});
      const auto state = test.send("GET", "/api/state");
      if (state.body.contains(test.directory.path().toUtf8()) || state.body.contains(downloads.toUtf8()))
        return QString("path");
      return (state.json()["inDownloads"].toBool() ? "in " : "") + state.json()["folder"].toString();
    };
    QCOMPARE(folder({}), QStringLiteral("in DeskSkim"));
    QCOMPARE(folder(downloads + "/Phone/New"), QStringLiteral("in Phone / New"));
    QCOMPARE(folder(test.inbox()), QStringLiteral("inbox"));
  }

  // The page works without the internet, and its look and its texts each have one place.
  void pageKeepsItsRules()
  {
    Fixture test;
    test.start();
    const auto page = QString::fromUtf8(test.send("GET", "/").body), script = QString::fromUtf8(test.send("GET", "/app.js").body);
    auto style = QString::fromUtf8(test.send("GET", "/app.css").body);
    for (const auto &text : {page, script, style})
      QVERIFY(!text.contains("://") && !text.contains("@import"));
    for (const auto *risky : {"innerHTML", "outerHTML", "insertAdjacentHTML", "document.write", "eval("})
      QVERIFY2(!script.contains(QLatin1String(risky)), risky);
    QVERIFY(!page.contains(" style=") && !page.contains("<style"));

    style.remove(QRegularExpression(R"(/\*.*?\*/)", QRegularExpression::DotMatchesEverythingOption));
    style.remove(QRegularExpression(R"(:root \{[^}]*\})"));
    static const QRegularExpression bare(R"(#[0-9a-fA-F]{3,8}\b|\b(rgb|hsl)a?\(|\b[1-9][0-9.]*(px|r?em|pt)\b)");
    const auto found = bare.match(style);
    QVERIFY2(!found.hasMatch(), qPrintable("Make this a variable in :root of app.css: " + found.captured()));

    static const QRegularExpression chinese(QStringLiteral("[\\x{4e00}-\\x{9fff}]"));
    QVERIFY(!page.contains(chinese));
    const auto table = script.section("const words = {", 1).section("\n};", 0, 0);
    QVERIFY(!QString(script).remove(table).contains(chinese));
    // Each row has a Chinese and an English text, and every text the page asks for exists.
    static const QRegularExpression row(QStringLiteral("^  (\\w+): \\['([^']+)',\\s+'([^']+)'\\],$"), QRegularExpression::MultilineOption);
    QSet<QString> keys;
    for (const auto &match : row.globalMatch(table)) {
      keys.insert(match.captured(1));
      QVERIFY2(!match.captured(3).contains(chinese), qPrintable(match.captured(3)));
    }
    QCOMPARE(keys.size(), table.count(QRegularExpression("^  \\w+: ", QRegularExpression::MultilineOption)));
    static const QRegularExpression used(R"re(data-text="(\w+)"|\b(?:say|showLink)\('(\w+)')re");
    for (const auto &match : used.globalMatch(page + script)) {
      const auto key = match.captured(1) + match.captured(2);
      QVERIFY2(keys.contains(key), qPrintable(key));
    }
  }

  void tellsWaitingPageAboutNews()
  {
    Fixture test;
    test.start();
    QVERIFY(test.join());
    const auto revision = test.send("GET", "/api/state").json()["revision"].toInteger();
    const auto socket = test.connect();
    socket->write(test.head("GET", "/api/state?after=" + QByteArray::number(revision), 0));
    QTest::qWait(50);
    QCOMPARE(socket->bytesAvailable(), 0);
    test.add("new.txt", "new");
    const auto news = readReply(*socket).json();
    QCOMPARE(news["files"].toArray().size(), 1);
    socket->write(test.head("GET", "/api/state?after=" + QByteArray::number(news["revision"].toInteger()), 0));
    QTest::qWait(50);
    test.service->command({{"op", "disconnect"}});
    QCOMPARE(readReply(*socket).json()["ended"].toBool(), true);
  }

  // What the page does is played here by hand: its reports, its requests and how they break off.
  void noticesWhenThePhoneLeavesThePage()
  {
    Fixture test;
    test.quick();
    test.start();
    QVERIFY(test.join());
    const auto revision = test.ask(1).json()["revision"].toInteger();
    auto waiting = test.wait(1, revision);
    QTest::qWait(300);
    QCOMPARE(test.all("presence").size(), 0); // A phone that just connected is there.

    // The page says that it is out of view. A request it sent before does not change that.
    QCOMPARE(test.report(2, "hidden").status, 204);
    QTRY_COMPARE(test.presence(), QStringLiteral("away"));
    QCOMPARE(waiting->state(), QAbstractSocket::ConnectedState);
    QCOMPARE(test.ask(1).status, 200);
    // A tab in the background may go on asking, and says so.
    QCOMPARE(test.ask(2, "&hidden=1").status, 200);
    QTest::qWait(300);
    QCOMPARE(test.all("presence").size(), 1);

    // A file added now is there when the user comes back, at once and with the same credential.
    test.add("later.txt", "later");
    const auto back = test.ask(3);
    QCOMPARE(back.json()["files"].toArray().size(), 1);
    QCOMPARE(test.presence(), QStringLiteral("here"));
    // A report that was overtaken changes nothing.
    QCOMPARE(test.report(2, "hidden").status, 204);
    waiting = test.wait(3, back.json()["revision"].toInteger());
    QTest::qWait(300);
    QCOMPARE(test.all("presence").size(), 2);

    // Wiped away without a word: the browser hangs up.
    waiting->abort();
    QTRY_COMPARE(test.presence(), QStringLiteral("away"));
    QCOMPARE(test.ask(3).status, 200);
    QCOMPARE(test.presence(), QStringLiteral("here"));
    // Switched off or out of reach: nobody hangs up, and no new request follows the answer.
    waiting = test.wait(3, back.json()["revision"].toInteger());
    QCOMPARE(readReply(*waiting).status, 200);
    QCOMPARE(test.presence(), QStringLiteral("here"));
    QTRY_COMPARE(test.presence(), QStringLiteral("away"));
    // None of this is a goodbye.
    QTest::qWait(600);
    QVERIFY(test.reason().isEmpty());
    QCOMPARE(test.all("presence").size(), 5);
  }

  void pageInViewStaysConnected()
  {
    Fixture test;
    test.quick();
    test.start();
    QVERIFY(test.join());
    const auto revision = test.ask(1).json()["revision"].toInteger();
    // One request after the other, as the page does it. Each waits longer than a page may be silent.
    const auto socket = test.connect();
    for (int i = 0; i < 4; ++i) {
      socket->write(test.head("GET", "/api/state?page=tab&turn=1&after=" + QByteArray::number(revision), 0));
      QCOMPARE(readReply(*socket).status, 200);
    }
    QCOMPARE(test.all("presence").size(), 0);
  }

  void closedPageEndsTheConnection()
  {
    Fixture test;
    test.quick();
    test.start();
    QVERIFY(test.join());
    // Loading the page again closes it and opens it under the same name.
    QCOMPARE(test.report(2, "closed").status, 204);
    QCOMPARE(test.ask(3).status, 200);
    QTest::qWait(500);
    QVERIFY(test.reason().isEmpty());
    // A browser can speak of a closed page although it lives on. The next request proves it.
    QCOMPARE(test.report(4, "closed").status, 204);
    QTRY_COMPARE(test.presence(), QStringLiteral("away"));
    QCOMPARE(test.ask(5, "&hidden=1").status, 200);
    QTest::qWait(500);
    QVERIFY(test.reason().isEmpty());
    // Another tab is still open.
    QCOMPARE(test.send("GET", "/api/state?page=other&turn=1").status, 200);
    QCOMPARE(test.report(6, "closed").status, 204);
    QTest::qWait(500);
    QVERIFY(test.reason().isEmpty() && test.portOpen());
    QCOMPARE(test.send("POST", "/api/presence?page=other&turn=2&state=closed", "{}").status, 204);
    QVERIFY(test.reason().isEmpty());
    QTRY_COMPARE(test.reason(), QStringLiteral("phone"));
    QVERIFY(!test.portOpen());
    QCOMPARE(test.presence(), QStringLiteral("away"));
  }

  // Without a network the goodbye of a tab is lost. The page is opened again in another tab and closed there.
  void lostTabDoesNotKeepTheConnection()
  {
    Fixture test;
    test.quick();
    test.start();
    QVERIFY(test.join());
    QCOMPARE(test.ask(2).status, 200);
    QTRY_COMPARE(test.presence(), QStringLiteral("away"));
    QCOMPARE(test.send("GET", "/api/state?page=again&turn=1").status, 200);
    QTRY_COMPARE(test.presence(), QStringLiteral("here"));
    QCOMPARE(test.send("POST", "/api/presence?page=again&turn=2&state=closed", "{}").status, 204);
    // The first tab lives after all and is shown again.
    QCOMPARE(test.ask(4).status, 200);
    QTest::qWait(500);
    QVERIFY(test.reason().isEmpty());
    QCOMPARE(test.send("GET", "/api/state?page=again&turn=3").status, 200);
    QCOMPARE(test.send("POST", "/api/presence?page=again&turn=4&state=closed", "{}").status, 204);
    QTRY_COMPARE(test.reason(), QStringLiteral("phone"));
    QVERIFY(!test.portOpen());
  }

  // A tab that went out of view may be asleep. It has to find its connection when the user goes back to it.
  void sleepingTabKeepsTheConnection()
  {
    Fixture test;
    test.quick();
    test.start();
    QVERIFY(test.join());
    QCOMPARE(test.report(2, "hidden").status, 204);
    QCOMPARE(test.send("GET", "/api/state?page=second&turn=1").status, 200);
    QCOMPARE(test.send("POST", "/api/presence?page=second&turn=2&state=closed", "{}").status, 204);
    QTRY_COMPARE(test.presence(), QStringLiteral("away"));
    QTest::qWait(700);
    QVERIFY(test.reason().isEmpty() && test.portOpen());
    QCOMPARE(test.ask(3).status, 200);
    QTRY_COMPARE(test.presence(), QStringLiteral("here"));
    QCOMPARE(test.report(4, "closed").status, 204);
    QTRY_COMPARE(test.reason(), QStringLiteral("phone"));
  }

  void movingFilesKeepThePhoneConnected()
  {
    Fixture test;
    test.quick();
    test.settings.stuck = 400ms;
    test.start();
    QVERIFY(test.join());
    const auto upload = test.connect();
    upload->write(test.head("POST", "/api/upload?key=slow&name=slow.bin", 200));
    QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("running"));
    QCOMPARE(test.report(2, "closed").status, 204);
    for (int i = 0; i < 10; ++i) {
      upload->write(QByteArray(10, 's'));
      QTest::qWait(80);
    }
    QCOMPARE(test.all("presence").size(), 0);
    QVERIFY(test.reason().isEmpty());
    // Nothing moves any more, so it no longer shows that the phone is there. The upload itself is left alone.
    QTRY_COMPARE(test.presence(), QStringLiteral("away"));
    QTest::qWait(500);
    QVERIFY(test.reason().isEmpty());
    QCOMPARE(test.last("transfer")["state"].toString(), QStringLiteral("running"));
    upload->write(QByteArray(100, 's'));
    QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("done"));
    QVERIFY(test.reason().isEmpty());
    QTRY_COMPARE(test.reason(), QStringLiteral("phone"));
    QCOMPARE(test.saved(), QStringList("slow.bin"));
  }

  void onlyThePhoneReportsItsPresence()
  {
    Fixture test;
    test.quick();
    test.start();
    QVERIFY(test.join());
    const auto mine = std::exchange(test.cookie, "deskskim_phone=" + QByteArray(64, 'a'));
    const auto waiting = [&] {
      auto socket = test.connect();
      socket->write("GET /api/state?page=tab&turn=1&after=1 HTTP/1.1\r\nHost: " + test.host() + "\r\nCookie: " + mine + "\r\n\r\n");
      return socket;
    }();
    for (const QByteArray state : {"hidden", "closed"})
      QCOMPARE(test.report(9, state).status, 401);
    test.cookie = mine;
    const auto body = QByteArray("{}");
    const auto head = "POST /api/presence?page=tab&turn=9&state=closed HTTP/1.1\r\nHost: " + test.host() +
                      "\r\nContent-Length: 2\r\nCookie: " + mine + "\r\n";
    // Without an origin, from a hidden one and from another site.
    QCOMPARE(test.raw(head + "\r\n" + body).status, 403);
    QCOMPARE(test.raw(head + "Origin: null\r\n\r\n" + body).status, 403);
    QCOMPARE(test.raw(head + "Origin: http://example.com\r\n\r\n" + body).status, 403);
    for (const QByteArray state : {"", "visible", "gone"})
      QCOMPARE(test.report(9, state).status, 400);
    QCOMPARE(test.send("GET", "/api/presence?page=tab&turn=9&state=closed").status, 404);
    QTest::qWait(300);
    QCOMPARE(test.all("presence").size(), 0);
    // Requests without the credential do not bring the phone back either.
    QCOMPARE(test.report(9, "hidden").status, 204);
    QTRY_COMPARE(test.presence(), QStringLiteral("away"));
    test.cookie.clear();
    QCOMPARE(test.ask(10).status, 401);
    QCOMPARE(test.presence(), QStringLiteral("away"));
  }

  void closesPort_data()
  {
    QTest::addColumn<bool>("connected");
    QTest::addColumn<QString>("reason");
    QTest::newRow("window closed") << false << "closed";
    QTest::newRow("idle, no phone") << false << "idle";
    QTest::newRow("idle, phone") << true << "idle";
    QTest::newRow("locked") << true << "locked";
    QTest::newRow("sleep") << true << "sleep";
    QTest::newRow("network") << true << "network";
    QTest::newRow("phone leaves") << true << "phone";
  }
  void closesPort()
  {
    QFETCH(bool, connected);
    QFETCH(QString, reason);
    Fixture test;
    if (reason == "idle")
      test.settings.idle = 400ms;
    if (reason == "sleep")
      test.settings.suspend = 300ms;
    test.start();
    QVERIFY(test.portOpen());
    if (connected)
      QVERIFY(test.join());
    if (reason == "closed")
      test.service->command({{"op", "window"}, {"open", false}});
    if (reason == "locked")
      test.locked = true;
    if (reason == "sleep")
      QTest::qSleep(600);
    if (reason == "network")
      test.networks.clear();
    if (reason == "phone")
      QCOMPARE(test.send("POST", "/api/leave").status, 204);
    QTRY_COMPARE(test.reason(), reason);
    QVERIFY(!test.portOpen());
    QCOMPARE(test.all("ended").size(), 1);
  }

  void staysOpenWhileInUse()
  {
    Fixture test;
    test.settings.idle = 500ms;
    test.start();
    QVERIFY(test.join());
    test.service->command({{"op", "window"}, {"open", false}});
    QVERIFY(test.reason().isEmpty());
    const auto socket = test.connect();
    socket->write(test.head("POST", "/api/upload?key=slow&name=slow.bin", 100));
    for (int i = 0; i < 10; ++i) {
      socket->write(QByteArray(10, 's'));
      QTest::qWait(100);
      QVERIFY(test.reason().isEmpty());
    }
    QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("done"));
    // Asking for news is not a transfer.
    QDeadlineTimer deadline(3000);
    while (test.reason().isEmpty() && !deadline.hasExpired()) {
      test.send("GET", "/api/state");
      QTest::qWait(20);
    }
    QCOMPARE(test.reason(), QStringLiteral("idle"));
  }

  void removesUploadWhenServiceEnds()
  {
    Fixture test;
    test.start();
    QVERIFY(test.join());
    const auto socket = test.connect();
    socket->write(test.head("POST", "/api/upload?key=a&name=a.bin", 100) + "part");
    QTRY_VERIFY(!test.saved().isEmpty());
    test.locked = true;
    QTRY_COMPARE(test.reason(), QStringLiteral("locked"));
    QCOMPARE(test.last("transfer")["state"].toString(), QStringLiteral("cancelled"));
    QCOMPARE(test.saved(), QStringList());
  }

  void reportsWhyItCannotStart()
  {
    Fixture test;
    test.networks.clear();
    test.start();
    QCOMPARE(test.reason(), QStringLiteral("noNetwork"));
    Fixture other;
    other.locked = true;
    other.start();
    QCOMPARE(other.reason(), QStringLiteral("locked"));
    QVERIFY(other.all("qr").isEmpty());
  }

  void takesNextPort()
  {
    Fixture first;
    first.start();
    Fixture second;
    second.settings.port = first.port();
    second.start();
    QVERIFY(second.port() > first.port());
    QVERIFY(second.port() <= first.port() + portAttempts);
    QVERIFY(second.join());
  }

  void movesToAnotherNetwork()
  {
    Fixture test;
    test.networks.append({"other", "Other", QHostAddress(QHostAddress::LocalHost)});
    test.start({{"network", "other"}});
    QCOMPARE(test.last("networks")["selected"].toString(), QStringLiteral("other"));
    const auto before = test.all("qr").size();
    test.service->command({{"op", "network"}, {"id", "test"}});
    QCOMPARE(test.last("networks")["selected"].toString(), QStringLiteral("test"));
    QCOMPARE(test.all("qr").size(), before + 1);
    QVERIFY(test.join());
    // A connected phone stays where it is.
    test.service->command({{"op", "network"}, {"id", "other"}});
    QCOMPARE(test.last("networks")["selected"].toString(), QStringLiteral("test"));
    QCOMPARE(test.send("GET", "/api/state").status, 200);
  }

  void encryptedServiceRefusesPlainConnections()
  {
    Fixture test;
    test.start({{"encrypted", true}});
    QCOMPARE(test.reason(), QString());
    QVERIFY(test.last("qr")["url"].toString().startsWith("https://127.0.0.1:"));
    // Speaks HTTP to the encrypted port, with the correct code.
    const auto body = QJsonDocument(QJsonObject{{"code", test.code()}}).toJson(QJsonDocument::Compact);
    for (const auto &request : {test.head("GET", "/", 0), test.head("POST", "/api/claim", body.size()) + body}) {
      const auto plain = test.connect(false);
      plain->write(request);
      QTRY_COMPARE(plain->state(), QAbstractSocket::UnconnectedState);
      QVERIFY(!plain->readAll().contains("HTTP/"));
    }
    QVERIFY(test.all("phone").isEmpty());

    const auto claimed = test.claim(test.code());
    QCOMPARE(claimed.status, 204);
    QVERIFY(claimed.header("Set-Cookie").endsWith("; Secure"));
    test.cookie = claimed.header("Set-Cookie").split(';').first();
    const QByteArray content(5 * 1024 * 1024 + 1, 'e');
    QCOMPARE(test.upload("video.mov", content).status, 201);
    QCOMPARE(readFile(test.inbox() + "/video.mov"), content);
    const auto id = test.add("back.bin", content).toLatin1();
    QCOMPARE(test.send("GET", "/api/files/" + id).body, content);
    QTRY_COMPARE(test.last("transfer")["state"].toString(), QStringLiteral("done"));
  }

  void plainServiceDropsTlsAttempts()
  {
    Fixture test;
    test.start();
    QElapsedTimer clock;
    clock.start();
    const auto socket = test.connect(true);
    QTRY_COMPARE(socket->state(), QAbstractSocket::UnconnectedState);
    QVERIFY(clock.elapsed() < 3000);
  }

  void certificateFollowsAddress()
  {
    QTemporaryDir directory;
    const auto folder = directory.filePath("phone");
    const auto first = serverIdentity(folder, QHostAddress("192.168.1.20"));
    QVERIFY(first);
    const auto certificate = first->localCertificate();
    QCOMPARE(certificate.subjectAlternativeNames().values(QSsl::IpAddressEntry), QStringList{"192.168.1.20"});
    QCOMPARE(serverIdentity(folder, QHostAddress("192.168.1.20"))->localCertificate(), certificate);
    const auto moved = serverIdentity(folder, QHostAddress("10.0.0.8"));
    QVERIFY(moved);
    QCOMPARE(moved->localCertificate().subjectAlternativeNames().values(QSsl::IpAddressEntry), QStringList{"10.0.0.8"});
    QVERIFY(moved->localCertificate().serialNumber() != certificate.serialNumber());
    QVERIFY(moved->privateKey() != first->privateKey());
    QVERIFY(QDir(folder).entryList(QDir::Files) == QStringList{"identity.pem"});
    // A damaged file is replaced.
    QFile file(identityPath(folder));
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write("damaged") == 7);
    file.close();
    QVERIFY(serverIdentity(folder, QHostAddress("10.0.0.8")));
    QVERIFY(readFile(identityPath(folder)).contains("BEGIN CERTIFICATE"));
  }

  void privateKeyBelongsToTheUser()
  {
    QTemporaryDir directory;
    const auto folder = directory.filePath("phone");
    QVERIFY(serverIdentity(folder, QHostAddress("192.168.1.20")));
#ifdef Q_OS_WIN
    // Exactly two entries: this user and the system.
    const auto path = QDir::toNativeSeparators(identityPath(folder)).toStdWString();
    PACL list = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    QCOMPARE(GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &list,
                                   nullptr, &descriptor), DWORD(ERROR_SUCCESS));
    const auto release = qScopeGuard([&] { LocalFree(descriptor); });
    HANDLE token = nullptr;
    QVERIFY(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token));
    DWORD size = 0;
    QByteArray user(1024, '\0');
    QVERIFY(GetTokenInformation(token, TokenUser, user.data(), DWORD(user.size()), &size));
    CloseHandle(token);
    QVERIFY(list);
    QVERIFY(list->AceCount >= 1);
    for (DWORD i = 0; i < list->AceCount; ++i) {
      ACCESS_ALLOWED_ACE *entry = nullptr;
      QVERIFY(GetAce(list, i, reinterpret_cast<void **>(&entry)));
      auto *sid = reinterpret_cast<PSID>(&entry->SidStart);
      QVERIFY(EqualSid(sid, reinterpret_cast<TOKEN_USER *>(user.data())->User.Sid) || IsWellKnownSid(sid, WinLocalSystemSid));
    }
#else
    constexpr auto others = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
                            QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
    QVERIFY(!(QFile::permissions(folder) & others));
    QVERIFY(!(QFile::permissions(identityPath(folder)) & others));
    // Loose permissions are repaired before the key is used again.
    QVERIFY(QFile::setPermissions(identityPath(folder), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadOther));
    QVERIFY(serverIdentity(folder, QHostAddress("192.168.1.20")));
    QVERIFY(!(QFile::permissions(identityPath(folder)) & others));
#endif
  }

  void choosesLocalNetworks()
  {
    for (const auto address : {"192.168.1.20", "10.1.2.3", "172.16.0.1", "172.31.255.1"})
      QVERIFY2(isLocalAddress(QHostAddress(QString::fromLatin1(address))), address);
    for (const auto address : {"127.0.0.1", "169.254.3.4", "100.64.0.1", "172.32.0.1", "8.8.8.8", "0.0.0.0", "::1", "fe80::1"})
      QVERIFY2(!isLocalAddress(QHostAddress(QString::fromLatin1(address))), address);
    for (const auto name : {"utun4", "tun0", "docker0", "br-12ab34", "veth9f", "vEthernet (WSL)", "ZeroTier One", "tailscale0", "wg0", "awdl0"})
      QVERIFY2(isVirtualAdapter(name), name);
    for (const auto name : {"en0", "wlan0", "eth0", "enp3s0", "br0", "Wi-Fi", "以太网 2"})
      QVERIFY2(!isVirtualAdapter(QString::fromUtf8(name)), name);
    for (const auto &network : localNetworks()) {
      QVERIFY(isLocalAddress(network.address));
      QVERIFY(!network.name.isEmpty());
#ifdef Q_OS_MACOS
      // "Wi-Fi" or "Ethernet", not "en0".
      QVERIFY2(network.name != network.id, qPrintable(network.name));
#endif
    }
  }

  // The real program, started the way the window starts it.
  void programEndsWithItsWindow_data()
  {
    QTest::addColumn<QString>("how");
    QTest::newRow("window gone") << "pipe";
    QTest::newRow("disconnect") << "disconnect";
    QTest::newRow("window gone during an upload") << "upload";
  }
  void programEndsWithItsWindow()
  {
    QFETCH(QString, how);
    Fixture test;
    QProcess process;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("DESKSKIM_PEER_DIR", test.settings.root);
#ifdef Q_OS_MACOS
    environment.insert("DYLD_FRAMEWORK_PATH", QLibraryInfo::path(QLibraryInfo::LibrariesPath));
#endif
    process.setProcessEnvironment(environment);
    process.start(DESKSKIM_PHONE_PROGRAM, {"--loopback"});
    QVERIFY2(process.waitForStarted(5000), qPrintable(process.errorString()));
    const auto read = [&] {
      while (process.canReadLine())
        test.events.append(QJsonDocument::fromJson(process.readLine()).object());
      return test.events;
    };
    process.write("{\"op\":\"start\",\"computer\":\"Office\"}\n");
    QTRY_VERIFY_WITH_TIMEOUT((read(), !test.all("qr").isEmpty() || !test.reason().isEmpty()), 10000);
    if (test.reason() == "locked")
      QSKIP("This desktop is locked");
    QVERIFY(test.join());
    std::unique_ptr<QTcpSocket> upload;
    if (how == "upload") {
      upload = test.connect();
      upload->write(test.head("POST", "/api/upload?key=a&name=a.bin", 100) + "part");
      QTRY_VERIFY(!test.saved().isEmpty());
    }
    if (how == "disconnect")
      process.write("{\"op\":\"disconnect\"}\n");
    else
      process.closeWriteChannel();
    QTRY_COMPARE_WITH_TIMEOUT(process.state(), QProcess::NotRunning, 5000);
    read();
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
    QCOMPARE(test.reason(), QStringLiteral("disconnected"));
    QVERIFY(!test.portOpen());
    QCOMPARE(test.saved(), QStringList());
  }
};

QTEST_GUILESS_MAIN(PhoneServiceTests)
#include "phone_test.moc"
