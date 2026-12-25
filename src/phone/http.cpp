// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "http.h"

#include <QSslSocket>
#include <QUrl>

namespace deskskim::phone {
using namespace std::chrono_literals;
namespace {
constexpr int maxHead = 16 * 1024;
constexpr int maxBody = 4 * 1024;
constexpr int maxConnections = 32;
constexpr qint64 blockSize = 64 * 1024;
constexpr qint64 readAhead = 256 * 1024;
constexpr auto headTimeout = 15s;

QByteArray statusText(int status)
{
  switch (status) {
  case 200:
    return "OK";
  case 201:
    return "Created";
  case 204:
    return "No Content";
  case 400:
    return "Bad Request";
  case 401:
    return "Unauthorized";
  case 403:
    return "Forbidden";
  case 404:
    return "Not Found";
  case 405:
    return "Method Not Allowed";
  case 409:
    return "Conflict";
  case 410:
    return "Gone";
  case 413:
    return "Content Too Large";
  case 421:
    return "Misdirected Request";
  case 429:
    return "Too Many Requests";
  case 507:
    return "Insufficient Storage";
  default:
    return "Error";
  }
}

bool isToken(const QByteArray &text)
{
  static const QByteArray extra("!#$%&'*+-.^_`|~");
  return !text.isEmpty() && std::all_of(text.begin(), text.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || extra.contains(c);
  });
}
} // namespace

std::optional<Request> parseRequest(const QByteArray &head)
{
  const auto lines = head.split('\n');
  const auto first = lines.first().trimmed().split(' ');
  if (first.size() != 3 || !isToken(first[0]) || !first[1].startsWith('/') ||
      (first[2] != "HTTP/1.1" && first[2] != "HTTP/1.0"))
    return {};
  Request request;
  request.method = first[0];
  const auto mark = first[1].indexOf('?');
  request.path = mark < 0 ? first[1] : first[1].left(mark);
  if (mark >= 0) {
    // Forms encode a space as "+"; the page always uses %20, so a plus sign stays a plus sign.
    request.query = QUrlQuery(QString::fromLatin1(first[1].mid(mark + 1)));
  }
  for (qsizetype i = 1; i < lines.size(); ++i) {
    auto line = lines[i];
    if (line.endsWith('\r'))
      line.chop(1);
    const auto colon = line.indexOf(':');
    const auto name = line.left(colon).toLower();
    if (colon <= 0 || !isToken(name))
      return {};
    // A second copy could make this service and a browser disagree about the request.
    if (request.headers.contains(name)) {
      if (name == "host" || name == "content-length" || name == "origin" || name == "cookie")
        return {};
    }
    request.headers.insert(name, line.mid(colon + 1).trimmed());
  }
  if (request.headers.contains("transfer-encoding"))
    return {};
  if (request.headers.contains("content-length")) {
    const auto text = request.headers["content-length"];
    if (text.isEmpty() || text.size() > 18 || !std::all_of(text.begin(), text.end(), [](char c) {
          return c >= '0' && c <= '9';
        }))
      return {};
    request.length = text.toLongLong();
  }
  const auto connection = request.headers.value("connection").toLower();
  request.keepAlive = first[2] == "HTTP/1.1" && !connection.contains("close");
  return request;
}

Connection::Connection(QTcpSocket *link, Handler handle, std::chrono::milliseconds stallTime)
    : socket(link), handler(std::move(handle)), stall(stallTime)
{
  socket->setParent(this);
  socket->setReadBufferSize(readAhead);
  connect(socket, &QTcpSocket::readyRead, this, &Connection::process);
  connect(socket, &QTcpSocket::bytesWritten, this, &Connection::sendMore);
  if (auto *secure = qobject_cast<QSslSocket *>(socket))
    connect(secure, &QSslSocket::encryptedBytesWritten, this, &Connection::sendMore);
  connect(socket, &QTcpSocket::disconnected, this, &Connection::lost);
  timer.setSingleShot(true);
  connect(&timer, &QTimer::timeout, this, &Connection::abort);
  timer.start(headTimeout);
}

