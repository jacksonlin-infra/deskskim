// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "network.h"

#include <QNetworkInterface>
#include <QRegularExpression>
#include <QUdpSocket>
#include <algorithm>
#ifdef Q_OS_MACOS
#include <SystemConfiguration/SystemConfiguration.h>
#endif

namespace deskskim::phone {
bool isLocalAddress(const QHostAddress &address)
{
  return address.protocol() == QAbstractSocket::IPv4Protocol &&
         (address.isInSubnet(QHostAddress("10.0.0.0"), 8) || address.isInSubnet(QHostAddress("172.16.0.0"), 12) ||
          address.isInSubnet(QHostAddress("192.168.0.0"), 16));
}

bool isVirtualAdapter(const QString &name)
{
  static const QRegularExpression virtualName(
      R"(^(utun|tun|tap|ppp|ipsec|wg|zt|tailscale|docker|br-|bridge|veth|virbr|vmnet|vnic|vboxnet|lxc|lxd|podman|cni|flannel|awdl|llw|anpi|ap\d))"
      R"(|vethernet|hyper-v|virtualbox|vmware|\bwsl\b|wireguard|openvpn|tap-windows|wintun|zerotier|tailscale|hamachi|radmin|\bvpn\b|loopback|bluetooth)",
      QRegularExpression::CaseInsensitiveOption
  );
  return virtualName.match(name).hasMatch();
}

// The name people know from the system settings. macOS reports only "en0" through Qt.
static QString adapterName(const QNetworkInterface &adapter)
{
  auto name = adapter.humanReadableName().isEmpty() ? adapter.name() : adapter.humanReadableName();
#ifdef Q_OS_MACOS
  if (const auto all = SCNetworkInterfaceCopyAll()) {
    for (CFIndex index = 0; index < CFArrayGetCount(all); ++index) {
      const auto entry = static_cast<SCNetworkInterfaceRef>(CFArrayGetValueAtIndex(all, index));
      const auto device = SCNetworkInterfaceGetBSDName(entry);
      const auto label = SCNetworkInterfaceGetLocalizedDisplayName(entry);
      if (device && label && QString::fromCFString(device) == adapter.name())
        name = QString::fromCFString(label);
    }
    CFRelease(all);
  }
#endif
  return name;
}

QList<Network> localNetworks()
{
  // Connecting a datagram socket only looks up the route. Nothing is sent, and the address is reserved for examples.
  QUdpSocket route;
  route.connectToHost(QHostAddress("192.0.2.1"), 9);
  const auto preferred = route.waitForConnected(200) ? route.localAddress() : QHostAddress();

  struct Candidate
  {
    Network network;
    int rank;
  };
  QList<Candidate> found;
  for (const auto &adapter : QNetworkInterface::allInterfaces()) {
    const auto flags = adapter.flags();
    if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
        flags.testFlag(QNetworkInterface::IsLoopBack) || flags.testFlag(QNetworkInterface::IsPointToPoint) ||
        adapter.type() == QNetworkInterface::Virtual || isVirtualAdapter(adapter.name()) ||
        isVirtualAdapter(adapterName(adapter)))
      continue;
    for (const auto &entry : adapter.addressEntries()) {
      if (!isLocalAddress(entry.ip()))
        continue;
      const bool wireless = adapter.type() == QNetworkInterface::Wifi;
      found.append({{adapter.name(), adapterName(adapter), entry.ip()}, entry.ip() == preferred ? 0 : wireless ? 1 : 2});
      break;
    }
  }
  std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.rank < b.rank; });
  QList<Network> result;
  for (const auto &candidate : std::as_const(found))
    result.append(candidate.network);
  return result;
}
} // namespace deskskim::phone
