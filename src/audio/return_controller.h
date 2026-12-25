// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "return_output.h"

#include <QUuid>
#include <deque>
#include <functional>
#include <map>

namespace deskskim {

// On the controller: plays the sound of one computer at a time. That is the one that has the mouse, unless the user chose
// one to be heard all the time. It only knows devices whose connection was authorized, by their input session. One thread, except for the buffer behind the output.
class ReturnController
{
public:
  using Send = std::function<void(const QUuid &session, const QByteArray &bytes)>;

  ReturnController(std::unique_ptr<ReturnOutput> output, Send send);
  ~ReturnController();

  void joined(const QUuid &session, ReturnTime now);
  void departed(const QUuid &session);

  // The input session that has the mouse, null for the controller itself. Also keeps the time: call it every 10 ms,
  // and with the current session right before receive().
  void focus(const QUuid &session, ReturnTime now);

  // The device to be heard wherever the mouse is, null for none. While it is not connected the sound follows the mouse.
  // Takes effect with the next focus().
  void stick(const QUuid &session) { m_stick = session; }

  // Any part of the stream. False when the connection has to be closed.
  bool receive(const QUuid &session, QByteArrayView bytes, ReturnTime now);

  // Nobody is connected and the output is closed: focus() has nothing left to do.
  bool idle() const { return m_peers.empty() && !m_started; }
  // Whose sound is coming out right now.
  QUuid heard() const;
  ReturnOutput::State output() const { return m_output->state(); }
  ReturnPlayout::Stats stats() const { return m_buffer.stats(); }

private:
  struct Peer
  {
    QByteArray partial;    // less than one message
    quint64 generation = 0; // the last one it was asked for
    bool capturing = false;
    std::optional<ReturnTime> left; // still capturing, in case the mouse comes back
    ReturnTime renewAt;
    double allowance;
    ReturnTime allowanceAt;
    int afterStop = 0;
    // The last frames while it captures, heard or not. When the mouse is back after a moment, the sound goes on from
    // these and does not wait for the buffer to fill again.
    std::deque<std::pair<ReturnFrame, qint64>> recent;
  };
  bool accept(const QUuid &session, Peer &peer, QByteArrayView body, ReturnTime now);
  void command(const QUuid &session, Peer &peer, ReturnMessage type);

  ReturnBuffer m_buffer; // outlives the output
  std::unique_ptr<ReturnOutput> m_output;
  Send m_send;
  std::map<QUuid, Peer> m_peers;
  QUuid m_target;
  QUuid m_stick;
  quint64 m_generation = 0;
  bool m_started = false;
  ReturnTime m_wanted; // the last time a device was capturing for us
  ReturnFrame m_frame;
};

}
