#include "peer_files.h"
#include "net/LockAction.h"
#include "peer_protocol.h"
#include "peer_store.h"
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace deskskim::peer {
bool sharingDesktopLocked()
{
  if (const auto locked = desktopLocked())
    return *locked;
#ifdef Q_OS_LINUX
  // Hyprland is authoritative for its own session. Use logind for other desktops.
  if (qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE") &&
      (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") || !qEnvironmentVariableIsEmpty("DISPLAY"))) {
    QProcess login;
    login.start(QStringLiteral("/usr/bin/loginctl"),
                {"show-session", "--no-pager", "--property=Active", "--property=Type",
                 "--property=LockedHint", "auto"});
    if (login.waitForFinished(120) && login.exitStatus() == QProcess::NormalExit && login.exitCode() == 0) {
      const auto values = login.readAllStandardOutput().split('\n');
      if (values.contains("Active=yes") && (values.contains("Type=wayland") || values.contains("Type=x11")))
        return !values.contains("LockedHint=no");
    }
  }
#endif
  return true;
}

static bool safeName(const QString &name)
{
  static const QRegularExpression forbidden(R"re([<>:"/\\|?*\x00-\x1f\x7f])re");
  static const QRegularExpression reserved(
      R"(^(con|prn|aux|nul|com[1-9]|lpt[1-9])(\.|$))", QRegularExpression::CaseInsensitiveOption
  );
  return !name.isEmpty() && name.size() <= 240 && !name.endsWith('.') && !name.endsWith(' ') &&
         !forbidden.match(name).hasMatch() && !reserved.match(name).hasMatch();
}

static bool sendable(const QFileInfo &file)
{
  return !QDir::fromNativeSeparators(file.filePath()).startsWith("//") && file.isAbsolute() && file.isFile() &&
         !file.isSymLink() && safeName(file.fileName()) && file.size() <= fileLimit;
}

static QString defaultInbox()
{
  return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/received";
}

static QString availableName(const QString &directory, const QString &name)
{
  const QDir folder(directory);
  auto candidate = folder.filePath(name);
  const QFileInfo info(name);
  const auto suffix = info.suffix().isEmpty() ? QString() : "." + info.suffix();
  for (int index = 2; QFileInfo::exists(candidate) || QFileInfo(candidate).isSymLink(); ++index)
    candidate = folder.filePath(QString("%1 (%2)%3").arg(info.completeBaseName()).arg(index).arg(suffix));
  return candidate;
}

static bool suitableForAutomaticOpen(const QString &path)
{
  const auto suffix = QFileInfo(path).suffix().toLower();
  const auto mime = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent).name();
  return (suffix == "pdf" && mime == "application/pdf") || (suffix == "png" && mime == "image/png") ||
         ((suffix == "jpg" || suffix == "jpeg") && mime == "image/jpeg") ||
         (suffix == "txt" && mime == "text/plain");
}

QJsonObject Files::state() const
{
  if (!busy())
    return {};
  const auto bytes = incoming ? offset : acknowledged;
  const auto title = batch ? tr("%1（%2 / %3）").arg(name).arg(batch->index + 1).arg(batch->members.size()) : name;
  return {{"id", id}, {"peer", alias}, {"name", title}, {"direction", incoming ? "in" : "out"}, {"stage", stage},
          {"bytes", batch ? batch->completed + bytes : bytes}, {"total", batch ? batch->total : length}};
}

QJsonObject Files::receipt(const QString &status, const QString &path) const
{
  return {{"id", id}, {"peer", alias}, {"identity", identity}, {"name", name}, {"direction", incoming ? "in" : "out"},
          {"status", status}, {"path", path}, {"total", length}, {"time", QDateTime::currentMSecsSinceEpoch()}};
}

QJsonObject Files::receiptState() const
{
  if (!incoming || !busy())
    return lastReceipt;
  auto current = state();
  current["key"] = batch ? batch->id : id;
  current["directory"] = destination.isEmpty() ? receiveDirectory(readObject(policyPath(root))) :
                                                  QFileInfo(destination).absolutePath();
  if (batch && stage == "waiting")
    current["members"] = batch->members;
  return current;
}

