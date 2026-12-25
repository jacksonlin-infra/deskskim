// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "PhoneSession.h"

#include "ProductSettings.h"
#include "peer_store.h"
#include "phone_protocol.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QProcess>
#include <QTimer>
#include <QWidget>

#include <algorithm>

using deskskim::peer::fileSizeLabel;
namespace pref = deskskim::product;
namespace phone = deskskim::phone;

namespace {
constexpr int kKeptResults = 50;
constexpr int kExitDelay = 3000;
const auto kSessionName = QStringLiteral("phoneSession");

QByteArray line(const QJsonObject &message)
{
  return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}
} // namespace

PhoneSession *PhoneSession::of(QWidget *widget)
{
  auto *window = widget->window();
  if (auto *existing = window->findChild<PhoneSession *>(kSessionName, Qt::FindDirectChildrenOnly))
    return existing;
  return new PhoneSession(window);
}

PhoneSession::PhoneSession(QObject *parent) : QObject(parent)
{
  setObjectName(kSessionName);
}

PhoneSession::~PhoneSession()
{
  // The service ends when its input closes. Nothing may keep the port open after the window is gone.
  const auto processes = findChildren<QProcess *>();
  for (auto *process : processes) {
    process->disconnect(this);
    process->closeWriteChannel();
  }
  for (auto *process : processes)
    if (process->state() != QProcess::NotRunning && !process->waitForFinished(300)) {
      process->kill();
      process->waitForFinished(500);
    }
}

void PhoneSession::begin()
{
  // A code that nobody scanned takes its files along to the next one.
  const auto files = m_wasLinked ? QStringList{} : m_wanted;
  release();
  m_round += m_wasLinked;
  m_state = State::Starting;
  m_wasLinked = false;
  m_phone.clear();
  m_reason.clear();
  m_code = {};
  m_networks.clear();
  m_network.clear();
  m_items.clear();
  m_wanted.clear();
  m_rejected.clear();
  m_unanswered = 0;
  m_queue = {{{"op", "start"},
              {"encrypted", Settings::value(pref::kEncryptPhone).toBool()},
              {"network", Settings::value(pref::kPhoneNetwork).toString()},
              {"computer", Settings::value(Settings::Core::ComputerName).toString()}}};

  auto *process = new QProcess(this);
  m_process = process;
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert(QStringLiteral("DESKSKIM_PEER_DIR"), pref::peerDataDirectory());
  process->setProcessEnvironment(environment);
  process->setProcessChannelMode(QProcess::ForwardedErrorChannel);
  connect(process, &QProcess::started, this, [this, process] {
    if (process != m_process)
      return;
    for (const auto &message : std::exchange(m_queue, {}))
      send(message);
  });
  connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
    if (process == m_process)
      read();
  });
  connect(process, &QProcess::finished, this, [this, process] {
    process->deleteLater();
    if (process != m_process)
      return;
    read();
    if (process == m_process && active())
      finish(QStringLiteral("stopped"));
  });
  connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
    if (error != QProcess::FailedToStart)
      return;
    process->deleteLater();
    if (process == m_process)
      finish(QStringLiteral("failedToStart"));
  });
  auto executable = program;
  if (executable.isEmpty()) {
    executable = QCoreApplication::applicationDirPath() + QStringLiteral("/deskskim-phone");
#ifdef Q_OS_WIN
    executable += QStringLiteral(".exe");
#endif
  }
  process->start(executable, arguments);
  add(files);
  Q_EMIT changed();
}

// Lets go of a process that is still busy ending.
void PhoneSession::release()
{
  auto *process = m_process.data();
  if (!process)
    return;
  if (process->state() == QProcess::Running) {
    process->write(line({{"op", "disconnect"}}));
    QTimer::singleShot(kExitDelay, process, &QProcess::kill);
  } else {
    process->kill();
  }
  m_process = nullptr;
  m_queue.clear();
}

void PhoneSession::closeWindow()
{
  m_wanted.clear();
  m_round += !linked();
  if (m_state == State::Ended) {
    m_state = State::Idle;
    Q_EMIT changed();
    return;
  }
  send({{"op", "window"}, {"open", false}});
}

void PhoneSession::disconnectPhone()
{
  release();
  finish(QStringLiteral("disconnected"));
}

