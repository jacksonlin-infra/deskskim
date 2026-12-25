// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>

#include <optional>

// How a controlled computer finds controllers on its own network. Two UDP packets of the same fixed size:
//
//   offset  size  query            answer
//        0     8  "DeskSkim"       "DeskSkim"
//        8     1  version, 1       version, 1
//        9     1  1                2
//       10     2  0                TCP port of the controller, big endian
//       12     8  random token     the token of the query
//       20    32  0                identity: deskskim::peer::desktopIdentity of its certificate
//       52    20  0                system name, UTF-8, padded with zeros
//       72    88  0                computer name, UTF-8, padded with zeros
//
// Nothing here is encrypted or proves anything. An answer may only fill in an address; the certificate is checked when
// connecting. An answer is as long as the query, so asking in somebody else's name does not multiply traffic.
// tools/omarchy/product_discovery.py is the second implementation. Both are tested with samples.json.
namespace deskskim::discovery {
inline constexpr quint16 kPort = 24881;
inline constexpr int kPacketSize = 160;
inline constexpr int kTokenSize = 8;
inline constexpr int kIdentitySize = 32;
inline constexpr int kSystemSize = 20;
inline constexpr int kNameSize = 88;

struct Answer
{
  QByteArray token;
  QString identity; // 64 lowercase hexadecimal digits
  QString system;
  QString name;
  quint16 port = 0;
};

QByteArray queryPacket(const QByteArray &token);
// The token of a valid query.
std::optional<QByteArray> parseQuery(QByteArrayView packet);
// Empty when the identity, the name or the port cannot be sent.
QByteArray answerPacket(const Answer &answer);
std::optional<Answer> parseAnswer(QByteArrayView packet);
// Text from the network, without line breaks, control or direction characters.
QString plainText(const QString &text);
// 24881, or DESKSKIM_DISCOVERY_PORT for tests next to a running DeskSkim.
quint16 discoveryPort();

// How many answers a controller sends per second, to one address and in total.
class RateLimit
{
public:
  static constexpr int kPerAddress = 8;
  static constexpr int kTotal = 64;

  bool allow(quint32 address, qint64 milliseconds);

private:
  QHash<quint32, int> m_answers;
  qint64 m_second = -1;
  int m_total = 0;
};
} // namespace deskskim::discovery