void Files::respond(const QString &request, const QString &action)
{
  if (request.isEmpty() || request != id || !incoming)
    return;
  if (action == "cancel")
    cancel();
  else if (stage == "waiting") {
    if (action == "reject")
      finish(tr("已拒绝"), true);
    else if (action == "receive" || (action == "receiveAndOpen" && !batch))
      accept(action == "receiveAndOpen");
  }
}

bool Files::record(const QJsonObject &row) const
{
  const auto key = row["id"].toString();
  const auto direction = row["direction"].toString();
  return !QUuid(key).isNull() && generation(QUuid(key)) == key && (direction == "in" || direction == "out") &&
         writeObject(QDir(root).filePath("history/" + key + "-" + direction + ".json"), row);
}

void Files::recoverFiles()
{
  for (const auto &key : ledger.childGroups()) {
    if (QUuid(key).isNull() || generation(QUuid(key)) != key)
      continue;
    const QFileInfo part(ledger.value(key + "/part").toString());
    if (part.isAbsolute() && part.fileName().startsWith(".deskskim-" + key + "-") &&
        part.fileName().endsWith(".part")) {
      QLockFile guard(part.absoluteFilePath() + ".lock");
      guard.setStaleLockTime(0);
      if (!guard.tryLock(0))
        continue;
      const auto pending = QJsonDocument::fromJson(ledger.value(key + "/pendingHistory").toByteArray()).object();
      if (!pending.isEmpty() && !part.exists() && QFileInfo(pending["path"].toString()).isFile() && !record(pending))
        continue;
      if (part.exists() && !QFile::remove(part.absoluteFilePath()))
        continue;
      ledger.remove(key + "/part");
      ledger.remove(key + "/pendingHistory");
    }
    const QFileInfo saved(ledger.value(key + "/opened").toString());
    const QString expected = QDir(legacyInbox).absoluteFilePath(key);
    if (saved.absolutePath() != expected || !safeName(saved.fileName()))
      continue;
    if (ledger.value(key + "/keepUntil").toLongLong() > QDateTime::currentSecsSinceEpoch())
      continue;
    if (saved.exists() && !QFile::remove(saved.absoluteFilePath()))
      continue;
    QDir().rmdir(expected);
    ledger.remove(key);
  }
  ledger.sync();
}
void Files::forgetPartial()
{
  if (!output)
    return;
  auto path = output->fileName();
  output.reset();
  if (!QFileInfo::exists(path) || path == destination)
    ledger.remove(id + "/part");
  ledger.remove(id + "/pendingHistory");
  stagingLock.reset();
}
Files::Files(Send write, Notice report, Locked locked, QString cache)
    : isLocked(locked ? std::move(locked) : Locked(sharingDesktopLocked)),
      send(std::move(write)),
      notice(std::move(report)),
      root(cache.isEmpty() ? storageRoot() : cache),
      legacyInbox(cache.isEmpty() ? defaultInbox() : cache),
      ledger(QDir(legacyInbox).filePath("receipts.ini"), QSettings::IniFormat)
{
  recoverFiles();
  connect(&timer, &QTimer::timeout, this, [this] {
    if (busy() && deadline.hasExpired())
      finish(tr("文件传输超时"), true);
    else if (!busy() && batch && batch->deadline.hasExpired())
      finish(tr("下一份文件等待超时"), false);
  });
  timer.start(500);
}
void Files::notify(const QString &text)
{
  notice(text);
}
void Files::transmit(const QString &type, QJsonObject values)
{
  values["op"] = type;
  values["id"] = id;
  send(other, values);
}
void Files::finish(QString status, bool abort, bool continueBatch)
{
  if (abort && busy())
    transmit("cancel");
  if (busy() && !status.isEmpty())
    record(receipt(status, incoming ? QString() : sourcePath));
  if (!status.isEmpty() && (incoming || (batch && lastReceipt["key"] == batch->id))) {
    lastReceipt = receiptState();
    lastReceipt["stage"] = "failed";
    lastReceipt["error"] = status;
  }
  forgetPartial();
  id.clear();
  other.clear();
  if (!continueBatch)
    batch.reset();
  input.reset();
  output.reset();
  digest.reset();
  destination.clear();
  identity.clear();
  sourcePath.clear();
  stage.clear();
  offset = acknowledged = 0;
  accepted = waitingComplete = opening = incoming = automaticOpen = false;
  if (!status.isEmpty())
    notify(status);
}
void Files::lost(const QString &peer)
{
  if ((busy() && other == peer) || (batch && batch->peer == peer))
    finish(tr("设备已断开"), false);
}
void Files::cancel()
{
  if (busy() || batch)
    finish(tr("文件传输已取消"), true);
}

