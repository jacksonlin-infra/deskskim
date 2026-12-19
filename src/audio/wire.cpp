// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "wire.h"

#include <QtEndian>

namespace deskskim {
namespace {
constexpr qsizetype uuidBytes = 16;
constexpr qsizetype generationOffset = 1 + uuidBytes;
constexpr qsizetype serialOffset = generationOffset + 8;

bool validControl(const AudioControlFrame &frame)
{
  const auto type = frame.type;
  return type >= AudioMessage::Prepare && type <= AudioMessage::Suspended &&
         !frame.grant.route.recipient.isNull() && frame.grant.route.generation != 0 &&
         (type == AudioMessage::Ready ? frame.grant.serial != 0 : frame.grant.serial == 0);
}
}

QByteArray encodeAudioControl(const AudioControlFrame &frame)
{
  if (!validControl(frame))
    return {};
  QByteArray bytes(1, static_cast<char>(frame.type));
  bytes += frame.grant.route.recipient.toRfc4122();
  bytes.resize(audioControlBytes);
  qToBigEndian(frame.grant.route.generation, bytes.data() + generationOffset);
  qToBigEndian(frame.grant.serial, bytes.data() + serialOffset);
  return bytes;
}

std::optional<AudioControlFrame> decodeAudioControl(QByteArrayView bytes)
{
  if (bytes.size() != audioControlBytes)
    return {};
  const AudioControlFrame frame{static_cast<AudioMessage>(bytes[0]),
                               {{QUuid::fromRfc4122(bytes.sliced(1, uuidBytes)),
                                 qFromBigEndian<quint64>(bytes.data() + generationOffset)},
                                qFromBigEndian<quint64>(bytes.data() + serialOffset)}};
  return validControl(frame) ? std::optional{frame} : std::nullopt;
}

QByteArray frameAudioPacket(QByteArray packet)
{
  if (packet.isEmpty() || packet.size() > maximumAudioPacket)
    return {};
  QByteArray prefix(audioMediaPrefix, Qt::Uninitialized);
  qToBigEndian(static_cast<quint16>(packet.size()), prefix.data());
  return prefix + packet;
}

qsizetype audioPacketLength(QByteArrayView prefix)
{
  if (prefix.size() != audioMediaPrefix)
    return 0;
  const auto length = qFromBigEndian<quint16>(prefix.data());
  return length > 0 && length <= maximumAudioPacket ? length : 0;
}

QByteArray syntheticAudioFrame(quint64 &sampleIndex)
{
  QByteArray samples(2 * pcmMinSamples, Qt::Uninitialized);
  // An exact 750 Hz square wave with a bounded peak, generated only in test mode.
  for (auto offset = 0; offset < samples.size(); offset += 2) {
    qToLittleEndian<qint16>(sampleIndex % 64 < 32 ? 4000 : -4000, samples.data() + offset);
    ++sampleIndex;
  }
  return samples;
}

}