bool PhoneSession::add(const QStringList &paths)
{
  if (!active())
    return false;
  QJsonArray batch;
  const auto flush = [&] {
    if (!batch.isEmpty())
      send({{"op", "add"}, {"paths", batch}});
    batch = {};
  };
  // Escapes can make a path longer than it looks.
  constexpr qsizetype room = phone::maxLine / 4;
  qsizetype used = 0;
  for (const auto &path : paths) {
    const auto existing = std::ranges::find_if(m_items, [&](const Item &item) { return !item.incoming && item.path == path; });
    if (existing != m_items.end()) {
      if (existing->stage == Item::Running)
        continue;
      // The file may have changed since, so the new offer takes the place of the old one.
      send({{"op", "remove"}, {"id", existing->file}});
      m_items.erase(existing);
    }
    const auto size = path.toUtf8().size() + 3;
    if (used + size > room) {
      flush();
      used = 0;
    }
    used += size;
    batch.append(path);
    ++m_unanswered;
    if (!linked() && !m_wanted.contains(path))
      m_wanted.append(path);
  }
  flush();
  return true;
}

void PhoneSession::cancel(const QString &key)
{
  const auto item = std::ranges::find(m_items, key, &Item::key);
  if (item == m_items.end())
    return;
  if (item->incoming || sharesFile(*item)) {
    send({{"op", "cancel"}, {"id", item->transfer}});
    return;
  }
  // Taking the file off the list also stops its download.
  m_wanted.removeAll(item->path);
  send({{"op", "remove"}, {"id", item->file}});
  m_items.erase(item);
  Q_EMIT changed();
}

void PhoneSession::addAgain(const QString &key)
{
  const auto item = std::ranges::find(m_items, key, &Item::key);
  if (item == m_items.end() || item->incoming)
    return;
  const auto path = item->path;
  add({path});
  Q_EMIT changed();
}

void PhoneSession::selectNetwork(const QString &id)
{
  if (id == m_network)
    return;
  Settings::setValue(pref::kPhoneNetwork, id);
  Settings::save();
  send({{"op", "network"}, {"id", id}});
}

void PhoneSession::send(const QJsonObject &message)
{
  if (!m_process)
    return;
  if (m_process->state() == QProcess::Running)
    m_process->write(line(message));
  else
    m_queue.append(message);
}

void PhoneSession::read()
{
  const QPointer<QProcess> process = m_process;
  while (process && process == m_process && process->canReadLine())
    handle(QJsonDocument::fromJson(process->readLine()).object());
}

void PhoneSession::handle(const QJsonObject &event)
{
  if (!active())
    return;
  const auto op = event["op"].toString();
  if (op == "networks") {
    m_network = event["selected"].toString();
    m_networks.clear();
    for (const auto &value : event["networks"].toArray()) {
      const auto row = value.toObject();
      m_networks.append({row["id"].toString(), row["name"].toString(), row["address"].toString()});
    }
  } else if (op == "qr") {
    if (linked())
      return;
    m_state = State::Waiting;
    m_code = {event["url"].toString(), event["port"].toInt(), event["encrypted"].toBool(), {}};
    // Browsers add the scheme by themselves unless it is https.
    if (const auto scheme = QStringLiteral("http://"); m_code.address.startsWith(scheme))
      m_code.address.remove(0, scheme.size());
    for (const auto &row : event["rows"].toArray())
      m_code.rows.append(row.toString());
  } else if (op == "phone") {
    m_state = State::Linked;
    m_wasLinked = true;
    m_wanted.clear();
    m_away = false;
    m_phone = event["name"].toString();
  } else if (op == "presence") {
    m_away = !event["present"].toBool(true);
  } else if (op == "added") {
    const auto file = event["file"].toObject();
    Item item;
    item.file = file["id"].toString();
    item.key = QStringLiteral("file-") + item.file;
    item.name = file["name"].toString();
    item.path = file["path"].toString();
    item.total = file["size"].toInteger();
    m_items.prepend(item);
    answered();
  } else if (op == "rejected") {
    reject(event["path"].toString(), event["reason"].toString());
    answered();
  } else if (op == "removed") {
    m_items.removeIf([&](const Item &item) { return !item.incoming && item.file == event["id"].toString(); });
  } else if (op == "transfer") {
    handleTransfer(event);
  } else if (op == "ended") {
    finish(event["reason"].toString());
    return;
  } else {
    return;
  }
  Q_EMIT changed();
}

// Whether the phone fetches the same file more than once right now.
bool PhoneSession::sharesFile(const Item &item) const
{
  return std::ranges::count_if(m_items, [&](const Item &row) { return !row.incoming && row.file == item.file; }) > 1;
}

