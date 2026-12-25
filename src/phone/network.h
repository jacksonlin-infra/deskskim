// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QHostAddress>
#include <QList>
#include <QString>

namespace deskskim::phone {
struct Network
{
  QString id, name;
  QHostAddress address;
  bool operator==(const Network &) const = default;
};

// Networks a phone on the same Wi-Fi can reach, best first: the one with the default route, then Wi-Fi, then cable.
QList<Network> localNetworks();
// Whether the address belongs to a private IPv4 network. The service never listens on a public address.
bool isLocalAddress(const QHostAddress &address);
// Whether an adapter name belongs to a VPN, a container or a virtual machine.
bool isVirtualAdapter(const QString &name);
} // namespace deskskim::phone
