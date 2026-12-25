// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "networks.h"

#include <QNetworkInterface>
#include <QRegularExpression>

namespace deskskim::discovery {
constexpr int kSmallestNetwork = 30;
constexpr int kWalkedPrefix = 24;

bool isTunnel(const QString &adapterName)
{
  static const QRegularExpression names(
      R"(^(utun|tun|tap|ppp|ipsec|wg|zt|tailscale|docker|br-|veth|virbr|vmnet|vboxnet|lxc|lxd|podman|cni|flannel|awdl|llw|anpi))"
      R"(|tap-windows|wintun|wireguard|openvpn|zerotier|tailscale|hamachi|radmin|\bvpn\b)",
      QRegularExpression::CaseInsensitiveOption
  );
  return names.match(adapterName).hasMatch();
}

QList<Network> attachedNetworks()
{
  QList<Network> networks;
  for (const auto &adapter : QNetworkInterface::allInterfaces()) {
    const auto flags = adapter.flags();
    if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
        flags.testFlag(QNetworkInterface::IsLoopBack) || flags.testFlag(QNetworkInterface::IsPointToPoint) ||
        isTunnel(adapter.name()) || isTunnel(adapter.humanReadableName()))
      continue;
    for (const auto &entry : adapter.addressEntries()) {
      const int prefix = entry.prefixLength();
      if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol || prefix < 1 || prefix > kSmallestNetwork)
        continue;
      const quint32 hosts = 0xffffffffu >> prefix;
      networks.append({entry.ip(), prefix, adapter.index(), QHostAddress(entry.ip().toIPv4Address() | hosts)});
    }
  }
  return networks;
}

QHostAddress answeringAddress(const QList<Network> &networks, const QHostAddress &sender, const QHostAddress &asked,
                              int adapter)
{
  QHostAddress sameAdapter, any;
  for (const auto &network : networks) {
    if (!network.contains(sender))
      continue;
    if (network.address == asked)
      return asked;
    if (network.adapter == adapter && sameAdapter.isNull())
      sameAdapter = network.address;
    if (any.isNull())
      any = network.address;
  }
  return sameAdapter.isNull() ? any : sameAdapter;
}

QList<QHostAddress> neighbours(const Network &network, const QHostAddress &last)
{
  auto around = network.address;
  int prefix = network.prefix;
  if (prefix < kWalkedPrefix) {
    if (last.isNull() || !network.contains(last))
      return {};
    around = last;
    prefix = kWalkedPrefix;
  }
  const quint32 hosts = 0xffffffffu >> prefix;
  const quint32 first = around.toIPv4Address() & ~hosts;
  QList<QHostAddress> result;
  for (quint32 host = 0; host <= hosts; ++host) {
    const QHostAddress address(first + host);
    // Inside a larger network, .0 and .255 are ordinary addresses.
    const bool reserved = prefix == network.prefix && (host == 0 || host == hosts);
    if (!reserved && address != network.address)
      result.append(address);
  }
  return result;
}
} // namespace deskskim::discovery
