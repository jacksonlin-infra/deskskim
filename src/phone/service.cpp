// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "service.h"

#include "identity.h"
#include "peer_store.h"
#include "qrcodegen.hpp"

#include <QMimeDatabase>
#include <QRandomGenerator>
#include <QStorageInfo>
#include <QSysInfo>
#include <array>

static void loadPages()
{
  Q_INIT_RESOURCE(phone_web);
}

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace deskskim::phone {
using namespace std::chrono_literals;
namespace {
constexpr int maxUploads = 4;
constexpr int maxDownloads = 8;
constexpr int keptResults = 100;
constexpr int maxPages = 8;
constexpr qint64 spareSpace = 64 * 1024 * 1024;
constexpr auto reportInterval = 200;
const QString partPrefix = QStringLiteral(".deskskim-phone-");

QString randomCode()
{
  // Without 0, o, 1, l and i, which are easy to mistake when typed on a phone.
  static const QString letters = QStringLiteral("23456789abcdefghjkmnpqrstuvwxyz");
  QString result;
  for (int i = 0; i < codeLength; ++i)
    result += letters.at(QRandomGenerator::system()->bounded(int(letters.size())));
  return result;
}

QByteArray randomCredential()
{
  std::array<quint32, 8> words;
  QRandomGenerator::system()->fillRange(words.data(), qsizetype(words.size()));
  return QByteArray(reinterpret_cast<const char *>(words.data()), sizeof words).toHex();
}

bool sameSecret(const QByteArray &a, const QByteArray &b)
{
  if (a.isEmpty() || a.size() != b.size())
    return false;
  uchar difference = 0;
  for (qsizetype i = 0; i < a.size(); ++i)
    difference |= uchar(a[i]) ^ uchar(b[i]);
  return difference == 0;
}

std::pair<QString, QString> phoneType(const QByteArray &agent, bool touch)
{
  if (agent.contains("iPhone") || agent.contains("iPod"))
    return {"iphone", "iPhone"};
  // An iPad introduces itself as a Mac. Only its touch screen gives it away.
  if (agent.contains("iPad") || (agent.contains("Macintosh") && touch))
    return {"ipad", "iPad"};
  if (agent.contains("Android"))
    return {"android", "Android"};
  return {"other", "Phone"};
}

// Only these types are ever shown inside the browser. Anything else, SVG included, is offered as a download.
QByteArray imageType(const QString &name)
{
  static const QHash<QString, QByteArray> types{
      {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"png", "image/png"},   {"gif", "image/gif"},   {"webp", "image/webp"},
      {"bmp", "image/bmp"},  {"heic", "image/heic"}, {"heif", "image/heif"}, {"avif", "image/avif"},
  };
  return types.value(QFileInfo(name).suffix().toLower());
}

QByteArray json(const QJsonObject &object)
{
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

void refuse(Connection *connection, int status, const char *error)
{
  connection->respond(status, "application/json", json({{"error", error}}));
}

// The name a page gave itself. It stays the same when the page is loaded again.
QString pageOf(const Request &request)
{
  static const QRegularExpression format("^[A-Za-z0-9-]{1,64}$");
  const auto name = request.query.queryItemValue("page");
  return format.match(name).hasMatch() ? name : QString();
}

QString freeName(const QDir &folder, const QString &name)
{
  auto candidate = folder.filePath(name);
  const QFileInfo info(name);
  const auto suffix = info.suffix().isEmpty() ? QString() : "." + info.suffix();
  for (int index = 2; QFileInfo::exists(candidate) || QFileInfo(candidate).isSymLink(); ++index)
    candidate = folder.filePath(QString("%1 (%2)%3").arg(info.completeBaseName()).arg(index).arg(suffix));
  return candidate;
}
} // namespace

QString cleanFileName(const QString &name)
{
  // Characters that are invalid on some system, and marks that reverse the text to disguise the extension.
  static const QRegularExpression unsafe(
      QStringLiteral(R"re([<>:"|?*\x{00}-\x{1f}\x{7f}-\x{9f}\x{200e}\x{200f}\x{202a}-\x{202e}\x{2066}-\x{2069}])re")
  );
  static const QRegularExpression reserved(
      R"(^(con|prn|aux|nul|com[1-9]|lpt[1-9])\s*(\.|$))", QRegularExpression::CaseInsensitiveOption
  );
  const auto trimEnd = [](QString &text) {
    while (!text.isEmpty() && (text.back() == '.' || text.back().isSpace()))
      text.chop(1);
  };
  auto result = name.section(QRegularExpression(R"([/\\])"), -1).normalized(QString::NormalizationForm_C);
  result.replace(unsafe, "_");
  result = result.trimmed();
  trimEnd(result);
  if (result.startsWith('.'))
    result[0] = '_';
  if (reserved.match(result).hasMatch())
    result.prepend('_');
  if (result.isEmpty())
    return QStringLiteral("file");
  // File systems count bytes, up to 255. Leave room for a number, and keep the extension.
  constexpr int limit = 200;
  if (result.toUtf8().size() > limit) {
    const auto dot = result.lastIndexOf('.');
    auto suffix = dot > 0 ? result.mid(dot) : QString();
    if (suffix.toUtf8().size() > 20)
      suffix.clear();
    result.chop(suffix.size());
    while (result.toUtf8().size() + suffix.toUtf8().size() > limit)
      result.chop(result.size() > 1 && result.back().isLowSurrogate() ? 2 : 1);
    trimEnd(result);
    result += suffix;
  }
  return result;
}

void removeAbandonedUploads(const QString &folder)
{
  const QDir directory(folder);
  for (const auto &part : directory.entryList({partPrefix + "*.part"}, QDir::Files | QDir::Hidden)) {
    QLockFile guard(directory.filePath(part + ".lock"));
    guard.setStaleLockTime(0);
    if (guard.tryLock(0))
      QFile::remove(directory.filePath(part));
  }
}

Service::Transfer::~Transfer()
{
  if (output) {
    output->close();
    output->remove();
  }
}

Service::Service(Settings values, Emit emitEvent) : settings(std::move(values)), send(std::move(emitEvent))
{
  loadPages();
  if (settings.computer.isEmpty())
    settings.computer = QSysInfo::machineHostName().section('.', 0, 0);
  connect(&timer, &QTimer::timeout, this, &Service::check);
  connect(&watcher, &QTimer::timeout, this, &Service::watch);
}

Service::~Service() = default;

void Service::command(const QJsonObject &message)
{
  if (closed)
    return;
  const auto op = message["op"].toString();
  if (op == "start") {
    if (!started)
      start(message);
    return;
  }
  if (!started)
    return;
  if (op == "disconnect") {
    end("disconnected");
  } else if (op == "window") {
    windowOpen = message["open"].toBool();
    if (!windowOpen && credential.isEmpty())
      end("closed");
  } else if (op == "network") {
    const auto wanted = message["id"].toString();
    for (const auto &candidate : std::as_const(networks)) {
      if (candidate.id != wanted || !credential.isEmpty() || candidate == network)
        continue;
      if (listenOn(candidate)) {
        showNetworks();
        showCode();
      }
      return;
    }
  } else if (op == "add") {
    for (const auto &path : message["paths"].toArray())
      offer(path.toString());
  } else if (op == "remove") {
    withdraw(message["id"].toString());
  } else if (op == "cancel") {
    cancel(message["id"].toString());
  }
}

void Service::start(const QJsonObject &message)
{
  started = true;
  encrypted = message["encrypted"].toBool();
  if (const auto name = message["computer"].toString(); !name.isEmpty())
    settings.computer = name;
  if (settings.locked()) {
    end("locked");
    return;
  }
  removeAbandonedUploads(peer::receiveDirectory(peer::readObject(peer::policyPath(settings.root))));
  networks = settings.networks();
  if (networks.isEmpty()) {
    end("noNetwork");
    return;
  }
  auto selected = networks.first();
  for (const auto &candidate : std::as_const(networks))
    if (candidate.id == message["network"].toString())
      selected = candidate;
  code = randomCode();
  activity.start();
  checked = QDateTime::currentDateTimeUtc();
  if (!listenOn(selected))
    return;
  timer.start(settings.check);
  showNetworks();
  showCode();
}

bool Service::listenOn(const Network &selected)
{
  std::optional<QSslConfiguration> tls;
  if (encrypted) {
    tls = serverIdentity(QDir(settings.root).filePath("phone"), selected.address);
    if (!tls) {
      end("encryption");
      return false;
    }
  }
  if (listener)
    listener->stop(true);
  listener = std::make_unique<Listener>(
      [this](Connection *connection) { handle(connection); },
      [](const Request &request) { return request.method == "POST" && request.path == "/api/upload"; }, settings.stall
  );
  network = selected;
  networkMissing = 0;
  if (!listener->start(selected.address, settings.port, portAttempts, tls)) {
    end("port");
    return false;
  }
  return true;
}

void Service::showNetworks()
{
  QJsonArray rows;
  for (const auto &candidate : std::as_const(networks))
    rows.append(QJsonObject{{"id", candidate.id}, {"name", candidate.name}, {"address", candidate.address.toString()}});
  send({{"op", "networks"}, {"selected", network.id}, {"networks", rows}});
}

void Service::showCode()
{
  const auto url = QString::fromLatin1(origin()) + "/#" + code;
  const auto matrix = qrcodegen::QrCode::encodeText(url.toLatin1().constData(), qrcodegen::QrCode::Ecc::MEDIUM);
  QJsonArray rows;
  for (int y = 0; y < matrix.getSize(); ++y) {
    QString row;
    for (int x = 0; x < matrix.getSize(); ++x)
      row += matrix.getModule(x, y) ? '1' : '0';
    rows.append(row);
  }
  send({{"op", "qr"},
        {"url", url},
        {"address", network.address.toString()},
        {"port", listener->serverPort()},
        {"encrypted", encrypted},
        {"size", matrix.getSize()},
        {"rows", rows}});
}

void Service::newCode()
{
  code = randomCode();
  guesses = 0;
  showCode();
}

void Service::check()
{
  const auto now = QDateTime::currentDateTimeUtc();
  const auto gap = checked.msecsTo(now);
  checked = now;
  if (gap > (settings.check + settings.suspend).count()) {
    end("sleep");
    return;
  }
  if (settings.locked()) {
    end("locked");
    return;
  }
  if (activity.durationElapsed() >= settings.idle) {
    end("idle");
    return;
  }
  const auto current = settings.networks();
  const bool present = std::any_of(current.begin(), current.end(), [this](const auto &candidate) {
    return candidate.address == network.address;
  });
  // Wi-Fi drops out for a moment now and then. Only a lasting change counts.
  networkMissing = present ? 0 : networkMissing + 1;
  if (networkMissing >= 5) {
    if (!credential.isEmpty() || current.isEmpty()) {
      end(credential.isEmpty() ? "noNetwork" : "network");
      return;
    }
    auto next = current.first();
    for (const auto &candidate : current)
      if (candidate.id == network.id)
        next = candidate;
    networks = current;
    if (listenOn(next)) {
      showNetworks();
      showCode();
    }
  } else if (present && current != networks) {
    networks = current;
    showNetworks();
  }
}

void Service::end(const QString &reason)
{
  if (closed)
    return;
  closed = true;
  timer.stop();
  watcher.stop();
  code.clear();
  credential.clear();
  while (!transfers.empty())
    finish(transfers.begin()->first, "cancelled");
  if (listener) {
    releaseWaiting();
    listener->stop(false);
  }
  send({{"op", "ended"}, {"reason", reason}});
}

// Which file this is and when it was last written. Names, sizes and rounded times can all match by chance, the number the
// file system gave the file cannot. Empty when there is no answer.
static QByteArray fileVersion(const QFile &open)
{
#ifdef Q_OS_WIN
  // Qt opens files without sharing the right to rename or delete, so the name still means the open file.
  auto path = QDir::toNativeSeparators(QDir::cleanPath(open.fileName()));
  if (path.size() >= 248 && !path.startsWith("\\\\"))
    path.prepend("\\\\?\\");
  const auto handle = CreateFileW(
      reinterpret_cast<const wchar_t *>(path.utf16()), 0,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr
  );
  if (handle == INVALID_HANDLE_VALUE)
    return {};
  BY_HANDLE_FILE_INFORMATION info{};
  const bool known = GetFileInformationByHandle(handle, &info);
  CloseHandle(handle);
  if (!known)
    return {};
  const quint64 values[]{info.dwVolumeSerialNumber, quint64(info.nFileIndexHigh) << 32 | info.nFileIndexLow,
                         quint64(info.ftLastWriteTime.dwHighDateTime) << 32 | info.ftLastWriteTime.dwLowDateTime};
#else
  struct stat info{};
  if (fstat(open.handle(), &info) != 0)
    return {};
#ifdef Q_OS_MACOS
  const auto &written = info.st_mtimespec;
#else
  const auto &written = info.st_mtim;
#endif
  const quint64 values[]{quint64(info.st_dev), quint64(info.st_ino), quint64(written.tv_sec), quint64(written.tv_nsec)};
#endif
  QByteArray result;
  for (const auto value : values)
    result += QByteArray::number(value) + ' ';
  return result;
}

void Service::offer(const QString &path)
{
  const QFileInfo info(path);
  const auto reject = [&](const char *reason) {
    send({{"op", "rejected"}, {"path", path}, {"reason", reason}});
  };
  if (!info.isAbsolute() || !info.exists())
    return reject("missing");
  if (!info.isFile() || info.isSymLink())
    return reject("notFile");
  QFile source(path);
  const auto version = source.open(QIODevice::ReadOnly) ? fileVersion(source) : QByteArray();
  if (version.isEmpty())
    return reject("missing");
  if (source.size() > fileLimit)
    return reject("tooLarge");
  if (files.size() >= maxFiles)
    return reject("tooMany");
  files.append({QString::number(nextFile++), QUuid::createUuid().toString(QUuid::WithoutBraces), info.fileName(), path,
                source.size(), version});
  const auto &file = files.last();
  activity.start();
  send({{"op", "added"}, {"file", QJsonObject{{"id", file.id}, {"name", file.name}, {"size", file.size}, {"path", path}}}});
  changed();
}

void Service::withdraw(const QString &id)
{
  const auto found = std::find_if(files.begin(), files.end(), [&](const auto &file) { return file.id == id; });
  if (found == files.end())
    return;
  files.erase(found);
  QStringList running;
  for (const auto &[transfer, details] : transfers)
    if (details->file == id)
      running.append(transfer);
  for (const auto &transfer : std::as_const(running))
    finish(transfer, "cancelled");
  send({{"op", "removed"}, {"id", id}});
  changed();
}

QByteArray Service::origin() const
{
  return (encrypted ? "https://" : "http://") + network.address.toString().toLatin1() + ':' +
         QByteArray::number(listener->serverPort());
}

QByteArray Service::cookieName() const
{
  // A browser refuses to replace a secure cookie from an unencrypted page, so each mode has its own name.
  return encrypted ? "deskskim_phone_secure" : "deskskim_phone";
}

bool Service::authorized(const Request &request) const
{
  for (const auto &part : request.headers.value("cookie").split(';')) {
    const auto pair = part.trimmed();
    const auto equals = pair.indexOf('=');
    if (equals > 0 && pair.left(equals) == cookieName() && sameSecret(credential, pair.mid(equals + 1)))
      return true;
  }
  return false;
}

void Service::handle(Connection *connection)
{
  const auto &request = connection->request;
  if (closed)
    return refuse(connection, 410, "ended");
  // Another web site can point its own name at this address, or send requests here from its pages. Neither can fake these
  // headers.
  if (request.headers.value("host") != origin().split('/').last())
    return refuse(connection, 421, "host");
  const auto source = request.headers.value("origin");
  const bool reads = request.method == "GET" || request.method == "HEAD";
  const bool api = request.path.startsWith("/api/");
  if ((!source.isEmpty() || !reads) && source != origin())
    return refuse(connection, 403, "origin");
  if (api && request.headers.contains("sec-fetch-site") && request.headers["sec-fetch-site"] != "same-origin")
    return refuse(connection, 403, "origin");

  if (!api) {
    static const QHash<QByteArray, std::pair<QString, QByteArray>> pages{
        {"/", {":/phone/index.html", "text/html; charset=utf-8"}},
        {"/app.js", {":/phone/app.js", "text/javascript; charset=utf-8"}},
        {"/app.css", {":/phone/app.css", "text/css; charset=utf-8"}},
        {"/logo.png", {":/phone/logo.png", "image/png"}},
    };
    if (!reads)
      return refuse(connection, 405, "method");
    const auto page = pages.constFind(request.path);
    if (page == pages.constEnd())
      return refuse(connection, 404, "missing");
    QFile file(page->first);
    if (!file.open(QIODevice::ReadOnly))
      return refuse(connection, 404, "missing");
    return connection->respond(200, page->second, file.readAll());
  }
  if (request.path == "/api/claim")
    return reads ? refuse(connection, 405, "method") : claim(connection);
  if (!authorized(request))
    return refuse(connection, 401, "unauthorized");
  if (request.path == "/api/state" && request.method == "GET")
    return state(connection);
  if (request.path == "/api/presence" && request.method == "POST")
    return presence(connection);
  if (request.path == "/api/upload" && request.method == "POST")
    return upload(connection);
  if (request.path.startsWith("/api/files/") && reads)
    return download(connection, QString::fromLatin1(request.path.mid(11)));
  if (request.path == "/api/cancel" && request.method == "POST")
    return stop(connection);
  if (request.path == "/api/leave" && request.method == "POST") {
    connection->respond(204);
    end("phone");
    return;
  }
  refuse(connection, 404, "missing");
}

void Service::claim(Connection *connection)
{
  if (!credential.isEmpty())
    return authorized(connection->request) ? connection->respond(204) : refuse(connection, 410, "used");
  const auto body = QJsonDocument::fromJson(connection->body).object();
  if (!sameSecret(code.toLatin1(), body["code"].toString().trimmed().toLower().toLatin1())) {
    if (++guesses >= maxGuesses)
      newCode();
    QTimer::singleShot(settings.guess, connection, [connection] { refuse(connection, 403, "code"); });
    return;
  }
  code.clear();
  credential = randomCredential();
  activity.start();
  const auto [type, name] = phoneType(connection->request.headers.value("user-agent"), body["touch"].toBool());
  phone = name;
  connection->respond(204, {}, {},
                      {{"Set-Cookie", cookieName() + '=' + credential + "; Path=/; HttpOnly; SameSite=Strict" +
                                          (encrypted ? "; Secure" : "")}});
  hear(connection->request, false, false);
  absent.start();
  left.start();
  watcher.start(settings.look);
  send({{"op", "phone"}, {"type", type}, {"name", name}});
}

QByteArray Service::stateBody() const
{
  QJsonArray list;
  for (const auto &file : files) {
    QJsonObject row{{"id", file.id}, {"name", file.name}, {"size", file.size}, {"image", !imageType(file.name).isEmpty()}};
    if (!file.download.isEmpty())
      row["download"] = file.download;
    list.append(row);
  }
  QJsonObject results;
  for (const auto &[key, result] : uploads)
    results.insert(key, result);
  // Where uploads go, for the user to find them. The phone does not learn the path of any other folder.
  const auto folder = peer::receiveDirectory(peer::readObject(peer::policyPath(settings.root)));
  const auto inside = QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)).relativeFilePath(folder);
  const bool inDownloads = !inside.startsWith('.') && !QDir::isAbsolutePath(inside);
  const auto name = QDir(folder).dirName(); // Empty for a whole drive.
  return json({{"revision", revision},
               {"ended", closed},
               {"computer", settings.computer},
               {"encrypted", encrypted},
               {"limit", fileLimit},
               {"inDownloads", inDownloads},
               {"folder", inDownloads ? inside.split('/').join(" / ") : name.isEmpty() ? QDir::toNativeSeparators(folder) : name},
               {"files", list},
               {"uploads", results}});
}

