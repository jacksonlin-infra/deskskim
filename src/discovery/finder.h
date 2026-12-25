// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "networks.h"
#include "protocol.h"

#include <QObject>
#include <QStringList>
#include <QTimer>

#include <memory>
#include <vector>

class QUdpSocket;

namespace deskskim::discovery {
// A controller that is sharing on the same network.
//
// Everything in it is what the network said. Show the name and the system as plain text (Qt::PlainText), and only use it
// to fill in an address: connecting still checks the certificate, and a new controller still needs its pairing code.
struct Controller
{
  QString name;
  QString system;        // "Windows", "macOS", "Ubuntu"… as deskskim::peer::systemName returns it, can be empty
  QString identity;      // deskskim::peer::desktopIdentity of its certificate
  QStringList addresses; // IPv4, never empty. Connect to the first one; the others are its other network adapters.
  quint16 port = 0;      // TCP, usually 24881
};

// Looks for controllers. This is the whole interface for a window:
//
//   Finder finder;
//   connect(&finder, &Finder::found, …);     one more controller, add a row
//   connect(&finder, &Finder::changed, …);   a controller already found has one more address
//   connect(&finder, &Finder::finished, …);  the search is over; controllers() is empty when there was none
//   finder.start();                          when the page opens and for "search again"; forgets what was found before
//   finder.stop();                           when the page closes; no signal follows
//
// A search asks once a second, five times, and ends after about five seconds. The first controllers usually answer at
// once. Where a firewall drops the answers to a broadcast (ufw does), every address of the network is asked after the
// first second, so they appear after one to two seconds. Use it on the thread that has the event loop.
class Finder : public QObject
{
  Q_OBJECT

public:
  // Only for tests.
  struct Setup
  {
    NetworkSource networks = attachedNetworks;
    quint16 port = discoveryPort();
    int interval = 1000;
  };

  explicit Finder(QObject *parent = nullptr);
  explicit Finder(Setup setup, QObject *parent = nullptr);
  ~Finder() override;

  // lastAddress is where a controller was before. It only matters in a network larger than 256 addresses. With an
  // identity the search is for that controller: answers from others do not save asking every address.
  void start(const QString &lastAddress = {}, const QString &identity = {});
  void stop();
  bool isSearching() const
  {
    return m_searching;
  }
  // In the order they answered.
  QList<Controller> controllers() const
  {
    return m_controllers;
  }

Q_SIGNALS:
  void found(const deskskim::discovery::Controller &controller);
  void changed(const deskskim::discovery::Controller &controller);
  void finished();

private:
  friend class DiscoveryTests;

  struct Channel
  {
    Network network;
    std::unique_ptr<QUdpSocket> socket;
    bool answered = false;
  };

  void askAll();
  void walkOn();
  void read(size_t channel);
  void take(const Network &network, const QByteArray &data, const QHostAddress &sender, int port);

  Setup m_setup;
  std::vector<Channel> m_channels;
  QList<Controller> m_controllers;
  QList<std::pair<size_t, QHostAddress>> m_walk;
  QByteArray m_query;
  QByteArray m_token;
  QHostAddress m_last;
  QString m_identity;
  QTimer m_rounds;
  QTimer m_steps;
  int m_round = 0;
  bool m_searching = false;
};
} // namespace deskskim::discovery