void Files::offerMany(const QString &target, const QStringList &paths, const QString &peerName, const QString &peerIdentity)
{
  if (busy() || batch) {
    notify(tr("请先完成当前传输"));
    return;
  }
  if (paths.size() == 1) {
    offer(target, paths.first(), peerName, peerIdentity);
    return;
  }
  if (paths.size() < 2 || paths.size() > 16) {
    notify(tr("一次最多发送 16 个文件"));
    return;
  }
  Batch next{uuid(), target, peerName, peerIdentity, {}, paths};
  for (const auto &path : paths) {
    const QFileInfo file(path);
    if (!sendable(file)) {
      notify(tr("请选择不超过 %1 的本地普通文件").arg(fileSizeLabel(fileLimit)));
      return;
    }
    next.members.append(QJsonObject{{"name", file.fileName()}, {"size", file.size()}});
    next.total += file.size();
  }
  batch = std::move(next);
  nextOffer();
}

void Files::nextOffer()
{
  if (!batch || batch->paths.isEmpty() || busy())
    return;
  const auto item = *batch;
  offer(item.peer, item.paths.at(item.index), item.alias, item.identity);
  if (!busy())
    finish(tr("无法继续发送剩余文件"), false);
}

void Files::offer(const QString &target, const QString &path, const QString &peerName, const QString &peerIdentity)
{
  if (busy()) {
    notify(tr("请先完成当前传输"));
    return;
  }
  QFileInfo info(path);
  if (!sendable(info)) {
    notify(tr("请选择一个不超过 %1 的本地普通文件").arg(fileSizeLabel(fileLimit)));
    return;
  }
  auto opened = std::make_unique<QFile>(path);
  if (!opened->open(QIODevice::ReadOnly) || opened->isSequential() || opened->size() != info.size()) {
    notify(tr("无法读取文件"));
    return;
  }
  if (batch && (batch->members.at(batch->index).toObject()["size"].toInteger(-1) != opened->size() ||
                batch->members.at(batch->index).toObject()["name"] != info.fileName())) {
    notify(tr("所选文件已改变，请重新选择"));
    return;
  }
  id = uuid();
  input = std::move(opened);
  length = input->size();
  sourceMtime = input->fileTime(QFileDevice::FileModificationTime).toMSecsSinceEpoch();
  name = info.fileName();
  alias = peerName;
  identity = peerIdentity;
  sourcePath = path;
  other = target;
  stage = "waiting";
  deadline = QDeadlineTimer(60000);
  QJsonObject message{{"name", name}, {"size", length}};
  if (batch) {
    message["batch"] = batch->id;
    message["index"] = batch->index;
    message["members"] = batch->members;
  }
  recordActivity(root, "file", id, "out", alias, "requested", name);
  transmit("offer", message);
  notify(tr("等待接收者确认"));
}
void Files::accept(bool open, bool automatic)
{
  if (!incoming || stage != "waiting")
    return;
  if (isLocked()) {
    finish(tr("桌面已锁定或不可用"), true);
    return;
  }
  const auto policy = readObject(policyPath(root));
  if (!receivesFiles(policy)) {
    finish(tr("本机已关闭文件接收"), true);
    return;
  }
  const auto folder = receiveDirectory(policy);
  if (!QDir().mkpath(folder)) {
    finish(tr("无法创建收件目录"), true);
    return;
  }
  auto staged = std::make_unique<QTemporaryFile>(QDir(folder).filePath(".deskskim-" + id + "-XXXXXX.part"));
  if (!staged->open()) {
    finish(tr("无法写入目标目录"), true);
    return;
  }
  stagingLock = std::make_unique<QLockFile>(staged->fileName() + ".lock");
  stagingLock->setStaleLockTime(0);
  if (!stagingLock->tryLock(0)) {
    stagingLock.reset();
    finish(tr("临时文件不可用"), true);
    return;
  }
  ledger.setValue(id + "/part", staged->fileName());
  ledger.sync();
  destination = availableName(folder, name);
  output = std::move(staged);
  if (batch)
    batch->approved = true;
  opening = open;
  automaticOpen = automatic && open;
  stage = "receiving";
  deadline = QDeadlineTimer(30000);
  notify(tr("正在接收文件"));
  transmit("accept");
}