void Service::state(Connection *connection)
{
  const auto &query = connection->request.query;
  hear(connection->request, query.queryItemValue("hidden") == "1", false);
  left.start(); // A tab that asks is open, even if its number is old.
  watch();
  bool known = false;
  const auto after = query.queryItemValue("after").toLongLong(&known);
  if (!known || after != revision) {
    connection->respond(200, "application/json", stateBody());
    return;
  }
  const auto page = pageOf(connection->request);
  waiting.append({connection, page});
  const auto answered = [this, connection, page] {
    const auto count = waiting.removeIf([&](const auto &row) { return row.connection == connection; });
    if (const auto found = pages.find(page); count > 0 && found != pages.end())
      found->second.heard.start();
    return count > 0;
  };
  // A browser that was closed hangs up. One that lost its network does not, and is missed after the answer.
  connection->dropped(answered);
  const auto since = revision;
  QTimer::singleShot(settings.hold, connection, [this, connection, since, answered] {
    if (since == revision && answered())
      connection->respond(200, "application/json", stateBody());
  });
}

// The page says that it went out of view or was closed. That it is back shows in its next state request.
void Service::presence(Connection *connection)
{
  const auto state = connection->request.query.queryItemValue("state");
  if (state != "hidden" && state != "closed")
    return refuse(connection, 400, "request");
  hear(connection->request, true, state == "closed");
  connection->respond(204);
  watch();
}

