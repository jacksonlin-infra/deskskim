#include "net/ExtensionProtocol.h"
#include "net/LockAction.h"
#include "peer_files.h"
#include "peer_protocol.h"
#include "peer_store.h"
#ifdef Q_OS_MACOS
#include "clipboard.h"
#endif
#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QSet>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTimer>
#include <cstdio>
#include <thread>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace deskskim::peer {
namespace ext = deskflow::extension;
using Message = QJsonObject;
static QString str(const Message &m, const char *key)
{
  return m.value(key).toString();
}
static bool fileOp(const QString &op)
{
  static const QStringList ops{"offer", "accept", "ack", "chunk", "end", "complete", "cancel"};
  return ops.contains(op);
}
static int desktopCaps(const QJsonObject &policy)
{
  return int(sendFiles | (receivesFiles(policy) ? receiveFiles : 0));
}

class DesktopPeer : public QObject
{
public:
  DesktopPeer() : files([this](auto to, auto msg) { outbound(to, msg); }, [this](auto text) { status = text; })
  {
    setObjectName("desktopPeer");
    local.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&local, &QLocalServer::newConnection, this, [this] {
      while (auto *s = local.nextPendingConnection()) {
        s->setReadBufferSize(maxFrame);
        connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
        connect(s, &QLocalSocket::readyRead, this, [this, s] {
          if (!s->canReadLine()) {
            if (s->bytesAvailable() >= maxFrame)
              s->abort();
            return;
          }
          auto request = QJsonDocument::fromJson(s->readLine(maxFrame)).object();
          auto op = str(request, "op");
          if (op == "send") {
            const auto target = str(request, "to");
            const auto row = directory.value(target).toObject();
            QStringList paths;
            for (const auto &path : request["paths"].toArray())
              paths.append(path.toString());
            if (paths.isEmpty())
              paths.append(str(request, "path"));
            if (target == self || !(row["caps"].toInt() & receiveFiles))
              status = tr("目标设备已离线或关闭了文件接收。");
            else if (paths.size() > 1 && !row["batch"].toBool())
              status = tr("目标版本暂不支持多文件，请选择一个文件。");
            else
              files.offerMany(target, paths, str(row, "name"), str(row, "identity"));
          }
          if (op == "openLink")
            sendLink(request);
          if (op == "respondFile")
            files.respond(str(request, "id"), str(request, "action"));
          if (op == "cancel")
            files.cancel();
          auto visible = directory;
          for (const auto &key : offline.keys())
            visible[key] = offline[key];
          s->write(line({{"devices", visible}, {"self", self}, {"host", host}, {"status", status}, {"busy", files.busy()},
                         {"transfer", files.state()}, {"fileReceipt", files.receiptState()}, {"linkResult", linkResult}}));
          s->disconnectFromServer();
        });
      }
    });
    timer.setInterval(100);
    connect(&timer, &QTimer::timeout, this, [this] {
      if (isHost) {
        for (auto it = routes.begin(); it != routes.end();) {
          if (!it->deadline.hasExpired()) {
            ++it;
            continue;
          }
          auto id = it.key();
          auto route = it.value();
          it = routes.erase(it);
          deliver(route.from, route.to, {{"op", "cancel"}, {"id", id}});
          deliver(route.to, route.from, {{"op", "cancel"}, {"id", id}});
        }
        for (auto it = linkRoutes.begin(); it != linkRoutes.end();) {
          if (!it->deadline.hasExpired()) {
            ++it;
            continue;
          }
          const auto id = it.key(), from = it->from, to = it->to;
          it = linkRoutes.erase(it);
          deliver(from, to, {{"op", "linkResult"}, {"id", id}, {"result", "timeout"}});
        }
      } else if (!linkTo.isEmpty() && linkDeadline.hasExpired()) {
        finishLink("timeout");
      }
    });
    timer.start();
    featureClock.setInterval(800);
    connect(&featureClock, &QTimer::timeout, this, [this] {
      publishLocalFeatures();
      if (isHost && QFileInfo(trustPath).lastModified() != trustUpdated)
        publishDirectory();
    });
    featureClock.start();
  }

  ~DesktopPeer() override
  {
    QObject::disconnect(&control, nullptr, this, nullptr);
    QObject::disconnect(&data, nullptr, this, nullptr);
  }

  void parent(const Message &command)
  {
    auto op = str(command, "op");
    if (op == "init" && self.isEmpty()) {
      isHost = command["host"].toBool();
      self = isHost ? uuid() : QStringLiteral("connecting");
      if (!local.listen(localSocket())) {
        QLocalSocket probe;
        probe.connectToServer(localSocket());
        if (!probe.waitForConnected(100)) {
          QLocalServer::removeServer(localSocket());
          local.listen(localSocket());
        }
      }
      if (isHost) {
        files.setSendWindow(fileWindowChunks);
        alias = str(command, "name");
        host = self;
        const auto policy = readObject(policyPath());
        const auto features = fileFeatures(policy);
        directory[self] = Message{{"name", alias}, {"caps", desktopCaps(policy)}, {"identity", command["identity"]},
                                  {"links", features["links"]}, {"batch", true}, {"fileMode", features["fileMode"]},
                                  {"os", features["os"]}};
        lastFeatures = features;
        trustPath = str(command, "trust");
        if (const auto identity = str(command, "identity"); validIdentity(identity) && !trustPath.isEmpty()) {
          knownPath = QDir(storageRoot()).filePath("known-" + identity + ".json");
          known = readObject(knownPath);
          refreshOffline();
        }
        output({{"op", "ready"}});
      } else
        connectRemote(command, false);
      return;
    }
    if (op == "peerUp" && isHost) {
      directory[str(command, "peer")] = command;
      publishDirectory();
      return;
    }
    if (op == "peerDown" && isHost) {
      auto id = str(command, "peer");
      files.lost(id);
      directory.remove(id);
      for (auto it = routes.begin(); it != routes.end();) {
        if (it->from != id && it->to != id) {
          ++it;
          continue;
        }
        const auto remaining = it->from == id ? it->to : it->from;
        deliver(remaining, id, {{"op", "cancel"}, {"id", it.key()}});
        it = routes.erase(it);
      }
      for (auto it = linkRoutes.begin(); it != linkRoutes.end();) {
        if (it->from != id && it->to != id) {
          ++it;
          continue;
        }
        const auto request = it.key(), from = it->from, to = it->to;
        it = linkRoutes.erase(it);
        if (to == id)
          deliver(from, id, {{"op", "linkResult"}, {"id", request}, {"result", "unavailable"}});
        else
          deliver(to, id, {{"op", "linkCancel"}, {"id", request}});
      }
      publishDirectory();
      return;
    }
    if (op == "wire" && isHost) {
      route(str(command, "from"), str(command, "to"), command["body"].toObject());
      return;
    }
    // The core lights the display of this computer itself.
    if (op == "lightScreens" && isHost)
      for (const auto &id : directory.keys())
        if (id != self)
          deliver(id, self, {{"op", "lightScreen"}});
  }

