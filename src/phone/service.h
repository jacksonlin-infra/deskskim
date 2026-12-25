// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "http.h"
#include "network.h"
#include "phone_protocol.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QLockFile>
#include <map>

namespace deskskim::phone {
struct Settings
{
  QString root;     // File sharing directory with settings.json, history/ and activity/.
  QString computer; // Name shown on the phone.
  std::function<QList<Network>()> networks;
  std::function<bool()> locked;
  quint16 port = defaultPort;
  std::chrono::milliseconds idle = std::chrono::minutes(idleMinutes);
  std::chrono::milliseconds check{2000};   // How often the desktop, the networks and the idle time are checked.
  std::chrono::milliseconds suspend{30000}; // A gap this long between two checks means that the computer slept.
  std::chrono::milliseconds stall{60000};  // An upload without new data for this long has failed.
  std::chrono::milliseconds hold{10000};   // How long a state request waits for news.
  std::chrono::milliseconds look{500};     // How often the service checks whether the phone is still on the page.
  std::chrono::milliseconds silence{4000}; // A page in view that asks for nothing for this long is gone.
  std::chrono::milliseconds stuck{10000};  // A transfer without new data for this long no longer shows that the phone is there.
  std::chrono::milliseconds settle{1000};  // The page must be gone for this long before the window hears of it.
  std::chrono::milliseconds comeback{15000}; // A closed page that is not opened again within this time ends the service.
  std::chrono::milliseconds guess{300};    // Delay before a wrong code is answered.
};

// A name from the phone, made safe for every supported file system. Never empty and never a path.
QString cleanFileName(const QString &name);
// Delete unfinished uploads that a crashed service left behind. Uploads of a running service are skipped.
void removeAbandonedUploads(const QString &folder);

// One QR window or phone connection, from "start" to "ended". Commands and events are described in phone_protocol.h.
class Service : public QObject
{
public:
  using Emit = std::function<void(const QJsonObject &)>;
  Service(Settings settings, Emit emitEvent);
  ~Service() override;
  void command(const QJsonObject &message);
  void end(const QString &reason);
  bool ended() const
  {
    return closed;
  }

private:
  struct Shared
  {
    QString id, uuid, name, path;
    qint64 size = 0;
    QByteArray version; // see fileVersion()
    QString latest;       // The newest download of this file, and how far it is. The page cannot see that itself.
    QJsonObject download;
  };
  struct Transfer
  {
    QString id, file, name, key, record, path;
    bool incoming = false, view = false; // view: shown in the page, not saved.
    qint64 bytes = 0, total = 0;
    QElapsedTimer reported;
    QPointer<Connection> connection;
    std::unique_ptr<QLockFile> guard;
    std::unique_ptr<QFile> output;
    ~Transfer();
  };

  // One tab of the phone's browser. Reports and requests can overtake each other, so the page numbers its changes and an
  // older number never replaces a newer one.
  struct Page
  {
    qint64 turn = -1;
    bool hidden = false, closed = false;
    QElapsedTimer heard;
  };
  struct Waiting
  {
    QPointer<Connection> connection;
    QString page;
  };

  void start(const QJsonObject &message);
  bool listenOn(const Network &network);
  void showNetworks();
  void showCode();
  void newCode();
  void check();
  void offer(const QString &path);
  void withdraw(const QString &id);

  void handle(Connection *connection);
  void claim(Connection *connection);
  void state(Connection *connection);
  void presence(Connection *connection);
  void hear(const Request &request, bool hidden, bool gone);
  void watch();
  void upload(Connection *connection);
  void download(Connection *connection, const QString &id);
  void stop(Connection *connection);
  bool authorized(const Request &request) const;
  QByteArray origin() const;
  QByteArray cookieName() const;
  QByteArray stateBody() const;
  void changed();
  void releaseWaiting();

  void report(const Transfer &transfer, const QString &state, const QString &error = {});
  void finish(const QString &id, const QString &state, const QString &error = {});
  void cancel(const QString &id);
  QString save(Transfer &transfer);
  void moved(Transfer &transfer, qint64 bytes);

  Settings settings;
  Emit send;
  std::unique_ptr<Listener> listener;
  QTimer timer, watcher;
  QElapsedTimer activity;
  QDateTime checked;
  QList<Network> networks;
  Network network;
  int networkMissing = 0;
  bool started = false, encrypted = false, windowOpen = true, closed = false;
  QString code, phone;
  int guesses = 0;
  QByteArray credential;
  QList<Shared> files;
  int nextFile = 1;
  std::map<QString, std::unique_ptr<Transfer>> transfers;
  QList<std::pair<QString, QJsonObject>> uploads; // Recent results by the key the page chose.
  QStringList stopped;                            // Keys of recently cancelled downloads.
  qint64 revision = 1;
  QList<Waiting> waiting;
  std::map<QString, Page> pages;
  QString seen; // the page that was last in view
  bool present = true;
  QElapsedTimer absent; // since the phone was last on the page
  QElapsedTimer left;   // since a page was open or asked for something
};
} // namespace deskskim::phone
