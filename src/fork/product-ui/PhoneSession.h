// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>

class QProcess;

// Exchanges files with one phone through the `deskskim-phone` process. phone_protocol.h describes the messages.
// It belongs to the main window, so a phone stays connected while the pages are built again in another language.
class PhoneSession final : public QObject
{
  Q_OBJECT

public:
  enum class State {
    Idle,     // no process
    Starting, // no QR code yet
    Waiting,  // the QR code is ready to be scanned
    Linked,   // a phone is connected
    Ended     // over, and the user has not started again
  };

  struct Network
  {
    QString id, name, address;
    bool operator==(const Network &) const = default;
  };

  struct Code
  {
    QString address; // as typed on the phone
    int port = 0;
    bool encrypted = false;
    QStringList rows; // "1" is dark
    bool operator==(const Code &) const = default;
  };

  // One row. An offered file has one, or one for each download while the phone fetches it several times at once.
  struct Item
  {
    enum Stage {
      Running,
      Ready,       // the phone can download it
      Interrupted, // the download broke off, the phone can start again
      Cancelled,   // the user stopped the download on the phone and can start it again there
      Changed,     // the file is not the one that was added, so it has to be added again
      Finished,
      Failed // only for a file from the phone
    };
    QString key;
    bool incoming = false;
    QString file; // the number of an offered file
    QString transfer;
    QString name;
    QString path;
    qint64 bytes = 0;
    qint64 total = 0;
    Stage stage = Ready;
  };

  // What happened, short enough for the card, and what to do now.
  struct Ending
  {
    QString title, advice;
    bool problem = false;
  };

  static PhoneSession *of(QWidget *widget);
  explicit PhoneSession(QObject *parent);
  ~PhoneSession() override;

  // Every QR code needs a new process. Ends the previous one.
  void begin();
  // Without a phone this makes the QR code invalid. A connected phone stays connected.
  void closeWindow();
  void disconnectPhone();
  bool add(const QStringList &paths);
  void cancel(const QString &key);
  void addAgain(const QString &key);
  void selectNetwork(const QString &id);

  State state() const { return m_state; }
  bool linked() const { return m_state == State::Linked; }
  // The phone is connected but not on the page. It can come back without a new code.
  bool away() const { return linked() && m_away; }
  bool active() const { return m_state != State::Idle && m_state != State::Ended; }
  // What was meant for one phone must not reach the next one. This changes when the files that wait are given up,
  // not when a new code takes the place of one that nobody scanned.
  int round() const { return m_round; }
  QString phone() const { return m_phone; }
  const Code &code() const { return m_code; }
  const QList<Network> &networks() const { return m_networks; }
  QString network() const { return m_network; }
  // Files that need the user come first, then the moving ones, the ones that wait and the finished ones.
  QList<Item> items() const;
  int running() const;
  Ending ending() const;
  static QString describe(const Item &item, const QString &phone);

  // Empty unless a firewall on this computer has to be told about the port.
  QString firewallCommand() const;

  // Tests start another program and read another firewall setting.
  static inline QString program;
  static inline QStringList arguments;
#ifdef Q_OS_LINUX
  static inline QString firewallSettings = QStringLiteral("/etc/ufw/ufw.conf");
#else
  static inline QString firewallSettings;
#endif

Q_SIGNALS:
  void changed();
  // Something the user should read once.
  void notice(const QString &text);

private:
  void send(const QJsonObject &message);
  void read();
  void handle(const QJsonObject &event);
  void handleTransfer(const QJsonObject &event);
  void handleDownload(const QJsonObject &event);
  bool sharesFile(const Item &item) const;
  void reject(const QString &path, const QString &reason);
  void answered();
  void finish(const QString &reason);
  void release();

  QPointer<QProcess> m_process;
  QList<QJsonObject> m_queue; // until the process runs
  State m_state = State::Idle;
  bool m_wasLinked = false;
  bool m_away = false;
  int m_round = 0;
  QString m_phone, m_reason, m_network;
  Code m_code;
  QList<Network> m_networks;
  QList<Item> m_items;
  QStringList m_wanted;   // offered to a phone that has not connected yet
  QStringList m_rejected; // reasons collected until every path has an answer
  int m_unanswered = 0;
};
