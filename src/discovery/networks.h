// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QHostAddress>
#include <QList>

#include <functional>

namespace deskskim::discovery {
// An IPv4 network this computer has an address in.
struct Network
{
  QHostAddress address;
  int prefix = 24;
  int adapter = 0; // the index the system gives it
  QHostAddress broadcast;

  bool contains(const QHostAddress &other) const
  {
    return other.isInSubnet(address, prefix);
  }
};

using NetworkSource = std::function<QList<Network>()>;

// Networks behind a cable or Wi-Fi. Leaves out loopback, VPN tunnels and container networks.
QList<Network> attachedNetworks();
bool isTunnel(const QString &adapterName);

// The address to answer from. A firewall on the other side drops an answer that comes from another address than the one
// it asked, so with two adapters the system's choice is not good enough. Null for a sender outside these networks.
QHostAddress answeringAddress(const QList<Network> &networks, const QHostAddress &sender, const QHostAddress &asked,
                              int adapter);

// Every address to ask one by one in the network, for a firewall that drops the answers to a broadcast. Networks larger
// than 256 addresses are not walked, except for the 256 around the last known address.
QList<QHostAddress> neighbours(const Network &network, const QHostAddress &last);
} // namespace deskskim::discovery