private:
  struct Route
  {
    QString from, to;
    qint64 length, forwarded = 0, confirmed = 0;
    bool accepted = false;
    bool ending = false;
    QDeadlineTimer deadline{65000};
  };
  struct LinkRoute
  {
    QString from, to;
    QDeadlineTimer deadline{25000};
  };

  static bool locked()
  {
    return sharingDesktopLocked();
  }
  void output(Message msg)
  {
    const auto frame = line(msg);
    if (frame.size() <= maxFrame) {
      std::fwrite(frame.data(), 1, frame.size(), stdout);
      std::fflush(stdout);
    }
  }
  void connectRemote(Message bootstrap, bool media)
  {
    auto *s = media ? &data : &control;
    QFile file(str(bootstrap, "cert"));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 128 * 1024)
      return;
    auto pem = file.readAll();
    auto config = s->sslConfiguration();
    config.setLocalCertificate(QSslCertificate(pem));
    QSslKey key(pem, QSsl::Rsa);
    if (key.isNull())
      key = QSslKey(pem, QSsl::Ec);
    if (key.isNull())
      return;
    config.setPrivateKey(key);
    config.setProtocol(QSsl::TlsV1_2OrLater);
    config.setAllowedNextProtocols({ext::Alpn});
    s->setSslConfiguration(config);
    s->setReadBufferSize(4 * maxFrame);
    const auto pin = QByteArray::fromHex(str(bootstrap, "pin").toLatin1());
    connect(s, &QSslSocket::sslErrors, this, [s, pin](const QList<QSslError> &errors) {
      if (s->peerCertificate().digest(QCryptographicHash::Sha256) != pin)
        return;
      for (auto &e : errors)
        if (e.error() != QSslError::SelfSignedCertificate && e.error() != QSslError::HostNameMismatch &&
            e.error() != QSslError::UnableToGetLocalIssuerCertificate &&
            e.error() != QSslError::UnableToVerifyFirstCertificate)
          return;
      s->ignoreSslErrors(errors);
    });
    auto token = QByteArray::fromHex(str(bootstrap, media ? "dataKey" : "controlKey").toLatin1());
    connect(s, &QSslSocket::encrypted, this, [s, media, token, pin] {
      if (s->peerCertificate().digest(QCryptographicHash::Sha256) != pin ||
          s->sslConfiguration().nextNegotiatedProtocol() != ext::Alpn) {
        s->abort();
        return;
      }
      s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
      auto offer = ext::offer(token, desktopCaps(readObject(policyPath())), 0);
      offer.replace(0, 4, media ? "DSKF" : "DSKP");
      s->write(offer);
    });
    connect(s, &QSslSocket::readyRead, this, [this, s, media, bootstrap, ready = false]() mutable {
      if (!ready) {
        if (s->bytesAvailable() < ext::ReplySize)
          return;
        auto reply = s->read(ext::ReplySize);
        if (!ext::acceptedReply(reply)) {
          s->abort();
          return;
        }
        if (media && self != generation(QUuid::fromRfc4122(reply.mid(7, 16)))) {
          s->abort();
          return;
        }
        ready = true;
        if (!media) {
          self = generation(QUuid::fromRfc4122(reply.mid(7, 16)));
          connectRemote(bootstrap, true);
        }
      }
      while (s->canReadLine()) {
        auto bytes = s->readLine(maxFrame);
        if (!bytes.endsWith('\n')) {
          s->abort();
          return;
        }
        auto env = QJsonDocument::fromJson(bytes).object();
        auto body = env["body"].toObject();
        if ((str(body, "op") == "chunk") != media) {
          s->abort();
          return;
        }
        incoming(str(env, "from"), body);
      }
      if (s->bytesAvailable() >= maxFrame)
        s->abort();
    });
    connect(s, &QSslSocket::disconnected, this, [this] {
      files.cancel();
      if (!linkTo.isEmpty())
        finishLink("unavailable");
      directory = {};
      offline = {};
      host.clear();
      lastFeatures = {};
      files.setSendWindow(1);
      status = tr("共享会话已断开");
    });
    s->connectToHostEncrypted(str(bootstrap, "address"), quint16(bootstrap["port"].toInt()));
  }
  void outbound(QString to, Message body)
  {
    if (isHost) {
      route(self, to, body);
      return;
    }
    auto &s = str(body, "op") == "chunk" ? data : control;
    if (!s.isEncrypted() || s.bytesToWrite() > 2 * maxFrame)
      return;
    s.write(line({{"to", to}, {"body", body}}));
  }
  void deliver(QString to, QString from, Message body)
  {
    if (to == self)
      incoming(from, body);
    else if (directory.contains(to))
      output({{"op", "wire"}, {"to", to}, {"from", from}, {"body", body}});
  }
  void publishDirectory()
  {
    refreshOffline();
    const Message body{{"op", "roster"}, {"devices", directory}, {"offline", offline},
                       {"host", self}, {"desktopFeatures", 1}, {"fileWindow", fileWindowChunks}};
    for (auto id : directory.keys())
      if (id != self)
        deliver(id, self, body);
  }

  void refreshOffline()
  {
    if (knownPath.isEmpty())
      return;
    QSet<QString> trusted, online;
    const QFileInfo metadata(trustPath);
    trustUpdated = metadata.lastModified();
    QFile file(trustPath);
    if (file.open(QIODevice::ReadOnly) && file.size() <= 64 * 1024) {
      for (auto line : file.readAll().split('\n')) {
        line = line.trimmed().toLower();
        const auto fingerprint = QString::fromLatin1(line.mid(10));
        if (line.startsWith("v2:sha256:") && validIdentity(fingerprint))
          trusted.insert(desktopIdentity(QByteArray::fromHex(fingerprint.toLatin1())));
      }
    }
    auto updated = known;
    for (const auto &identity : updated.keys())
      if (!trusted.contains(identity))
        updated.remove(identity);
    for (const auto &id : directory.keys()) {
      const auto row = directory[id].toObject();
      const auto identity = str(row, "identity");
      if (id != self && trusted.contains(identity) && (row["caps"].toInt() & sendFiles)) {
        online.insert(identity);
        updated[identity] = Message{{"name", row["name"]}, {"identity", identity}, {"caps", int(sendFiles)},
                                    {"offline", true}, {"os", row["os"]}};
      }
    }
    if (updated != known) {
      known = updated;
      writeObject(knownPath, known);
    }
    offline = {};
    for (const auto &identity : known.keys())
      if (!online.contains(identity))
        offline["offline-" + identity] = known[identity];
  }

  static void lightScreen()
  {
    // Without a display there is nothing to light, which is also how the tests run.
    const bool display = QGuiApplication::platformName() != QLatin1String("offscreen");
    qInfo("display asked to light up: %s",
          !display ? "none" : requestDisplayOn() ? "requested" : "not supported on this desktop");
  }

  static Message fileFeatures(const QJsonObject &policy)
  {
    const auto mode = !policy["directReceive"].toBool() ? "confirm" :
                       policy["autoOpen"].toBool() ? "autoOpen" : "direct";
    return {{"op", "desktopFeatures"}, {"files", receivesFiles(policy)}, {"batch", true},
            {"links", receivesLinks(policy)}, {"fileMode", mode}, {"os", systemName()}};
  }

  void publishLocalFeatures()
  {
    if (host.isEmpty())
      return;
    const auto features = fileFeatures(readObject(policyPath()));
    if (features == lastFeatures)
      return;
    lastFeatures = features;
    if (isHost)
      updateFeatures(self, features);
    else
      outbound(host, features);
  }

  void updateFeatures(const QString &peer, const Message &features)
  {
    auto row = directory.value(peer).toObject();
    const int caps = (row["caps"].toInt() & ~int(receiveFiles)) | (features["files"].toBool() ? int(receiveFiles) : 0);
    const auto mode = str(features, "fileMode");
    const auto old = row;
    row["caps"] = caps;
    row["links"] = features["links"].toBool();
    row["batch"] = features["batch"].toBool();
    if (const auto system = str(features, "os").left(maxSystemName); !system.isEmpty())
      row["os"] = system;
    if (mode == "confirm" || mode == "direct" || mode == "autoOpen")
      row["fileMode"] = mode;
    else
      row.remove("fileMode");
    if (old == row)
      return;
    directory[peer] = row;
    publishDirectory();
  }

  void logLink(const QString &id, const QString &direction, const QString &target, const QString &result)
  {
    recordActivity(storageRoot(), "link", id, direction, str(directory.value(target).toObject(), "name"), result);
  }

  void finishLink(QString result)
  {
    static const QStringList outcomes{"opened", "refused", "failed", "unavailable", "timeout"};
    if (!outcomes.contains(result))
      result = "failed";
    logLink(linkId, "out", linkTo, result);
    linkResult = {{"id", linkId}, {"result", result}};
    linkTo.clear();
  }

  void sendLink(const Message &request)
  {
    const auto id = str(request, "id"), target = str(request, "to");
    const auto url = website(str(request, "url"));
    if (QUuid(id).isNull() || generation(QUuid(id)) != id)
      return;
    if (url.isEmpty() || target == self || !directory.value(target).toObject()["links"].toBool()) {
      logLink(id, "out", target, "unavailable");
      linkResult = {{"id", id}, {"result", "unavailable"}};
      return;
    }
    if (!linkTo.isEmpty()) {
      logLink(id, "out", target, "busy");
      linkResult = {{"id", id}, {"result", "busy"}};
      return;
    }
    linkId = id;
    linkTo = target;
    linkDeadline = QDeadlineTimer(26000);
    logLink(id, "out", target, "requested");
    linkResult = {{"id", id}, {"result", "waiting"}};
    outbound(target, {{"op", "openLink"}, {"id", id}, {"url", url.toString(QUrl::FullyEncoded)}});
  }

  void routeLink(const QString &from, const QString &to, const Message &body)
  {
    const auto op = str(body, "op"), id = str(body, "id");
    if (QUuid(id).isNull() || generation(QUuid(id)) != id || from == to)
      return;
    if (op == "openLink") {
      if (!directory.value(to).toObject()["links"].toBool() || website(str(body, "url")).isEmpty() ||
          linkRoutes.size() >= 16 || linkRoutes.contains(id)) {
        deliver(from, to, {{"op", "linkResult"}, {"id", id}, {"result", "unavailable"}});
        return;
      }
      linkRoutes.insert(id, {from, to});
    } else {
      auto route = linkRoutes.find(id);
      if (route == linkRoutes.end() || route->from != to || route->to != from)
        return;
      linkRoutes.erase(route);
    }
    deliver(to, from, body);
  }

  void handleLink(const QString &source, const Message &body)
  {
    const auto id = str(body, "id");
    if (str(body, "op") == "linkResult") {
      if (id == linkId && source == linkTo)
        finishLink(str(body, "result"));
      return;
    }
    const auto url = website(str(body, "url"));
    if (url.isEmpty() || source == self || !directory.contains(source) ||
        !receivesLinks(readObject(policyPath())) || locked()) {
      logLink(id, "in", source, "unavailable");
      outbound(source, {{"op", "linkResult"}, {"id", id}, {"result", "unavailable"}});
      return;
    }
    const bool opened = QDesktopServices::openUrl(url);
    logLink(id, "in", source, opened ? "opened" : "failed");
    outbound(source, {{"op", "linkResult"}, {"id", id}, {"result", opened ? "opened" : "failed"}});
  }

  void route(QString from, QString to, Message body)
  {
    const auto op = str(body, "op"), id = str(body, "id");
    if (!directory.contains(from))
      return;
    if (op == "desktopFeatures" && to == self) {
      updateFeatures(from, body);
      return;
    }
    if (op == "openLink" || op == "linkResult") {
      routeLink(from, to, body);
      return;
    }
    if (!fileOp(op) || QUuid(id).isNull() || from == to)
      return;
    if (op == "offer") {
      const auto length = body["size"].toInteger(-1);
      if (!directory.contains(to) || !(directory[to].toObject()["caps"].toInt() & receiveFiles) ||
          (body.contains("batch") && !directory[to].toObject()["batch"].toBool()) ||
          routes.contains(id) || routes.size() >= maxFileRoutes || length < 0 || length > fileLimit) {
        deliver(from, to, {{"op", "cancel"}, {"id", id}});
        return;
      }
      for (const auto &r : std::as_const(routes))
        if (r.from == from || r.to == from || r.from == to || r.to == to) {
          deliver(from, to, {{"op", "cancel"}, {"id", id}});
          return;
        }
      routes.insert(id, {from, to, length});
    } else {
      auto it = routes.find(id);
      if (it == routes.end())
        return;
      const bool forward = it->from == from && it->to == to, back = it->from == to && it->to == from;
      if (!forward && !back)
        return;
      if (op == "cancel" || (op == "complete" && back && it->ending)) {
        routes.erase(it);
        deliver(to, from, body);
        return;
      }
      if (op == "accept" && back && !it->accepted) {
        it->accepted = true;
      } else if (!it->accepted || it->ending) {
        return;
      } else if (op == "chunk" && forward) {
        const auto count = qMin<qint64>(chunkSize, it->length - it->forwarded);
        if (count <= 0 || body["offset"].toInteger(-1) != it->forwarded ||
            it->forwarded + count - it->confirmed > fileWindowChunks * chunkSize ||
            body["data"].toString().size() != ((count + 2) / 3) * 4)
          return;
        it->forwarded += count;
      } else if (op == "ack" && back) {
        const auto confirmed = body["offset"].toInteger(-1);
        if (confirmed <= it->confirmed || confirmed > it->forwarded ||
            (confirmed != it->length && confirmed % chunkSize != 0))
          return;
        it->confirmed = confirmed;
      } else if (op == "end" && forward && it->confirmed == it->length) {
        it->ending = true;
      } else {
        return;
      }
      it->deadline = QDeadlineTimer(35000);
    }
    deliver(to, from, body);
  }

  void incoming(QString from, Message body)
  {
    auto op = str(body, "op");
    if (fileOp(op)) {
      const auto row = directory.value(from).toObject();
      files.receive(from, str(row, "name"), body, str(row, "identity"));
      return;
    }
    if (op == "openLink" || op == "linkResult") {
      handleLink(from, body);
      return;
    }
    // Only from this computer's own controller, never from another computer connected to it. Older versions ignore it.
    if (op == "lightScreen") {
      if (!isHost && !host.isEmpty() && from == host)
        lightScreen();
      return;
    }
    if (op == "roster" && from == str(body, "host")) {
      const auto nextDirectory = body["devices"].toObject();
      for (const auto &id : directory.keys())
        if (!nextDirectory.contains(id))
          files.lost(id);
      directory = nextDirectory;
      offline = body["offline"].toObject();
      if (body["desktopFeatures"].toInt() == 1) {
        host = from;
        files.setSendWindow(body["fileWindow"].toInt(1));
        publishLocalFeatures();
      }
    }
  }

