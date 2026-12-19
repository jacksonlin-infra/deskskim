#pragma once
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QSettings>
#include <QStringList>
#include <QTemporaryFile>
#include <QTimer>
#include <functional>
#include <memory>
#include <optional>

namespace deskskim::peer {
bool sharingDesktopLocked();

class Files : public QObject
{
public:
  using Send = std::function<void(QString, QJsonObject)>;
  using Notice = std::function<void(QString)>;
  using Locked = std::function<bool()>;
  Files(Send send, Notice notice, Locked locked = {}, QString cache = {});
  void offer(const QString &target, const QString &path, const QString &alias = {}, const QString &identity = {});
  void offerMany(const QString &target, const QStringList &paths, const QString &alias, const QString &identity);
  void receive(const QString &source, const QString &alias, const QJsonObject &msg, const QString &identity = {});
  void lost(const QString &peer);
  void cancel();
  void respond(const QString &request, const QString &action);
  void setSendWindow(int chunks);
  QJsonObject state() const;
  QJsonObject receiptState() const;
  bool busy() const
  {
    return !id.isEmpty();
  }

private:
  void notify(const QString &text);
  void transmit(const QString &type, QJsonObject values = {});
  void finish(QString status, bool abort, bool continueBatch = false);
  void accept(bool open, bool automatic = false);
  void sendAvailableChunks();
  QJsonObject receipt(const QString &status, const QString &path) const;
  bool record(const QJsonObject &row) const;
  bool admitBatch(const QString &peer, const QJsonObject &message);
  void nextOffer();
  struct Batch
  {
    QString id, peer, alias, identity;
    QJsonArray members;
    QStringList paths;
    int index = 0;
    qint64 total = 0, completed = 0;
    QDeadlineTimer deadline{25000};
    bool approved = false;
  };
  std::optional<Batch> batch;
  Locked isLocked;
  Send send;
  Notice notice;
  QString id, other, name, alias, identity, sourcePath, destination, stage;
  std::unique_ptr<QFile> input;
  std::unique_ptr<QTemporaryFile> output;
  QJsonObject lastReceipt;
  QCryptographicHash digest{QCryptographicHash::Sha256};
  QDeadlineTimer deadline;
  QTimer timer;
  qint64 length = 0, offset = 0, sourceMtime = 0;
  qint64 acknowledged = 0;
  int sendWindow = 1;
  void recoverFiles();
  void forgetPartial();
  QString root, legacyInbox;
  QSettings ledger;
  std::unique_ptr<QLockFile> stagingLock;
  bool opening = false, automaticOpen = false, waitingComplete = false, accepted = false;
  bool incoming = false;
};
} // namespace deskskim::peer