bool Files::admitBatch(const QString &peer, const QJsonObject &message)
{
  const auto token = message["batch"].toString();
  if (token.isEmpty())
    return !batch;
  const auto index = message["index"].toInt(-1);
  const auto members = message["members"].toArray();
  if (QUuid(token).isNull() || generation(QUuid(token)) != token || members.size() < 2 || members.size() > 16 ||
      index < 0 || index >= members.size())
    return false;
  const auto selected = members.at(index).toObject();
  if (selected["name"] != message["name"] || selected["size"] != message["size"])
    return false;
  if (batch)
    return batch->paths.isEmpty() && batch->approved && batch->peer == peer && batch->id == token &&
           batch->index == index && batch->members == members && !batch->deadline.hasExpired();
  if (index != 0)
    return false;
  Batch candidate{token, peer, {}, {}, members, {}};
  for (const auto &entry : members) {
    const auto item = entry.toObject();
    const auto count = item["size"].toInteger(-1);
    if (count < 0 || count > fileLimit || !safeName(item["name"].toString()))
      return false;
    candidate.total += count;
  }
  batch = std::move(candidate);
  return true;
}
void Files::setSendWindow(int chunks)
{
  sendWindow = qBound(1, chunks, fileWindowChunks);
}

void Files::sendAvailableChunks()
{
  if (offset == length && acknowledged == length) {
    if (input->size() != length ||
        input->fileTime(QFileDevice::FileModificationTime).toMSecsSinceEpoch() != sourceMtime) {
      finish(tr("发送期间源文件已改变"), true);
      return;
    }
    waitingComplete = true;
    stage = "verifying";
    transmit("end", {{"sha", QString::fromLatin1(digest.result().toHex())}});
    return;
  }
  const auto request = id;
  while (id == request && input && offset < length && offset - acknowledged < sendWindow * chunkSize) {
    const auto count = qMin<qint64>(chunkSize, length - offset);
    const auto bytes = input->read(count);
    if (bytes.size() != count) {
      finish(tr("源文件读取失败"), true);
      return;
    }
    digest.addData(bytes);
    const auto start = offset;
    offset += bytes.size();
    transmit("chunk", {{"offset", start}, {"data", QString::fromLatin1(bytes.toBase64())}});
  }
  if (id == request)
    notify(tr("已发送 %1 / %2").arg(fileSizeLabel(acknowledged), fileSizeLabel(length)));
}
void Files::receive(const QString &source, const QString &sender, const QJsonObject &msg, const QString &peerIdentity)
{
  const auto op = msg["op"].toString();
  const auto request = msg["id"].toString();
  if (QUuid(request).isNull() || generation(QUuid(request)) != request)
    return;
  if (op == "offer") {
    auto size = msg["size"].toInteger(-1);
    auto fileName = msg["name"].toString();
    const auto policy = readObject(policyPath(root));
    if (busy() || !receivesFiles(policy) || size < 0 || size > fileLimit || !safeName(fileName)) {
      recordActivity(root, "file", request, "in", sender, "unavailable");
      send(source, {{"op", "cancel"}, {"id", request}});
      return;
    }
    if (isLocked()) {
      recordActivity(root, "file", request, "in", sender, "unavailable", fileName);
      notify(tr("未接收来自 %1 的文件：桌面已锁定或不可用").arg(sender));
      send(source, {{"op", "cancel"}, {"id", request}});
      return;
    }
    if (!admitBatch(source, msg)) {
      recordActivity(root, "file", request, "in", sender, "unavailable", fileName);
      send(source, {{"op", "cancel"}, {"id", request}});
      return;
    }
    id = request;
    other = source;
    alias = sender;
    identity = peerIdentity;
    name = fileName;
    length = size;
    stage = "waiting";
    incoming = true;
    deadline = QDeadlineTimer(60000);
    recordActivity(root, "file", id, "in", alias, "requested", name);
    if (batch && batch->approved)
      accept(false);
    else if (policy["directReceive"].toBool())
      accept(!batch && policy["autoOpen"].toBool(), true);
    else
      notify(tr("等待本机确认收件"));
    return;
  }
  if (id != request || other != source)
    return;
  deadline = QDeadlineTimer(30000);
  if (op == "cancel") {
    finish(tr("对端取消或无法接收"), false);
    return;
  }
  if (op == "complete" && input && waitingComplete) {
    const bool more = batch && batch->index + 1 < batch->members.size();
    if (more) {
      ++batch->index;
      batch->completed += length;
      batch->deadline = QDeadlineTimer(25000);
    }
    finish(tr("文件已送达"), false, more);
    if (more)
      QTimer::singleShot(0, this, [this] { nextOffer(); });
    return;
  }
  if (op == "accept" && input && !accepted) {
    accepted = true;
    stage = "sending";
    sendAvailableChunks();
    return;
  }
  if (op == "ack" && input && accepted && !waitingComplete) {
    const auto confirmed = msg["offset"].toInteger(-1);
    if (confirmed <= acknowledged || confirmed > offset || (confirmed != length && confirmed % chunkSize != 0))
      return;
    acknowledged = confirmed;
    sendAvailableChunks();
    return;
  }
  if (op == "chunk" && output && offset == msg["offset"].toInteger(-1)) {
    const auto bytes =
        QByteArray::fromBase64(msg["data"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (bytes.isEmpty() || bytes.size() > chunkSize || bytes.size() > length - offset ||
        output->write(bytes) != bytes.size()) {
      finish(tr("数据或磁盘写入失败"), true);
      return;
    }
    digest.addData(bytes);
    offset += bytes.size();
    notify(tr("已接收 %1 / %2").arg(fileSizeLabel(offset), fileSizeLabel(length)));
    transmit("ack", {{"offset", offset}});
    return;
  }
  if (op == "end" && output && offset == length && msg["sha"].toString().toLatin1() == digest.result().toHex() &&
      output->flush()) {
    if (!receivesFiles(readObject(policyPath(root)))) {
      finish(tr("本机已关闭文件接收"), true);
      return;
    }
    stage = "verifying";
    destination = availableName(QFileInfo(destination).absolutePath(), name);
    const auto saved = receipt(tr("已保存"), destination);
    ledger.setValue(id + "/pendingHistory", QJsonDocument(saved).toJson(QJsonDocument::Compact));
    ledger.sync();
    if (ledger.status() != QSettings::NoError) {
      finish(tr("无法记录文件保存状态"), true);
      return;
    }
    output->close();
    if (!output->rename(destination)) {
      finish(tr("保存失败，请检查收件目录或磁盘空间"), true);
      return;
    }
    output->setAutoRemove(false);
    output.reset();
    const bool savedHistory = record(saved);
    if (savedHistory) {
      ledger.remove(id + "/pendingHistory");
      ledger.remove(id + "/part");
      ledger.sync();
    }
    stagingLock.reset();
    const auto policy = readObject(policyPath(root));
    const bool eligible = !automaticOpen ||
                          (policy["directReceive"].toBool() && policy["autoOpen"].toBool() &&
                           suitableForAutomaticOpen(destination));
    const bool opened = opening && savedHistory && eligible && !isLocked() &&
                        QDesktopServices::openUrl(QUrl::fromLocalFile(destination));
    const auto result = opened ? tr("已保存并打开") : opening && eligible ? tr("已保存 · 未打开") : tr("已保存");
    if (savedHistory && opening)
      record(receipt(result, destination));
    const bool more = batch && batch->index + 1 < batch->members.size();
    lastReceipt = receiptState();
    if (!more) {
      lastReceipt["stage"] = opened ? "opened" : opening && eligible ? "notOpened" : "saved";
      lastReceipt["path"] = destination;
    }
    if (more) {
      ++batch->index;
      batch->completed += length;
      batch->deadline = QDeadlineTimer(25000);
    }
    transmit("complete");
    notify(savedHistory ? tr("%1：%2").arg(result, destination) : tr("文件已保存，历史待恢复：%1").arg(destination));
    finish({}, false, more);
    return;
  }
  finish(tr("传输顺序或摘要不一致"), true);
}
} // namespace deskskim::peer
