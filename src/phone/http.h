// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QFile>
#include <QHash>
#include <QPointer>
#include <QSslConfiguration>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>

namespace deskskim::phone {
// The parts of one HTTP/1.1 request that this service uses. Header names are lower case.
struct Request
{
  QByteArray method, path;
  QUrlQuery query;
  QHash<QByteArray, QByteArray> headers;
  qint64 length = 0; // Declared body size.
  bool keepAlive = true;
};

// Parses a request head without its final blank line. Returns nothing when it is malformed or uses a body encoding
// that hides the length, because every body must announce its size.
std::optional<Request> parseRequest(const QByteArray &head);

using Headers = QList<std::pair<QByteArray, QByteArray>>;

// One browser connection. Requests are handled one after another. The handler answers each request with exactly one of
// respond(), receive() or send(). It may answer later; dropped() tells it when the browser is gone.
class Connection : public QObject
{
public:
  using Handler = std::function<void(Connection *)>;
  using Chunk = std::function<bool(const QByteArray &)>;
  using Progress = std::function<void(qint64)>;
  using Finished = std::function<void(bool)>;

  Connection(QTcpSocket *socket, Handler handler, std::chrono::milliseconds stall);

  Request request;

  // Also ends a receive() that is still running. Its callbacks are not called any more.
  void respond(int status, const QByteArray &type = {}, const QByteArray &body = {}, const Headers &extra = {});
  // Read the request body in pieces. `finished` reports whether all of it arrived. Respond from there, or later.
  void receive(Chunk chunk, Finished finished);
  // Send an open file as the response. `progress` gets the bytes still to go and `finished` whether every byte left this
  // process. A HEAD request gets the headers only and no callbacks.
  void send(std::unique_ptr<QFile> file, qint64 length, const QByteArray &type, const Headers &extra, Progress progress,
            Finished finished);
  // Called once if the connection ends while a response is still owed.
  void dropped(std::function<void()> callback);
  // Close after the pending response. The next request needs a new connection.
  void closeAfterResponse();
  void abort();
  // Whether send() stopped because the file could not be read to its announced length.
  bool sourceFailed() const
  {
    return shortSource;
  }

private:
  enum class State
  {
    Head,
    Body,
    Handling,
    Receiving,
    Sending,
    Closing
  };
  void process();
  void writeHead(int status, const QByteArray &type, qint64 length, const Headers &extra);
  void sendMore();
  void finishResponse();
  void close();
  void lost();
  qint64 pending() const;

  QTcpSocket *socket;
  Handler handler;
  std::chrono::milliseconds stall;
  State state = State::Head;
  QByteArray buffer;
  QTimer timer;
  qint64 left = 0;
  bool fresh = true, gone = false, shortSource = false;
  Chunk chunk;
  Progress progress;
  Finished finished;
  std::function<void()> onDropped;
  std::unique_ptr<QFile> source;

public:
  QByteArray body; // Small request bodies, read before the handler runs. Uploads use receive() instead.
  std::function<bool(const Request &)> streams; // Whether the handler reads this body with receive().
};

// Listens on one address. With a TLS configuration every connection must start with a TLS handshake.
class Listener : public QTcpServer
{
public:
  Listener(Connection::Handler handler, std::function<bool(const Request &)> streams, std::chrono::milliseconds stall);
  bool start(const QHostAddress &address, quint16 first, int attempts, const std::optional<QSslConfiguration> &tls);
  // Stop listening. Open connections end, after a short time for responses that are on their way.
  void stop(bool immediately);

protected:
  void incomingConnection(qintptr descriptor) override;

private:
  Connection::Handler handler;
  std::function<bool(const Request &)> streams;
  std::chrono::milliseconds stall;
  std::optional<QSslConfiguration> tls;
  QList<QPointer<Connection>> connections;
};
} // namespace deskskim::phone