void Connection::process()
{
  while (!gone) {
    if (state == State::Closing) {
      // Read on for a moment: closing with unread data would reset the connection and lose the response.
      socket->readAll();
      return;
    }
    if (state == State::Receiving) {
      if (left == 0) {
        timer.stop();
        state = State::Handling;
        chunk = {};
        if (const auto done = std::exchange(finished, {}))
          done(true);
        return;
      }
      auto bytes = buffer.isEmpty() ? socket->read(qMin(blockSize, left)) : buffer.left(left);
      if (bytes.isEmpty())
        return;
      buffer.remove(0, qMin(buffer.size(), bytes.size()));
      left -= bytes.size();
      timer.start(stall);
      const auto consume = chunk;
      if (!consume(bytes) && state == State::Receiving) {
        state = State::Handling;
        timer.stop();
        chunk = {};
        request.keepAlive = false;
        if (const auto done = std::exchange(finished, {}))
          done(false);
        return;
      }
      continue;
    }
    if (state != State::Head && state != State::Body)
      return;

    const auto limit = state == State::Head ? maxHead : maxBody;
    if (buffer.size() < limit)
      buffer += socket->read(limit - buffer.size());
    if (state == State::Head) {
      if (buffer.isEmpty())
        return;
      // A TLS handshake on an unencrypted port. Hang up at once, so a browser that tried HTTPS first moves on.
      if (fresh && buffer.front() == 0x16) {
        abort();
        return;
      }
      const auto end = buffer.indexOf("\r\n\r\n");
      if (end < 0) {
        if (buffer.size() >= maxHead) {
          request.keepAlive = false;
          state = State::Handling;
          respond(400);
        }
        return;
      }
      const auto parsed = parseRequest(buffer.left(end));
      buffer.remove(0, end + 4);
      fresh = false;
      request = parsed.value_or(Request{});
      body.clear();
      if (!parsed) {
        request.keepAlive = false;
        state = State::Handling;
        respond(400);
        return;
      }
      if (request.length == 0 || streams(request)) {
        left = request.length;
        state = State::Handling;
        timer.stop();
        handler(this);
        return;
      }
      if (request.length > maxBody) {
        request.keepAlive = false;
        state = State::Handling;
        respond(413);
        return;
      }
      state = State::Body;
    }
    if (buffer.size() < request.length)
      return;
    body = buffer.left(request.length);
    buffer.remove(0, request.length);
    state = State::Handling;
    timer.stop();
    handler(this);
  }
}

