// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "protocol.h"

#include <QStringDecoder>
#include <QtEndian>

#include <algorithm>

namespace deskskim::discovery {
namespace {
constexpr char kMagic[] = "DeskSkim";
constexpr char kVersion = 1;
constexpr char kQuery = 1;
constexpr char kAnswer = 2;
constexpr int kKindAt = 9;
constexpr int kPortAt = 10;
constexpr int kTokenAt = 12;
constexpr int kIdentityAt = 20;
constexpr int kSystemAt = 52;
constexpr int kNameAt = 72;
static_assert(kNameAt + kNameSize == kPacketSize);

QByteArray packetOf(char kind, const QByteArray &token)
{
  QByteArray packet(kPacketSize, '\0');
  packet.replace(0, 8, kMagic);
  packet[8] = kVersion;
  packet[kKindAt] = kind;
  packet.replace(kTokenAt, kTokenSize, token);
  return packet;
}

bool isPacket(QByteArrayView packet, char kind)
{
  return packet.size() == kPacketSize && packet.first(8) == QByteArrayView(kMagic) && packet[8] == kVersion &&
         packet[kKindAt] == kind;
}

// Whole characters only.
QByteArray shortened(const QString &text, int size)
{
  auto kept = plainText(text);
  while (kept.toUtf8().size() > size)
    kept.chop(kept.size() > 1 && kept.back().isLowSurrogate() ? 2 : 1);
  return kept.trimmed().toUtf8();
}

std::optional<QString> textAt(QByteArrayView packet, int at, int size)
{
  const auto field = packet.sliced(at, size);
  const auto end = field.indexOf('\0');
  const auto text = end < 0 ? field : field.first(end);
  if (!std::all_of(field.begin() + text.size(), field.end(), [](char byte) { return byte == 0; }))
    return std::nullopt;
  QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless | QStringDecoder::Flag::ConvertInitialBom);
  const QString decoded = decoder(text);
  if (decoder.hasError())
    return std::nullopt;
  return plainText(decoded);
}
} // namespace

QString plainText(const QString &text)
{
  QString kept;
  for (qsizetype i = 0; i < text.size(); ++i) {
    const bool pair = text[i].isHighSurrogate() && i + 1 < text.size() && text[i + 1].isLowSurrogate();
    const char32_t character = pair ? QChar::surrogateToUcs4(text[i], text[i + 1]) : text[i].unicode();
    switch (QChar::category(character)) {
    case QChar::Other_Control:
    case QChar::Other_Format:
    case QChar::Other_Surrogate:
    case QChar::Other_PrivateUse:
    case QChar::Separator_Line:
    case QChar::Separator_Paragraph:
      break;
    default:
      kept += text.sliced(i, pair ? 2 : 1);
    }
    i += pair;
  }
  return kept.trimmed();
}

QByteArray queryPacket(const QByteArray &token)
{
  return token.size() == kTokenSize ? packetOf(kQuery, token) : QByteArray();
}

std::optional<QByteArray> parseQuery(QByteArrayView packet)
{
  if (!isPacket(packet, kQuery))
    return std::nullopt;
  return packet.sliced(kTokenAt, kTokenSize).toByteArray();
}

QByteArray answerPacket(const Answer &answer)
{
  const auto identity = QByteArray::fromHex(answer.identity.toLatin1());
  const auto name = shortened(answer.name, kNameSize);
  if (answer.token.size() != kTokenSize || identity.size() != kIdentitySize || name.isEmpty() || !answer.port)
    return {};
  auto packet = packetOf(kAnswer, answer.token);
  qToBigEndian(answer.port, packet.data() + kPortAt);
  packet.replace(kIdentityAt, kIdentitySize, identity);
  const auto system = shortened(answer.system, kSystemSize);
  packet.replace(kSystemAt, system.size(), system);
  packet.replace(kNameAt, name.size(), name);
  return packet;
}

std::optional<Answer> parseAnswer(QByteArrayView packet)
{
  if (!isPacket(packet, kAnswer))
    return std::nullopt;
  const auto system = textAt(packet, kSystemAt, kSystemSize);
  const auto name = textAt(packet, kNameAt, kNameSize);
  const auto port = qFromBigEndian<quint16>(packet.data() + kPortAt);
  if (!system || !name || name->isEmpty() || !port)
    return std::nullopt;
  return Answer{packet.sliced(kTokenAt, kTokenSize).toByteArray(),
                QString::fromLatin1(packet.sliced(kIdentityAt, kIdentitySize).toByteArray().toHex()), *system, *name, port};
}

quint16 discoveryPort()
{
  bool valid = false;
  const auto port = qEnvironmentVariable("DESKSKIM_DISCOVERY_PORT").toUShort(&valid);
  return valid && port ? port : kPort;
}

bool RateLimit::allow(quint32 address, qint64 milliseconds)
{
  if (const auto second = milliseconds / 1000; second != m_second) {
    m_second = second;
    m_total = 0;
    m_answers.clear();
  }
  if (m_total >= kTotal || m_answers.value(address) >= kPerAddress)
    return false;
  ++m_total;
  ++m_answers[address];
  return true;
}
} // namespace deskskim::discovery