void Service::hear(const Request &request, bool hidden, bool gone)
{
  const auto name = pageOf(request);
  auto found = pages.find(name);
  if (found == pages.end()) {
    // Only a phone that is connected gets here. Forget the tab that has been silent for the longest time.
    if (pages.size() >= maxPages)
      pages.erase(std::max_element(pages.begin(), pages.end(), [](const auto &a, const auto &b) {
        return a.second.heard.durationElapsed() < b.second.heard.durationElapsed();
      }));
    found = pages.emplace(name, Page{}).first;
  }
  auto &page = found->second;
  page.heard.start();
  const auto turn = request.query.queryItemValue("turn").toLongLong();
  if (turn >= page.turn) {
    page.turn = turn;
    page.hidden = hidden;
    page.closed = gone;
    if (!hidden && !gone)
      seen = name;
  }
}

// Tells the window whether the phone is on the page, and ends the service once the page was closed for good.
void Service::watch()
{
  if (closed || pages.empty())
    return;
  const bool moving = std::any_of(transfers.begin(), transfers.end(), [this](const auto &row) {
    return row.second->reported.durationElapsed() < settings.stuck;
  });
  const auto asks = [this](const QString &page) {
    return std::any_of(waiting.begin(), waiting.end(), [&](const auto &row) { return row.connection && row.page == page; });
  };
  const bool here = moving || std::any_of(pages.begin(), pages.end(), [&](const auto &row) {
    const auto &[name, page] = row;
    return !page.hidden && !page.closed && (page.heard.durationElapsed() < settings.silence || asks(name));
  });
  if (here)
    absent.start();
  // Opening the page again or a short look at something else is not worth a word.
  if (here != present && (here || absent.durationElapsed() >= settings.settle)) {
    present = here;
    send({{"op", "presence"}, {"present", present}});
  }
  // A page that went out of view or fell silent can come back, so only a page that said goodbye counts. The goodbye can be
  // lost, though: a page that never left the view while another one was looked at is gone. A download goes on without its
  // page, and a request that still waits belongs to a tab that is open.
  const bool open = std::any_of(pages.begin(), pages.end(), [this](const auto &row) {
    return !row.second.closed && (row.second.hidden || row.first == seen);
  });
  if (!transfers.empty() || !waiting.isEmpty() || open)
    left.start();
  else if (left.durationElapsed() >= settings.comeback)
    end("phone");
}

