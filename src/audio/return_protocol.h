// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// The connection that carries the sound of a controlled computer to the controller. The controlled computer opens it
// with the handshake of the other channels (ExtensionProtocol.h, returnChannelMagic). Then both sides send messages:
// a 16-bit length, a type, a generation, and for a frame the capture time and the samples.
#pragma once

#include "return_capture.h"

#include <QByteArray>
#include <array>
#include <chrono>
#include <optional>

namespace deskskim {

using ReturnTime = std::chrono::steady_clock::time_point;

// From the controller. Every start has a new generation and is repeated to keep it going.
inline constexpr auto returnRenewEvery = std::chrono::milliseconds(250);
inline constexpr auto returnLease = std::chrono::seconds(1);

enum class ReturnMessage : quint8 { Start = 1, Stop = 2, Frame = 3 };

struct ReturnCommand
{
  ReturnMessage type; // Start or Stop
  quint64 generation;
};

struct ReturnFrame
{
  quint64 generation = 0;
  qint64 captureNs = 0; // clock of the sender
  std::array<qint16, returnFrameValues> pcm{};
};

inline constexpr qsizetype returnPrefixBytes = 2;
inline constexpr qsizetype returnCommandBytes = 1 + 8;
inline constexpr qsizetype returnFrameBytes = 1 + 8 + 8 + 2 * returnFrameValues;

// Including the length in front.
QByteArray encodeReturnCommand(const ReturnCommand &command);
QByteArray encodeReturnFrame(const ReturnFrame &frame);

// Without it. The size has to match exactly.
std::optional<ReturnCommand> decodeReturnCommand(QByteArrayView body);
bool decodeReturnFrame(QByteArrayView body, ReturnFrame &frame);

qsizetype returnBodyLength(QByteArrayView prefix);

inline qint64 returnNanoseconds(ReturnTime time)
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count();
}

// On the controlled computer: capture only between a start and its stop, and only while the controller keeps asking.
class ReturnLease
{
public:
  void command(const ReturnCommand &command, ReturnTime now);
  bool active(ReturnTime now) const { return m_granted && now < m_deadline; }
  quint64 generation() const { return m_generation; }

private:
  quint64 m_generation = 0;
  bool m_granted = false; // taken back by a stop only, so a late renewal continues after the deadline
  ReturnTime m_deadline;
};

}
