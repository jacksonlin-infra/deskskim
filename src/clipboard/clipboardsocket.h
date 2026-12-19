#pragma once

#include "clipboardsession.h"
#include "net/IDataSocket.h"

#include <algorithm>

namespace deskskim {

class ClipboardSocket
{
public:
  ClipboardSocket(IDataSocket &stream, quint32 limit)
    : session(limit, [&stream](const QByteArray &packet) { stream.write(packet.constData(), packet.size()); }),
      m_stream(stream)
  {
  }

  bool read(const std::function<ClipboardStamp()> &stamp, const ClipboardSession::Accept &accept,
            const ClipboardSession::Deliver &deliver, const ClipboardSession::Focus &focus = {},
            const ClipboardSession::Capture &capture = {})
  {
    // The core schedules another drain on its timer if the event budget is spent.
    qsizetype budget = ClipboardSession::maximumFrameBytes * 2;
    for (int messages = 0; messages < 16 && budget > 0; ++messages) {
      if (!fill(ClipboardSession::headerBytes, budget))
        return true;
      const auto length = ClipboardSession::frameBytes(m_frame);
      if (length <= 0)
        return false;
      if (!fill(length, budget))
        return true;
      if (!session.receive(m_frame, stamp(), accept, deliver, focus, capture))
        return false;
      m_frame.clear();
    }
    return true;
  }

  ClipboardSession session;

private:
  bool fill(qsizetype length, qsizetype &budget)
  {
    const auto buffered = m_frame.size();
    const auto available = std::min<qsizetype>({length - buffered, budget, m_stream.getSize()});
    if (available > 0) {
      m_frame.resize(buffered + available);
      const auto count = m_stream.read(m_frame.data() + buffered, available);
      m_frame.resize(buffered + count);
      budget -= count;
    }
    return m_frame.size() >= length;
  }

  IDataSocket &m_stream;
  QByteArray m_frame;
};

}