void Service::changed()
{
  ++revision;
  releaseWaiting();
}

void Service::releaseWaiting()
{
  for (const auto &row : std::exchange(waiting, {})) {
    if (const auto page = pages.find(row.page); page != pages.end())
      page->second.heard.start();
    if (row.connection)
      row.connection->respond(200, "application/json", stateBody());
  }
}

void Service::upload(Connection *connection)
{
  const auto &request = connection->request;
  const auto key = request.query.queryItemValue("key");
  static const QRegularExpression keyFormat("^[A-Za-z0-9-]{1,64}$");
  if (!request.headers.contains("content-length") || !keyFormat.match(key).hasMatch())
    return refuse(connection, 400, "request");
  if (request.length > fileLimit)
    return refuse(connection, 413, "tooLarge");
  const auto running = std::count_if(transfers.begin(), transfers.end(), [](const auto &row) { return row.second->incoming; });
  if (running >= maxUploads)
    return refuse(connection, 429, "busy");

  auto transfer = std::make_unique<Transfer>();
  auto &row = *transfer;
  row.id = row.record = QUuid::createUuid().toString(QUuid::WithoutBraces);
  row.name = cleanFileName(request.query.queryItemValue("name", QUrl::FullyDecoded));
  row.key = key;
  row.incoming = true;
  row.total = request.length;
  row.connection = connection;
  peer::recordActivity(settings.root, "file", row.id, "in", phone, "requested", row.name);
  const auto id = row.id;
  transfers.emplace(id, std::move(transfer));
  report(row, "running");

  const QDir folder(peer::receiveDirectory(peer::readObject(peer::policyPath(settings.root))));
  bool ready = folder.mkpath(".");
  if (ready) {
    const QStorageInfo storage(folder.path());
    ready = !storage.isValid() || storage.bytesAvailable() - spareSpace >= request.length;
  }
  if (ready) {
    const auto part = folder.filePath(partPrefix + id + ".part");
    // The lock comes first, so another service never mistakes this upload for an abandoned one.
    row.guard = std::make_unique<QLockFile>(part + ".lock");
    row.guard->setStaleLockTime(0);
    if (row.guard->tryLock(0)) {
      auto output = std::make_unique<QFile>(part);
      if (output->open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
          output->setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        row.output = std::move(output);
    }
  }
  if (!row.output)
    return finish(id, "failed", "disk");

  connection->receive(
      [this, id](const QByteArray &bytes) {
        const auto found = transfers.find(id);
        if (found == transfers.end())
          return false;
        auto &upload = *found->second;
        if (upload.output->write(bytes) != bytes.size())
          return false;
        moved(upload, upload.bytes + bytes.size());
        return true;
      },
      [this, id](bool complete) {
        const auto found = transfers.find(id);
        if (found == transfers.end())
          return;
        auto &upload = *found->second;
        if (!complete)
          return finish(id, "failed", upload.output->error() == QFileDevice::NoError ? "connection" : "disk");
        upload.path = save(upload);
        if (upload.path.isEmpty())
          return finish(id, "failed", "disk");
        finish(id, "done");
      }
  );
}

// Give the complete upload its final name. Returns the path, or nothing when that failed.
QString Service::save(Transfer &transfer)
{
  auto &output = *transfer.output;
  if (!output.flush() || transfer.bytes != transfer.total || output.size() != transfer.total)
    return {};
  output.close();
  const QDir folder(QFileInfo(output.fileName()).absolutePath());
  // rename() never replaces a file. Try again if another program took the name in between.
  for (int attempt = 0; attempt < 5; ++attempt) {
    const auto path = freeName(folder, transfer.name);
    if (output.rename(path)) {
      transfer.output.reset();
      transfer.guard.reset();
      return path;
    }
    if (!QFileInfo::exists(path))
      break;
  }
  return {};
}

void Service::download(Connection *connection, const QString &id)
{
  const auto found = std::find_if(files.begin(), files.end(), [&](const auto &file) { return file.id == id; });
  if (found == files.end())
    return refuse(connection, 404, "missing");
  // A browser takes a cancelled download for a network problem and starts it again by itself. The page chooses a new key
  // each time the user asks, so only those repeats are refused.
  const auto key = connection->request.query.queryItemValue("key").left(64);
  if (!key.isEmpty() && stopped.contains(key))
    return refuse(connection, 404, "cancelled");
  const auto running = std::count_if(transfers.begin(), transfers.end(), [](const auto &row) { return !row.second->incoming; });
  if (running >= maxDownloads)
    return refuse(connection, 429, "busy");

  auto source = std::make_unique<QFile>(found->path);
  const QFileInfo info(found->path);
  // The user allowed one file, not whatever is at that path later. The open file is compared, so it cannot change places
  // after the check.
  const bool usable = info.isFile() && !info.isSymLink() && source->open(QIODevice::ReadOnly) && !source->isSequential() &&
                      source->size() == found->size && fileVersion(*source) == found->version;
  const auto size = found->size;
  const auto image = imageType(found->name);
  const bool view = !image.isEmpty() && connection->request.query.queryItemValue("view") == "1";
  const auto type = view ? image : QMimeDatabase().mimeTypeForFile(found->name, QMimeDatabase::MatchExtension).name().toLatin1();
  const Headers headers{{"Accept-Ranges", "none"},
                        {"Content-Disposition", (view ? "inline" : "attachment") +
                                                    QByteArray("; filename*=UTF-8''") + QUrl::toPercentEncoding(found->name)}};
  if (connection->request.method == "HEAD") {
    if (!usable)
      return refuse(connection, 409, "source");
    return connection->send(std::move(source), size, type, headers, {}, {});
  }

  auto transfer = std::make_unique<Transfer>();
  auto &row = *transfer;
  row.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  row.record = found->uuid; // Repeated downloads of one file stay one entry in the recent files.
  row.file = found->id;
  row.key = key;
  row.view = view;
  row.name = found->name;
  row.path = found->path;
  row.total = size;
  row.connection = connection;
  const auto transferId = row.id;
  if (!view)
    found->latest = transferId;
  transfers.emplace(transferId, std::move(transfer));
  peer::recordActivity(settings.root, "file", row.record, "out", phone, "requested", row.name);
  report(row, "running");
  if (!usable) {
    finish(transferId, "failed", "source");
    return refuse(connection, 409, "source");
  }
  connection->send(
      std::move(source), size, type, headers,
      [this, transferId](qint64 left) {
        const auto entry = transfers.find(transferId);
        if (entry != transfers.end())
          moved(*entry->second, qMax(qint64(0), entry->second->total - left));
      },
      [this, transferId, connection](bool complete) {
        finish(transferId, complete ? "done" : "failed", complete ? "" : connection->sourceFailed() ? "source" : "connection");
      }
  );
}

void Service::moved(Transfer &transfer, qint64 bytes)
{
  if (bytes == transfer.bytes)
    return;
  transfer.bytes = bytes;
  activity.start();
  if (transfer.reported.elapsed() >= reportInterval)
    report(transfer, "running");
}

void Service::report(const Transfer &transfer, const QString &state, const QString &error)
{
  const_cast<Transfer &>(transfer).reported.start();
  send({{"op", "transfer"},
        {"id", transfer.id},
        {"direction", transfer.incoming ? "in" : "out"},
        {"file", transfer.file},
        {"name", transfer.name},
        {"bytes", transfer.bytes},
        {"total", transfer.total},
        {"state", state},
        {"path", transfer.incoming ? transfer.path : QString()},
        {"error", error}});
  const auto file = std::find_if(files.begin(), files.end(), [&](const auto &row) { return row.latest == transfer.id; });
  if (transfer.incoming || file == files.end())
    return;
  file->download = {{"state", state}, {"bytes", transfer.bytes}, {"error", error}};
  changed();
}

void Service::finish(const QString &id, const QString &state, const QString &error)
{
  const auto found = transfers.find(id);
  if (found == transfers.end())
    return;
  const auto transfer = std::move(found->second);
  transfers.erase(found);
  const auto connection = transfer->connection;

  // The same record as a transfer between computers, so the recent files need no second format.
  const auto status = state == "done" ? (transfer->incoming ? QStringLiteral("已保存") : QStringLiteral("文件已送达")) :
                      state == "cancelled" ? QStringLiteral("文件传输已取消") :
                      error == "disk" ? QStringLiteral("保存失败，请检查收件目录或磁盘空间") :
                      error == "source" ? QStringLiteral("源文件读取失败") : QStringLiteral("设备已断开");
  peer::writeObject(QDir(settings.root).filePath("history/" + transfer->record + (transfer->incoming ? "-in" : "-out") + ".json"),
                    {{"id", transfer->record},
                     {"peer", phone},
                     {"identity", ""},
                     {"name", transfer->incoming && !transfer->path.isEmpty() ? QFileInfo(transfer->path).fileName() : transfer->name},
                     {"direction", transfer->incoming ? "in" : "out"},
                     {"status", status},
                     {"path", transfer->path},
                     {"total", transfer->total},
                     {"time", QDateTime::currentMSecsSinceEpoch()}});
  report(*transfer, state, error);

  if (!transfer->incoming) {
    if (state == "cancelled" && !transfer->key.isEmpty()) {
      stopped.append(transfer->key);
      if (stopped.size() > keptResults)
        stopped.removeFirst();
    }
    if (connection && state == "cancelled")
      connection->abort();
    return;
  }
  // The page asks for this result when its own request broke off.
  uploads.append({transfer->key, {{"state", state}, {"name", QFileInfo(transfer->path).fileName()}, {"error", error}}});
  if (uploads.size() > keptResults)
    uploads.removeFirst();
  changed();
  if (!connection)
    return;
  if (state == "done")
    connection->respond(201, "application/json", json({{"name", QFileInfo(transfer->path).fileName()}}));
  else if (state == "cancelled")
    refuse(connection, 410, "cancelled");
  else if (error == "disk")
    refuse(connection, 507, "disk");
}

// The phone stops its own upload, by the key its page chose, or its downloads of one file. A picture that the page shows
// at the same time stays.
void Service::stop(Connection *connection)
{
  const auto &query = connection->request.query;
  const auto key = query.queryItemValue("key"), file = query.queryItemValue("file");
  QStringList chosen;
  for (const auto &[id, transfer] : transfers)
    if (transfer->incoming ? !key.isEmpty() && transfer->key == key : !file.isEmpty() && transfer->file == file && !transfer->view)
      chosen.append(id);
  for (const auto &id : std::as_const(chosen))
    cancel(id);
  connection->respond(204);
}

void Service::cancel(const QString &id)
{
  finish(id, "cancelled");
}
} // namespace deskskim::phone