void Connection::writeHead(int status, const QByteArray &type, qint64 length, const Headers &extra)
{
  QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + statusText(status) + "\r\n";
  const auto add = [&head](const QByteArray &name, const QByteArray &value) {
    head += name + ": " + value + "\r\n";
  };
  if (!type.isEmpty())
    add("Content-Type", type);
  if (status != 204)
    add("Content-Length", QByteArray::number(length));
  add("Connection", request.keepAlive ? "keep-alive" : "close");
  add("Cache-Control", "no-store");
  add("X-Content-Type-Options", "nosniff");
  add("Referrer-Policy", "no-referrer");
  add("Cross-Origin-Resource-Policy", "same-origin");
  add("X-Frame-Options", "DENY");
  add("Content-Security-Policy", "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
                                 "connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
  for (const auto &[name, value] : extra)
    add(name, value);
  socket->write(head + "\r\n");
}

void Connection::respond(int status, const QByteArray &type, const QByteArray &content, const Headers &extra)
{
  if (gone || state == State::Closing)
    return;
  // An unread body cannot be skipped cheaply, so the connection ends after the answer.
  if (left != 0)
    request.keepAlive = false;
  chunk = {};
  finished = {};
  onDropped = {};
  if (socket->state() != QAbstractSocket::ConnectedState) {
    abort();
    return;
  }
  writeHead(status, type, content.size(), extra);
  if (request.method != "HEAD")
    socket->write(content);
  finishResponse();
}

void Connection::receive(Chunk consume, Finished done)
{
  if (request.headers.value("expect").toLower() == "100-continue")
    socket->write("HTTP/1.1 100 Continue\r\n\r\n");
  left = request.length;
  chunk = std::move(consume);
  finished = std::move(done);
  state = State::Receiving;
  timer.start(stall);
  QTimer::singleShot(0, this, &Connection::process);
}

void Connection::send(std::unique_ptr<QFile> file, qint64 length, const QByteArray &type, const Headers &extra,
                      Progress report, Finished done)
{
  onDropped = {};
  if (socket->state() != QAbstractSocket::ConnectedState) {
    done(false);
    abort();
    return;
  }
  writeHead(200, type, length, extra);
  if (request.method == "HEAD") {
    finishResponse();
    return;
  }
  source = std::move(file);
  left = length;
  progress = std::move(report);
  finished = std::move(done);
  state = State::Sending;
  sendMore();
}

qint64 Connection::pending() const
{
  const auto *secure = qobject_cast<const QSslSocket *>(socket);
  return socket->bytesToWrite() + (secure ? secure->encryptedBytesToWrite() : 0);
}

void Connection::sendMore()
{
  if (state != State::Sending || gone)
    return;
  while (left > 0 && pending() < readAhead) {
    const auto bytes = source->read(qMin(blockSize, left));
    if (bytes.isEmpty()) {
      // The file became shorter. The announced length can no longer be met, so the browser must see a failure.
      shortSource = true;
      abort();
      return;
    }
    left -= bytes.size();
    socket->write(bytes);
  }
  const auto waiting = left + pending();
  const QPointer<Connection> self(this);
  if (const auto report = progress)
    report(waiting);
  if (!self || state != State::Sending || waiting > 0)
    return;
  source.reset();
  progress = {};
  const auto done = std::exchange(finished, {});
  finishResponse();
  if (done)
    done(true);
}

void Connection::finishResponse()
{
  left = 0;
  if (!request.keepAlive) {
    close();
    return;
  }
  state = State::Head;
  timer.start(stall);
  QTimer::singleShot(0, this, &Connection::process);
}

void Connection::closeAfterResponse()
{
  request.keepAlive = false;
  if (state == State::Head)
    close();
}

void Connection::close()
{
  state = State::Closing;
  buffer.clear();
  timer.start(2s);
  // Give an uploading browser a moment to notice the response before the connection goes away.
  QTimer::singleShot(streams(request) ? 1s : 0s, this, [this] {
    if (!gone)
      socket->disconnectFromHost();
  });
}

void Connection::dropped(std::function<void()> callback)
{
  onDropped = std::move(callback);
}

void Connection::abort()
{
  if (gone)
    return;
  socket->abort();
  lost();
}

void Connection::lost()
{
  if (gone)
    return;
  // The browser can send the last bytes and hang up at once.
  if (state == State::Receiving && socket->bytesAvailable() > 0)
    process();
  if (gone)
    return;
  gone = true;
  timer.stop();
  source.reset();
  chunk = {};
  progress = {};
  if (const auto done = std::exchange(finished, {}))
    done(false);
  if (const auto callback = std::exchange(onDropped, {}))
    callback();
  deleteLater();
}

Listener::Listener(Connection::Handler handle, std::function<bool(const Request &)> stream,
                   std::chrono::milliseconds stallTime)
    : handler(std::move(handle)), streams(std::move(stream)), stall(stallTime)
{
}

bool Listener::start(const QHostAddress &address, quint16 first, int attempts,
                     const std::optional<QSslConfiguration> &configuration)
{
  tls = configuration;
  for (int i = 0; i <= attempts; ++i)
    if (listen(address, quint16(first + i)))
      return true;
  return false;
}

void Listener::stop(bool immediately)
{
  QTcpServer::close();
  for (const auto &connection : std::as_const(connections)) {
    if (!connection)
      continue;
    if (immediately)
      connection->abort();
    else
      connection->closeAfterResponse();
  }
  connections.clear();
}

void Listener::incomingConnection(qintptr descriptor)
{
  auto *socket = tls ? new QSslSocket : new QTcpSocket;
  connections.removeIf([](const auto &connection) { return connection.isNull(); });
  if (!socket->setSocketDescriptor(descriptor) || connections.size() >= maxConnections) {
    socket->abort();
    delete socket;
    return;
  }
  socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
  socket->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
  auto *connection = new Connection(socket, handler, stall);
  connection->setParent(this);
  connection->streams = streams;
  connections.append(connection);
  if (tls) {
    auto *secure = static_cast<QSslSocket *>(socket);
    secure->setSslConfiguration(*tls);
    secure->startServerEncryption();
  }
}
} // namespace deskskim::phone