void PhoneSession::handleTransfer(const QJsonObject &event)
{
  if (event["direction"] != "in") {
    handleDownload(event);
    return;
  }
  const auto id = event["id"].toString();
  const auto state = event["state"].toString();
  const auto error = event["error"].toString();
  auto item = std::ranges::find_if(m_items, [&](const Item &row) { return row.incoming && row.transfer == id; });
  if (item == m_items.end()) {
    m_items.prepend(Item{.key = id, .incoming = true, .transfer = id, .name = event["name"].toString()});
    item = m_items.begin();
  }
  item->bytes = event["bytes"].toInteger();
  item->total = event["total"].toInteger();
  item->stage = Item::Running;
  if (state == "cancelled") {
    m_items.erase(item);
  } else if (state == "done") {
    item->stage = Item::Finished;
    item->path = event["path"].toString();
    if (!item->path.isEmpty())
      item->name = QFileInfo(item->path).fileName();
  } else if (state == "failed") {
    item->stage = Item::Failed;
    Q_EMIT notice(error == "disk" ? tr("「%1」没有保存，请检查接收文件夹和磁盘空间。").arg(item->name)
                                  : tr("「%1」没有传完，请在手机上重新发送。").arg(item->name));
  }
  int kept = 0;
  m_items.removeIf([&](const Item &row) { return row.incoming && row.stage != Item::Running && ++kept > kKeptResults; });
}

void PhoneSession::handleDownload(const QJsonObject &event)
{
  const auto id = event["id"].toString();
  const auto state = event["state"].toString();
  auto row = std::ranges::find_if(m_items, [&](const Item &item) { return !item.incoming && item.transfer == id; });
  if (state == "running") {
    if (row == m_items.end()) {
      row = std::ranges::find_if(m_items, [&](const Item &item) { return !item.incoming && item.file == event["file"].toString(); });
      if (row == m_items.end())
        return;
      if (row->stage == Item::Running) {
        auto another = *row;
        another.key = id;
        row = m_items.insert(row + 1, another);
      }
      row->transfer = id;
      row->stage = Item::Running;
    }
    row->bytes = event["bytes"].toInteger();
    return;
  }
  if (row == m_items.end())
    return;
  const bool changed = state == "failed" && event["error"] == "source";
  if (changed)
    Q_EMIT notice(tr("「%1」改过了，手机下载不了。请重新添加。").arg(row->name));
  // The last download decides what the file is waiting for.
  if (sharesFile(*row)) {
    m_items.erase(row);
    return;
  }
  row->transfer.clear();
  row->bytes = event["bytes"].toInteger();
  row->stage = state == "done"        ? Item::Finished
               : state == "cancelled" ? Item::Cancelled
               : changed              ? Item::Changed
                                      : Item::Interrupted;
}

void PhoneSession::reject(const QString &path, const QString &reason)
{
  m_wanted.removeAll(path);
  const QFileInfo file(path);
  const auto name = file.fileName();
  if (reason == "missing")
    m_rejected.append(tr("找不到「%1」，或者没有权限读取。").arg(name));
  else if (reason == "notFile")
    m_rejected.append(tr("「%1」不是普通文件，不能发送。").arg(name));
  else if (reason == "tooLarge")
    m_rejected.append(tr("「%1」有 %2，超过单个文件 %3 的上限。")
                          .arg(name, fileSizeLabel(file.size()), fileSizeLabel(phone::fileLimit)));
  else if (reason == "tooMany")
    m_rejected.append(tr("一次最多给手机 %1 个文件，「%2」没有加进去。").arg(phone::maxFiles).arg(name));
  else
    m_rejected.append(tr("「%1」没有加进去。").arg(name));
}

// Many files can be turned down at once. That makes one message.
void PhoneSession::answered()
{
  if (m_unanswered > 0 && --m_unanswered > 0)
    return;
  if (const auto reasons = std::exchange(m_rejected, {}); reasons.size() == 1)
    Q_EMIT notice(reasons.first());
  else if (!reasons.isEmpty())
    Q_EMIT notice(tr("%1另外还有 %2 个文件没有加进去。").arg(reasons.first(), QString::number(reasons.size() - 1)));
}

