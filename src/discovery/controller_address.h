// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "common/Settings.h"

#include <QStringList>
#include <QVariantMap>

// Where a controlled computer connects to. The address in the settings (Client::RemoteHost) is the one the user chose. An
// address found by looking for the paired controller is kept next to it until the controller has proven its identity there.
namespace deskskim::discovery {
// {host: the chosen address this one belongs to, address, fingerprint: the certificate it was looked for with,
//  confirmed: the paired controller was reached there}
inline const auto kFoundController = QStringLiteral("deskskimProduct/foundController");

// An address as the user types it: a name or an IP address, with or without a port. The port goes before the one in the
// settings, like in NetworkAddress.
struct Endpoint
{
  QString host;
  int port = 0; // 0 for the one in the settings
};

inline Endpoint endpoint(const QString &address)
{
  if (address.count(u':') == 1)
    return {address.section(u':', 0, 0), address.section(u':', 1).toInt()};
  if (const auto end = address.indexOf(QStringLiteral("]:")); address.startsWith(u'[') && end > 0)
    return {address.mid(1, end - 1), address.mid(end + 2).toInt()};
  return {address, 0};
}

// The one the user chose, the first of several.
inline Endpoint chosenController()
{
  auto chosen = endpoint(Settings::value(Settings::Client::RemoteHost).toString().section(u',', 0, 0).trimmed());
  if (chosen.port <= 0)
    chosen.port = Settings::value(Settings::Core::Port).toInt();
  return chosen;
}

struct FoundAddress
{
  QString address; // empty when there is none for the chosen address
  QString fingerprint;
  bool confirmed = false;
};

inline FoundAddress foundAddress()
{
  const auto found = Settings::value(kFoundController).toMap();
  const auto host = Settings::value(Settings::Client::RemoteHost).toString();
  // Without certificates nothing would tell who is there.
  if (host.isEmpty() || found.value("host").toString() != host || !Settings::value(Settings::Security::TlsEnabled).toBool())
    return {};
  return {found.value("address").toString(), found.value("fingerprint").toString(), found.value("confirmed").toBool()};
}

inline void setFoundAddress(const FoundAddress &found)
{
  Settings::setValue(kFoundController, QVariantMap{{"host", Settings::value(Settings::Client::RemoteHost).toString()},
                                                  {"address", found.address}, {"fingerprint", found.fingerprint},
                                                  {"confirmed", found.confirmed}});
}

inline void clearFoundAddress()
{
  Settings::setValue(kFoundController);
}

// The core tells this about every attempt, and asks about every trusted controller that it reached before it says or accepts
// anything.
class Admission
{
public:
  enum class Answer
  {
    Yes,
    Later, // the controller that was found before goes first
    No     // the found address belongs to somebody else now
  };

  void trying(const QString &host)
  {
    const auto found = foundAddress();
    m_triedFound |= found.confirmed && endpoint(found.address).host == host;
  }

  // A found address is for the one controller it was looked for, not for others this computer is paired with. When the
  // chosen name or address leads to another one, that has to wait until the found address was tried.
  Answer ask(const QString &host, const QString &fingerprint)
  {
    const auto found = foundAddress();
    const bool same = found.address.isEmpty() || found.fingerprint == fingerprint;
    if (!same && endpoint(found.address).host == host)
      return Answer::No;
    if (!same && found.confirmed && !m_triedFound)
      return Answer::Later;
    // The next connection starts with the found one again.
    m_triedFound = false;
    return Answer::Yes;
  }

private:
  bool m_triedFound = false;
};

// In the order the core tries them. A name the user typed goes before an address found for it, except for the one
// attempt that has to show whether the address is right.
inline QStringList serverAddresses()
{
  QStringList addresses;
  for (const auto &part : Settings::value(Settings::Client::RemoteHost).toString().split(',', Qt::SkipEmptyParts))
    if (const auto address = part.trimmed(); !address.isEmpty())
      addresses.append(address);
  if (const auto found = foundAddress(); !found.address.isEmpty() && !addresses.contains(found.address))
    addresses.insert(found.confirmed ? addresses.size() : 0, found.address);
  return addresses;
}
} // namespace deskskim::discovery