private:
  Files files;
  QLocalServer local;
  QSslSocket data, control;
  QTimer timer, featureClock;
  bool isHost = false;
  QString self, host, alias, status, linkTo, linkId, trustPath, knownPath;
  QDateTime trustUpdated;
  QJsonObject directory, lastFeatures, linkResult, known, offline;
  QHash<QString, Route> routes;
  QHash<QString, LinkRoute> linkRoutes;
  QDeadlineTimer linkDeadline;
};
int run(int argc, char **argv)
{
#ifdef Q_OS_WIN
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
#ifdef Q_OS_MACOS
  qputenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM", "1");
#endif
  QApplication app(argc, argv);
#ifdef Q_OS_MACOS
  hideHelperFromDock();
#endif
  app.setApplicationName("DeskSkim Desktop Peer");
  app.setQuitOnLastWindowClosed(false);
  if (!QSslSocket::setActiveBackend("openssl") || !QSslSocket::supportsSsl() ||
      !QSslSocket::isFeatureSupported(QSsl::SupportedFeature::ClientSideAlpn))
    return 3;
  DesktopPeer node;
  std::thread reader([&] {
    char buf[maxFrame + 1];
    while (std::fgets(buf, sizeof buf, stdin)) {
      const QByteArray bytes(buf);
      if (!bytes.endsWith('\n'))
        break;
      auto msg = QJsonDocument::fromJson(bytes).object();
      QMetaObject::invokeMethod(
          &node,
          [&node, msg] { node.parent(msg); },
          Qt::QueuedConnection
      );
    }
    QMetaObject::invokeMethod(&app, &QCoreApplication::quit, Qt::QueuedConnection);
  });
  const auto code = app.exec();
  reader.join();
  return code;
}
} // namespace deskskim::peer
