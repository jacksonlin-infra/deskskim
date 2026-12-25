// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "return_protocol.h"

#include <QtEndian>

namespace deskskim {
namespace {
constexpr qsizetype generationOffset = 1;
constexpr qsizetype timeOffset = generationOffset + 8;
constexpr qsizetype samplesOffset = timeOffset + 8;
constexpr qint64 latestTime = qint64(1) << 62; // leaves room for the arithmetic of the buffer

QByteArray message(ReturnMessage type, quint64 generation, qsizetype body)
{
  QByteArray bytes(returnPrefixBytes + body, Qt::Uninitialized);
  qToBigEndian(static_cast<quint16>(body), bytes.data());
  bytes[returnPrefixBytes] = static_cast<char>(type);
  qToBigEndian(generation, bytes.data() + returnPrefixBytes + generationOffset);
  return bytes;
}
}

QByteArray encodeReturnCommand(const ReturnCommand &command)
{
  return message(command.type, command.generation, returnCommandBytes);
}

QByteArray encodeReturnFrame(const ReturnFrame &frame)
{
  auto bytes = message(ReturnMessage::Frame, frame.generation, returnFrameBytes);
  qToBigEndian(frame.captureNs, bytes.data() + returnPrefixBytes + timeOffset);
  qToLittleEndian<qint16>(frame.pcm.data(), returnFrameValues, bytes.data() + returnPrefixBytes + samplesOffset);
  return bytes;
}

std::optional<ReturnCommand> decodeReturnCommand(QByteArrayView body)
{
  if (body.size() != returnCommandBytes)
    return {};
  const ReturnCommand command{static_cast<ReturnMessage>(body[0]), qFromBigEndian<quint64>(body.data() + generationOffset)};
  if ((command.type != ReturnMessage::Start && command.type != ReturnMessage::Stop) || !command.generation)
    return {};
  return command;
}

bool decodeReturnFrame(QByteArrayView body, ReturnFrame &frame)
{
  if (body.size() != returnFrameBytes || body[0] != static_cast<char>(ReturnMessage::Frame))
    return false;
  frame.generation = qFromBigEndian<quint64>(body.data() + generationOffset);
  frame.captureNs = qFromBigEndian<qint64>(body.data() + timeOffset);
  if (!frame.generation || frame.captureNs < 0 || frame.captureNs >= latestTime)
    return false;
  qFromLittleEndian<qint16>(body.data() + samplesOffset, returnFrameValues, frame.pcm.data());
  return true;
}

qsizetype returnBodyLength(QByteArrayView prefix)
{
  return prefix.size() < returnPrefixBytes ? 0 : qFromBigEndian<quint16>(prefix.data());
}

void ReturnLease::command(const ReturnCommand &command, ReturnTime now)
{
  if (command.generation < m_generation)
    return;
  if (command.type == ReturnMessage::Stop) {
    m_generation = command.generation;
    m_granted = false;
  } else if (command.generation > m_generation || m_granted) {
    m_generation = command.generation;
    m_granted = true;
    m_deadline = now + returnLease;
  }
}

}