void PhoneSession::finish(const QString &reason)
{
  // The process closes its port before it says so and leaves by itself.
  if (m_process && m_process->state() == QProcess::Running)
    QTimer::singleShot(kExitDelay, m_process, &QProcess::kill);
  m_process = nullptr;
  m_queue.clear();
  m_items.clear();
  m_networks.clear();
  m_code = {};
  m_rejected.clear();
  m_unanswered = 0;
  m_reason = reason;
  const bool wanted = reason == "closed" || reason == "disconnected";
  m_state = wanted ? State::Idle : State::Ended;
  if (wanted) {
    m_wanted.clear();
    ++m_round;
  }
  Q_EMIT changed();
}

QList<PhoneSession::Item> PhoneSession::items() const
{
  auto result = m_items;
  const auto rank = [](const Item &item) {
    switch (item.stage) {
    case Item::Changed:
      return 0;
    case Item::Running:
      return 1;
    case Item::Finished:
    case Item::Failed:
      return 3;
    default:
      return 2;
    }
  };
  std::ranges::stable_sort(result, {}, rank);
  return result;
}

int PhoneSession::running() const
{
  return int(std::ranges::count(m_items, Item::Running, &Item::stage));
}

PhoneSession::Ending PhoneSession::ending() const
{
  const auto again = tr("重新显示二维码，再扫一次就能接着传。");
  if (m_reason == "phone")
    return {tr("%1 已断开").arg(m_phone), again};
  if (m_reason == "idle")
    return {m_wasLinked ? tr("%1 分钟没有传输，已自动断开").arg(phone::idleMinutes)
                        : tr("%1 分钟没有手机连接，二维码已失效").arg(phone::idleMinutes), again};
  if (m_reason == "locked")
    return {m_wasLinked ? tr("电脑锁屏了，手机已自动断开") : tr("电脑锁屏了，二维码已失效"), again};
  if (m_reason == "sleep")
    return {m_wasLinked ? tr("电脑睡眠了，手机已自动断开") : tr("电脑睡眠了，二维码已失效"), again};
  if (m_reason == "network")
    return {tr("电脑的网络断了，手机已断开"), tr("网络恢复后，重新显示二维码，再扫一次。"), true};
  if (m_reason == "noNetwork")
    return {tr("电脑没有连上局域网"), tr("连上 Wi-Fi 或网线后，再显示二维码。"), true};
  if (m_reason == "port")
    return {tr("没能显示二维码，端口被占用"), tr("关掉一些程序，或者重启电脑，然后再试一次。"), true};
  if (m_reason == "encryption")
    return {tr("没能打开加密，二维码没有显示"),
            tr("可以再试一次，或者在「设置 → 权限」里关掉「加密手机传输」。"), true};
  if (m_reason == "failedToStart")
    return {tr("没能启动手机传输"), tr("再试一次。还是不行，就重新安装 DeskSkim。"), true};
  return {tr("手机传输意外停止了"), tr("没有传完的文件需要重新传。重新显示二维码，再扫一次。"), true};
}

QString PhoneSession::describe(const Item &item, const QString &phone)
{
  const auto way = item.incoming ? tr("来自 %1").arg(phone) : tr("发到 %1").arg(phone);
  const auto total = fileSizeLabel(item.total);
  switch (item.stage) {
  case Item::Running:
    return tr("%1，%2，共 %3").arg(way, fileSizeLabel(item.bytes), total);
  case Item::Ready:
    return tr("%1，%2，等手机下载").arg(way, total);
  case Item::Interrupted:
    return tr("%1，%2，没有传完，等手机重新下载").arg(way, total);
  case Item::Cancelled:
    return tr("%1，%2，已取消，手机可以重新下载").arg(way, total);
  case Item::Changed:
    return tr("文件改过了，请重新添加");
  case Item::Finished:
    return item.incoming ? tr("%1，%2，已保存").arg(way, total) : tr("%1，%2，已送达").arg(way, total);
  case Item::Failed:
    return tr("%1，%2，没有传完").arg(way, total);
  }
  return {};
}

QString PhoneSession::firewallCommand() const
{
  if (firewallSettings.isEmpty() || !m_code.port)
    return {};
  QFile settings(firewallSettings);
  if (!settings.open(QIODevice::ReadOnly))
    return {};
  static const QRegularExpression enabled(QStringLiteral(R"(^\s*ENABLED\s*=\s*"?yes)"),
                                          QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
  if (!enabled.match(QString::fromUtf8(settings.read(64 * 1024))).hasMatch())
    return {};
  return QStringLiteral("sudo ufw allow %1/tcp").arg(m_code.port);
}
