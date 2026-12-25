// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "finder.h"

#include <QNetworkDatagram>
#include <QRandomGenerator>
#include <QUdpSocket>

#include <algorithm>

namespace deskskim::discovery {
namespace {
constexpr int kRounds = 5;
// 320 packets a second: a network of 256 addresses takes less than one.
constexpr int kStepMilliseconds = 50;
constexpr int kStepSize = 16;
constexpr int kMostWalked = 1024;
constexpr int kMostControllers = 64;
constexpr int kMostAddresses = 8;
constexpr int kMostRead = 256;
} // namespace

Finder::Finder(QObject *parent) : Finder(Setup{}, parent)
{
}

Finder::Finder(Setup setup, QObject *parent) : QObject(parent), m_setup(std::move(setup))
{
  connect(&m_rounds, &QTimer::timeout, this, &Finder::askAll);
  connect(&m_steps, &QTimer::timeout, this, &Finder::walkOn);
}

Finder::~Finder() = default;

void Finder::start(const QString &lastAddress, const QString &identity)
{
  stop();
  m_controllers.clear();
  m_last = QHostAddress(lastAddress);
  m_identity = identity;
  m_token.resize(kTokenSize);
  QRandomGenerator::system()->generate(m_token.begin(), m_token.end());
  m_query = queryPacket(m_token);
  for (const auto &network : m_setup.networks()) {
    auto socket = std::make_unique<QUdpSocket>();
    if (!socket->bind(network.address, 0))
      continue;
    connect(socket.get(), &QUdpSocket::readyRead, this, [this, index = m_channels.size()] { read(index); });
    m_channels.push_back({network, std::move(socket)});
  }
  m_searching = true;
  m_round = 0;
  m_rounds.start(m_setup.interval);
  askAll();
}

void Finder::stop()
{
  m_searching = false;
  m_rounds.stop();
  m_steps.stop();
  m_walk.clear();
  // stop() can be called from a signal of one of these sockets.
  for (auto &channel : m_channels) {
    channel.socket->disconnect(this);
    channel.socket.release()->deleteLater();
  }
  m_channels.clear();
}

void Finder::askAll()
{
  if (m_round == kRounds) {
    stop();
    Q_EMIT finished();
    return;
  }
  const auto firstOf = [this](const Channel &channel) {
    return &channel == &*std::ranges::find_if(m_channels, [&channel](const Channel &other) {
      return other.network.prefix == channel.network.prefix && other.network.contains(channel.network.address);
    });
  };
  // The second round gives a broadcast time to be answered first. The fourth repeats it for lost packets.
  const bool walk = m_round % 2 == 1 && m_walk.isEmpty();
  for (size_t i = 0; i < m_channels.size(); ++i) {
    auto &channel = m_channels[i];
    channel.socket->writeDatagram(m_query, channel.network.broadcast, m_setup.port);
    if (!walk || !firstOf(channel) || (m_identity.isEmpty() && channel.answered))
      continue;
    for (const auto &address : neighbours(channel.network, m_last))
      if (m_walk.size() < kMostWalked)
        m_walk.append({i, address});
  }
  ++m_round;
  if (!m_walk.isEmpty())
    m_steps.start(kStepMilliseconds);
}

void Finder::walkOn()
{
  for (int sent = 0; sent < kStepSize && !m_walk.isEmpty(); ++sent) {
    const auto [channel, address] = m_walk.takeFirst();
    m_channels[channel].socket->writeDatagram(m_query, address, m_setup.port);
  }
  if (m_walk.isEmpty())
    m_steps.stop();
}

void Finder::read(size_t index)
{
  // stop() can be called from a signal, and closes the sockets.
  for (int count = 0; count < kMostRead && index < m_channels.size() && m_channels[index].socket->hasPendingDatagrams();
       ++count) {
    // One byte more than a packet, so that a longer one is not taken for a good one.
    const auto datagram = m_channels[index].socket->receiveDatagram(kPacketSize + 1);
    take(m_channels[index].network, datagram.data(), datagram.senderAddress(), datagram.senderPort());
  }
}

void Finder::take(const Network &network, const QByteArray &data, const QHostAddress &sender, int port)
{
  const auto answer = parseAnswer(data);
  if (!answer || answer->token != m_token || port != m_setup.port || !network.contains(sender))
    return;
  // Two adapters in one network: an answer to either is an answer from that network.
  for (auto &channel : m_channels)
    channel.answered |= channel.network.contains(sender);

  const auto address = QHostAddress(sender.toIPv4Address()).toString();
  const auto known = std::ranges::find(m_controllers, answer->identity, &Controller::identity);
  if (known == m_controllers.end()) {
    if (m_controllers.size() == kMostControllers)
      return;
    const Controller controller{answer->name, answer->system, answer->identity, {address}, answer->port};
    m_controllers.append(controller);
    Q_EMIT found(controller);
  } else if (!known->addresses.contains(address) && known->addresses.size() < kMostAddresses) {
    // Whoever answers first is believed. A later answer in its name adds an address, nothing else.
    known->addresses.append(address);
    const auto controller = *known;
    Q_EMIT changed(controller);
  }
}
} // namespace deskskim::discovery
